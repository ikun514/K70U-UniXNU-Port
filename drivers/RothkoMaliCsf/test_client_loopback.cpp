// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "RothkoMaliCsfClient.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>

namespace {

struct Pool {
    uint64_t *pages[64]{};
    uint64_t pas[64]{};
    bool used[64]{};
    uint32_t allocs = 0, frees = 0;
};

uint64_t *p_alloc(void *ctx, uint64_t *pa_out) {
    auto *p = static_cast<Pool *>(ctx);
    for (uint32_t i = 0; i < 64; ++i) {
        if (!p->used[i]) {
            if (!p->pages[i]) {
                p->pages[i] = static_cast<uint64_t *>(std::calloc(512, sizeof(uint64_t)));
                p->pas[i] = 0x110000000ULL + uint64_t(i) * 4096ULL;
            }
            p->used[i] = true;
            p->allocs++;
            *pa_out = p->pas[i];
            return p->pages[i];
        }
    }
    return nullptr;
}

void p_free(void *ctx, uint64_t pa, uint64_t *cpu) {
    auto *p = static_cast<Pool *>(ctx);
    for (uint32_t i = 0; i < 64; ++i) {
        if (p->used[i] && p->pas[i] == pa && p->pages[i] == cpu) {
            p->used[i] = false;
            p->frees++;
            return;
        }
    }
    assert(!"pool mismatch");
}

uint64_t *p_map(void *ctx, uint64_t pa) {
    auto *p = static_cast<Pool *>(ctx);
    for (uint32_t i = 0; i < 64; ++i) {
        if (p->used[i] && p->pas[i] == pa) return p->pages[i];
    }
    return nullptr;
}

struct HwState {
    uint64_t next_pa = 0x250000000ULL;
    uint32_t releases = 0, sync_to = 0, sync_from = 0, packets = 0;
    uint64_t last_insert = 0;
};

int hw_alloc(void *ctx, uint64_t bytes, uint32_t, uint32_t,
             uint64_t *pa_out, void **cookie_out, uint64_t (**cb)(void *, uint64_t)) {
    auto *h = static_cast<HwState *>(ctx);
    *pa_out = h->next_pa;
    h->next_pa += bytes + 0x10000ULL;
    *cookie_out = nullptr;
    *cb = nullptr;
    return ROTHKO_MALI_OK;
}

int hw_import(void *ctx, uint64_t, uint64_t bytes, uint32_t,
              uint64_t *pa_out, void **cookie_out, uint64_t (**cb)(void *, uint64_t)) {
    return hw_alloc(ctx, bytes, 0, 12, pa_out, cookie_out, cb);
}

void hw_release(void *ctx, void *, uint64_t, uint32_t) {
    static_cast<HwState *>(ctx)->releases++;
}

int hw_sync(void *ctx, void *, uint64_t, uint64_t, uint32_t dir) {
    auto *h = static_cast<HwState *>(ctx);
    if (dir == ROTHKO_MALI_SYNC_TO_DEVICE) h->sync_to++;
    else h->sync_from++;
    return ROTHKO_MALI_OK;
}

int hw_enqueue(void *ctx, uint32_t, uint32_t, uint64_t, uint64_t, uint32_t, uint64_t, uint32_t) {
    auto *h = static_cast<HwState *>(ctx);
    h->packets++;
    h->last_insert += ROTHKO_MALI_SUBMIT_PKT_BYTES;
    return ROTHKO_MALI_OK;
}

int hw_terminate(void *, uint32_t, uint64_t) { return 0; }

} // namespace

int main() {
    Pool pool{};
    HwState hw{};
    RothkoMaliHwOps hops{ &hw, hw_release, nullptr, hw_sync, hw_enqueue, hw_terminate, nullptr, nullptr };
    RothkoLpaeOps lops{ &pool, p_alloc, p_free, p_map, nullptr };
    RothkoLpaeTableMeta meta[32];
    RothkoMaliClient kmd{};
    assert(rothko_mali_init(&kmd, &hops, &lops, meta, 32U,
                            ROTHKO_MALI_DEV_FLAG_HW_LIVE | ROTHKO_MALI_DEV_FLAG_MCU_READY) == ROTHKO_MALI_OK);
    RothkoMaliAllocOps aops{ &hw, hw_alloc, hw_import };
    rothko::mali::LoopbackTransport tr(&kmd, &aops);
    rothko::mali::Phase1Client client(tr);

    assert(client.open(2U, 4096U) == ROTHKO_MALI_OK);
    assert(client.device_info().gpu_id == ROTHKO_MALI_GPU_ID_G720);
    assert(client.device_info().memattr_nc_idx == 1U);

    // Normal-WB + non-coherent interconnect: BOTH WC-flagged and imported BOs MUST issue BO_CPU_SYNC.
    rothko::mali::GpuBuffer stream{}, imported{};
    assert(client.allocate_and_map(4096ULL, ROTHKO_MALI_BO_FLAG_WRITE_COMBINE,
                                   ROTHKO_MALI_VM_FLAG_READ, stream) == ROTHKO_MALI_OK);
    assert(client.import_and_map(0x00100000ULL, 8192ULL,
                                 ROTHKO_MALI_VM_FLAG_READ | ROTHKO_MALI_VM_FLAG_WRITE, imported) == ROTHKO_MALI_OK);

    assert(client.make_gpu_visible(stream) == ROTHKO_MALI_OK);
    assert(client.make_gpu_visible(imported) == ROTHKO_MALI_OK);
    assert(hw.sync_to == 2U && client.wc_skipped_syncs() == 0U);

    uint64_t fence = 0, completed = 0;
    assert(client.submit(0U, stream.gpu_va, 168U, 0U, fence) == ROTHKO_MALI_OK);
    assert(fence == 1ULL && hw.packets == 1U);
    assert(client.wait(0U, fence, 1000ULL, completed) == ROTHKO_MALI_ERR_TIMEOUT);
    assert(client.retire(stream) == ROTHKO_MALI_OK);

    // Stream BO is still in flight -> deferred!
    RothkoMaliAbiStatus st{};
    assert(client.query_status(st) == ROTHKO_MALI_OK);
    assert(st.deferred_retires == 2U && hw.releases == 0U);

    // Complete fence -> stream retired automatically.
    assert(rothko_mali_complete_and_retire(&kmd, client.group_id(), 0U, fence, hw.last_insert, 0U, nullptr, nullptr) == ROTHKO_MALI_OK);
    assert(client.wait(0U, fence, 1000ULL, completed) == ROTHKO_MALI_OK && completed == fence);
    assert(hw.releases == 1U);

    assert(client.make_cpu_visible(imported) == ROTHKO_MALI_OK);
    assert(hw.sync_from == 1U && client.issued_syncs() == 3U);
    assert(client.retire(imported) == ROTHKO_MALI_OK);
    assert(hw.releases == 2U);

    assert(client.close_group() == ROTHKO_MALI_OK);
    assert(rothko_mali_client_close(&kmd) == ROTHKO_MALI_OK);
    assert(pool.allocs == pool.frees);
    for (auto *pg : pool.pages) std::free(pg);
    std::puts("PASS: Phase1Client six-primitive loopback (mandatory PoC sync, deferred retire)");
    return 0;
}

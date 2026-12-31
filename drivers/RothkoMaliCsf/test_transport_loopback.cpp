// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "RothkoMaliCsfTransport.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>

namespace {

struct Pool {
    uint64_t *pages[128]{};
    uint64_t pas[128]{};
    bool used[128]{};
    uint32_t allocs = 0, frees = 0;
};

uint64_t *p_alloc(void *ctx, uint64_t *pa_out) {
    auto *p = static_cast<Pool *>(ctx);
    for (uint32_t i = 0; i < 128; ++i) {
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
    for (uint32_t i = 0; i < 128; ++i) {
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
    for (uint32_t i = 0; i < 128; ++i) {
        if (p->used[i] && p->pas[i] == pa) return p->pages[i];
    }
    return nullptr;
}

struct HwState {
    uint64_t next_pa = 0x280000000ULL;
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

int hw_write_qword(void *, void *, uint64_t, uint64_t) { return ROTHKO_MALI_OK; }

int hw_read_ts(void *ctx, uint64_t *ts_out, uint32_t *flush_out) {
    auto *h = static_cast<HwState *>(ctx);
    *ts_out = 13000000ULL + uint64_t(h->packets) * 1000ULL;
    *flush_out = h->packets;
    return ROTHKO_MALI_OK;
}

struct FakeMapper final : rothko::mali::IMemoryMapper {
    std::unordered_map<uint32_t, uint8_t *> maps;
    uint32_t map_calls = 0, unmap_calls = 0;
    uint8_t *map_bo(uint32_t token, uint64_t expected_bytes) override {
        auto *ptr = static_cast<uint8_t *>(std::calloc(1, static_cast<size_t>(expected_bytes)));
        maps[token] = ptr;
        map_calls++;
        return ptr;
    }
    void unmap_bo(uint32_t token, uint8_t *ptr, uint64_t) override {
        assert(maps.count(token) && maps[token] == ptr);
        std::free(ptr);
        maps.erase(token);
        unmap_calls++;
    }
};

} // namespace

int main() {
    Pool pool{};
    HwState hw{};
    FakeMapper mapper{};
    RothkoMaliHwOps hops{ &hw, hw_release, nullptr, hw_sync, hw_enqueue, hw_terminate, hw_write_qword, hw_read_ts };
    RothkoLpaeOps lops{ &pool, p_alloc, p_free, p_map, nullptr };
    RothkoLpaeTableMeta meta[64];
    RothkoMaliClient kmd{};
    assert(rothko_mali_init(&kmd, &hops, &lops, meta, 64U,
                            ROTHKO_MALI_DEV_FLAG_HW_LIVE | ROTHKO_MALI_DEV_FLAG_MCU_READY) == ROTHKO_MALI_OK);
    RothkoMaliAllocOps aops{ &hw, hw_alloc, hw_import };
    rothko::mali::LoopbackTransport loop(&kmd, &aops);
    rothko::mali::RothkoMaliTransport tr(loop, &mapper);

    const char *err = nullptr;
    assert(tr.open(&err));
    const auto props = tr.make_hw_props();
    assert(props.gpu_id == ROTHKO_MALI_GPU_ID_G720);
    assert(props.arch == 12U);
    assert(props.core_count == 12U);
    assert(props.core_id_range == 23U); /* util_last_bit64(0x7700bb) == 23, NOT G925's 27 */
    assert(props.memattr_nc_idx == 1U);
    assert(props.page_size == 4096U);

    assert(tr.create_group(2U, 65536U));
    assert(tr.create_tiler_heap(2097152U, 2U, 8U));
    assert(tr.tiler_heap().handle == 1ULL);
    assert(tr.tiler_heap().ctx_gpu_va == ROTHKO_MALI_KERN_TILER_VA_BASE);
    assert(tr.tiler_heap().first_chunk_gpu_va == ROTHKO_MALI_KERN_TILER_VA_BASE + 0x10000ULL);
    uint64_t ts0 = 0;
    uint32_t fl0 = 99U;
    assert(tr.read_timestamp(ts0, &fl0) && ts0 == 13000000ULL && fl0 == 0U);

    // Exec shader BO + CPU-mapped data BO + GPU-only BO (36 MiB -> 2 chunks!) + imported BO.
    rothko::mali::RothkoTransportBo shader{}, data{}, gpu_only{}, imported{};
    assert(tr.alloc_bo(4096ULL, true, shader));
    assert(shader.gpu_va == rothko::mali::kRothkoDefaultExecVaBase && shader.cpu_ptr != nullptr);
    assert(tr.alloc_bo(8192ULL, false, data));
    assert(data.gpu_va == rothko::mali::kRothkoDefaultDataVaBase && data.cpu_ptr != nullptr);
    assert(tr.alloc_bo_gpu_only(36ULL * 1024ULL * 1024ULL, gpu_only));
    assert(gpu_only.gpu_only && gpu_only.cpu_ptr == nullptr && gpu_only.chunks.size() == 2U);
    assert(gpu_only.chunks[0].bytes == 32ULL * 1024ULL * 1024ULL);
    assert(gpu_only.chunks[1].bytes == 4ULL * 1024ULL * 1024ULL);
    assert(tr.import_bo(reinterpret_cast<void *>(0x00400000ULL), 16384ULL, false, imported));
    assert(imported.imported && imported.cpu_token == 0U);

    // Mandatory PoC sync on both CPU-mapped and chunked GPU-only BOs.
    assert(tr.bo_cpu_sync(data.handle, 0ULL, 8192ULL, ROTHKO_MALI_SYNC_TO_DEVICE));
    assert(tr.bo_cpu_sync(gpu_only.handle, 31ULL * 1024ULL * 1024ULL, 2ULL * 1024ULL * 1024ULL,
                          ROTHKO_MALI_SYNC_TO_DEVICE));
    assert(hw.sync_to == 3U); /* 1 for data + 2 chunks spanned on gpu_only */

    uint64_t fence = 0, done = 0;
    assert(tr.submit(0U, data.gpu_va, 168U, 0U, fence) && fence == 1ULL);
    assert(!tr.wait(0U, fence, 1000ULL, done));
    assert(rothko_mali_complete_and_retire(&kmd, tr.group().group_id, 0U, fence,
                                           hw.last_insert, 0U, nullptr, nullptr) == ROTHKO_MALI_OK);
    assert(tr.wait(0U, fence, 1000ULL, done) && done == 1ULL);
    assert(tr.bo_cpu_sync(data.handle, 0ULL, 8192ULL, ROTHKO_MALI_SYNC_FROM_DEVICE));
    assert(hw.sync_from == 1U);

    // Free explicit BOs and let close() release the rest cleanly.
    assert(tr.free_bo(gpu_only.handle));
    assert(tr.free_bo(shader.handle));
    tr.close();
    assert(mapper.map_calls == 2U && mapper.unmap_calls == 2U && mapper.maps.empty());
    assert(hw.releases == 8U); /* shader + data + 2 gpu_only chunks + imported + tiler ctx + 2 tiler chunks */
    assert(rothko_mali_client_close(&kmd) == ROTHKO_MALI_OK);
    assert(pool.allocs == pool.frees);
    for (auto *pg : pool.pages) std::free(pg);
    std::puts("PASS: RothkoMaliTransport loopback (v12 core_id_range=23, NC=1, PoC sync, 36 MiB chunked gpu_only)");
    return 0;
}

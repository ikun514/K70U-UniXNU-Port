// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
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
    unsigned writes = 0;
    uint64_t header[ROTHKO_MALI_TILER_MAX_CHUNKS]{};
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

int hw_write_qword(void *context, void *, uint64_t offset, uint64_t value) {
    auto *h = static_cast<HwState *>(context);
    assert(offset == 0); // only chunk links, never a descriptor in the firmware context
    h->header[h->writes++ % ROTHKO_MALI_TILER_MAX_CHUNKS] = value;
    return ROTHKO_MALI_OK;
}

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

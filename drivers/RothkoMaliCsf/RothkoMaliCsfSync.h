// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace RothkoMaliXnu {
// One budget across all user clients. Retain only full imported planes.
// The owning client's lock serializes access to each map and its counters.
struct SyncBudget {
    static constexpr uint64_t limit = 32ULL << 20;
    uint64_t used = 0;
    bool reserve(uint64_t bytes) {
        uint64_t old = __atomic_load_n(&used, __ATOMIC_RELAXED);
        while (bytes <= limit - old) {
            if (__atomic_compare_exchange_n(&used, &old, old + bytes, false,
                                            __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return true;
        }
        return false;
    }
    void refund(uint64_t bytes) {
        __atomic_fetch_sub(&used, bytes, __ATOMIC_RELAXED);
    }
};

struct SyncStats {
    uint64_t kept = 0, hits = 0, dropped = 0;
};

template<class Map>
struct SyncMapping {
    Map *full = nullptr;

    template<class Create, class Maintain>
    bool sync(SyncBudget &budget, SyncStats &stats, bool imported,
              uint64_t bytes, uint64_t off, uint64_t size, Create create, Maintain maintain) {
        if (!size || off > bytes || size > bytes - off) return false;
        Map *m = full ? full : create(off, size);
        if (!m) return false;
        const uintptr_t base = static_cast<uintptr_t>(m->getVirtualAddress());
        const uint64_t span = full ? bytes : size;
        if (!base || span > UINTPTR_MAX - base || m->getLength() < span) {
            if (!full) m->release();
            return false;
        }
        if (full) ++stats.hits;
        maintain(base + (full ? off : 0), size);
        if (!full) {
            if (imported && !off && size == bytes && bytes >= (1ULL << 20) &&
                bytes <= (16ULL << 20) && m->getLength() == bytes && budget.reserve(bytes)) {
                full = m;
                ++stats.kept;
            } else {
                m->release();
            }
        }
        return true;
    }

    void drop(SyncBudget &budget, SyncStats &stats) {
        if (!full) return;
        const uint64_t bytes = full->getLength();
        full->release();
        full = nullptr;
        budget.refund(bytes);
        ++stats.dropped;
    }
};
}

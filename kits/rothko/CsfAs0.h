// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "CsfLayout.h"

namespace RothkoCsf {
// Start from idle. A bound client must confirm shutdown before restoration.
// Like Panthor, use the noncacheable slot for coherent requests until the
// CPU/GPU interconnect and cache ownership protocol are established.
struct As0 {
    static constexpr uint64_t memattr = 0x4c88; // [0] WB, [1] NC
    static constexpr uint64_t config = (1ULL << 30) | (2ULL << 24) |
                                       ((55ULL - 48) << 6) | 6;
    static unsigned attributes(const Segment &s) {
        return s.cacheMode() == CacheMode::cached ? 0u : 4u;
    }
    enum : unsigned { table = 0x400, attr = 0x408, command = 0x418,
                      fault = 0x41c, status = 0x428, cfg = 0x430 };
    enum : unsigned { pending, occupied, updating, timeout, mismatch, restoring,
                      restoreFailed, completed, faulted };
    unsigned phase = pending, checks = 0, observed = 0, faults = 0;
    bool pinned = false;

    template<class Bus>
    static uint64_t get(Bus &bus, unsigned off) {
        const uint32_t lo = bus.read(off);
        return lo | (uint64_t(bus.read(off+4)) << 32);
    }
    template<class Bus>
    static void put(Bus &bus, unsigned off, uint64_t data) {
        bus.write(off, uint32_t(data));
        bus.write(off+4, uint32_t(data >> 32));
    }
    template<class Bus>
    static bool update(Bus &bus, uint64_t root, uint64_t attributes64, uint64_t mode) {
        put(bus, table, root);
        put(bus, attr, attributes64);
        put(bus, cfg, mode);
        bus.barrier();
        bus.write(command, 1);
        bus.barrier();
        for (unsigned i = 0; i < 2000; ++i) {
            if (!(bus.read(status) & 1)) return true;
            bus.delay();
        }
        return false;
    }

    template<class Bus>
    void run(Bus &bus, uint64_t root) {
        run(bus, root, [] { return true; });
    }

    // If a client is started, require it to stop and flush before restoring.
    // Never reuse the allocation on failed shutdown.
    template<class Bus, class Client>
    void run(Bus &bus, uint64_t root, Client client) {
        if (phase != pending) return;
        phase = occupied;
        if (!root || (root & 4095) || root >= (1ULL << 40) ||
            !bus.idle() || bus.read(status) || bus.read(fault) ||
            get(bus, table) || get(bus, cfg) != 1) return;
        const uint64_t saved = get(bus, attr);
        pinned = true;
        phase = updating;
        if (!update(bus, root, memattr, config)) { phase = timeout; return; }
        observed = bus.read(cfg);
        checks = get(bus, table) == root ? 1u : 0u;
        if (get(bus, attr) == memattr) checks |= 2;
        if (get(bus, cfg) == config) checks |= 4;
        faults = bus.read(fault);
        if (checks == 7 && !faults) {
            const bool stopped = client();
            faults |= bus.read(fault);
            if (!stopped) { phase = restoreFailed; return; }
        }
        phase = restoring;
        if (!bus.idle() || !update(bus, 0, saved, 1) ||
            get(bus, table) || get(bus, attr) != saved || get(bus, cfg) != 1 ||
            !bus.idle()) {
            phase = restoreFailed;
            return;
        }
        faults |= bus.read(fault);
        checks |= 8;
        pinned = false;
        phase = faults ? faulted : checks == 15 ? completed : mismatch;
    }
};
} // namespace RothkoCsf

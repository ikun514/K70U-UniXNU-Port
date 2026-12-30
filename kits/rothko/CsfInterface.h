// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace RothkoCsf {
// K70U shared control page. All offsets below are relative to the validated
// 12-page window. No addresses from firmware are used as CPU pointers.
struct Interface {
    static constexpr unsigned input = 0x2000, output = 0x6000;
    static constexpr uint32_t ping = 1u << 8;
    static constexpr uint32_t halt = 1;
    // CSF MMU_INT_RAWSTAT[31:16] is REQ_COMPLETE, one bit per AS.
    // Keep the raw snapshot for diagnostics, including AS0 UPDATE completion.
    static constexpr bool faulted(uint32_t gpu, uint32_t mmu) {
        return (gpu & 3u) || (mmu & 0xffffu);
    }
    enum : unsigned { noAttempt, badLayout, waiting, fatal, bootTimeout,
                      incompatible, pingTimeout, replied };
    unsigned phase = noAttempt, version = 0, flags = 0, status = 0;
    enum : unsigned { ready = 1, echo = 2, halted = 4, disabled = 8 };

    template<class Bus>
    bool boot(Bus &bus) {
        if (phase != noAttempt) return false;
        phase = badLayout;
        if (bus.load(0) || bus.load(8) != 0x04000000 + input ||
            bus.load(12) != 0x04000000 + output || bus.load(16) != 8 ||
            bus.load(20) != 0xa0 || bus.load(input) || bus.load(output)) return true;
        phase = waiting;
        bus.control(2);
        for (unsigned i = 0; i < 10000; ++i) {
            status = bus.status();
            version = bus.load(0);
            if (status == 3 || bus.fault()) { phase = fatal; break; }
            if (version && status == 1) {
                flags |= ready;
                bus.ready(version);
                phase = incompatible;
                if ((version >> 24) == 3) exchange(bus);
                break;
            }
            bus.delay();
        }
        if (phase == waiting) phase = bootTimeout;
        if ((flags & ready) && phase != fatal && bus.status() == 1) {
            const uint32_t req = bus.load(input);
            // Global state fields supersede GLB_HALT starting with CSF 4.1.
            if ((version >> 24) == 3) {
                bus.request(req | halt);
                for (unsigned i = 0; i < 2000; ++i) {
                    if (bus.status() == 2) { flags |= halted; break; }
                    bus.delay();
                }
            }
        }
        bus.control(0);
        for (unsigned i = 0; i < 10000; ++i) {
            if (!bus.status()) { flags |= disabled; return true; }
            bus.delay();
        }
        return false;
    }

    template<class Bus>
    void exchange(Bus &bus) {
        const unsigned ack = bus.load(output);
        const unsigned req = bus.load(input);
        phase = pingTimeout;
        if ((req ^ ack) & ping) return;
        bus.request(req ^ ping);
        for (unsigned i = 0; i < 2000; ++i) {
            if (bus.status() != 1 || bus.fault()) { phase = fatal; return; }
            if ((bus.load(output) ^ ack) & ping) {
                phase = replied;
                flags |= echo;
                bus.onPing();
                return;
            }
            bus.delay();
        }
    }
};
} // namespace RothkoCsf

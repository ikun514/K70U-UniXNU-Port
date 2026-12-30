// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace Rothko {
// MT6989 GPUFREQ channel 1. Offsets are relative to the 4 KiB SRAM and
// doorbell pages, not the MT6991 offsets. Only handle the initial status
// exchange. No voltage, clock, power or OPP commands.
struct Gpueb {
    static constexpr uintptr_t sram = 0x13c4f000, doorbell = 0x13c62000;
    static constexpr unsigned gpr13 = 0xd50, tx = 0xd90, rx = 0xe68;
    static constexpr unsigned send = 0, notify = 4, ack = 0x74, recv = 0x78;
    static constexpr uint32_t mask = 1u << 1, shared = 0x7fe70000, size = 0x4000;

    static bool present(uint32_t word) { return word && word != 0xffffffffu; }

    enum class Phase { idle, waiting, completed, timeout, unexpected };
    Phase phase = Phase::idle;
    uint32_t result = 0;
    uint64_t began = 0;

    // Caller must own the mailbox and the first 16 KiB of GPUEB_SHARED,
    // prepare that status area, and keep MFG0 powered through completion.
    // Bus methods use byte offsets. Only a single caller drives transitions.
    template<class Bus>
    bool begin(Bus &bus, uint64_t now) {
        if (phase != Phase::idle || !bus.ready()) return false;
        const uint32_t token = bus.load(gpr13);
        if (!present(token) || ((bus.status(send) | bus.status(recv)) & mask) ||
            bus.load(gpr13) != token) return false;
        // 64-bit shared base aligned to word four in the AArch64 IPI union.
        const uint32_t request[8] = {token, 0, 0, 0, shared, 0, size, 0};
        bus.store(gpr13, 0);
        for (unsigned i = 0; i < 8; ++i) bus.store(tx + 4*i, request[i]);
        bus.barrier();
        began = now;
        phase = Phase::waiting;
        bus.signal(notify, mask);
        return true;
    }

    template<class Bus>
    Phase poll(Bus &bus, uint64_t now, uint64_t timeout) {
        if (phase != Phase::waiting) return phase;
        if (now - began >= timeout) return phase = Phase::timeout;
        if (!bus.ready() || !(bus.status(recv) & mask)) return phase;
        bus.barrier();
        const uint32_t command = bus.load(rx + 4);
        result = bus.load(rx + 16);
        bus.barrier();
        bus.signal(ack, mask);
        // Completion only describes the exchange. Shared status must be
        // independently checked before using it to make power decisions.
        return phase = command == 0 ? Phase::completed : Phase::unexpected;
    }
};
} // namespace Rothko

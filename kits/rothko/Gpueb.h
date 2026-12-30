// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace Rothko {
// MT6989 GPUFREQ channel 1. Offsets are relative to the 4 KiB SRAM and
// doorbell pages. The optional identity trial pairs firmware power requests.
// No voltage, clock, OPP or active-sleep commands.
struct Gpueb {
    static constexpr uintptr_t sram = 0x13c4f000, doorbell = 0x13c62000;
    static constexpr unsigned gpr13 = 0xd50, tx = 0xd90, rx = 0xe68;
    static constexpr unsigned send = 0, notify = 4, ack = 0x74, recv = 0x78;
    static constexpr uint32_t mask = 1u << 1, shared = 0x7fe70000, size = 0x4000;

    static bool present(uint32_t word) { return word && word != 0xffffffffu; }

    enum class Phase { idle, waiting, completed, timeout, unexpected };
    Phase phase = Phase::idle;
    uint32_t result = 0;
    uint32_t cookie = 0, command = 0;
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
        cookie = token;
        bus.store(gpr13, 0);
        submit(bus, now, 0, shared);
        return true;
    }

    template<class Bus>
    bool power(Bus &bus, uint64_t now, bool on) {
        if (phase != Phase::completed || !cookie || !bus.ready() ||
            ((bus.status(send) | bus.status(recv)) & mask)) return false;
        submit(bus, now, 6, on ? 1u : 0u);
        return true;
    }

private:
    template<class Bus>
    void submit(Bus &bus, uint64_t now, unsigned cmd, unsigned arg) {
        command = cmd;
        const uint32_t request[8] = {cookie, cmd, 0, 0, arg, 0, cmd ? 0u : size, 0};
        for (unsigned i = 0; i < 8; ++i) bus.store(tx + 4*i, request[i]);
        bus.barrier();
        began = now;
        phase = Phase::waiting;
        bus.signal(notify, mask);
    }

public:
    template<class Bus>
    Phase poll(Bus &bus, uint64_t now, uint64_t timeout) {
        if (phase != Phase::waiting) return phase;
        if (now - began >= timeout) return phase = Phase::timeout;
        if (!bus.ready() || !(bus.status(recv) & mask)) return phase;
        bus.barrier();
        const uint32_t reply = bus.load(rx + 4);
        result = bus.load(rx + 16);
        bus.barrier();
        bus.signal(ack, mask);
        // Completion only describes the exchange. Shared status must be
        // independently checked before using it to make power decisions.
        return phase = reply == command ? Phase::completed : Phase::unexpected;
    }
};

#if defined(ROTHKO_LAB_GPU_ID)
// Single diagnostic worker. At most one reference and one matching release.
// Never submit another message on top of a pending or timed-out transaction.
struct GpuIdTrial {
    enum State : uint32_t { idle, waitOn, release, waitOff, finished, refused, noReply, badReply };
    State state = idle;
    uint32_t onResult = ~0u, offResult = ~0u;
    unsigned id[4]{}, path[4]{};
    uint64_t since = 0;
    Gpueb power{};

    template<class Bus, class Meters>
    void step(Bus &bus, const Meters &meters, uint64_t now) {
        using Phase = Gpueb::Phase;
        if (state >= finished) return;
        if (state == idle) {
            if (bus.exchange.phase != Phase::completed || bus.exchange.result ||
                !bus.ready() || bus.shared[0x1c/4] || bus.shared[0xc4/4] != 1 ||
                bus.shared[0xd0/4] != 0x7700bb || !meters.gpuPath(path) || path[0] != 0x3312) {
                state = refused;
                return;
            }
            power = bus.exchange;
            state = power.power(bus, now, true) ? waitOn : refused;
            return;
        }
        if (state == waitOn || state == waitOff) {
            const auto phase = power.poll(bus, now, 100000);
            if (phase == Phase::waiting) return;
            if (phase == Phase::timeout) { state = noReply; return; }
            if (state == waitOff) {
                offResult = power.result;
                state = phase == Phase::completed && int32_t(offResult) >= 0 ? finished : badReply;
                return;
            }
            onResult = power.result;
            if (phase != Phase::completed || int32_t(onResult) < 0) {
                // Release only if the shared count confirms acquisition.
                if (bus.shared[0x1c/4] != 1) { state = badReply; return; }
                power.phase = Phase::completed;
            } else {
                // read(20) rechecks power, isolation and EMI immediately before ID.
                if (meters.gpuPath(path) && !meters.read(20, id))
                    for (unsigned &word : id) word = 0;
            }
            since = now;
            state = release;
        }
        if (state == release) {
            if (power.power(bus, now, false)) state = waitOff;
            else if (now-since >= 100000) state = noReply;
        }
    }
};
#endif
} // namespace Rothko

// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace Rothko {
// MT6989 GPUFREQ channel 1. Offsets are relative to the 4 KiB SRAM and
// doorbell pages. The optional identity trial pairs firmware power requests.
// No direct voltage, clock or OPP commands.
struct Gpueb {
    static constexpr uintptr_t sram = 0x13c4f000, doorbell = 0x13c62000;
    static constexpr unsigned gpr13 = 0xd50, tx = 0xd90, rx = 0xe68;
    static constexpr unsigned send = 0, notify = 4, ack = 0x74, recv = 0x78;
    static constexpr uint32_t mask = 1u << 1, shared = 0x7fe70000, size = 0x4000;

    // Preserve delayed probing without a client. A published CSF submission
    // has already started a bounded wait in the submitting process.
    static constexpr bool initDue(uint64_t elapsedUs, bool submitted) {
        return submitted || elapsedUs >= 45000000;
    }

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
    bool power(Bus &bus, uint64_t now, bool on, bool active = false) {
        if (phase != Phase::completed || !cookie || !bus.ready() ||
            ((bus.status(send) | bus.status(recv)) & mask)) return false;
        submit(bus, now, active ? 7 : 6, on ? 1u : 0u);
        return true;
    }

#if defined(ROTHKO_LAB_GPU_RELEASE) || defined(ROTHKO_LAB_MALI_LIVE)
    // MT6989 MFG2_BEFORE_OFF. GPUEB takes a POST_ACTIVE reference when
    // L2 comes up. It must see PRE_SLEEP while L2 is still powered.
    static constexpr unsigned footprint = 0xd60;
    enum class L2 { on, prepared, off };
    template<class Bus>
    bool matchesL2(Bus &bus, L2 stage) const {
        // The L2 power domain holds an additional active reference until
        // the hardware power-off request. Never release it through IPI 7.
        return bus.ready() && bus.shared[7] == 1 &&
               bus.shared[11] == (stage == L2::off ? 1u : 2u) &&
               !((bus.status(send) | bus.status(recv)) & mask) &&
               (bus.load(footprint) & 0xff) == (stage == L2::on ? 0x86u : 0x87u) &&
               // The shared DVFS snapshot can lag the private PRE_SLEEP bit.
               !(bus.shared[0xcc/4] & 0x22); // neither POWER_OFF nor SLEEP
    }
    template<class Bus>
    bool beforeL2Off(Bus &bus, uint64_t now) {
        if (phase != Phase::completed || !cookie || command != 7 || result != 1 ||
            !matchesL2(bus, L2::on)) return false;
        submit(bus, now, 17, 18, ~0u); // SET_MFGSYS_CONFIG, BEFORE_OFF, IGNORE
        return true;
    }
#endif

private:
    template<class Bus>
    void submit(Bus &bus, uint64_t now, unsigned cmd, unsigned arg, unsigned val = 0) {
        command = cmd;
        const uint32_t request[8] = {cookie, cmd, 0, 0, arg, val, cmd ? 0u : size, 0};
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
    enum State : uint32_t { idle, waitOn, release, waitOff, finished, refused, noReply, badReply,
                            waitActive, sample, deactivate, waitIdle, held };
    State state = idle;
    uint32_t onResult = ~0u, offResult = ~0u, activeResult = ~0u, idleResult = ~0u;
    unsigned id[4]{}, path[4]{}, clocks[4]{}, present[4]{}, features[4]{};
    unsigned as0[4]{}, smmu[4]{};
    uint64_t since = 0;
    Gpueb power{};

    template<class Bus, class Meters>
    void step(Bus &bus, const Meters &meters, uint64_t now) {
        using Phase = Gpueb::Phase;
        if ((state >= finished && state <= badReply) || state == held) return;
        if (state == idle) {
            if (bus.exchange.phase != Phase::completed || bus.exchange.result ||
                !bus.ready() || bus.shared[0x1c/4] || bus.shared[0x2c/4] || bus.shared[0xc4/4] != 1 ||
                bus.shared[0xd0/4] != 0x7700bb || !meters.gpuPath(path) || path[0] != 0x3312) {
                state = refused;
                return;
            }
            power = bus.exchange;
            state = power.power(bus, now, true) ? waitOn : refused;
            return;
        }
        if (state == waitOn || state == waitOff || state == waitActive || state == waitIdle) {
            const auto phase = power.poll(bus, now, 100000);
            if (phase == Phase::waiting) return;
            if (phase == Phase::timeout) { state = noReply; return; }
            const bool ok = phase == Phase::completed && int32_t(power.result) >= 0;
            since = now;
            if (state == waitOff) {
                offResult = power.result;
                state = ok && !offResult && !bus.shared[0x1c/4] && !bus.shared[0x2c/4] ?
                        finished : badReply;
                return;
            }
            if (state == waitIdle) {
                idleResult = power.result;
                // F46at/av returned zero on the last IDLE. A positive count
                // contradicts a zero active count in the status page.
                if (!ok || idleResult || bus.shared[0x1c/4] != 1 || bus.shared[0x2c/4]) {
                    state = badReply;
                    return;
                }
                state = release;
#if defined(ROTHKO_LAB_MCU)
                // Make the IDLE acknowledgement observable before POWER_OFF.
                return;
#endif
            } else if (state == waitActive) {
                activeResult = power.result;
                if (phase != Phase::completed || bus.shared[0x1c/4] != 1) {
                    state = badReply;
                    return;
                }
                if (activeResult == 1 && bus.shared[0x2c/4] == 1) state = sample;
                else if (!ok && !bus.shared[0x2c/4]) state = release;
                else { state = badReply; return; }
            } else {
                onResult = power.result;
                if (!ok || onResult != 1 || bus.shared[0x1c/4] != 1 || bus.shared[0x2c/4]) {
                    state = badReply;
                    return;
                }
                if (bus.shared[0xc8/4] == 1 && power.power(bus, now, true, true)) {
                    state = waitActive;
                    return;
                }
                state = sample;
            }
        }
        if (state == sample) {
            // Give firmware a bounded settling interval, even if RPC stays blocked.
            if (now - since < 5000) return;
            clocks[0] = bus.shared[0x44/4];
            clocks[1] = bus.shared[0x48/4];
            clocks[2] = bus.shared[0xcc/4];
            clocks[3] = bus.shared[0x2c/4];
            if (meters.gpuPath(path) && meters.read(20, id) && clocks[3] == 1) {
                meters.capabilities(present, features);
                if (features[0] == 0x2830 && (features[1] & 1) &&
                    features[2] == 0x04200412 && !features[3]) {
                    meters.translation(as0, smmu);
#if defined(ROTHKO_LAB_AS0)
                    if (id[0] == 0xc8700008 && activeResult == 1 && !id[1] && !id[2] && !id[3] &&
                        as0[3] == 2 && !as0[0] && as0[1] == 1 && !as0[2] &&
                        smmu[0] == 0x080f363f && !smmu[1] && !smmu[2] && !smmu[3])
                        bus.roundTrip();
#endif
                }
            }
            since = now;
#if defined(ROTHKO_LAB_GPU_HOLD)
            // Timed lab only. F46bc stalled inside the firmware idle request
            // after MCU use. Do not claim either reference has been returned.
            if (activeResult == 1 && bus.usedMcu()) {
                state = held;
                return;
            }
#endif
            state = activeResult != ~0u ? deactivate : release;
#if defined(ROTHKO_LAB_MCU)
            // The synchronous GPU trial can exceed the mailbox timeout.
            // Submit on the next tick with a fresh timestamp.
            return;
#endif
        }
        if (state == deactivate || state == release) {
            const bool active = state == deactivate;
            uint64_t settle = 0;
#if defined(ROTHKO_LAB_MCU)
            // Keep servicing USB between firmware power transitions.
            if (activeResult == 1) settle = 500000;
#endif
            if (now - since < settle) return;
            // Recheck after the settling delay. Only release the sole
            // reference that this single-owner trial can account for.
            if (!bus.ready() || bus.shared[0x1c/4] != 1 || bus.shared[0x2c/4] != unsigned(active)) {
                state = badReply;
                return;
            }
            if (power.power(bus, now, false, active)) state = active ? waitIdle : waitOff;
            else if (now - since >= settle + 100000) state = noReply;
        }
    }
};
#endif
} // namespace Rothko

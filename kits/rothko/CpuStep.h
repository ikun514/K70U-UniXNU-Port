// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace Rothko {
// Timed K70U lab only. Firmware owns voltage, PLL, domain enable and CCI.
// Only use the vendor FDVFS interface if already selected and populated.
struct CpuStep {
#if defined(ROTHKO_LAB_CPU_ALL)
    static constexpr unsigned first = 0, limit = 8;
#else
    static constexpr unsigned first = 4, limit = 7;
#endif
    static constexpr unsigned bank(unsigned i) { return i < 4 ? 0 : i < 7 ? 1 : 2; }
    static constexpr unsigned initial(unsigned i) { return i < 4 ? 39 : i < 7 ? 27 : 49; }
#if defined(ROTHKO_LAB_CPU_MID_900)
    static constexpr unsigned middleMHz = 900;
#else
    static constexpr unsigned middleMHz = 1000;
#endif
    static constexpr unsigned targetMHz(unsigned i) { return i < 4 ? 1100 : i < 7 ? middleMHz : 1400; }
    static constexpr unsigned vote(unsigned i) { return (targetMHz(i) + 25) / 26; }
    static const volatile uint32_t *domain(const volatile uint32_t *cpu, unsigned i) {
        return cpu + (0x360 + 0x120*bank(i))/4;
    }
    static bool admits(const volatile uint32_t *cpu, unsigned i) {
        const auto *lut = domain(cpu, i);
        if (lut[0x88/4] != initial(i)*26000) return false;
        unsigned last = 4096;
        for (unsigned j = 0; j < 32; ++j) {
            const unsigned mhz = lut[j] & 4095;
            if (!mhz || mhz >= last) return false;
            if (mhz == targetMHz(i)) return true;
            last = mhz;
        }
        return false;
    }
#if defined(ROTHKO_LAB_CPU_ALL)
    // Observe each actual change after one controller period, including
    // a thermal stop. Rejected admission has no votes to restore.
    uint64_t sampleAt = 0;
    void observeChange(bool wasActive, uint64_t now) {
        if (wasActive != active) sampleAt = now + 250000;
    }
    const char *sampleDue(uint64_t now) {
        if (!sampleAt || now < sampleAt) return nullptr;
        sampleAt = 0;
        return active ? "FDAPPLY" : "FDRESET";
    }
#endif
    uint64_t next = 0, changed[16]{}, valid[16]{};
    unsigned prior[8]{}, samples[16]{}, warm = 0, phase = 0;
    unsigned retries = 0, fault = 0, grace = 0, low = 18000, high = 15000;
    bool active = false, done = false;

    template<class Bus> void stop(Bus &bus, unsigned why) {
        if (active) {
            for (unsigned i = first; i < limit; ++i)
                if (bus.read(i) == vote(i)) bus.write(i, prior[i]);
            bus.fence();
            active = false;
        }
        done = true;
        phase = why;
    }

    template<class Bus>
    void tick(Bus &bus, const volatile uint32_t *cpu, const volatile uint32_t *mcu,
              uint64_t us, bool pilot) {
        if (done || us < next) return;
        next = us + 250000;
        if (!pilot || us >= 155000000) return stop(bus, 9);
        if (!cpu || !mcu || !bus.ready() || !cpu[0x81c/4]) return stop(bus, 2);
        for (unsigned i = first; i < limit; ++i) {
            if (i > first && bank(i) == bank(i-1)) continue;
            const auto *lut = domain(cpu, i);
            const unsigned top = i < 4 ? 2000 : i < 7 ? 2850 : 3400;
            if ((lut[0] & 4095) != top || lut[0x8c/4] != 3) return stop(bus, 3);
        }
        // This unit: all four MCU golden values 61, coefficients <= 224000.
        // At 15000 counts the hottest possible reading is below 52 C.
        bool fresh = false;
        for (unsigned j = 0; j < 16; ++j) {
            auto *msr = mcu + (j/4)*64 + 36 + (j%4);
            unsigned v = *msr & 0x1ffff;
            // A group can clear VALID during conversion. Retry only that
            // condition, for at most 2 ms across the entire 16-sensor scan.
            // An out-of-band raw count always fails immediately.
            if (v >= 15000 && v <= 18000) {
                ++retries;
                for (unsigned k = 0; k < 256 && bus.elapsed() - us < 2000; ++k) {
                    bus.pause();
                    v = *msr & 0x1ffff;
                    if (v < 15000 || v > 18000) break;
                }
            }
            // The MT6989 driver converts MSR[15:0]. Check it even while
            // VALID is low. Require recent VALID independently per sensor,
            // and all 16 asserted during admission. Never retain a hot vote.
            const unsigned raw = v & 65535;
            const bool ready = (v & 65536) != 0;
            if (raw < 15000 || raw > 18000 ||
                (!ready && (!active || !valid[j] || us - valid[j] >= 1000000))) {
                fault = ((j+1) << 17) | v;
                if (active || us > 30000000) return stop(bus, 4);
                warm = 0;
                return;
            }
            if (ready) valid[j] = us;
            else ++grace;
            if (raw < low) low = raw;
            if (raw > high) high = raw;
            if (ready && raw != samples[j]) {
                fresh = true;
                changed[j] = us;
                samples[j] = raw;
            }
            if (us - changed[j] >= 2000000) {
                fault = ((j+1) << 17) | v;
                return stop(bus, 5);
            }
        }
        fault = 0;
        if (active) {
            for (unsigned i = first; i < limit; ++i)
                if (bus.read(i) != vote(i)) return stop(bus, 8);
            return;
        }
        if (++warm < 9 || !fresh) return;
        // Validate every domain and every prior vote before the first write.
        for (unsigned i = first; i < limit; ++i) {
            if ((i == first || bank(i) != bank(i-1)) && !admits(cpu, i))
                return stop(bus, 6);
            prior[i] = bus.read(i);
            if (prior[i] != initial(i)) return stop(bus, 7);
        }
        for (unsigned i = first; i < limit; ++i) bus.write(i, vote(i));
        bus.fence();
        active = true;
        phase = 1;
    }
};
}

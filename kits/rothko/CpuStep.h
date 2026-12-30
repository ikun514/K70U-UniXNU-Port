// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace Rothko {
// Timed K70U lab only. Firmware owns voltage, PLL, domain enable and CCI.
// Only use the vendor FDVFS interface if already selected and populated.
struct CpuStep {
    static constexpr unsigned vote = (1200000 + 25999) / 26000;
    uint64_t next = 0, changed = 0;
    unsigned prior[3]{}, samples[16]{}, warm = 0, phase = 0;
    unsigned retries = 0, fault = 0;
    bool active = false, done = false;

    template<class Bus> void stop(Bus &bus, unsigned why) {
        if (active) {
            for (unsigned i = 0; i < 3; ++i)
                if (bus.read(i+4) == vote) bus.write(i+4, prior[i]);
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
        const auto *mid = cpu + 0x480/4;
        if ((mid[0] & 4095) != 2850 || mid[0x8c/4] != 3) return stop(bus, 3);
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
            if (v < 65536+15000 || v > 65536+18000) {
                fault = ((j+1) << 17) | v;
                if (active || us > 30000000) return stop(bus, 4);
                warm = 0;
                return;
            }
            fresh |= v != samples[j];
            samples[j] = v;
        }
        fault = 0;
        if (fresh) changed = us;
        if (us - changed >= 2000000) return stop(bus, 5);
        if (active) {
            for (unsigned i = 4; i <= 6; ++i)
                if (bus.read(i) != vote) return stop(bus, 8);
            return;
        }
        if (++warm < 9 || !fresh) return;
        bool found = false;
        unsigned last = 4096;
        for (unsigned i = 0; i < 32; ++i) {
            unsigned mhz = mid[i] & 4095;
            if (!mhz || mhz >= last) break;
            if (mhz == 1200) { found = true; break; }
            last = mhz;
        }
        if (!found || mid[0x88/4] != 702000) return stop(bus, 6);
        for (unsigned i = 0; i < 3; ++i) {
            prior[i] = bus.read(i+4);
            if (prior[i] != 27) return stop(bus, 7);
        }
        for (unsigned i = 4; i <= 6; ++i) bus.write(i, vote);
        bus.fence();
        active = true;
        phase = 1;
    }
};
}

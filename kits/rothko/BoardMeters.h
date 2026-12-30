// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace Rothko {
// MT6989 K70U. A USB query selects an entire fixed row. Never follow an
// address supplied by a client. Do not access GPU, stack or APU registers.
struct BoardMeters {
    const volatile uint32_t *spm, *cpu, *mcu;

    template<typename Map>
    void map(Map io) {
        spm = io(0x1c001000);
        cpu = io(0x0c0dd000);
        mcu = io(0x10316000);
    }
    bool read(unsigned op, unsigned *v) const {
        if (op == 10 && spm) {
            // MFG0_PWR_CON in the always-on sleep controller.
            const unsigned power = spm[0xf04/4];
            v[0] = power >> 30;
            v[1] = (power >> 2) & 3;
            v[2] = (power >> 1) & 1;
            v[3] = (power >> 4) & 1;
        } else if (op >= 11 && op <= 13 && cpu) {
            // Firmware LUT row 0, enable, request, status. No clock estimate.
            const auto *domain = cpu + (0x360 + (op-11) * 0x120)/4;
            v[0] = domain[0] & 0xfff;
            v[1] = domain[0x84/4];
            v[2] = domain[0x88/4];
            v[3] = domain[0x8c/4];
        } else if (op >= 14 && op <= 17 && mcu) {
            const auto *msr = mcu + (0x90 + (op-14) * 0x100)/4;
            for (unsigned i = 0; i < 4; ++i) v[i] = msr[i] & 0x1ffff;
        } else return false;
        return true;
    }
};
} // namespace Rothko

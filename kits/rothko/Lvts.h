// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// MT6989 only. Inputs are already sampled. No register or power-domain access.
namespace RothkoLvts {
struct Channel {
    uint8_t domain;     // AP, MCU, APU, GPU in device-tree resource order
    uint8_t controller;
    uint8_t lane;
    uint8_t trim;       // count_r ordering, distinct from controller order
    bool high;
    unsigned offset() const { return 0x100u * controller + 0x90u + 4u * lane; }
};

inline bool channel(unsigned tc, unsigned lane, Channel &out)
{
    if (tc >= 9 || lane >= 4 || (tc == 7 && lane != 1) || (tc == 8 && lane == 3))
        return false;
    static constexpr uint8_t bases[] = {0, 4, 8, 12, 24, 28, 16, 19, 21};
    out.domain = tc < 4 ? 1 : tc < 6 ? 0 : tc < 8 ? 2 : 3;
    out.controller = tc < 4 ? tc : tc < 6 ? tc - 4 : tc < 8 ? tc - 6 : 0;
    out.lane = lane;
    out.trim = bases[tc] + lane;
    out.high = tc < 2;
    return true;
}

inline int coefficient(uint16_t countR)
{
    return int(280000ULL * countR / 14437) - 60040;
}

// Calibration word 0 selects the high-temperature reference for MCU 0 and 1.
// Require an actual valid sample, never use a default trim for control.
inline bool temperature(const Channel &c, uint32_t word0, uint16_t countR,
                        uint32_t measurement, int &milliC)
{
    const unsigned shift = c.high && (word0 >> 31) ? 8 : 0;
    const unsigned golden = (word0 >> shift) & 255;
    const unsigned raw = measurement & 65535;
    const int a = coefficient(countR);
    if (!(measurement & (1u << 16)) || !raw || !golden || a <= 0)
        return false;
    const int64_t t = int64_t(a) * 16384 / raw + golden * 500 - a;
    if (t < INT32_MIN || t > INT32_MAX) return false;
    milliC = int(t);
    return true;
}
} // namespace RothkoLvts

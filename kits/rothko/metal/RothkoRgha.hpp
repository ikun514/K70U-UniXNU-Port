// SPDX-License-Identifier: BSD-2-Clause-Patent
// Four independent buffer ranges for the N12 RGhA conversion kernel.
// All addresses are device virtual addresses in the same address space.
#pragma once
#include <stdint.h>
#include "../../../drivers/RothkoRamMedia/RothkoFp16Srgb.h"

namespace RothkoRgha {
constexpr unsigned width = 1220, height = 2712, entries = 65536;
constexpr unsigned groupsX = (width + 7) / 8, groupsY = (height + 3) / 4;

struct Range {
    uint64_t address, bytes;
};
struct alignas(8) Pitches {
    uint32_t sourcePixels, destPixels;
};
static_assert(sizeof(Pitches) == 8);

inline void makeTable(uint32_t (&table)[entries])
{
    for (unsigned i = 0; i < entries; ++i)
        table[i] = uint32_t(RothkoPanel::kFp16ToSrgb[i]) | (uint32_t(RothkoPanel::fp16LinearAlphaU8(i)) << 24);
}

// Require disjoint allocations and a complete last row, including padding.
// Keep signed 32-bit byte offsets representable by the typed AIR frontend.
// The submitter must pin these ranges and rule out physical aliases.
inline bool prepare(const Range (&ranges)[4], uint64_t srcPitch, uint64_t dstPitch, Pitches &out)
{
    if (srcPitch % 8 || dstPitch % 4 || srcPitch < width * 8 || dstPitch < width * 4 ||
        srcPitch > INT32_MAX / height || dstPitch > INT32_MAX / height) return false;
    const uint64_t used[] = {srcPitch * height, dstPitch * height, entries * 4, sizeof(Pitches)};
    const unsigned alignment[] = {8, 4, 4, 8};
    for (unsigned i = 0; i < 4; ++i) {
        const auto [a, size] = ranges[i];
        if (!a || a % alignment[i] || size < used[i] || size > UINT64_MAX - a) return false;
        for (unsigned j = 0; j < i; ++j) {
            const auto [b, n] = ranges[j];
            if (a < b + n && b < a + size) return false;
        }
    }
    out = {uint32_t(srcPitch / 8), uint32_t(dstPitch / 4)};
    return true;
}
}

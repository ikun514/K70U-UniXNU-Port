// SPDX-License-Identifier: BSD-2-Clause-Patent
// Compute-only AIR input for the G720 fixed gradient comparison.
// Buffer 0 covers 12 padded rows. The host initializes both guards per row.
#include <metal_stdlib>
using namespace metal;

kernel void rothko_gradient(device uint2 *rows [[buffer(0)]],
                            uint2 gid [[thread_position_in_grid]])
{
    if (gid.x >= 8u || gid.y >= 12u) return;
    const uint blue = 240u - 16u * gid.y;
    const uint green = 20u * gid.y;
    const uint red = 32u * gid.x;
    const uint bgra = blue | (green << 8) | (red << 16) | 0xff000000u;
    rows[10u * gid.y + 1u + gid.x] = uint2(bgra, bgra + 0x00100000u);
}

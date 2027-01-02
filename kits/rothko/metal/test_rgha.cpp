// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "RothkoRgha.hpp"
#include "../../../drivers/RothkoRamMedia/RothkoPanel.h"
#include <cassert>
#include <cstring>
#include <vector>

using namespace RothkoRgha;
extern "C" void run_pixel(const void *, void *, const void *, const void *, unsigned, unsigned);
static uint32_t lut[entries];
static_assert(width == RothkoPanel::width && height == RothkoPanel::height);

static void boundaries()
{
    const uint64_t src = 8 * width, dst = 4 * width;
    Range r[] = {{0x10000000, src * height}, {0x20000000, dst * height},
                 {0x30000000, sizeof(lut)}, {0x40000000, sizeof(Pitches)}};
    Pitches p{};
    assert(prepare(r, src, dst, p) && p.sourcePixels == width && p.destPixels == width);
    for (unsigned i = 0; i < 4; ++i) {
        auto good = r[i];
        r[i].bytes--;
        assert(!prepare(r, src, dst, p));
        r[i] = {0, good.bytes};
        assert(!prepare(r, src, dst, p));
        r[i] = {good.address + 1, good.bytes};
        assert(!prepare(r, src, dst, p));
        r[i] = {UINT64_MAX - 7, good.bytes};
        assert(!prepare(r, src, dst, p));
        for (unsigned j = 0; j < 4; ++j) {
            if (i == j) continue;
            r[i] = {r[j].address + r[j].bytes - 8, good.bytes};
            assert(!prepare(r, src, dst, p));
        }
        r[i] = good;
    }
    for (auto pitch : {src - 8, src + 1, UINT64_MAX - 7})
        assert(!prepare(r, pitch, dst, p));
    for (auto pitch : {dst - 4, dst + 1, UINT64_MAX - 3})
        assert(!prepare(r, src, pitch, p));
    assert(p.sourcePixels == width && p.destPixels == width);
}

static void frame(unsigned srcPitch, unsigned dstPitch)
{
    constexpr unsigned guard = 64;
    // Extra rows and columns expose stores past both dispatch boundaries.
    const unsigned inBytes = height * srcPitch, outBytes = height * dstPitch;
    std::vector<uint8_t> source(inBytes + 2 * guard + 5 * srcPitch, 0x3c);
    std::vector<uint8_t> output(outBytes + 2 * guard + 5 * dstPitch, 0xa5);
    auto *in = source.data() + guard;
    auto *out = output.data() + guard;
    auto expected = output;
    Range r[] = {{0x10000000, inBytes}, {0x20000000, outBytes},
                 {0x30000000, sizeof(lut)}, {0x40000000, sizeof(Pitches)}};
    Pitches pitches{};
    assert(prepare(r, srcPitch, dstPitch, pitches));
    for (unsigned y = 0; y < height; ++y) {
        auto row = in + y * srcPitch;
        for (unsigned x = 0; x < width; ++x) {
            // Each lane visits all 65536 patterns, including NaNs and subnormals.
            unsigned n = y * width + x;
            const uint16_t px[] = {uint16_t(n), uint16_t(3 * n + 17),
                                   uint16_t(n ^ 0xa5a5), uint16_t(13 * n + 23)};
            std::memcpy(row + 8 * x, px, 8);
        }
        RothkoPanel::convertRghaRow(row, expected.data() + guard + y * dstPitch);
    }
    const auto prior = source;
    for (unsigned y = 0; y < 4 * (groupsY + 1); ++y)
        for (unsigned x = 0; x < 8 * (groupsX + 1); ++x)
            run_pixel(in, out, lut, &pitches, x, y);
    assert(output == expected && source == prior);
    auto matches = [&](uint64_t n, uint64_t pitch, uint64_t m) {
        return RothkoPanel::matchesPackedRgha(in, n, pitch, out, m);
    };
    const bool packed = dstPitch == RothkoPanel::packed;
    assert(matches(inBytes, srcPitch, outBytes) == packed);
    if (packed) {
        assert(!matches(inBytes - 1, srcPitch, outBytes));
        assert(!matches(inBytes, srcPitch - 1, outBytes));
        assert(!matches(inBytes, width * 8 - 8, outBytes));
        assert(!matches(inBytes, srcPitch, outBytes - 1));
        assert(!matches(inBytes, srcPitch, outBytes + 1));
        assert(!RothkoPanel::matchesPackedRgha(nullptr, inBytes, srcPitch, out, outBytes));
        assert(!RothkoPanel::matchesPackedRgha(in, inBytes, srcPitch, nullptr, outBytes));
        for (unsigned offset : {0u, 1u, 2u, 3u, outBytes / 2, outBytes - 1}) {
            out[offset] ^= 1;
            assert(!matches(inBytes, srcPitch, outBytes));
            out[offset] ^= 1;
        }
        if (srcPitch > width * 8) {
            in[width * 8] ^= 1;
            assert(matches(inBytes, srcPitch, outBytes));
            in[width * 8] ^= 1;
        }
        in[1] ^= 0x3c;
        assert(!matches(inBytes, srcPitch, outBytes));
        in[1] ^= 0x3c;
        assert(output == expected && source == prior);
    }
    assert(pitches.sourcePixels == srcPitch / 8 && pitches.destPixels == dstPitch / 4);
}

int main()
{
    makeTable(lut);
    boundaries();
    frame(8 * width, RothkoPanel::packed);
    frame(9792, RothkoPanel::pitch);
    frame(9984, RothkoPanel::packed);
}

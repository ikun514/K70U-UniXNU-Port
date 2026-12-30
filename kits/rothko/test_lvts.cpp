// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "Lvts.h"
#include <assert.h>
#include <stdio.h>

using namespace RothkoLvts;

int main(int argc, char **)
{
    uint32_t seen = 0;
    Channel c{};
    for (unsigned tc = 0; tc < 9; ++tc) {
        for (unsigned lane = 0; lane < 4; ++lane) {
            if (!channel(tc, lane, c)) continue;
            assert(c.trim < 32 && !(seen & (1u << c.trim)));
            seen |= 1u << c.trim;
            assert(c.offset() < 4096);
        }
    }
    assert(seen == UINT32_MAX && !channel(7, 0, c) && !channel(8, 3, c));
    assert(channel(7, 1, c) && c.domain == 2 && c.offset() == 0x194 && c.trim == 20);
    assert(channel(5, 3, c) && c.domain == 0 && c.trim == 31);
    assert(channel(8, 2, c) && c.domain == 3 && c.trim == 23);
    const uint32_t cal = 0x8000aa3c;
    int t = 0;
    assert(temperature(c, cal, 14437, 0x14000, t) && t == 30000);
    assert(channel(0, 0, c) && c.domain == 1 && c.offset() == 0x90);
    assert(temperature(c, cal, 14437, 0x14000, t) && t == 85000);
    assert(temperature(c, 60, 14437, 0x13000, t) && t == 103320);
    assert(!temperature(c, cal, 14437, 0x10000, t));
    assert(!temperature(c, cal, 14437, 0x4000, t));
    assert(!temperature(c, cal, 0, 0x14000, t));
    assert(!temperature(c, 0, 14437, 0x14000, t));

    // Optional stdin replay of Android count_r values and tc/lane/coefficient rows.
    if (argc > 1) {
        unsigned counts[32], tc, lane;
        int expected;
        for (auto &v : counts)
            if (scanf("%u", &v) != 1 || v > 65535) return 1;
        seen = 0;
        while (scanf("%u%u%d", &tc, &lane, &expected) == 3) {
            if (!channel(tc, lane, c) || (seen & (1u << c.trim)) ||
                coefficient(counts[c.trim]) != expected) return 1;
            seen |= 1u << c.trim;
        }
        if (seen != UINT32_MAX) return 1;
        puts("32 Android LVTS coefficients matched");
    }
    puts("MT6989 LVTS conversion OK");
}

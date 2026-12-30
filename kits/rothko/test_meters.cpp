// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "BoardMeters.h"
#include <assert.h>
#include <stdio.h>

int main()
{
    Rothko::BoardMeters meters{};
    unsigned v[4]{};
    assert(!meters.read(10, v));
    uint32_t spm[1024]{}, cpu[1024]{}, mcu[1024]{};
    meters.map([&](uintptr_t p) {
        if (p == 0x1c001000) return spm;
        if (p == 0x0c0dd000) return cpu;
        assert(p == 0x10316000);
        return mcu;
    });
    spm[0xf04/4] = 0xc000000c;
    assert(meters.read(10, v) && v[0] == 3 && v[1] == 3 && !v[2] && !v[3]);
    unsigned domains[] = {0x360, 0x480, 0x5a0};
    for (unsigned i = 0; i < 3; ++i) {
        auto *p = cpu + domains[i]/4;
        p[0] = 0xf0000000 | (2000+i);
        p[33] = 1; p[34] = i; p[35] = i+4;
        assert(meters.read(11+i, v) && v[0] == 2000+i);
        assert(v[1] == 1 && v[2] == i && v[3] == i+4);
    }
    for (unsigned tc = 0; tc < 4; ++tc) {
        for (unsigned j = 0; j < 4; ++j)
            mcu[tc*64 + 36 + j] = 0xfff10000 | (4*tc+j);
        assert(meters.read(14+tc, v));
        for (unsigned j = 0; j < 4; ++j)
            assert(v[j] == 65536 + 4*tc + j);
    }
    assert(!meters.read(9, v) && !meters.read(18, v));
    puts("MFG0, CPU domains and MCU LVTS offsets OK");
}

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
    uint32_t rpc[1024]{}, infra[1024]{}, mali[1024]{}, gpio[1024]{};
    uint32_t sram[1024]{}, mbox[1024]{};
    meters.map([&](uintptr_t p) {
        if (p == 0x13c4f000) return sram;
        if (p == 0x13c62000) return mbox;
        if (p == 0x13f91000) return rpc;
        if (p == 0x1002c000) return infra;
        if (p == 0x13000000) return mali;
        if (p == 0x10005000) return gpio;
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
    spm[0xf04/4] = 0;
    assert(!meters.read(25, v));
    assert(!meters.read(19, v) && !meters.read(20, v));
    spm[0xf04/4] = 0xc000000c;
    assert(meters.read(25, v) && !v[0] && !v[1] && !v[2] && v[3]);
    sram[0xd50/4] = 0x1234;
    mbox[0] = 3;
    mbox[0x78/4] = 4;
    assert(meters.read(25, v) && v[0] == 1 && v[1] && !v[2] && v[3]);
    assert(sram[0xd50/4] == 0x1234 && mbox[0] == 3 && mbox[0x78/4] == 4);
    assert(meters.read(19, v) && !meters.read(20, v));
    rpc[0x70/4] = 0xc000000c;
    mali[0] = 0xc8700000;
    mali[0x140/4] = 0x7700bb;
    rpc[0x48/4] = 1 << 6;
    assert(!meters.read(20, v));
    rpc[0x48/4] = 0;
    infra[0x10c/4] = 1 << 20;
    assert(!meters.read(20, v));
    infra[0x10c/4] = 0;
    assert(meters.read(20, v) && v[0] == 0xc8700000 && v[1] == 0x7700bb);
    // MT6989 direction and DIN use 32 pins per bank. GPIO196 is bank 6.
    gpio[0x480/4] = 1 << 16;
    gpio[0x60/4] = 16;
    assert(meters.read(21, v) && v[0] == 1 && v[1] && !v[2]);
    gpio[0x480/4] = 0;
    gpio[0x60/4] = 0;
    gpio[0x260/4] = 16;
    assert(meters.read(21, v) && !v[0] && !v[1] && v[2]);
    puts("MFG0/1, GPU isolation, GPIO196, CPU domains and MCU LVTS offsets OK");
}

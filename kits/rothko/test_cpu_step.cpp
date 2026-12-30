// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "CpuStep.h"
#include <cassert>
#include <cstdio>
struct Bus {
    unsigned votes[8]{0,0,0,0,27,27,27,0}, writes = 0;
    bool enabled = true;
    bool ready() const { return enabled; }
    unsigned read(unsigned i) { assert(i >= 4 && i <= 6); return votes[i]; }
    void write(unsigned i, unsigned value) {
        assert(i >= 4 && i <= 6 && (value == 27 || value == 47));
        votes[i] = value;
        ++writes;
    }
    void fence() {}
};
int main() {
    for (unsigned test = 0; test < 12; ++test) {
        Rothko::CpuStep s{};
        Bus bus;
        uint32_t cpu[1024]{}, mcu[1024]{};
        cpu[0x81c/4] = 1;
        auto *mid = cpu + 0x480/4;
        mid[0] = 2850;
        mid[1] = 1200;
        mid[0x88/4] = 702000;
        mid[0x8c/4] = 3;
        for (auto &v : mcu) v = 65536+16000;
        if (test == 0) bus.enabled = false;
        if (test == 1) cpu[0x81c/4] = 0;
        if (test == 2) mid[0x8c/4] = 1;
        if (test == 3) mcu[3*64+39] = 16000;
        if (test == 4) mid[1] = 1300;
        if (test == 5) bus.votes[6] = 0;
        for (unsigned i = 0; i < 10; ++i) {
            if (test != 6) ++mcu[36];
            s.tick(bus, cpu, mcu, 3000000+i*250000, true);
        }
        if (test <= 6) { assert(!bus.writes && !s.active); continue; }
        assert(s.active && bus.writes == 3 && bus.votes[5] == 47);
        if (test == 7) --bus.votes[5];
        if (test == 8) mcu[3*64+39] = 65536+14999;
        s.tick(bus, cpu, mcu, test == 9 ? 155000000 : test == 10 ? 8000000 : 5500000, test != 11);
        assert(s.done && !s.active && bus.votes[4] == 27 && bus.votes[6] == 27);
        assert(bus.votes[5] == (test == 7 ? 46u : 27u));
        unsigned writes = bus.writes;
        s.tick(bus, cpu, mcu, 180000000, true);
        assert(writes == bus.writes);
    }
    puts("CPU4-6 FDVFS: 12 admission, stale, thermal and restore paths passed");
}

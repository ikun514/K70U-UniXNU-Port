// SPDX-License-Identifier: BSD-2-Clause-Patent
#define ROTHKO_LAB_CPU_ALL 1
#include "CpuStep.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

static constexpr unsigned prior[8] = {39,39,39,39,27,27,27,49};
#if defined(ROTHKO_LAB_CPU_MID_900)
static constexpr unsigned mid = 35, target = 900;
#else
static constexpr unsigned mid = 39, target = 1000;
#endif
static constexpr unsigned higher[8] = {43,43,43,43,mid,mid,mid,54};

struct Probe {
    uint32_t cpu[1024]{}, mcu[1024]{};
    unsigned votes[8]{}, writes = 0, fences = 0;
    uint64_t time = 3000000;
    bool enabled = true;
    Rothko::CpuStep step{};
    Probe() {
        cpu[0x81c/4] = 1;
        for (unsigned i = 0; i < 8; ++i) votes[i] = prior[i];
        for (unsigned d = 0; d < 3; ++d) {
            auto *lut = cpu + (0x360 + d*0x120)/4;
            lut[0] = d == 0 ? 2000 : d == 1 ? 2850 : 3400;
            lut[1] = d == 0 ? 1100 : d == 1 ? target : 1400;
            lut[0x8c/4] = 3;
            lut[0x88/4] = d == 0 ? 1014000 : d == 1 ? 702000 : 1274000;
        }
        for (auto &v : mcu) v = 65536+16000;
    }
    bool ready() const { return enabled; }
    unsigned read(unsigned i) { assert(i < 8); return votes[i]; }
    void write(unsigned i, unsigned v) {
        assert(i < 8 && v == (fences ? prior[i] : higher[i]));
        votes[i] = v;
        ++writes;
    }
    void fence() { ++fences; }
    uint64_t elapsed() { return time; }
    void pause() { time += 10; }
    void tick() {
        for (auto &v : mcu) ++v;
        const bool before = step.active;
        step.tick(*this, cpu, mcu, time, true);
        step.observeChange(before, time);
        time += 250000;
    }
    void warm() { for (unsigned j = 0; j < 9; ++j) tick(); }
    void check(bool active) {
        assert(step.active == active);
        for (unsigned j = 0; j < 8; ++j)
            assert(votes[j] == (active ? higher[j] : prior[j]));
    }
};

int main() {
    for (unsigned d = 0; d < 3; ++d) {
        for (unsigned off : {0u, 4u, 0x88u, 0x8cu}) {
            Probe p;
            ++p.cpu[(0x360 + d*0x120 + off)/4];
            p.warm();
            assert(p.step.done && !p.writes && !p.step.sampleDue(p.time));
            p.check(false);
        }
    }
    for (unsigned i = 0; i < 8; ++i) {
        Probe bad;
        ++bad.votes[i];
        bad.warm();
        assert(!bad.writes && bad.step.phase == 7);
        Probe changed;
        changed.warm();
        changed.check(true);
        --changed.votes[i];
        changed.tick();
        assert(changed.step.phase == 8 && changed.writes == 15);
        assert(changed.votes[i] == higher[i]-1);
        for (unsigned j = 0; j < 8; ++j)
            if (j != i) assert(changed.votes[j] == prior[j]);
    }
    for (unsigned i = 0; i < 18; ++i) {
        Probe p;
        p.warm();
        p.check(true);
        assert(!p.step.sampleDue(p.time-1));
        assert(!strcmp(p.step.sampleDue(p.time), "FDAPPLY"));
        assert(!p.step.sampleDue(p.time));
        if (i < 16) p.mcu[(i/4)*64+36+i%4] = 65536+14998;
        if (i == 16) p.time = 155000000;
        if (i == 17) p.enabled = false;
        p.tick();
        assert(p.step.phase == (i < 16 ? 4u : i == 16 ? 9u : 2u));
        assert(p.writes == 16 && p.fences == 2);
        assert(!p.step.sampleDue(p.time-1));
        assert(!strcmp(p.step.sampleDue(p.time), "FDRESET"));
        assert(!p.step.sampleDue(p.time));
        p.check(false);
    }
    puts("Three FDVFS domains, 46 admission, ownership, thermal and restore cases passed");
}

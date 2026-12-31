// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "CsfSubmit.h"
#include <cassert>
#include <cstdio>
using S = RothkoCsf::Submit;
using C = RothkoCsf::Compute;
struct Model {
    unsigned test;
    unsigned page[0xc000/4]{};
    unsigned bells = 0, pos = 0, polls = 0, writes = 0;
    bool publish(const C &job) {
        assert(job.paired() && bells == 3 && pos == 168 && polls && !writes);
        ++writes;
        return test != 26;
    }
    unsigned status() const { return 1; }
    unsigned cores() const { return 0x7700bb; }
    unsigned shaderReady() const { return 1; }
    bool fault() const { return test == 2 && bells == 1; }
    void delay() {}
    unsigned load(unsigned off) const { assert(off < sizeof(page)); return page[off/4]; }
    void put(unsigned off, unsigned val) {
        assert(off < sizeof(page));
        page[off/4] = val;
    }
    void insert(const C &job, unsigned end) {
        if (bells == 2) {
            assert(end == (job.paired() ? 168 : job.insert));
        } else {
            assert(job.paired() && bells == 3 && pos == 168 && end == 480);
            assert(polls == (test == 22 ? 4u : 1u) && writes == 1);
        }
        pos = end;
    }
    uint64_t read64(unsigned off) {
        if (off == 0xf000) {
            if (test == 3 || test == 13) return 0;
            if (test == 14) return 176; // beyond the first INSERT
            if (test == 15 && bells == 4) return 160; // regression
            if (test == 16 && bells == 4) return 168; // stalled second job
            if (test == 23 && polls) return 160; // regressed at the fence
            return pos;
        }
        if (off == 0x10140) return test == 17 ? 0 : C::firstExpected;
        if (off == 0x10148) {
            if (bells == 3 && (load(S::gi) & 7)) {
                ++polls;
                if (test == 22 && polls < 4) return 0;
                if (test == 24) return 1ULL << 32;
            } else if (test == 25) return 2; // changed after admission
            return test == 18 ? 2 : test == 19 ? 0 : 1;
        }
        if (off == 0x10100) return test == 4 ? 0 : C::expected;
        if (off >= 0x10200) {
            unsigned y = (off-0x10200)/C::stride, pos = (off-0x10200)%C::stride;
            assert(y < C::height && !(pos%8));
            if (pos == 0 || pos == C::stride-8)
                return (test == 9 && y == C::height-1 && pos == C::stride-8) || (test == 10 && !y && !pos) ? 0 : C::guard;
            unsigned x = (pos-8)/4;
            if (test == 11 && x == C::width-2 && y == C::height-1) return 0;
            return C::pixel(x,y) | (uint64_t(C::pixel(x+1,y)) << 32);
        }
        assert(off == 0x10108);
        return test == 5 ? 0 : test == 20 ? 2 : 1;
    }
    void ring() {
        ++bells;
        if (bells == 1) {
            assert((load(S::in) & 0x1010e) == 0x10e);
            put(S::out, load(S::in));
            return;
        }
        assert((load(S::out+8) ^ load(S::in+8)) == 1);
        put(S::out+8, load(S::in+8));
        put(S::go+8, load(S::gi+8));
        if (bells == 2) {
            assert(load(S::si+0x10) == C::ring && load(S::si+0x38) == C::user+4096);
            assert(load(S::gi+0x34) == 1 && load(S::gi+0x50) == 0);
            put(S::go, load(S::gi));
            put(S::so, 1);
        } else if (load(S::gi) & 7) {
            assert(bells == 3 || (bells == 4 && pos == 480));
            if (test == 6 || (test == 21 && bells == 4)) put(S::so, 1u << 30);
        } else {
            assert(bells == 4 || bells == 5);
            if (test != 7) put(S::go, 0);
        }
    }
};
int main() {
    for (unsigned i = 0; i < (C::tileStart ? 27u : 13u); ++i) {
        Model bus{i};
        bus.put(0, 0x03060000);
        bus.put(0x1040, 0x7107f);
        bus.put(0x1004, 0x4003000);
        bus.put(0x1008, 0x4007000);
        bus.put(0x100c, i == 1 ? 0x8000 : 0x6c00);
        bus.put(0x1010, 0x6c00);
        bus.put(0x1014, 8);
        bus.put(0x1018, 12);
        bus.put(0x1044, 0x4003400);
        bus.put(0x1048, 0x4007200);
        bus.put(S::in, 256);
        bus.put(S::out, 256);
        C job{};
#if defined(ROTHKO_LAB_GPU_SURFACE)
        for (unsigned y=0; y<C::height; ++y)
            for (unsigned x=0; x<C::width; ++x)
                job.surface.pixels[y*C::width+x] = C::background(x,y);
        job.surface.ready = 1;
#endif
        job.resultOff = 65536;
        job.offscreen = i >= 8;
        job.insert = i == 12 ? 168 : job.end();
        S probe{};
        probe.run(bus, job);
        if (i==3 || i==13 || i==16) assert(probe.phase==S::failed);
        probe.verify(bus, job);
        assert((probe.phase == S::completed) == (i == 0 || i == 8 || i == 22));
        constexpr unsigned full = (1u << C::height)-1;
        if (i == 8) assert(probe.rows == full && probe.guards == full);
        if (i == 9 || i == 10) assert(probe.rows == full && probe.guards != full);
        if (i == 11) assert(probe.rows == (full >> 1) && probe.guards == full);
        if (i == 12) { assert(!bus.bells); continue; }
        if (i == 1) assert(!bus.bells);
        if (i == 2) assert(bus.bells == 1);
        if (i >= 3) {
            const bool second = job.paired() && i != 13 && i != 14 && i != 18 && i != 19 && i != 23 && i != 24 && i != 26;
            assert(bus.writes == unsigned(second || i == 26));
            assert(probe.published == (second ? C::imageBytes : 0));
            if (i == 19) assert(probe.fencePolls == 5000 && !probe.fenceSync);
            if (i == 22) assert(probe.fencePolls == 4 && probe.fenceSync == 1);
            assert(bus.bells == (second ? 5u : 4u));
            if (second) assert(probe.firstExtract == 168 && probe.terminated);
            if (i >= 13 && i != 22) assert(probe.phase != S::completed && !probe.rows);
        }
    }
    puts("CSF fixed queue, extraction, independent store and sync checks passed");
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../LinkG1.h"
#include <assert.h>
#include <stdio.h>

struct Mock {
    uint32_t stale = 0x410, first = 0x400, second = 0x10, rc = 0, pmc = 1;
    unsigned reads = 0, commands = 0, writes = 0, reject = 0;
    bool busy = false, wrongMode = false;
    bool idle() const { return !busy; }
    bool ready() const { return true; }
    uint32_t errors() const { return 4; }
    uint32_t status() {
        if (!commands) return stale;
        return reads++ == 0 ? first : second;
    }
    void ack(uint32_t mask) { stale &= ~mask; }
    void record(const char *, uint32_t) {}
    bool next() const { return reads < 3; }
    void start(uint32_t mode) { assert(!stale && mode == 0x11); ++commands; }
    uint32_t upmcrs() const { return pmc; }
    uint32_t result() const { return rc; }
    bool power(uint32_t mode) { return Rothko::requestPower(*this, mode); }
    bool set(uint16_t id, uint32_t value) {
        ++writes;
        if (id == 0x1580) assert(value == 2);
        if (id == 0x1560) assert(value == 1);
        return id != reject;
    }
    bool get(uint16_t id, uint32_t &value) {
        if (id == 0x1571) value = commands && !wrongMode ? 0x11 : 0x55;
        else value = id == 0x1580 ? 2 : 1;
        return true;
    }
};

struct GearTest {
    unsigned sets = 0, gear = 1, hostMax = 5, peerMax = 5, lanes = 1;
    bool reject = false, fail = false, bad = false;
    bool idle() { return true; }
    bool get(uint16_t id, uint32_t &v) {
        v = id == 0x1571 ? 0x11 : id == 0x1587 ? hostMax :
            id == 0x1583 || id == 0x1568 ? gear : id == 0x1580 ? lanes : 1;
        return true;
    }
    bool peer(uint16_t id, uint32_t &v) { v = peerMax; return id == 0x1587; }
    bool set(uint16_t id, uint32_t v) {
        ++sets;
        return !reject && v == 3 && (id == 0x1583 || id == 0x1568 || id == 0x15d4);
    }
    bool power(uint32_t v) {
        if (!bad) gear = 3;
        return sets == 3 && !fail && v == 0x11;
    }
    void record(const char *, uint32_t) {}
};

struct TwoLane {
    unsigned lanes = 2, writes = 0, pmc = 0;
    bool stale = false;
    bool idle() { return true; }
    bool get(uint16_t id, uint32_t &v) {
        if (id == 0x1581 || id == 0x1561) v = lanes;
        else if (id == 0x1587) v = 5;
        else if (id == 0x1571) v = 0x11;
        else if (id == 0x1583 || id == 0x1568) v = pmc ? 4 : 3;
        else if (id == 0x1580 || id == 0x1560) v = pmc && !stale ? 2 : 1;
        else v = 1;
        return true;
    }
    bool peer(uint16_t id, uint32_t &v) { v = 4; return id == 0x1587; }
    bool set(uint16_t id, uint32_t v) {
        ++writes;
        if (id == 0x15d4) return v == 1 && writes == 1;
        if (id == 0x1583 || id == 0x1568) return v == 4;
        return (id == 0x1580 || id == 0x1560) && v == 2;
    }
    bool power(uint32_t mode) { return ++pmc == 1 && writes == 5 && mode == 0x11; }
    void record(const char *, uint32_t) {}
};

int main() {
    TwoLane pair;
    assert(Rothko::tryG4x2(pair) == Rothko::G4Result::promoted);
    pair = {}; pair.lanes = 1;
    assert(Rothko::tryG4x2(pair) == Rothko::G4Result::singleLane && !pair.writes);
    pair = {}; pair.stale = true;
    assert(Rothko::tryG4x2(pair) == Rothko::G4Result::failed);
    puts("G4 x2 promotion, single-lane retention and lane readback passed");
    GearTest g;
    assert(Rothko::tryG3(g) && g.gear == 3);
    g = {}; g.hostMax = 2; assert(!Rothko::tryG3(g) && !g.sets);
    g = {}; g.peerMax = 2; assert(!Rothko::tryG3(g) && !g.sets);
    g = {}; g.lanes = 2; assert(!Rothko::tryG3(g) && !g.sets);
    g = {}; g.reject = true; assert(!Rothko::tryG3(g) && g.sets == 1);
    g = {}; g.fail = true; assert(!Rothko::tryG3(g));
    g = {}; g.bad = true; assert(!Rothko::tryG3(g));
    puts("G3 transition and 6 rejection paths passed");
    Mock m;
    assert(Rothko::fastG1(m) && m.writes == 17 && m.commands == 1);
    m = {}; m.first = 0x10; m.second = 0x400; assert(Rothko::fastG1(m));
    m = {}; m.first = 0x410; assert(Rothko::fastG1(m));
    m = {}; m.busy = true; assert(!Rothko::fastG1(m) && !m.writes);
    m = {}; m.reject = 0x15d4; assert(!Rothko::fastG1(m) && !m.commands);
    m = {}; m.second = 0; assert(!Rothko::fastG1(m));
    m = {}; m.first = 0; assert(!Rothko::fastG1(m));
    m = {}; m.first |= 4; assert(!Rothko::fastG1(m));
    m = {}; m.pmc = 0; assert(!Rothko::fastG1(m));
    m = {}; m.rc = 1; assert(!Rothko::fastG1(m));
    m = {}; m.wrongMode = true; assert(!Rothko::fastG1(m));
    puts("3 completion orders and 8 fail-closed cases passed");
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "CsfInterface.h"
#include <assert.h>
#include <stdio.h>
using F = RothkoCsf::Interface;
struct Mock {
    unsigned scenario, state = 0, bells = 0, req = 0, ack = 0;
    void control(unsigned v) { if (v || scenario != 4) state = v ? 1 : 0; }
    uint32_t load(unsigned off) const {
        if (off == 0) return state && scenario != 1 ? 0x030a0000 : 0;
        if (off == 8) return 0x04002000;
        if (off == 12) return scenario == 5 ? 0x0400c000 : 0x04006000;
        if (off == 16) return 8;
        if (off == 20) return 0xa0;
        if (off == F::input) return req;
        assert(off == F::output);
        return ack;
    }
    void ready(unsigned version) { assert(version == 0x030a0000); }
    void onPing() { assert(scenario == 0 || scenario == 4); }
    void delay() {}
    bool fault() const {
        return F::faulted(0x700, scenario == 2 ? 0x10001 : 0x10000);
    }
    unsigned status() const { return state; }
    void request(unsigned v) {
        ++bells;
        if (v & F::halt) state = 2;
        else { assert(v == F::ping); if (scenario != 3) ack = v; }
        req = v;
    }
};
int main() {
    static_assert(!F::faulted(0x80700, 0xffff0000));
    static_assert(F::faulted(1, 0) && F::faulted(2, 0));
    static_assert(F::faulted(0, 0x8000));
    for (unsigned i = 0; i < 6; ++i) {
        Mock mock{i};
        F probe{};
        assert(probe.boot(mock) == (i != 4));
        if (!i) assert(probe.phase == F::replied && probe.flags == 15 && mock.bells == 2);
        if (i == 1) assert(probe.phase == F::bootTimeout);
        if (i == 2) assert(probe.phase == F::fatal);
        if (i == 3) assert(probe.phase == F::pingTimeout && !(probe.flags & F::echo));
        if (i == 4) assert(!(probe.flags & F::disabled));
        if (i == 5) assert(probe.phase == F::badLayout && !mock.bells);
    }
    puts("CSF 3.x version, ping, halt, disable and failure cases passed");
}

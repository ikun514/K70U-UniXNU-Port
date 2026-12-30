// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "CsfAs0.h"
#include <assert.h>
#include <stdio.h>

using namespace RothkoCsf;
struct Bus {
    uint32_t regs[512]{};
    unsigned commands = 0, busy = 0, fail = 0, delays = 0;
    bool idle() const { return true; }
    void barrier() {}
    void delay() { ++delays; }
    uint32_t read(unsigned off) {
        if (off == As0::status && busy) { --busy; return 1; }
        return regs[off/4];
    }
    void write(unsigned off, uint32_t value) {
        regs[off/4] = value;
        if (off != As0::command) return;
        assert(value == 1);
        ++commands;
        assert(As0::get(*this, As0::table) == (commands == 1 ? 0x1a0004000ULL : 0));
        busy = fail == commands ? 2001 : 2;
        if (fail == 3 && commands == 1) regs[As0::cfg/4] &= ~0x40u;
        if (fail == 4 && commands == 1) regs[As0::fault/4] = 0x44;
    }
    Bus() {
        regs[As0::cfg/4] = 1;
        regs[As0::attr/4+1] = 0x12345678;
    }
};
int main() {
    for (unsigned fail = 0; fail <= 5; ++fail) {
        As0 test{};
        Bus b;
        b.fail = fail;
        if (fail == 5) b.regs[As0::table/4] = 4096;
        test.run(b, 0x1a0004000ULL);
        assert(test.pinned == (fail == 1 || fail == 2));
        assert(b.commands == (fail == 5 ? 0u : fail == 1 ? 1u : 2u));
        if (!fail) assert(test.phase == As0::completed && test.checks == 15 &&
                          test.observed == 0x420001c6 && b.delays == 4);
        if (fail == 3) assert(test.phase == As0::mismatch && test.checks == 11);
        if (fail == 4) assert(test.phase == As0::faulted && test.faults == 0x44);
        if (!test.pinned && fail != 5)
            assert(As0::get(b, As0::attr) == 0x1234567800000000ULL && !As0::get(b, As0::table));
    }
    Bus stopped;
    As0 trial{};
    trial.run(stopped, 0x1a0004000ULL, [&] {
        assert(stopped.commands == 1 && trial.pinned);
        return false;
    });
    assert(trial.pinned && trial.phase == As0::restoreFailed && stopped.commands == 1);
    puts("AS0 bind, restore, timeouts, mismatch, fault and occupied slot OK");
}

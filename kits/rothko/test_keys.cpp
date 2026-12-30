// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "BoardKeys.h"
#include <assert.h>
#include <stdio.h>

struct Bus {
    unsigned regs[1024]{};
    unsigned commands = 0;
    unsigned read(unsigned off) { return regs[off/4]; }
    uint16_t read16(unsigned off) { return read(off); }
    void delay(unsigned) {}
    void write(unsigned off, unsigned val) {
        regs[off/4] = val;
        if (off == 0x880) {
            ++commands;
            assert(((val >> 24) & 15) == 4);
            if (!(val & (1u<<29))) regs[0x8a8/4] = 12;
        } else if (off == 0x8a4) regs[0x8a8/4] = 0;
    }
};
int main()
{
    using namespace RothkoKeys;
    Bus pmic, gpio, keypad;
    uint8_t value = 0;
    pmic.regs[0x894/4] = 0xa4;
    assert(read(pmic, enable, value) && value == 0xa4);
    assert(write(pmic, enable, value | owned) && pmic.read(0x884) == 0xbf);
    assert(write(pmic, status, 0xff) && pmic.read(0x884) == owned);
    assert(write(pmic, status, 0x80) && pmic.commands == 3);
    pmic.regs[0x8a8/4] = 2;
    assert(!read(pmic, status, value) && pmic.commands == 3);
    gpio.regs[0x480/4] = 1 << 16;
    assert(volumeUp(gpio, keypad) == -1);
    keypad.regs[0x24/4] = 1;
    keypad.regs[4/4] = 1;
    assert(volumeUp(gpio, keypad) == 0);
    gpio.regs[0x260/4] = 16;
    keypad.regs[4/4] = 0;
    assert(volumeUp(gpio, keypad) == 1);
    gpio.regs[0x480/4] = 0;
    assert(volumeUp(gpio, keypad) == 0);
    State state;
    unsigned n = 0;
    const unsigned expected[] = {2,10,2,6,4,0,8,0};
    auto send = [&](unsigned mask) {
        assert(n < sizeof(expected)/sizeof(*expected) && expected[n] == mask);
        ++n;
    };
    for (unsigned i = 0; i < 8; ++i) state.sample(0,1,send);
    assert(!n);
    state.sample(1,0,send);
    state.sample(1,1,send);
    state.sample(0x12,0,send);
    for (unsigned i = 0; i < 5; ++i) state.sample(0,1,send);
    state.sample(8,1,send);
    for (unsigned i = 0; i < 5; ++i) state.sample(0,0,send);
    state.sample(2,0,send);
    state.sample(16,0,send);
    assert(n == 8 && !state.held);
    puts("MT6363 SID4 masks, press/release pairs, simultaneous tap and GPIO196/KPCOL0 debounce OK");
}

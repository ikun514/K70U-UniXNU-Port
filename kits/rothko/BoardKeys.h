// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// MT6363 PSC edges and exactly one source for volume up. Bit assignments
// follow the native 24B156 keyboard's Consumer report 2. Bit 0 is unused.
namespace RothkoKeys {
constexpr uint8_t power = 2, up = 4, down = 8;
constexpr uint8_t owned = 0x1b;
constexpr unsigned enable = 0x90f, status = 0x91b;

template<class Bus> bool wait(Bus &bus, unsigned expected)
{
    for (unsigned i = 0; i < 1000; ++i) {
        if (((bus.read(0x8a8) >> 1) & 7) == expected) return true;
        bus.delay(1);
    }
    return false;
}

template<class Bus> bool read(Bus &bus, unsigned addr, uint8_t &value)
{
    if ((addr != enable && addr != status) || !wait(bus, 0)) return false;
    bus.write(0x880, (3u << 30) | (4u << 24) | addr);
    if (!wait(bus, 6)) return false;
    value = bus.read(0x894) & 255;
    bus.write(0x8a4, 1);
    return wait(bus, 0);
}

template<class Bus> bool write(Bus &bus, unsigned addr, uint8_t value)
{
    if (addr == status) value &= owned;
    else if (addr != enable || (value & owned) != owned) return false;
    if (!value) return true;
    if (!wait(bus, 0)) return false;
    bus.write(0x884, value);
    bus.write(0x880, (3u << 30) | (1u << 29) | (4u << 24) | addr);
    return wait(bus, 0);
}

struct State {
    uint8_t held = 0;
    unsigned streak = 0;
    bool armed = false;
    template<class Emit> void set(uint8_t bit, bool press, Emit &send)
    {
        if (bool(held & bit) == press) return;
        held ^= bit;
        send(held);
    }

    template<class Emit> void edges(uint8_t flags, uint8_t bit, unsigned index, Emit &send)
    {
        const bool make = flags & (1u << index);
        const bool release = flags & (8u << index);
        if (make && release) {
            // Two edges arrived within one sample. Preserve a short tap
            // (or a release followed by a re-press) without changing held.
            set(bit, !(held & bit), send);
            set(bit, !(held & bit), send);
        } else if (make || release) set(bit, make, send);
    }

    template<class Emit> void sample(uint8_t flags, int volume, Emit send)
    {
        edges(flags, power, 0, send);
        edges(flags, down, 1, send);
        // Wait for a valid idle sample before accepting a key. Neither an
        // unclocked matrix nor inherited firmware state should press a key.
        if (!armed && volume == 0) armed = true;
        if (!armed || volume < 0 || bool(held & up) == bool(volume)) {
            streak = 0;
        } else if (++streak == 5) { // four full 8 ms intervals
            streak = 0;
            set(up, volume != 0, send);
        }
    }
};

template<class Bus> int volumeUp(Bus &gpio, Bus &keypad)
{
    const unsigned mux = (gpio.read(0x480) >> 16) & 15;
    if (!mux && !(gpio.read(0x60) & 16)) return !(gpio.read(0x260) & 16);
    if (mux == 1 && (keypad.read16(0x24) & 1)) return !(keypad.read16(4) & 1);
    return -1;
}
} // namespace RothkoKeys

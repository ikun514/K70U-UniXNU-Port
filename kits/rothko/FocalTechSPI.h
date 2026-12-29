// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// N12 36 lab board only. FocalTech SPI mode 0. Never send a write
// transaction to the touch device. SPI6 clock and pads are board-specific.
namespace RothkoFT {
constexpr uint32_t cmd = (2u << 22) | (1u << 19) | (1u << 18) | (3u << 12);
constexpr uint32_t gate = 1u << 18;
inline uint16_t crc16(const uint8_t *bytes, unsigned count)
{
    unsigned crc = 0xffff;
    while (count--) {
        crc ^= *bytes++;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0x8408 : 0);
    }
    return static_cast<uint16_t>(crc);
}

template<class IO> bool wait(IO &io, unsigned off, unsigned mask, unsigned expected)
{
    for (unsigned i = 0; i < 1000; ++i) {
        if ((io.read(off) & mask) == expected) return true;
        io.delay(1);
    }
    return false;
}

// PMIF-P read transaction, MT6373 SID 5. Acknowledge only our valid reply.
template<class IO> unsigned pmicRead(IO &pmif, unsigned address)
{
    if ((address != 0x1c87 && address != 0x1c23 && address != 0x1e99 && address != 0x1e19) ||
        !wait(pmif, 0x8a8, 14, 0)) return 256;
    pmif.write(0x880, (3u << 30) | (5u << 24) | address);
    if (!wait(pmif, 0x8a8, 14, 12)) return 256;
    unsigned value = pmif.read(0x894) & 255;
    pmif.write(0x8a4, 1);
    return wait(pmif, 0x8a8, 14, 0) ? value : 256;
}

template<class IO> unsigned rail(IO &pmif, unsigned address)
{
    if (address != 0x1c87 && address != 0x1c23) return 2;
    unsigned value = pmicRead(pmif, address);
    return value == 256 ? 2 : value & 1;
}

// Only VCN33_3 then VANT18, fixed by this board's FDT. Never write a selector.
template<class IO> unsigned startRails(IO &pmif, unsigned &io, unsigned &analog)
{
    io = pmicRead(pmif, 0x1e99);
    analog = io > 255 ? 256 : pmicRead(pmif, 0x1e19);
    if (io > 255 || analog > 255 || (io & 15) != 12 || (analog & 15) != 13) return 1;
    if (rail(pmif, 0x1c23) != 0 || rail(pmif, 0x1c87) != 0) return 2;
    for (unsigned i = 0; i < 2; ++i) {
        unsigned address = i ? 0x1c87 : 0x1c23;
        unsigned value = pmicRead(pmif, address);
        if (value > 255 || (value & 1)) return 3 + i;
        pmif.write(0x884, value | 1);
        pmif.write(0x880, (3u << 30) | (1u << 29) | (5u << 24) | address);
        pmif.delay(1000);
        if (pmicRead(pmif, address) != (value | 1)) return 5 + i;
    }
    return 0;
}

// Short, single-packet FIFO read. No DMA, interrupts or indefinite polling.
template<class IO> unsigned identify(IO &spi, unsigned reg, unsigned &value)
{
    if (reg != 0xa3 && reg != 0x9f) return 4;
    spi.write(0x18, cmd | 4);
    spi.write(0x18, cmd);
    spi.write(0x24, 1);
    spi.write(0x28, (6u << 16) | 6);
    spi.write(0, (207u << 16) | 207);
    spi.write(0x40, 0);
    spi.write(4, (9u << 16) | 207);
    spi.write(0x68, 0);
    spi.write(0x10, reg | 0x0100a000u);
    spi.write(0x10, 0);
    spi.write(0x10, 0);
    spi.write(0x18, cmd | 0x80);
    spi.write(0x18, cmd | 0x81);
    bool done = false;
    for (unsigned i = 0; i < 1000; ++i) {
        if (spi.read(0x20)) { done = true; break; }
        spi.delay(1);
    }
    uint32_t rx[3] = {};
    if (done) for (auto &v : rx) v = spi.read(0x14);
    spi.write(0x18, cmd);
    spi.write(0x18, cmd | 4);
    spi.write(0x18, cmd);
    spi.delay(200);
    if (!done) return 1;
    if ((rx[0] >> 24) & 0xa0) return 2;
    uint8_t byte = rx[1] >> 24;
    if (crc16(&byte, 1) != (rx[2] & 0xffff)) return 3;
    value = byte;
    return 0;
}
} // namespace RothkoFT

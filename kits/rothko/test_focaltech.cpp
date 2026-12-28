// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "FocalTechReport.h"
#include <assert.h>
#include <stdio.h>
using namespace RothkoTouch;

// Independent bit-at-a-time reference for short synthetic SPI reports.
static void seal(uint8_t *rx, unsigned n)
{
    unsigned crc = 0xffff;
    for (unsigned i = 7; i < n - 2; ++i)
        for (unsigned b = 0; b < 8; ++b) {
            bool bit = ((rx[i] >> b) ^ crc) & 1;
            crc >>= 1;
            if (bit) crc ^= 0x8408;
        }
    rx[n - 2] = crc;
    rx[n - 1] = crc >> 8;
}

int main()
{
    uint8_t rx[93] = {0,0,0,0,0,0,0, 0,0x21,0,0, 0x84,0xc3,0x9a,0x97,0xff,1,1,0, 0x70,0xfa};
    Frame f = {};
    constexpr unsigned n = 21;
    assert(decode(rx, n, f) == Result::ok);
    assert(f.count == 1 && f.points[0].slot == 9 && f.points[0].event == 2);
    assert(f.points[0].x == 1220 * 16 - 1 && f.points[0].y == 2712 * 16 - 1);
    for (unsigned i = 0; i < n; ++i) assert(decode(rx, i, f) != Result::ok);
    rx[3] = 0x20;
    assert(decode(rx, n, f) == Result::status);
    rx[3] = 0;
    rx[8] = 0x01;
    assert(decode(rx, n, f) == Result::checksum);
    seal(rx, n);
    assert(decode(rx, n, f) == Result::variant);
    rx[8] = 0x22;
    seal(rx, n);
    assert(decode(rx, n, f) == Result::length);
    rx[19] = 0x40;
    rx[20] = 0;
    rx[21] = 0x90;
    seal(rx, n + 8);
    assert(decode(rx, n + 8, f) == Result::invalid);
    assert(f.count == 1 && f.points[0].slot == 9);
    rx[21] = 0;
    seal(rx, n + 8);
    assert(decode(rx, n + 8, f) == Result::ok && f.count == 2 && f.points[1].event == 1);
    rx[12]++;
    seal(rx, n + 8);
    assert(decode(rx, n + 8, f) == Result::invalid);
    rx[12]--;
    rx[14]++;
    seal(rx, n + 8);
    assert(decode(rx, n + 8, f) == Result::invalid);
    rx[14]--;
    for (unsigned i = 19; i < sizeof(rx); ++i) rx[i] = 0;
    rx[8] = 0x2a;
    for (unsigned i = 1; i < 10; ++i) rx[13 + 8 * i] = (i - 1) << 4;
    seal(rx, sizeof(rx));
    assert(decode(rx, sizeof(rx), f) == Result::ok && f.count == 10);
    puts("FocalTech type 2 synthetic frame bounds, CRC, variant, slots and coordinates passed");
}

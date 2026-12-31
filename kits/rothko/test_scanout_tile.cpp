// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "ScanoutTile.h"
#include <cassert>
#include <cstdio>

using namespace RothkoTile;
static uint32_t a[352][200], b[352][192];
static uint64_t pixels[pairs];
struct Bus {
    bool corrupt;
    void barrier() { if (corrupt) b[351][191] ^= 1; }
};
int main() {
    for (unsigned i=0; i<pairs; i++)
        pixels[i] = (uint64_t(2*i+2)<<32) | (2*i+1);
    Target one{a[0], sizeof(a), sizeof(a[0])}, two{b[0], sizeof(b), sizeof(b[0])};
    Bus bus{false};
    unsigned x, y;
    auto bad = two;
    --bad.bytes;
    assert(!composite(bus, pixels, one, bad, x, y));
    bad = two;
    bad.stride -= 4;
    assert(!composite(bus, pixels, one, bad, x, y));
    assert(!composite(bus, nullptr, one, two, x, y));
    assert(!composite(bus, pixels, one, one, x, y));
    assert(!a[256][64] && !b[256][64]);
    assert(composite(bus, pixels, one, two, x, y) && x == 12288 && y == x);
    for (unsigned row=0; row<352; ++row) {
        for (unsigned col=0; col<200; ++col) {
            unsigned v = row<256 || col<64 || col>=192 ? 0 :
                         1 + (row-256)/4*32 + (col-64)/4;
            assert(a[row][col] == v);
            if (col<192) assert(b[row][col] == v);
        }
    }
    bus.corrupt = true;
    assert(!composite(bus, pixels, one, two, x, y) && x == 12288 && y == 12287);
    puts("GPU tile geometry, two pitches, padding and corruption checks passed");
}

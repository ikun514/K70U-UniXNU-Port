// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "ScanoutTile.h"
#include <cassert>
#include <cstdio>

using namespace RothkoTile;
#if defined(ROTHKO_LAB_GPU_BAND)
alignas(8) static uint32_t a[14][1248], b[14][1220];
struct Bus {
    unsigned barriers = 0;
    void barrier() {
        if (++barriers==2) {
            a[1][0]^=1;
            a[12][1219]^=2;
            b[12][1218]^=4;
        }
    }
};
int main() {
    static uint64_t pixels[pairs];
    for (unsigned i=0; i<pairs; ++i) pixels[i]=(uint64_t(2*i+2)<<32)|(2*i+1);
    Target one{a[0],sizeof(a),sizeof(a[0]),0,1}, two{b[0],sizeof(b),sizeof(b[0]),0,1};
    Bus bus{};
    unsigned x, y;
    auto bad = one;
    bad.originX=1;
    assert(!composite(bus,pixels,bad,two,x,y));
    bad=one;
    bad.stride-=4;
    assert(!composite(bus,pixels,bad,two,x,y));
    bad=two;
    bad.bytes=13*sizeof(b[0])-1;
    assert(!composite(bus,pixels,one,bad,x,y));
    assert(!bus.barriers);
    assert(composite(bus,pixels,one,two,x,y) && x==14640 && y==x);
    for (unsigned row=0; row<14; ++row)
        for (unsigned col=0; col<1248; ++col) {
            const unsigned v=(row && row<13 && col<1220) ? (row-1)*1220+col+1 : 0;
            assert(a[row][col]==v);
            if (col<1220) assert(b[row][col]==v);
        }
    assert(!composite(bus,pixels,one,two,x,y) && x==14638 && y==14639);
    puts("G720 band aligned scanout, padding, row limits and both pixel lanes passed");
}
#else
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
#endif

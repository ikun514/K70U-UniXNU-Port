// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "CsfCompute.h"
#include "ScanoutTile.h"
#include <cassert>
#include <cstdio>
#include <cstring>

using C = RothkoCsf::Compute;
using T = RothkoTile::SurfaceTile;
constexpr unsigned stride=4992, bytes=stride*T::lines;
static unsigned char image[bytes+1];
alignas(4096) static uint8_t gpu[8192];
static uint32_t a[64][128], b[64][96];
struct Barrier { void barrier() {} };

int main() {
    C c{};
    c.offscreen=true;
    c.resultOff=4096;
    auto &s=c.surface;
    auto *base=image+1;
    assert(!s.offer(nullptr,bytes,stride,1));
    assert(!s.offer(base,bytes-1,stride,1));
    assert(!s.offer(base,bytes,UINT64_MAX,1));
    assert(!s.offer(base,bytes,4879,1));
    assert(!s.offer(base,bytes,stride,1));
    memset(base,255,bytes);
    assert(!s.offer(base,bytes,stride,1));
    memset(base,0,bytes);
    const unsigned off=36*stride+48*4;
    const uint32_t src=0x230911b3;
    memcpy(base+off,&src,4);
    assert(!s.offer(base,bytes,stride,49));
    assert(!c.bindSurface(gpu,sizeof(gpu)));
    assert(s.offer(base,bytes,stride,2) && s.visible==1 && s.frame==2 && s.left==32 && s.top==24);
    assert(s.matches(base,bytes,stride) && !s.matches(base,bytes-1,stride));
    base[off]^=1;
    assert(!s.matches(base,bytes,stride) && !s.offer(base,bytes,stride,3));
    base[off]^=1;
    assert(s.matches(base,bytes,stride));
    struct Clock {
        unsigned us = 0, steps = 0, done = 0, stepUs = 1000, finish = 12;
        uint64_t now() const { return us; }
        void pause() { us += stepUs; if (++steps == finish) done = 1; }
    } timer;
    unsigned wait;
    assert(!s.awaitResult(timer,&timer.done,3,wait) && !timer.steps && !wait);
    assert(s.awaitResult(timer,&timer.done,2,wait) && wait == 12000);
    assert(s.awaitResult(timer,&timer.done,2,wait) && !wait);
    timer = Clock{};
    timer.finish = 32;
    assert(!s.awaitResult(timer,&timer.done,2,wait) && wait == T::budgetUs);
    timer = Clock{};
    timer.stepUs = 0; timer.finish = 33;
    assert(!s.awaitResult(timer,&timer.done,2,wait) && timer.steps == 32);
    auto *out=reinterpret_cast<uint64_t *>(gpu+c.resultOff);
    assert(!c.bindSurface(gpu,sizeof(gpu)));
    for (unsigned y=0; y<T::h; ++y)
        out[C::offset(y,0)/8-1]=out[C::offset(y,C::pairs)/8]=C::guard;
    assert(!c.bindSurface(gpu,sizeof(gpu)-1));
    assert(c.bindSurface(gpu,sizeof(gpu)) && !c.bindSurface(gpu,sizeof(gpu)));
    uint64_t finalPixels[T::count/2]{};
    for (unsigned y=0; y<T::h; ++y) {
        assert(out[C::offset(y,0)/8-1]==C::guard && out[C::offset(y,C::pairs)/8]==C::guard);
        for (unsigned x=0; x<T::w; ++x) {
            const uint32_t bg=uint32_t(out[C::offset(y,x/2)/8]>>(32*(x%2)));
            assert(bg==((x==16 && y==12) ? 0xff0911b3u : 0xff000000u));
            const unsigned grad=0xff000000u | (x*8<<16) | (y*10<<8) | (240-y*8);
            const auto v=(grad&bg)+(((grad^bg)&0xfefefefeu)>>1);
            assert(v==c.expectedPixel(x,y));
            finalPixels[(y*T::w+x)/2]|=uint64_t(v)<<(32*(x%2));
        }
    }
    unsigned primary, packed;
    Barrier bus;
    RothkoTile::Target t{a[0],sizeof(a),sizeof(a[0]),s.left,s.top};
    RothkoTile::Target u{b[0],sizeof(b),sizeof(b[0]),s.left,s.top};
    assert(RothkoTile::composite(bus,finalPixels,t,u,primary,packed));
    assert(primary==768 && packed==768 && a[36][48]==c.expectedPixel(16,12));
    assert(!a[24][31] && !b[24][64] && !a[48][32]);
    u.originX=UINT32_MAX;
    assert(!u.fits());
    t.originY=UINT32_MAX;
    assert(!t.fits());
    puts("Live crop, changed source rejection, guarded prefill, independent blend and 1:1 scanout passed");
}

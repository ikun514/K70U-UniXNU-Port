// SPDX-License-Identifier: BSD-2-Clause-Patent
// Build with a host C++ compiler. No hardware or artwork required.
#include "../RothkoPanel.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
using namespace RothkoPanel;

struct Fake {
    unsigned bank[4][1024], layer[3][1024], writes[7], count, polls;
    unsigned mode, active, pulse, con, trigger;
    unsigned tickStep = 100;
    unsigned fsm = 0;
    unsigned reg(unsigned b, unsigned off) { return bank[b][off / 4]; }
    unsigned ovl(unsigned j, unsigned off) { return layer[j][off / 4]; }
    unsigned dsi(unsigned off) {
        if (off == 0x160) return fsm;
        if (off == 0xd00) return 0x002c3909;
        if (off == 0) return trigger;
        if (off == 0x10) return con;
        if (off == 0x14) return mode;
        if (off == 8) return 0;
        if (off == 0x18) return 0x1023c;
        if (off == 0x1c) return 0x2c0504c4;
        if (off == 0x60) return 0x8001;
        if (off == 0x6c) return 0x50000;
        assert(off == 12);
        if (!count || writes[count - 1] != 11) return active;
        return pulse == 2 || (pulse == 3 && polls++ == 1) ? busy : 0;
    }
    void enable(unsigned b) { assert(count < 5); writes[count++] = b; }
    void start(unsigned v) {
        assert(count < 7);
        writes[count++] = 10 + v;
        trigger = v;
    }
    unsigned ticks() { return ++polls * tickStep; }
    void barrier() {}
};

static Fake good()
{
    Fake io = {};
    io.con = 2;
    io.bank[0][12] = 1;
    io.bank[1][12] = 0x8000;
    io.bank[2][12] = 1;
    io.layer[0][3] = 1;
    io.layer[0][11] = 3;
    io.layer[0][8] = io.layer[0][14] = dim;
    io.layer[0][12] = 0x2000;
    io.layer[0][17] = pitch;
    io.layer[0][0xf40 / 4] = base;
    io.layer[0][22] = dim;
    io.layer[0][20] = 0x2000;
    io.layer[0][25] = packed;
    io.layer[0][0xf60 / 4] = second;
    return io;
}

struct Lamp : Fake {
    unsigned cmd = 0x002c3909, prev = 0x34567890, size = 0x8001;
    unsigned packet = 0, triggered = 0;
    bool ignore = false;
    unsigned idleAfter = 0;
    Lamp() : Fake(good()) {
        con = 0;
        trigger = 1;
        layer[0][0xc0 / 4] = layer[0][0xe0 / 4] = 1;
    }
    unsigned dsi(unsigned off) {
        if (off == 12) {
            if (!trigger && idleAfter && polls * 100 >= idleAfter) {
                active &= ~busy;
                idleAfter = 0;
            }
            return active;
        }
        if (off == 0xd00) return cmd;
        if (off == 0xd04) return prev;
        if (off == 0x60) return size;
        return Fake::dsi(off);
    }
    void dsiWrite(unsigned off, unsigned word) {
        if (off == 12) active &= word;
        else if (off == 0xd00) cmd = word;
        else if (off == 0xd04) prev = word;
        else if (off == 0x60) size = word;
        else assert(false);
    }
    void start(unsigned value) {
        trigger = value;
        if (value && cmd == 0x00033902) {
            assert(size == 0x8002 && !(active & (busy | 2)));
            packet = prev;
            if (!ignore) active = 2;
            ++triggered;
        }
    }
};

static void lights()
{
    unsigned hdr = 0, flags = 0;
    Lamp io;
    assert(setLight(io, 146, hdr, flags) == 1 && !io.triggered);
    io.active = busy;
    assert(setLight(io, 147, hdr, flags) == 3 && !io.triggered);
    assert(firmwareHandoff(io, true) && io.cmd == 0x002c3909);
    assert(io.polls * 100 >= idleTicks && io.polls * 100 <= idleTicks + 300);
    Lamp stalled;
    stalled.active = busy;
    stalled.tickStep = 0;
    assert(setLight(stalled, 147, hdr, flags) == 3 && !stalled.triggered);
    Lamp late;
    late.active = busy | 2;
    late.idleAfter = 40000 * ticksPerUs;
    assert(setLight(late, 147, hdr, flags) == 5 && late.triggered == 1);
    assert(late.polls * 100 >= 40000 * ticksPerUs && late.polls * 100 < idleTicks);
    io.trigger = 1;
    io.active = 2;
    io.cmd = 0;
    assert(setLight(io, 148, hdr, flags) == 2 && !io.triggered);
    for (unsigned op = 147; op <= 149; ++op) {
        Lamp panel;
        panel.active = 2;
        assert(setLight(panel, op, hdr, flags) == 5);
        assert(panel.triggered == 1 && flags == 2 && panel.cmd == hdr);
        const unsigned expected[] = {0x000251, 0xdc0551, 0xb80b51};
        assert(panel.packet == expected[op-147]);
        assert(panel.size == 0x8001 && panel.prev == 0x34567890);
        assert(firmwareHandoff(panel, true));
        assert(submit(panel, true, true, true) && firmwareHandoff(panel));
    }
    for (unsigned i = 0; i < 4; ++i) {
        Lamp wait;
        wait.active = 0x800a5014;
        wait.fsm = i == 1 ? 0x800 : 0x01000008;
        if (i == 2) wait.bank[1][0x20/4] = 1;
        if (i == 3) wait.idleAfter = 3000;
        bool drain = false;
        const auto rc = setLight(wait, 148, hdr, flags, &drain);
        assert(drain == (i == 0 || i == 3));
        assert(wait.count == (drain ? 3u : 0u));
        assert(rc == (i == 3 ? 5u : 3u));
        assert(wait.triggered == (i == 3));
    }
    for (unsigned i = 0; i < 4; ++i) {
        Lamp initial;
        initial.active = 0x800a5014;
        initial.fsm = i == 2 ? 0x800 : 0x01000008;
        if (i == 3) initial.bank[1][0x20/4] = 1;
        if (i == 0) initial.idleAfter = 3000;
        assert(drainFirstFrame(initial) == (i < 2));
        assert(initial.count == (i < 2 ? 3u : 0u));
        assert(!initial.triggered && initial.cmd == 0x002c3909);
        assert(bool(initial.active & busy) == (i != 0));
        assert(firmwareHandoff(initial, i < 2));
    }
    Lamp frame;
    frame.active = 0x800a5014;
    frame.fsm = 0x01000008;
    assert(submit(frame, true, true) == 5);
    assert(frame.polls*100 >= rdmaTicks && frame.polls*100 < rdmaTicks+300);
    Lamp timeout;
    timeout.ignore = true;
    assert(setLight(timeout, 149, hdr, flags) == 6 && !flags && timeout.triggered == 1);
    assert(timeout.cmd == 0x002c3909 && firmwareHandoff(timeout, true));
    assert(timeout.polls * 100 >= 260000 && timeout.polls * 100 < 261000);
}

static void mappingLifetime()
{
    struct Mock {
        unsigned refs = 0;
        uint64_t length = secondBytes;
        uint64_t getLength() const { return length; }
        void release() { assert(refs); --refs; }
        Mock *map() { ++refs; return this; }
    } a,b,c,d;
    RecentScanouts<Mock> maps{};
    assert(maps.finish(a.map(),false) == 0 && !a.refs);
    assert(maps.finish(a.map(),true) == 1);
    assert(maps.finish(b.map(),true) == 1);
    assert(maps.finish(c.map(),true) == 1);
    assert(maps.finish(a.map(),true) == 2 && a.refs == 1);
    assert(maps.finish(d.map(),true) == 1 && !b.refs);
    assert(maps.finish(d.map(),true) == 2 && d.refs == 1);
    assert(maps.finish(nullptr,true) == 0 && !a.refs && !c.refs && !d.refs);
    a.length = 32U << 20;
    assert(maps.finish(a.map(),true) == 1 && a.refs == 1);
    ++a.length;
    assert(!maps.finish(a.map(),true) && !a.refs);
    assert(maps.finish(c.map(),true) == 1);
    assert(!maps.finish(c.map(),false) && !c.refs);
    Mock *cycle[] = {&b, &c, &d};
    for (unsigned i = 0; i < 30000; ++i) {
        assert(maps.finish(cycle[i%3]->map(),true) == (i < 3 ? 1U : 2U));
        assert(b.refs + c.refs + d.refs == (i < 3 ? i+1 : 3));
    }
    maps.clear();
    assert(!b.refs && !c.refs && !d.refs);
    maps.clear();
}

int main()
{
    mappingLifetime();
    lights();
    for (unsigned result = 1; result <= 3; ++result) {
        Fake io = good();
        io.pulse = result;
        assert(ready(io));
        assert(submit(io) == result && io.count == 5);
        const unsigned expected[] = {0, 1, 2, 10, 11};
        assert(!memcmp(io.writes, expected, sizeof(expected)));
    }
    for (unsigned i = 0; i < 21; ++i) {
        Fake io = good();
        switch (i) {
        case 0: io.active = busy; break;
        case 1: io.mode = 1; break;
        case 2: io.layer[0][0xf40/4] += 4096; break;
        case 3: io.layer[0][0xf4c/4] = 1; break;
        case 4: io.bank[0][11] = 1; break;
        case 5: io.layer[0][17] = 4880; break;
        case 6: io.layer[0][16] = 1; break;
        case 7: io.layer[0][12] = 0; break;
        case 8: io.layer[0][14]--; break;
        case 9: io.bank[3][12] = 1; break;
        case 10: io.bank[1][20] = 0x8000; io.bank[2][20] = 1; break;
        case 11: io.layer[0][11] = 0; break;
        case 12: io.layer[0][11] = 1; break;
        case 13: io.layer[0][25] = pitch; break;
        case 14: io.layer[0][0xf60/4] = base; break;
        case 15: io.layer[0][0xf6c/4] = 1; break;
        case 16: io.layer[0][22]--; break;
        case 17: io.con = 0; break;
        case 18: io.con = 3; break;
        case 19: io.mode = 1U << 20; break;
        case 20: io.trigger = 4; break;
        }
        assert(!submit(io) && !io.count);
        if (i) assert(!submit(io, true) && !io.count);
    }
    for (unsigned pulse = 1; pulse <= 2; ++pulse) {
        Fake io = good();
        io.active = busy;
        io.trigger = 1;
        io.pulse = pulse;
        assert(submit(io, true) == 3 + pulse);
        if (pulse == 2) {
            // Check both independent loop bounds with BUSY held throughout.
            assert(io.polls == 1 + (250000 + 63) / 64);
            Fake slow = good();
            slow.trigger = 1;
            slow.active = busy;
            slow.pulse = 2;
            slow.tickStep = 200;
            assert(submit(slow, true) == 5 && slow.polls == 1 + 650000 / 200);
        }
        const unsigned expected[] = {0, 1, 2, 10, 11};
        assert(io.count == 5 && !memcmp(io.writes, expected, sizeof(expected)));
    }
    for (unsigned test = 0; test < 7; ++test) {
        Fake io = good();
        io.trigger = 1;
        io.active = busy;
        io.con = 0;
        io.layer[0][0xc0 / 4] = io.layer[0][0xe0 / 4] = 1;
        if (test == 0) io.trigger = 0;
        if (test == 1) io.layer[0][0xc0 / 4] = 0;
        if (test == 2) io.layer[0][0xe0 / 4] = 0;
        if (test == 3) io.layer[0][0xf40 / 4] = 0;
        if (test == 4) io.con = 4;
        if (test == 5) io.mode = 2;
        assert(!submit(io, false, true) && !io.count);
        unsigned result = submit(io, true, true);
        if (test < 6) assert(!result && !io.count);
        else {
            const unsigned expected[] = {0, 1, 2, 10, 11};
            assert(result == 4 && io.count == 5 && !memcmp(io.writes, expected, sizeof(expected)));
        }
    }
    static uint32_t frame[bytes / 4 + 2];
    static unsigned char picture[128*128];
    picture[0] = 80;
    picture[128*128-1] = 80;
    assert(render(frame + 1, picture) == 18);
    assert(frame[0] == 0 && frame[1 + bytes / 4] == 0);
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = width; x < pitch / 4; ++x)
            assert(frame[1 + y * pitch / 4 + x] == 0);
    static uint32_t copy[width * height + 2];
    assert(mirror(frame + 1, copy + 1) == 18);
    assert(sourceInk(frame + 1, pitch) == 18);
    assert(sourceInk(copy + 1, packed) == 18);
    static uint8_t rows[bytes+1];
    memset(rows, 255, sizeof(rows));
    for (unsigned y = 0; y < height; ++y)
        memcpy(rows + 1 + y * pitch, copy + 1 + y * width, packed);
    assert(sourceInk(rows + 1, pitch) == 18);
    assert(copy[0] == 0 && copy[width * height + 1] == 0);
    for (unsigned y = 0; y < height; ++y)
        assert(!memcmp(copy + 1 + y * width, frame + 1 + y * (pitch / 4), packed));
    alignas(8) static uint32_t primary[bytes / 4 + 4], secondary[width * height + 4];
    memset(primary, 0x5a, sizeof(primary));
    memset(secondary, 0x5a, sizeof(secondary));
    auto *p = primary + 2;
    auto *q = secondary + 2;
    unsigned ink = 0;
    assert(!copyLayers<true>(p, q, rows+1, bytes-1, pitch, ink));
    assert(!copyLayers<true>(p, q, rows+1, bytes, packed-1, ink));
    assert(!copyLayers<true>(p, q, rows+1, bytes, UINT64_MAX, ink));
    assert(!copyLayers<true>(p, q, rows+1, UINT64_MAX, pitch, ink));
    assert(!copyLayers<true>(p+1, q, rows+1, bytes, pitch, ink));
    assert(!copyLayers<true>(p, q+1, rows+1, bytes, pitch, ink));
    assert(!copyLayers<true>(p, p, rows+1, bytes, pitch, ink));
    assert(!copyLayers<true>(p, q, p, bytes, pitch, ink));
    assert(!ink && p[0] == 0x5a5a5a5a && q[0] == 0x5a5a5a5a);
    // Different padding, unaligned input, and a nonblack final pixel in the short burst.
    rows[1+(height-1)*pitch+packed-4] = 0xef;
    assert(copyLayers<true>(p, q, rows+1, bytes, pitch, ink));
    assert(ink == sourceInk(rows+1, pitch));
    for (unsigned y = 0; y < height; ++y) {
        assert(!memcmp(p + y * (pitch/4), rows + 1 + y*pitch, packed));
        assert(!memcmp(q + y * width, rows + 1 + y*pitch, packed));
        for (unsigned x = width; x < pitch/4; ++x)
            assert(p[y * (pitch/4)+x] == 0x5a5a5a5a);
    }
    assert(copyLayers<false>(p, q, copy+1, secondBytes, packed, ink) && !ink);
    assert(!memcmp(q, copy+1, secondBytes));
    assert(primary[1] == 0x5a5a5a5a && p[bytes/4] == 0x5a5a5a5a);
    assert(secondary[1] == 0x5a5a5a5a && q[width*height] == 0x5a5a5a5a);
    TouchWindow touch{};
    assert(!touch.begin(0,123) && !touch.begin(100,99));
    for (unsigned n=1; n<=16; ++n) assert(touch.begin(100,100+n)==n);
    assert(!touch.begin(100,117) && touch.begin(200,201)==1);
    assert(!touch.begin(100,210) && !touch.begin(200,2000200));
    assert(touch.begin(0x100000001ULL,0x100000005ULL)==1);
    static uint64_t history[secondBytes/8];
    LayerHistory delta{history,0,false};
    auto draw = [&]() {
        assert((copyLayers<true,true>(p,q,rows+1,bytes,pitch,ink,&delta)));
        assert(ink == sourceInk(rows+1,pitch));
        for (unsigned y=0; y<height; ++y) {
            assert(!memcmp(p+y*(pitch/4),rows+1+y*pitch,packed));
            assert(!memcmp(q+y*width,rows+1+y*pitch,packed));
            assert(!memcmp(history+y*(packed/8),rows+1+y*pitch,packed));
            assert(p[y*(pitch/4)+width] == 0x5a5a5a5a);
        }
        assert(!delta.valid);
        delta.finish(3,0);
        return delta.written;
    };
    assert(draw()==secondBytes);
    for (auto row : delta.previewRows) assert(row == 1);
    assert(draw()==0);
    for (auto row : delta.previewRows) assert(row == 0);
    rows[1+pitch]^=1;
    rows[1+pitch*2+packed-1]^=1;
    rows[1+pitch*(height-2)]^=1;
    assert(draw()==144);
    for (unsigned i=0; i<height/2; ++i)
        assert(delta.previewRows[i] == (i==1 || i==height/2-1));
    rows[1+pitch]^=1;
    rows[1+pitch*2+packed-1]^=1;
    rows[1+pitch*(height-2)]^=1;
    assert(draw()==144 && draw()==0);
    static uint64_t band[12*packed/8];
    assert(!rememberBand(delta,0,band)); // published history is immutable
    for (unsigned test=0; test<2; ++test) {
        const unsigned top = test ? height-12 : 0;
        assert((copyLayers<true,true>(p,q,rows+1,bytes,pitch,ink,&delta)));
        assert(!delta.written && !delta.valid);
        assert(!rememberBand(delta,height-11,band) && !rememberBand(delta,0,nullptr));
        const auto offset = top*packed/8;
        unsigned expectedInk = ink;
        for (unsigned j=0; j<12*packed/8; ++j) {
            const auto old = history[offset+j];
            // Toggle every pixel between opaque white and black, including
            // the last 16 bytes of the last row. All bursts must be repaired.
            band[j] = (old & 0xffffff ? 0xff000000ULL : 0xffffffffULL) |
                      (old & 0xffffff00000000ULL ? 0xff00000000000000ULL : 0xffffffff00000000ULL);
            expectedInk = expectedInk-nonblack(old)+nonblack(band[j]);
        }
        for (unsigned y=0; y<12; ++y) {
            memcpy(p+(top+y)*(pitch/4),band+y*(packed/8),packed);
            memcpy(q+(top+y)*width,band+y*(packed/8),packed);
        }
        assert(rememberBand(delta,top,band) && delta.rgb==expectedInk && !delta.valid);
        assert(!memcmp(history+offset,band,sizeof(band)));
        delta.finish(3,0);
        assert(draw()==sizeof(band) && draw()==0);
    }
    assert((copyLayers<true,true>(p,q,rows+1,bytes,pitch,ink,&delta)));
    assert(rememberBand(delta,0,band));
    delta.finish(2,0);
    assert(!delta.valid && draw()==secondBytes);
    rows[1+packed]^=1; // padding
    assert(draw()==0);
    rows[1+3]^=128; // alpha only
    rows[1+pitch+64]^=4;
    rows[1+(height-1)*pitch+packed-1]^=128;
    assert(draw()==64+64+16);
    p[0]^=1; q[0]^=1; // independently composited overlay
    delta.finish(3,1);
    assert(draw()==secondBytes);
    delta.finish(2,0);
    assert(draw()==secondBytes);
    assert((!copyLayers<false,true>(p,q,rows+1,bytes-1,pitch,ink,&delta)));
    assert(!delta.valid && draw()==secondBytes);
    auto *wrapped = reinterpret_cast<uint32_t *>(UINTPTR_MAX-7);
    assert((!copyLayers<false,true>(wrapped,q,rows+1,bytes,pitch,ink,&delta)));
    assert(!delta.valid && !delta.written);
    assert((!copyLayers<false,true>(p,wrapped,rows+1,bytes,pitch,ink,&delta)));
    assert((!copyLayers<false,true>(p,q,wrapped,bytes,pitch,ink,&delta)));
    assert((!copyLayers<false,true>(p,q,rows+1,UINT64_MAX,pitch,ink,&delta)));
    delta.words=reinterpret_cast<uint64_t *>(p);
    assert((!copyLayers<false,true>(p,q,rows+1,bytes,pitch,ink,&delta)));
    assert(!delta.valid);
    delta.words=history;
    assert((copyLayers<false,true>(p,q,rows+1,bytes,pitch,ink,&delta)));
    assert(delta.written==secondBytes && !ink);
    delta.finish(3,0);
    assert((copyLayers<false,true>(p,q,rows+1,bytes,pitch,ink,&delta)));
    assert(!delta.written && !ink);
    delta.finish(3,0);
    // A sample following an unsampled swap needs a full count but no stores.
    assert(draw()==0 && delta.counted && delta.rgb==ink && ink);
    memset(rows+1,0,bytes);
    assert(draw()>0 && !ink);
    rows[1]=1;
    rows[1+packed-4]=2;
    assert(draw()==80 && ink==2);
    rows[1]=0;
    rows[1+packed-1]=255; // alpha alone does not count
    assert(draw()==80 && ink==1);
    rows[1+packed-4]=0;
    assert((copyLayers<false,true>(p,q,rows+1,bytes,pitch,ink,&delta)));
    assert(delta.written==16 && !delta.counted && !ink);
    delta.finish(3,0);
    rows[1+64]=1;
    assert(draw()==64 && ink==1);
    rows[1+64]=0;
    rows[1+128]=1;
    assert(draw()==128 && ink==1);
    assert(draw()==0 && ink==1);
    // Padded, unaligned RGhA, including the final 16-byte scanout burst.
    static uint8_t fp[2*bytes+1];
    const uint16_t color[] = {0x3c00, 0x3800, 0xbc00, 0x3800};
    const uint16_t edge[] = {0x7e00, 0xfc00, 0x7c00, 0x3c00};
    memcpy(fp+1, color, sizeof(color));
    memcpy(fp+1+2*pitch*(height-1)+8*(width-1), edge, sizeof(edge));
    assert((!copyLayers<true,false,true>(p,q,fp+1,2*bytes-1,2*pitch,ink)));
    assert((!copyLayers<true,false,true>(p,q,fp+1,2*bytes,2*packed-1,ink)));
    delta.valid = false;
    assert((copyLayers<true,true,true>(p,q,fp+1,2*bytes,2*pitch,ink,&delta)));
    assert(ink == 2 && p[0] == 0x80ffbc00 && q[0] == p[0]);
    assert(q[width*height-1] == 0xff0000ff && p[(height-1)*pitch/4+width-1] == 0xff0000ff);
    delta.finish(3,0);
    assert((copyLayers<true,true,true>(p,q,fp+1,2*bytes,2*pitch,ink,&delta)));
    assert(!delta.written && ink == 2);
    puts("Panel geometry, DSI pulses, full and incremental N12 BGRA and RGhA copies passed");
}

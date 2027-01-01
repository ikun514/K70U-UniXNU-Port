// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "FocalTechStream.h"
#include <assert.h>
using namespace RothkoFT;
struct Bus {
    Packet p = {};
    unsigned at=0, n=0, tx=0, rx=0, loads=0, delayed=0, stop=70, last=0;
    unsigned read(unsigned off) {
        if (off==0x1c) return loads == stop ? 0 : 2;
        assert(off==0x14 && rx<n);
        unsigned w=0;
        for (unsigned j=0;j<4 && rx<n;++j) w|=unsigned(p.bytes[at+rx++])<<(8*j);
        if (rx==n) at+=n;
        return w;
    }
    void write(unsigned off,unsigned v) {
        if (off==4) { n=(v>>16)+1; assert(n<=32 && at+n<=sizeof(p.bytes)); tx=rx=0; }
        if (off==0x10) { assert(v==((at+tx)==0?0x8008a001:0)); tx+=4; }
        if (off==0x18) {
            last=v;
            if (v&3) { assert(v==(cmd|0x80|(loads?2:1)) && tx>=n && tx<n+4); ++loads; }
        }
    }
    void delay(unsigned n) { delayed+=n; }
};
static void gridTest()
{
    using namespace RothkoTouch;
    Packet p = {};
    auto r = p.bytes + 7;
    r[0] = 0xa5;
    r[1] = 0x5f;
    for (unsigned i = 12; i < 20; ++i) r[i] = 255;
    r[48] = 37;
    r[49] = 17;
    Frame f = {};
    auto check = [&]() {
        unsigned crc = crc16(r, payloadBytes);
        r[payloadBytes] = crc;
        r[payloadBytes+1] = crc >> 8;
        return decode(p.bytes, sizeof(p.bytes), f);
    };
    auto put = [&](unsigned i, int v) {
        r[64+2*i] = uint16_t(v) >> 8;
        r[65+2*i] = uint8_t(v);
    };
    Matrix m;
    Finger finger;
    assert(check() == Result::matrix && !finger.updateGrid(p, m));
    r[48] = 17;
    assert(check() == Result::invalid);
    r[48] = 37;
    r[12] = 1;
    assert(check() == Result::invalid);
    r[12] = 255;
    put(0, -1000);
    put(285, 1109);
    assert(check() == Result::matrix && !finger.updateGrid(p, m));
    put(286, 1108);
    assert(decode(p.bytes, sizeof(p.bytes), f) == Result::checksum);
    assert(check() == Result::matrix && finger.updateGrid(p, m));
    assert(m.index == 285 && m.peak == 1109 && finger.active == 0);
    assert(m.x == 15*1220*8/17 && m.y == 31664);
    put(285, 220);
    put(286, 150);
    assert(check() == Result::matrix && finger.updateGrid(p, m));
    unsigned lastY = finger.report[5];
    put(285, 219);
    assert(check() == Result::matrix && finger.updateGrid(p, m));
    assert(finger.active == -1 && finger.report[1] == 2 && finger.report[5] == lastY);
    assert(!finger.updateGrid(p, m));
    put(285, 299);
    assert(check() == Result::matrix && !finger.updateGrid(p, m));
    put(285, 300);
    assert(check() == Result::matrix && finger.updateGrid(p, m));
    for (unsigned i = 0; i < 35; ++i) put(i, 500);
    assert(check() == Result::matrix && finger.updateGrid(p, m) && finger.active < 0);
    for (unsigned i = 0; i < 629; ++i) put(i, 0);
    put(628, 32767);
    put(627, 32767);
    assert(check() == Result::matrix && finger.updateGrid(p, m));
    assert(m.index == 627 && m.x == 1220*16-1 && m.y == 72*2712*8/37);
}

static void edges(unsigned pixels, unsigned nodes) {
    using RothkoTouch::Matrix;
    const unsigned last = pixels * 16 - 1, half = pixels * 8 / nodes;
    assert(Matrix::edge(half, pixels, nodes) == 0);
    assert(Matrix::edge(last - half, pixels, nodes) == last);
    unsigned previous = 0;
    for (unsigned i = 0; i <= last; ++i) {
        const auto value = Matrix::edge(i, pixels, nodes);
        assert(value >= previous && value <= last);
        assert(value + Matrix::edge(last-i, pixels, nodes) == last);
        if (i >= 2*half && i <= last-2*half) assert(value == i);
        previous = value;
    }
}

static void scanTest() {
    ScanClock scan;
    constexpr uint64_t period = 104000; // 8 ms at 13 MHz
    for (uint64_t t = 0; t < 1000*period; t += period)
        assert(scan.deadline(t, t + (t / period % 7) * 13000, period) == t + period);
    assert(!scan.deadline(0, period, period));
    assert(!scan.deadline(0, 2*period, period));
    assert(!scan.deadline(2, 1, period));
    assert(!scan.deadline(UINT64_MAX-1, UINT64_MAX, period));
    assert(!scan.deadline(20, 20, 0));
    for (unsigned i = 0; i < 7; ++i) assert(!scan.failed() && !scan.recovering());
    scan.received();
    for (unsigned cycle = 0; cycle < 2; ++cycle) {
        for (unsigned i = 1; i <= 8; ++i) assert(scan.failed() == (i == 8));
        for (unsigned i = 0; i < 1000; ++i)
            assert(!scan.failed() && scan.recovering() && scan.failures == 8);
        scan.received();
        assert(!scan.recovering() && !scan.failures);
    }
}

int main() {
    scanTest();
    edges(1220, 17);
    edges(2712, 37);
    gridTest();
    Bus b;
    b.p.bytes[8]=0x21;
    b.p.bytes[11]=4;
    b.p.bytes[12]=0xc3;
    b.p.bytes[13]=0x9a;
    b.p.bytes[14]=0x97;
    b.p.bytes[15]=0xff;
    for (unsigned i=100;i<payloadBytes+7;++i) b.p.bytes[i]=uint8_t(i*29+17);
    unsigned crc=crc16(b.p.bytes+7,payloadBytes);
    b.p.bytes[payloadBytes+7]=crc;
    b.p.bytes[payloadBytes+8]=crc>>8;
    Packet p;
    assert(readReport(b,p) && b.loads==69 && b.last==cmd && b.at==sizeof(p.bytes));
    RothkoTouch::Frame f={};
    assert(RothkoTouch::decode(p.bytes,sizeof(p.bytes),f)==RothkoTouch::Result::ok);
    Finger finger;
    assert(finger.update(f) && finger.active==9);
    assert(finger.report[3]==255 && finger.report[4]==127 && finger.report[6]==127);
    f.points[0].event=2;
    f.points[0].x=0;
    assert(finger.update(f) && !finger.report[3] && !finger.report[4]);
    f.points[0].event=1;
    f.points[0].slot=0;
    assert(!finger.update(f));
    f.points[0].slot=9;
    assert(finger.update(f) && finger.active<0 && finger.report[1]==2);
    f.points[0].event=2;
    assert(!finger.update(f));
    Bus timeout;
    timeout.stop=25;
    assert(!readReport(timeout,p) && timeout.last==cmd && timeout.delayed==5200);
}

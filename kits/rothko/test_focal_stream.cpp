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
int main() {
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

// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "FocalTechSPI.h"
#include <assert.h>

struct Fake {
    unsigned tx = 0, n = 0, replies = 0, delays = 0;
    unsigned state = 0, railValue = 1, out[3] = {};
    bool ready = true;
    void write(unsigned off, unsigned v) {
        if (off == 0x880) {
            assert(v == 0xc5001c87 || v == 0xc5001c23);
            state = 12;
        }
        if (off == 0x8a4) { assert(state == 12 && v == 1); state = 0; }
        if (off == 0x10) { if (!n) tx = v; else assert(!v); ++n; }
    }
    unsigned read(unsigned off) {
        if (off == 0x8a8) return state;
        if (off == 0x894) return railValue;
        if (off == 0x20) return ready;
        assert(off == 0x14 && replies < 3);
        return out[replies++];
    }
    void delay(unsigned n) { delays += n; }
};
struct PMIC {
    unsigned state = 0, data = 0, result = 0, writes = 0;
    unsigned vio = 12, va = 13, io = 0x40, analog = 0x80;
    bool ignore = false;
    void write(unsigned off, unsigned v) {
        if (off == 0x8a4) { assert(state == 12 && v == 1); state = 0; return; }
        assert(state == 0);
        if (off == 0x884) { data = v; return; }
        assert(off == 0x880);
        if ((v >> 16) == 0xe500) {
            assert(writes < 2 && v == (writes ? 0xe5001c87 : 0xe5001c23));
            unsigned &reg = writes++ ? io : analog;
            assert(data == (reg | 1));
            if (!ignore) reg = data;
            return;
        }
        assert((v >> 16) == 0xc500);
        state = 12;
        switch (v & 65535) {
        case 0x1e99: result = vio; break;
        case 0x1e19: result = va; break;
        case 0x1c87: result = io; break;
        case 0x1c23: result = analog; break;
        default: assert(false);
        }
    }
    unsigned read(unsigned off) {
        if (off == 0x8a8) return state;
        assert(off == 0x894 && state == 12);
        return result;
    }
    void delay(unsigned) {}
};
int main() {
    using namespace RothkoFT;
    unsigned value = 0;
    for (unsigned i = 0; i < 7; ++i) {
        PMIC pm;
        unsigned a, b;
        if (i == 1) pm.va = 12;
        if (i == 2) pm.vio = 13;
        if (i == 3) pm.io |= 1;
        if (i == 4) pm.analog |= 1;
        if (i == 5) pm.state = 2;
        if (i == 6) pm.ignore = true;
        unsigned rc = startRails(pm, a, b);
        assert(rc == (i == 0 ? 0 : i == 6 ? 5 : (i == 3 || i == 4) ? 2 : 1));
        assert(pm.writes == (i == 0 ? 2 : i == 6 ? 1 : 0));
        if (!rc) assert(pm.io == 0x41 && pm.analog == 0x81 && a == 12 && b == 13);
    }
    Fake io;
    assert(rail(io,0x1c87)==1 && io.state==0);
    io.railValue = 0;
    assert(!rail(io,0x1c23));
    assert(rail(io,0)==2);
    io.state = 2;
    assert(rail(io,0x1c87)==2 && io.delays==1000);
    for (unsigned i = 0; i < 5; ++i) {
        Fake spi;
        uint8_t id = i ? 0x83 : 0x36;
        spi.out[1] = unsigned(id)<<24;
        spi.out[2] = crc16(&id,1);
        if (i==2) spi.out[2] ^= 1;
        if (i==3) spi.out[0] = 0x20000000;
        if (i==4) spi.ready = false;
        unsigned status = identify(spi, i ? 0x9f : 0xa3, value);
        assert(status == (i<2 ? 0 : 5-i));
        assert(spi.tx == (i ? 0x0100a09f : 0x0100a0a3) && spi.n==3);
        if (!status) assert(value==id);
        if (!spi.ready) assert(!spi.replies && spi.delays==1200);
    }
    assert(identify(io,0, value)==4 && io.n==0);
    assert(crc16(reinterpret_cast<const uint8_t *>("123456789"),9)==0x6f91);
}

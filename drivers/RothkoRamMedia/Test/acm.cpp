// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../Ufs/Mtu3Log.h"
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
struct Fake {
    static constexpr unsigned phyBase = 0x4000;
    unsigned reg[0x4400/4]{}, writes = 0, fifo = 0;
    bool clock = true, caps = true;
    bool map() {
        reg[0x2e00/4] = 0x10411021;
        reg[0x2e08/4] = 1;
        reg[0x2e28/4] = 0x101;
        reg[0x2e50/4] = 0x4f;
        return true;
    }
    unsigned read(unsigned off) { return reg[off/4]; }
    void put(unsigned off, unsigned v) {
        reg[off/4] = v;
        if (off == 0x2e50 && v == 0x1848 && clock) {
            reg[0x2e10/4] = 0x501;
            reg[0x2e14/4] = 1;
            reg[0xc10/4] = caps ? 0x808 : 0x404;
            reg[0xc08/4] = reg[0xc0c/4] = 8192;
        }
        if (off < 0x2e00) ++writes;
    }
    void note(const char *, unsigned) {}
    void delay(unsigned) {}
    void send(unsigned off, const uint8_t *, unsigned) { fifo = off; }
    void receive(uint8_t *, unsigned) {}
};
int main() {
    for (int i = 0; i < 3; ++i) {
        Rothko::Mtu3Log<Fake> log{};
        log.bus.clock = i > 0;
        log.bus.caps = i > 1;
        CHECK(log.attach() == (i == 2));
        CHECK((log.bus.writes != 0) == (i == 2));
        CHECK(!log.progress(12));
        if (i == 2) {
            log.acm.config = 1;
            log.acm.dtr = true;
            CHECK(log.progress(13) && log.bus.fifo == 0x310);
            CHECK(!log.progress(14));
        }
        log.close();
        CHECK(log.read(0x2e00) == 0x10411021 && log.read(0x2e08) == 1 &&
              log.read(0x2e50) == 0x4f && !log.read(0x4368));
    }
    Rothko::Acm acm;
    using A = Rothko::Acm::Action;
    auto ctrl = [&](uint8_t bm, uint8_t req, unsigned val, uint8_t index, unsigned len, bool hs=true) {
        uint8_t setup[8] = {bm,req,uint8_t(val),uint8_t(val>>8),index,0,uint8_t(len),uint8_t(len>>8)};
        return acm.setup(setup, hs, 1, 2);
    };
    CHECK(ctrl(128,6,256,0,8) == A::send && acm.size == 8);
    CHECK(ctrl(128,6,256,0,64) == A::send && acm.size == 18);
    CHECK(ctrl(0,5,128,0,0) == A::stall && ctrl(0,5,1,0,0) == A::address);
    CHECK(ctrl(128,6,512,0,65535) == A::send && acm.size == 67 && acm.packet() == 64);
    acm.sent += acm.packet();
    CHECK(acm.packet() == 3 && acm.data[65] == 2);
    CHECK(ctrl(128,6,0x700,0,67) == A::send && acm.data[1] == 7 && acm.data[64] == 64);
    CHECK(ctrl(128,6,512,0,67,false) == A::send && acm.data[64] == 64);
    CHECK(ctrl(0x21,34,1,0,0) == A::stall && !acm.ready());
    CHECK(ctrl(0,9,1,0,0) == A::configure && !acm.ready());
    CHECK(ctrl(0x21,32,0,0,8) == A::stall);
    uint8_t line[7] = {0x80,0x25,0,0,0,0,8};
    CHECK(ctrl(0x21,32,0,0,7) == A::receiveCoding && !acm.line(line,8));
    CHECK(ctrl(0x21,32,0,0,7) == A::receiveCoding && acm.line(line,7));
    CHECK(ctrl(0xa1,33,0,0,7) == A::send && acm.data[1] == 0x25);
    CHECK(ctrl(0x21,34,3,0,0) == A::status && acm.ready());
    CHECK(ctrl(0x21,34,0,0,0) == A::status && !acm.ready());
    CHECK(ctrl(0x40,1,0,0,0) == A::stall);
    CHECK(ctrl(0x21,34,1,0,0) == A::status && acm.ready());
    acm.reset();
    CHECK(!acm.ready() && !acm.config && !acm.receiving);
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
#define ROTHKO_LAB_ECM 1
#include "../Ufs/Mtu3Log.h"
#include <assert.h>
#include <string.h>

using namespace Rothko;
struct Bus {
    unsigned pending = 0, bytes = 0;
    uint8_t req[60]{}, out[508]{};
    unsigned read(unsigned off) {
        if (off == 0x240) return pending << 16;
        if (off == 0x24c) return 60 << 16;
        return off == 0x800 ? 3 : 0;
    }
    void put(unsigned off, unsigned v) {
        if (off == 0x240 && (v & 65536)) pending = 0;
    }
    void receiveAt(unsigned off, uint8_t *p, unsigned n) {
        assert(off == 0x340 && n == 60);
        memcpy(p, req, n);
    }
    void send(unsigned off, const uint8_t *p, unsigned n) {
        if (off == 0x330) return;
        assert(off == 0x340 && n <= sizeof(out));
        bytes = n;
        memcpy(out, p, n);
    }
};

int main() {
    Mtu3Log<Bus> dev{};
    auto &a = dev.acm;
    using A = Acm::Action;
    assert(a.setup({128,6,0,2,0,0,255,0},true,0,0) == A::send);
    assert(a.size == 154 && a.data[4] == 4);
    unsigned i = 0, iad = 0;
    while (i < a.size) {
        assert(a.data[i] >= 2);
        if (a.data[i+1] == 11) ++iad;
        i += a.data[i];
    }
    assert(i == a.size && iad == 2);
    assert(a.setup({0xc0,33,0,0,4,0,40,0},true,0,0) == A::send);
    assert(a.data[16] == 2 && !memcmp(a.data+18, "WINUSB", 6));
    assert(a.setup({0xc1,33,2,0,5,0,146,0},true,0,0) == A::send);
    assert(a.size == 146 && a.data[66] == '{' && a.data[140] == '}');
    assert(a.setup({0,9,1,0,0,0,0,0},true,0,0) == A::configure);
    assert(a.setup({1,11,1,0,3,0,0,0},true,0,0) == A::status);
    assert(a.alt && !a.ready());
    auto &b = dev.bus;
    auto &e = dev.ecm;
    static uint32_t src[2712][1224];
    static uint16_t pixels[Ecm::bytes/2];
    static uint16_t reference[Ecm::bytes/2];
    uint8_t changed[Ecm::height]{};
    auto *image = reinterpret_cast<uint8_t *>(pixels);
    src[0][0] = 0x00ff0000;
    src[2710][1218] = 0x0000ff00;
    Ecm::sample(pixels, src, sizeof(src[0]));
    assert(pixels[0] == 0xf800 && pixels[Ecm::bytes/2-1] == 0x07e0);
    src[124][246] = 0x0040ff80;
    src[2710][1218] = 0x000000ff;
    changed[62] = changed[Ecm::height-1] = 1;
    Ecm::sample(pixels, src, sizeof(src[0]), changed, 1, 2);
    Ecm::sample(reference, src, sizeof(src[0]));
    assert(!memcmp(pixels, reference, sizeof(pixels)));
    // Omit a frame where the first row changed. A subsequent empty
    // damage set must force a full refresh across the missing sequence.
    src[0][0] = 0x0000ff00;
    memset(changed, 0, sizeof(changed));
    Ecm::sample(pixels, src, sizeof(src[0]), changed, 2, 4);
    Ecm::sample(reference, src, sizeof(src[0]));
    assert(!memcmp(pixels, reference, sizeof(pixels)));
    memset(pixels, 0, sizeof(pixels));
    Ecm::sample(pixels, src, sizeof(src[0]), changed, 0, 1);
    assert(!memcmp(pixels, reference, sizeof(pixels)));
    memcpy(b.req,"\x02\x4b\x37\x30\x55\x02\x02\x4b\x37\x30\x55\x01\x88\xb5K70D",18);
    Ecm::store(b.req+20, 73);
    for (unsigned op = 1; op <= 3; ++op) {
        b.req[18] = op;
        b.pending = 1;
        assert(e.pump(dev,image) && e.command == op && e.token == 73);
        e.response(0, 12, 17, op == 3 ? Ecm::bytes : 0);
        unsigned pos = 0;
        while (e.command) {
            assert(!e.pump(dev,image));
            assert(b.out[18] == op && Ecm::word(b.out+24) == 17);
            if (op != 3) { assert(b.bytes == 60); break; }
            assert(b.bytes == 508 && Ecm::word(b.out+28) == pos);
            unsigned n = Ecm::word(b.out+32);
            assert(n && n <= Ecm::chunk && pos+n <= Ecm::bytes);
            assert(!memcmp(b.out+44,image+pos,n));
            pos += n;
        }
        assert(!e.command && pos == (op == 3 ? Ecm::bytes : 0));
    }
    assert(e.rx == 3 && !e.bad);
    b.req[18] = 18;
    e.request(b.req, 60);
    assert(e.command == 18 && e.rx == 4 && !e.bad);
    Rothko::LabSamples s{};
    unsigned polls, reports;
    s.readTouch(polls, reports);
    assert(!polls && !reports);
    const unsigned counts[] = {10000u, 10001u, 12345678u, 0xffffffffu, 0u};
    for (auto n : counts) {
        s.touch(n, n/3);
        s.readTouch(polls, reports);
        assert(polls == n && reports == n/3);
    }
    unsigned values[4];
    s.error(Rothko::LabSamples::appTrap);
    s.error(Rothko::LabSamples::noSpace);
    s.readback(true);
    s.readback(false);
    assert(s.read(22, values) && !values[0] && !values[1] && values[2] == 1 && !values[3]);
    assert(s.read(23, values) && values[3] == 1 && s.readbacks == 2 && s.mismatches == 1);
    b.req[18] = 24;
    e.request(b.req, 60);
    assert(e.command == 24 && !e.bad);
    assert(Ecm::supported(26) && Ecm::supported(34) && !Ecm::supported(146));
#if defined(ROTHKO_DISPLAY_AB)
    assert(Ecm::supported(50) && Ecm::supported(145));
    LabSamples timings{};
    unsigned row[4]{};
    timings.present(96, false, (15ULL << 32) | 21, (4ULL << 32) | 50);
    assert(!timings.read(144, row));
    timings.present(96, true, (10ULL << 32) | 11, 12);
    assert(timings.read(144, row) && row[0] == 15 && row[1] == 21 && row[2] == 4 && row[3] == 50);
    assert(timings.read(145, row) && row[0] == 10 && row[1] == 11 && row[2] == 12 && row[3] == 96);
#else
    assert(!Ecm::supported(50));
#endif
#if defined(ROTHKO_LAB_MCU)
    assert(Ecm::supported(48) && Ecm::supported(49));
#else
    assert(!Ecm::supported(48) && !Ecm::supported(49));
#endif
#if defined(ROTHKO_LAB_AS0)
    assert(Ecm::supported(47));
#else
    assert(!Ecm::supported(47));
#endif
#if defined(ROTHKO_LAB_CSF)
    assert(Ecm::supported(46));
#else
    assert(!Ecm::supported(46));
#endif
#if defined(ROTHKO_LAB_GPU_ID)
    assert(Ecm::supported(37) && Ecm::supported(38) && Ecm::supported(39) && Ecm::supported(40) && Ecm::supported(41));
    assert(Ecm::supported(42) && Ecm::supported(43) && Ecm::supported(44) && Ecm::supported(45));
#else
    assert(!Ecm::supported(37));
#endif
#if defined(ROTHKO_LAB_GPUEB)
    assert(Ecm::supported(35) && Ecm::supported(36));
#else
    assert(!Ecm::supported(35));
#endif
#if defined(ROTHKO_LAB_METERS)
    assert(Ecm::supported(25));
#else
    assert(!Ecm::supported(25));
#endif
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "Mtu3Acm.h"
#if defined(ROTHKO_LAB_ECM)
#include "Mtu3Ecm.h"
#endif

namespace Rothko {
// USB0, peripheral mode, PIO only. No DMA descriptors, host mode or USB IRQ.
// Requires the exact dormant state recorded in F46u. Restore it on exit.
template<class Bus>
struct Mtu3Log {
    Bus bus;
    Acm acm{};
#if defined(ROTHKO_LAB_ECM)
    Ecm ecm{};
#endif
    unsigned ctrl = 0, dev = 0, port = 0, phy[5]{};
    bool owned = false, connected = false;
    unsigned resets = 0, setups = 0, stalls = 0, packets = 0;
    static constexpr unsigned phyOffsets[5] = {0x300, 0x318, 0x320, 0x368, 0x36c};
    static constexpr unsigned ippc = 0x2e00, pm = 0x2404, csr = 0x100;
    static constexpr unsigned rx = 1u << 16, setup = 1u << 17, tx = 1u << 18;
    static constexpr unsigned end = 1u << 19, in = 1u << 20, stall = 1u << 25;
    unsigned read(unsigned off) { return bus.read(off); }
    void put(unsigned off, unsigned v) { bus.put(off, v); }
    void update(unsigned off, unsigned clear, unsigned set) { put(off, (read(off) & ~clear) | set); }

    bool attach() {
        if (owned || !bus.map()) return false;
        ctrl = read(ippc);
        dev = read(ippc+8);
        port = read(ippc+0x50);
        if (ctrl != 0x10411021 || dev != 1 || port != 0x4f ||
            read(ippc+0x10) || read(ippc+0x14) || read(ippc+0x28) != 0x101) return false;
        for (unsigned i = 0; i != 5; ++i) {
            phy[i] = read(phyOffsets[i] + Bus::phyBase);
            if (phy[i] == ~0u) return false;
        }
        bus.note("UD0", phy[3]);
        bus.note("UD1", phy[4]);
        if ((phy[3] & (1u<<26)) || (phy[4] & (1u<<16)) || (phy[2] & 0x300)) return false;
        owned = true;
        // MT6989 XSPHY U2 common block starts at +0x300. Leave trim, rail
        // voltages, shared USB3 resources and the DP switch untouched.
        const unsigned p = Bus::phyBase;
        update(p+0x318, 1u<<23, 0);
        update(p+0x300, 0, 1u<<5);
        put(p+0x368, (phy[3] & ~8u) | (1u<<18));
        update(p+0x368, 0, 8);
        bus.delay(30);
        update(p+0x368, 0xbe3cfc, 0);
        update(p+0x318, 1u<<23, 1u<<20);
        update(p+0x36c, 0x34, 0x24);
        bus.delay(800);
        put(ippc, ctrl & ~1u);
        put(ippc+8, dev & ~1u);
        put(ippc+0x50, (port & ~0x287u) | 0x1800);
        for (unsigned i = 0; i != 300; ++i) {
            if ((read(ippc+0x10) & 0x40000501) == 0x501 && (read(ippc+0x14) & 1)) break;
            bus.delay(100);
        }
        const unsigned a = read(ippc+0x10), b = read(ippc+0x14);
        bus.note("UA1", a);
        bus.note("UA2", b);
        bus.note("UAP", read(ippc+0x50));
        if ((a & 0x40000501) != 0x501 || !(b & 1) || read(ippc+0x50) != 0x1848) return false;
        const unsigned count = read(0xc10), txSize = read(0xc08), rxSize = read(0xc0c);
        bus.note("UEP", count);
        bus.note("UTX", txSize);
        bus.note("URX", rxSize);
        if (count != 0x808 || txSize != 8192 || rxSize != 8192 || (read(pm) & 0x40)) return false;
        put(0x0c, ~0u);
        put(0x8c, ~0u);
        put(0x70c, ~0u);
        put(0x80, read(0x80));
        put(0x241c, read(0x241c));
        put(0x800, 0);
        update(0xc84, 3, 1); // force-vbus in the board FDT
        bus.delay(1000);
        update(0xc84, 0, 3);
        put(csr, 64);
        put(0x88, 0x10001);
        update(pm, 0, 0x461);
        connected = true;
        return true;
    }

    void close() {
        if (!owned) return;
        if (connected) {
            bus.note("UCF", read(0x800));
            bus.note("UPM", read(pm));
            bus.note("UCS", read(csr));
            bus.note("URS", resets);
            bus.note("USQ", setups);
            bus.note("UST", stalls);
            bus.note("UAC", acm.config | (acm.dtr ? 2 : 0));
            bus.note("USN", packets);
#if defined(ROTHKO_LAB_ECM)
            bus.note("EAL", acm.alt);
            bus.note("ERQ", ecm.rx);
            bus.note("ETX", ecm.tx);
            bus.note("EBD", ecm.bad);
            bus.note("EFB", ecm.captured);
#endif
            update(pm, 0x41, 0);
            bus.delay(1000);
            update(0xc84, 3, 0);
        }
        put(ippc+0x50, port);
        put(ippc+8, dev);
        put(ippc, ctrl);
        for (unsigned i = 5; i; --i) put(Bus::phyBase + phyOffsets[i-1], phy[i-1]);
        owned = connected = false;
    }

    void endpoints() {
#if defined(ROTHKO_LAB_ECM)
        ecm.reset();
        put(0x804, 0x1e0012);
#else
        put(0x804, 0x60002);
#endif
        put(0x804, 0);
        if (!acm.config) return;
        unsigned n = (read(0x800) & 7) == 3 ? 512 : 64;
        // Separate 512-byte FIFO segments. EP1 IN/OUT bulk, EP2 IN interrupt.
        put(0x110, n); put(0x114, 0); put(0x118, 0x90040);
        put(0x210, n); put(0x214, 0); put(0x218, 0x90020);
        put(0x120, 16); put(0x124, 16); put(0x128, 0x9090020);
#if defined(ROTHKO_LAB_ECM)
        put(0x130, 16); put(0x134, 16); put(0x138, 0x9090060);
        put(0x140, n); put(0x144, 0); put(0x148, 0x90080);
        put(0x240, n); put(0x244, 0); put(0x248, 0x90080);
#endif
    }
    void reject(unsigned ack) {
        ++stalls;
        acm.receiving = false;
        acm.sent = acm.size = 0;
        put(csr, 64 | stall | ack);
    }
    void controlIn() {
        const unsigned n = acm.packet();
        if (n) {
            bus.send(0x300, acm.data + acm.sent, n);
            acm.sent += n;
            put(csr, 64 | in | tx);
        } else {
            put(csr, 64 | in | end);
            acm.sent = acm.size = 0;
        }
    }
    void poll() {
        if (!connected) return;
        const unsigned events = read(0x241c);
        if (events) put(0x241c, events);
        if (events & 4) {
            ++resets;
            acm.reset();
#if defined(ROTHKO_LAB_ECM)
            ecm.reset();
#endif
            update(0x800, 0x7f000000, 0);
            put(csr, 64);
        }
        const unsigned ep = read(0x80) & 0x10001;
        if (ep) put(0x80, ep);
        if (ep & 0x10000) { acm.sent = acm.size = 0; acm.receiving = false; }
        unsigned status = read(csr);
        if (status & (1u<<22)) {
            put(csr, 64 | (1u<<22));
            status = read(csr);
        }
        if (status & setup) {
            if ((read(0x108) & 0xffff) != 8) { reject(setup); return; }
            uint8_t s[8];
            bus.receive(s, 8);
            if (++setups <= 24) bus.note("URQ", unsigned(s[0])<<24 | s[1]<<16 | s[3]<<8 | s[2]);
            using A = Acm::Action;
            // pid.codes shared test ID. Non-unique, in-house lab only.
            // Never distribute, manufacture or sell devices using this ID.
            const uint16_t pid = Acm::interfaces == 4 ? 0x0002 : 0x0001;
            switch (acm.setup(s, (read(0x800)&7) == 3, 0x1209, pid)) {
            case A::send: put(csr, 64 | setup | in); controlIn(); return;
            case A::receiveCoding: put(csr, 64 | setup); return;
            case A::address: update(0x800, 0x7f000000, unsigned(s[2])<<24); break;
            case A::configure: endpoints(); break;
            case A::clearHalt:
                put(0x804, 1u << ((s[4]&15) + ((s[4]&128) ? 16 : 0)));
                put(0x804, 0);
                break;
            case A::status:
#if defined(ROTHKO_LAB_ECM)
                if (s[0] == 1 && s[1] == 11 && s[4] == 3) {
                    put(0x804, 0x100010);
                    put(0x804, 0);
                    ecm.reset();
                }
#endif
                break;
            default: reject(setup); return;
            }
            put(csr, 64 | setup | end);
        } else if (acm.receiving && (status & rx)) {
            if ((read(0x108)&0xffff) != 7) { reject(rx); return; }
            uint8_t line[7];
            bus.receive(line, 7);
            acm.line(line, 7);
            put(csr, 64 | rx | end);
        } else if (acm.size && (ep & 1) && !(status & (tx | (1u<<23)))) {
            controlIn();
        }
    }

    bool event(const char *name, unsigned a, unsigned b, unsigned ms) {
        if (!connected || !acm.ready() || (read(0x110) & 0x2010000)) return false;
        char line[60] = "K70U ";
        unsigned pos = 5;
        for (unsigned i = 0; name[i] && i < 8; ++i) line[pos++] = name[i];
        auto decimal = [&](unsigned value) {
            line[pos++] = ' ';
            for (unsigned i = 0; i < 10; ++i) {
                line[pos+9-i] = char('0' + (value % 10));
                value /= 10;
            }
            pos += 10;
        };
        decimal(a);
        decimal(b);
        decimal(ms);
        line[pos++] = '\r';
        line[pos++] = '\n';
        bus.send(0x310, reinterpret_cast<const uint8_t *>(line), pos);
        update(0x110, 1u<<22, 1u<<16);
        ++packets;
        return true;
    }
    bool progress(unsigned elapsed) {
        if (!connected || !acm.ready() || (read(0x110) & 0x2010000)) return false;
        char line[] = "K70U VROK OSPASS SYPASS ms=00000000\r\n";
        for (unsigned i = 0; i != 8; ++i) {
            line[sizeof(line)-4-i] = '0' + (elapsed % 10);
            elapsed /= 10;
        }
        bus.send(0x310, reinterpret_cast<const uint8_t *>(line), sizeof(line)-1);
        update(0x110, 1u<<22, 1u<<16);
        ++packets;
        return true;
    }
};
} // namespace Rothko

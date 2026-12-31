// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "CsfShutdown.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
using namespace RothkoCsf;

struct Bus {
    unsigned failWait = 0, waits = 0, writes = 0, irq = 0x100;
    unsigned shader = 0x7700bb, tiler = 1, l2 = 1;
    bool busy = false, error = false, stale = false;
    bool reject = false, notified = false;
    unsigned transition = 0;
    bool beforeL2Off() {
        assert(!shader && !tiler && l2 && !transition && !notified);
        notified = true;
        return !reject;
    }
    unsigned status() const { return busy; }
    bool fault() const { return error; }
    static void mark(unsigned, unsigned) {}
    static unsigned asReg(unsigned off) {
        assert(off == 0 || off == As0::status || off == As0::cfg);
        return off == As0::cfg;
    }
    unsigned reg(unsigned off) const {
        switch (off) {
            case 0x20: return irq;
            case 0x140: return shader;
            case 0x150: return tiler;
            case 0x160: return l2;
            case 0x34: case 0x200: case 0x210: return 0;
            case 0x220: return transition;
            default: assert(false); return 0;
        }
    }
    void write(unsigned off, unsigned value) {
        ++writes;
        switch (off) {
            case 0x1c0: assert(value == shader && l2); shader = 0; break;
            case 0x1d0: assert(value == tiler && l2); tiler = 0; break;
            case 0x1e0:
#if defined(ROTHKO_LAB_GPU_RELEASE)
                assert(notified && !reject);
#endif
                assert(!shader && !tiler && value == 1); l2 = 0; break;
            case 0x24: assert(!l2 && value == 0x100); if (!stale) irq = 0; break;
            case 0x30: assert(!irq && value == 0x101); irq = 0x100; break;
            default: assert(false);
        }
    }
    bool wait(unsigned off, unsigned mask, unsigned expected) {
        assert((reg(off) & mask) == expected);
        return ++waits != failWait;
    }
};

int main() {
    for (unsigned flags = 0; flags < 8; ++flags) {
        for (unsigned us : {159999999u, 160000000u, 164999999u, 165000000u}) {
            const auto decision = Shutdown::admission(us, flags & 1, flags & 2, flags & 4);
            assert(decision == (us < 160000000 ? Shutdown::defer :
                   flags == 7 && us < 165000000 ? Shutdown::release : Shutdown::hold));
        }
    }
    for (unsigned i = 0; i <= 16; ++i) {
        Bus b{};
        Shutdown drain{};
        As0 as{};
        as.phase = As0::completed;
        unsigned steps = 31;
        if (i <= 9) b.failWait = i;
        if (i == 10) b.stale = true;
        if (i == 11) b.error = true;
        if (i == 12) as.pinned = true;
        if (i == 13) as.phase = As0::restoreFailed;
        if (i == 14) b.busy = true;
        if (i == 15) steps = 0;
        if (i == 16) b.shader = b.tiler = 0;
        drain.run(b, steps, as);
        const bool good = i == 0 || i == 16;
        assert(drain.clean() == good && drain.observed == good);
        if (good) {
            assert(steps == 63 && b.writes == (i ? 3u : 5u));
            drain.run(b, steps, as);
            assert(b.writes == (i ? 3u : 5u));
            for (auto field : {&Shutdown::raw, &Shutdown::status, &Shutdown::config,
                               &Shutdown::asStatus, &Shutdown::mmu, &Shutdown::mcu}) {
                Shutdown bad = drain;
                bad.*field ^= 1;
                assert(!bad.clean() && !bad.acknowledge(b));
            }
            auto blocked = b;
            blocked.irq |= 1;
            assert(!drain.acknowledge(blocked) && blocked.writes == b.writes);
            blocked = b;
            blocked.l2 = 1;
            assert(!drain.acknowledge(blocked) && blocked.writes == b.writes);
            blocked = b;
            blocked.stale = true;
            assert(!drain.acknowledge(blocked));
            assert(drain.acknowledge(b) && !b.irq);
            assert(!drain.acknowledge(b));
        } else if (i >= 14) assert(!b.writes);
        else if (i < 7) assert(b.l2);
        else if (i != 9) assert(b.writes < 5);
    }
#if defined(ROTHKO_LAB_GPU_RELEASE)
    for (unsigned i = 0; i < 4; ++i) {
        Bus b{};
        Shutdown drain{};
        As0 as{};
        as.phase = As0::completed;
        unsigned steps = i == 3 ? 15 : 31;
        b.reject = i == 0;
        b.transition = i == 1;
        if (i == 2) b.l2 = 2;
        drain.run(b, steps, as);
        assert(!drain.observed && b.writes == 2 && b.notified == b.reject);
    }
#endif
    puts("17 GPU drain paths and six independent reset fields passed");
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
#define ROTHKO_LAB_GPU_ID 1
#include "BoardMeters.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

using G = Rothko::Gpueb;
struct Bus {
    uint32_t ram[1024]{}, request, reply;
    unsigned barriers = 0, kicks = 0, clears = 0;
    bool on = true;
    bool ready() const { return on; }
    void barrier() { ++barriers; }
    uint32_t load(unsigned off) const { return ram[off/4]; }
    void store(unsigned off, uint32_t word) {
        assert(off == 0xd50 || (off >= 0xd90 && off < 0xdb0));
        ram[off/4] = word;
    }
    uint32_t status(unsigned off) const {
        assert(off == 0 || off == 0x78);
        return off ? reply : request;
    }
    void signal(unsigned off, uint32_t value) {
        assert(value == 2);
        if (off == 4) {
            assert(barriers == 1 && !kicks);
            ++kicks;
        } else {
            assert(off == 0x74 && barriers == 3 && !clears);
            ++clears;
            reply &= ~value;
        }
    }
};

#if defined(ROTHKO_LAB_GPU_RELEASE)
static void presleep() {
    struct SleepBus : Bus { unsigned shared[64]{}; };
    for (unsigned i = 0; i < 17; ++i) {
        SleepBus b{};
        G g{};
        g.cookie = 42;
        g.phase = i == 1 ? G::Phase::waiting : G::Phase::completed;
        g.command = i == 2 ? 6 : 7;
        g.result = i == 3 ? 0 : 1;
        b.on = i != 4;
        b.shared[7] = i == 5 ? 2 : 1;
        b.shared[11] = i == 6 ? 1 : 2;
        b.ram[0xd60/4] = i == 7 ? 0x87 : 0x2a030186;
        b.shared[0xcc/4] = i == 8 ? 0x20 : 0x100;
        b.request = i == 9 ? 2 : 0;
        b.reply = i == 10 ? 2 : 0;
        bool sent = g.beforeL2Off(b, 100);
        assert(sent == (!i || i >= 11) && b.kicks == unsigned(sent));
        if (!sent) continue;
        const unsigned words[] = {42,17,0,0,18,~0u,0,0};
        assert(!memcmp(words, b.ram + G::tx/4, sizeof(words)));
        assert(!g.beforeL2Off(b, 101) && !g.power(b, 102, false, true));
        b.reply = 2;
        b.ram[G::rx/4 + 1] = i == 11 ? 7 : 17;
        auto phase = g.poll(b, i == 12 ? 100100 : 105, 100000);
        if (i == 11 || i == 12) {
            assert(phase == (i == 11 ? G::Phase::unexpected : G::Phase::timeout));
            assert(!g.power(b, 100110, false, true));
            continue;
        }
        assert(phase == G::Phase::completed && !g.beforeL2Off(b, 106));
        if (i != 13) b.ram[0xd60/4] = 0x2a030187;
        if (i == 14) b.shared[11] = 0;
        if (i == 15) b.shared[0xcc/4] |= 2;
        if (i == 16) b.reply = 2;
        assert(g.matchesL2(b, G::L2::prepared) == !i);
        assert(!g.matchesL2(b, G::L2::off));
        b.shared[11] = 1;
        assert(!g.matchesL2(b, G::L2::prepared));
        assert(g.matchesL2(b, G::L2::off) == (!i || i == 14));
    }
}
#endif

struct TrialBus {
    bool ranMcu = false;
    bool usedMcu() const { return ranMcu; }
    G exchange{};
    unsigned shared[64]{}, ram[1024]{}, count = 0, pending = 0;
    bool ready() const { return true; }
    void barrier() {}
    uint32_t load(unsigned off) const { return ram[off/4]; }
    void store(unsigned off, uint32_t word) { ram[off/4] = word; }
    uint32_t status(unsigned off) const { return off == 0x78 ? pending : 0; }
    void signal(unsigned off, uint32_t word) {
        assert(word == 2);
        if (off == 0x74) { pending = 0; return; }
        const bool active = shared[0xc8/4] && (count == 1 || count == 2);
        const unsigned command = active ? 7 : 6;
        const unsigned arg = count < (shared[0xc8/4] ? 2u : 1u);
        assert(off == 4 && !pending && count < 4);
        assert(load(0xd90) == 42 && load(0xd94) == command && load(0xda0) == arg);
        assert(!load(0xda8));
        pending = 2;
        ram[0xe6c/4] = command;
        ram[0xe78/4] = shared[active ? 11 : 7] = arg;
        ++count;
    }
};

static void trial(bool isolated, bool activate, bool hold = false) {
    TrialBus bus{};
    bus.ranMcu = hold;
    bus.exchange.phase = G::Phase::completed;
    bus.exchange.cookie = 42;
    bus.shared[0xc4/4] = 1;
    bus.shared[0xc8/4] = activate;
    bus.shared[0xd0/4] = 0x7700bb;
    Rothko::BoardMeters meters{};
    unsigned spm[1024]{}, rpc[1024]{}, infra[1024]{}, mali[1024]{};
    meters.spm = spm;
    meters.rpc = rpc;
    meters.infra = infra;
    meters.mali = mali;
    spm[0xf04/4] = 0xc000000c;
    rpc[0x70/4] = 0x3312;
    mali[0] = 0xc8700001;
    mali[0x100/4] = 0x7700bb;
    mali[0x110/4] = mali[0x120/4] = 1;
    mali[0x300/4] = 3;
    mali[0x14/4] = 0x2830;
    mali[0x18/4] = 0xff;
    mali[0x1c/4] = 0x04200412;
    unsigned asPage[1024]{}, smmu[1024]{};
    meters.asPage = asPage;
    meters.smmu = smmu;
    asPage[0x404/4] = 0x1234;
    asPage[0x430/4] = 6;
    smmu[0] = 0x80;
    smmu[0x44/4] = 0x100000;
    Rothko::GpuIdTrial probe{};
    probe.step(bus, meters, 1);
    assert(bus.count == 1 && bus.shared[7] == 1);
    rpc[0x70/4] = 0xc000000c;
    if (isolated) rpc[0x48/4] = 1;
    probe.step(bus, meters, 2);
    probe.step(bus, meters, 3);
    probe.step(bus, meters, 5010);
    if (hold) {
        probe.step(bus, meters, 1005012);
        assert(probe.state == Rothko::GpuIdTrial::held);
        assert(bus.count == 2 && !bus.pending && bus.shared[7] && bus.shared[11]);
        assert(probe.idleResult == ~0u && probe.offResult == ~0u);
        return;
    }
#if defined(ROTHKO_LAB_MCU)
    assert(!bus.pending);
    if (activate) {
        probe.step(bus, meters, 305010);
        assert(!bus.pending && probe.state == Rothko::GpuIdTrial::deactivate);
        probe.step(bus, meters, 505010);
        assert(bus.pending && probe.state == Rothko::GpuIdTrial::waitIdle);
        probe.step(bus, meters, 505011);
        assert(!bus.pending && probe.state == Rothko::GpuIdTrial::release && !probe.idleResult);
        probe.step(bus, meters, 805011);
        assert(!bus.pending && bus.shared[7] == 1);
    }
    probe.step(bus, meters, 1005011);
    probe.step(bus, meters, 1005012);
#else
    probe.step(bus, meters, 5011);
    probe.step(bus, meters, 5012);
#endif
    assert(probe.clocks[3] == unsigned(activate));
    assert(probe.state == Rothko::GpuIdTrial::finished && probe.onResult == 1 && !probe.offResult);
    assert(probe.id[0] == (isolated ? 0 : mali[0]));
    if (!isolated && activate) {
        assert(probe.present[0] == 0x7700bb && !probe.id[1]);
        assert(probe.present[1] && probe.present[2] && probe.present[3] == 3);
        assert(probe.features[0] == 0x2830 && probe.features[1] == 0xff);
        assert(probe.features[2] == 0x04200412 && !probe.features[3]);
        assert(probe.as0[1] == 6 && probe.as0[3] == 3);
        assert(probe.smmu[0] == 0x80 && probe.smmu[3] == 0x100000);
    } else assert(!probe.present[0] && !probe.features[0] && !probe.as0[3]);
    probe.step(bus, meters, 1005013);
    assert(!bus.pending && bus.count == (activate ? 4u : 2u) && !bus.shared[7] && !bus.shared[11]);
}

#if defined(ROTHKO_LAB_MCU)
// Reproduce the F46bc boundary in the mailbox model. A missing, late,
// mismatched or inconsistent IDLE response must never result in POWER_OFF.
static void idleFailure(unsigned test) {
    using Trial = Rothko::GpuIdTrial;
    TrialBus bus{};
    Rothko::BoardMeters meters{};
    Trial probe{};
    bus.shared[0xc8/4] = 1;
    bus.shared[7] = bus.shared[11] = 1;
    bus.count = 2;
    probe.state = Trial::deactivate;
    probe.activeResult = 1;
    probe.power.phase = G::Phase::completed;
    probe.power.cookie = 42;
    probe.step(bus, meters, 500000);
    assert(probe.state == Trial::waitIdle && bus.pending && bus.count == 3);
    if (test == 0) bus.pending = 0;
    if (test == 1) bus.ram[0xe6c/4] = 6;
    if (test == 2) bus.ram[0xe78/4] = ~0u;
    if (test == 3) bus.shared[11] = 1;
    if (test == 4) bus.ram[0xe78/4] = 1;
    if (test == 5) bus.shared[7] = 0;
    probe.step(bus, meters, 599999);
    if (test == 0) {
        assert(probe.state == Trial::waitIdle);
        probe.step(bus, meters, 600000);
        assert(probe.state == Trial::noReply);
        bus.pending = 2;
    } else {
        assert(probe.state == Trial::badReply);
    }
    for (unsigned i = 1; i <= 3; ++i)
        probe.step(bus, meters, 600000 + i*500000);
    assert(bus.count == 3 && bus.shared[7] == unsigned(test != 5) && probe.offResult == ~0u);
    if (!test) assert(bus.pending && probe.state == Trial::noReply);
}

static void inconsistentAcquisition(unsigned test) {
    using Trial = Rothko::GpuIdTrial;
    TrialBus bus{};
    Rothko::BoardMeters meters{};
    Trial probe{};
    bus.shared[0xc8/4] = 1;
    probe.power.phase = G::Phase::completed;
    probe.power.cookie = 42;
    const bool active = test >= 2 && test <= 4;
    bus.shared[7] = bus.count = unsigned(active);
    assert(probe.power.power(bus, 0, true, active));
    probe.state = active ? Trial::waitActive : Trial::waitOn;
    if (test == 0 || test == 2) bus.ram[0xe78/4] = 2;
    if (test == 1) bus.shared[11] = 1;
    if (test == 3) bus.shared[7] = 0;
    if (test == 4) bus.shared[11] = 0;
    if (test == 5) bus.ram[0xe78/4] = ~0u;
    probe.step(bus, meters, 10);
    probe.step(bus, meters, 1000000);
    assert(probe.state == Trial::badReply && !bus.pending);
    assert(bus.count == 1 + unsigned(active));
}

static void releaseFailure(unsigned test) {
    using Trial = Rothko::GpuIdTrial;
    TrialBus bus{};
    Rothko::BoardMeters meters{};
    Trial probe{};
    bus.shared[0xc8/4] = 1;
    bus.shared[7] = 1;
    bus.count = 3;
    probe.state = Trial::release;
    probe.activeResult = 1;
    probe.idleResult = 0;
    probe.power.phase = G::Phase::completed;
    probe.power.cookie = 42;
    probe.step(bus, meters, 499999);
    assert(probe.state == Trial::release && !bus.pending);
    if (test == 0) bus.shared[7] = 2;
    if (test == 1) bus.shared[11] = 1;
    probe.step(bus, meters, 500000);
    if (test < 2) {
        assert(!bus.pending && bus.count == 3);
    } else {
        assert(probe.state == Trial::waitOff && bus.pending && bus.count == 4);
        if (test == 2) bus.ram[0xe78/4] = 1;
        if (test == 3) bus.shared[11] = 1;
        probe.step(bus, meters, 500001);
    }
    assert(probe.state == Trial::badReply);
}
#endif

int main() {
    static_assert(!G::initDue(44999999, false) && G::initDue(45000000, false));
    static_assert(G::initDue(0, true) && G::initDue(18000000, true));
    // A command arrives before the original idle probe. The mailbox still
    // has to accept it, and a second poll must not send another request.
    {
        Bus early{};
        early.ram[G::gpr13 / 4] = 37;
        G exchange{};
        unsigned accepted = 0;
        for (uint64_t t = 18000000; t <= 18000002; ++t) {
            if (G::initDue(t, t >= 18000001) && exchange.begin(early, t)) ++accepted;
        }
        assert(exchange.began == 18000001 && accepted == 1 && early.kicks == 1);
        early.reply = G::mask;
        assert(exchange.poll(early, 18000100, 100000) == G::Phase::completed);
    }
#if defined(ROTHKO_LAB_GPU_RELEASE)
    presleep();
#endif
#if defined(ROTHKO_LAB_MCU)
    for (unsigned i = 0; i < 6; ++i) inconsistentAcquisition(i);
    for (unsigned i = 0; i < 6; ++i) idleFailure(i);
    for (unsigned i = 0; i < 4; ++i) releaseFailure(i);
#endif
    trial(false, false);
    trial(false, true);
    trial(true, true);
#if defined(ROTHKO_LAB_GPU_HOLD)
    trial(false, true, true);
#endif
    G g{};
    Bus b{};
    assert(!g.begin(b, 0));
    b.ram[0xd50/4] = 123;
    b.reply = 2;
    assert(!g.begin(b, 1) && b.ram[0xd50/4] == 123);
    b.reply = 4;
    assert(g.begin(b, 2) && b.kicks == 1 && !b.ram[0xd50/4]);
    const uint32_t words[] = {123,0,0,0,0x7fe70000,0,16384,0};
    assert(!memcmp(b.ram+0xd90/4, words, sizeof(words)));
    assert(!g.begin(b, 3));
    assert(g.poll(b, 4, 10) == G::Phase::waiting);
    b.reply |= 2;
    b.ram[0xe78/4] = 7;
    assert(g.poll(b, 5, 10) == G::Phase::completed && g.result == 7);
    assert(b.reply == 4 && b.clears == 1);
    G late{};
    Bus stalled{};
    stalled.ram[0xd50/4] = 456;
    assert(late.begin(stalled, 3));
    assert(late.poll(stalled, 13, 10) == G::Phase::timeout);
    stalled.reply = 2;
    assert(late.poll(stalled, 14, 10) == G::Phase::timeout && !stalled.clears);
    puts("K70U GPUEB initial request, reply slot, interrupt ownership and timeout OK");
}

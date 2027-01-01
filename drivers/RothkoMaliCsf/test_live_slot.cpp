// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "RothkoMaliCsfSlot.h"
#include <cassert>
#include <cstdio>
#include <thread>
#include <atomic>
#include <initializer_list>

using Slot = RothkoMaliXnu::LiveSlot;

int main() {
    RothkoMaliXnu::LiveStats stats{};
    stats.record(648, 1);
    stats.record(43808, 1);
    stats.record(65536, 6);
    assert(stats.entered == 3 && stats.succeeded == 2 && stats.failed == 1);
    assert(stats.maximum == 65536 && stats.last == 0x06010000 && stats.packed() == 0x10002);
    for (unsigned i = 0; i < 70000; ++i) stats.record(8192, 1);
    assert(stats.large == 70002 && stats.packed() == 0x1ffff && stats.failed == 1);
    for (unsigned i = 0; i < 70000; ++i) stats.record(8, 3);
    assert(stats.packed() == ~0u && stats.failed == 70001);
    assert(stats.succeeded + stats.failed == stats.entered);
    RothkoMaliXnu::StreamTiming timing{};
    timing.record(true, true, 120000, 11, 1234, 0, 0);
    assert(timing.slowest == 120000 && timing.recovered == 1 && !timing.phase);
    timing.record(false, true, 560000, 5, 2048, 17, 1);
    timing.record(false, false, 980, 2, 0, 0, 0);
    assert(timing.phase == 5 && timing.extract == 2048 && timing.groupAck == 17 && timing.streamAck == 1);
    assert(timing.slowest == 560000 && timing.failureUs == 560000);
    assert(timing.extended == 2 && timing.recovered == 1);
    RothkoMaliXnu::StreamBoundary edge{};
    edge.record(8128, 8192, true, 0, 0);
    assert(!edge.tested);
    edge.record(8168, 16384, true, 0, 0);
    edge.record(16328, 32768, false, 0x42, 0);
    edge.record(6784, 8192, false, 0, 1);
    assert(edge.tested == 2 && edge.passed == 1);
    assert(edge.lastBytes == 16328 && edge.lastSpan == 32768);
    assert(edge.failureBytes == 16328 && edge.failureSpan == 32768 && edge.fatal == 0x42 && !edge.fault);
    using Ep = RothkoMaliXnu::Endpoints;
    constexpr auto compute = Ep::select(0x7700bb, false);
    static_assert(compute.request == 12 && !compute.fragment && !compute.other);
    constexpr auto full = Ep::select(0x7700bb, true);
    static_assert(full.compute == 0x7700bb && full.fragment == full.compute &&
                  full.other == 1 && full.request == 0x10c0c);
    constexpr auto pair = Ep::select(0x400001, true);
    static_assert(pair.fragment == 0x400001 && pair.other == 1 && pair.request == 0x10202);
    Slot m;
    assert(m.reserve() && !m.reserve() && m.publish() && m.take());
    assert(!m.take() && !m.reserve() && !m.consumeClose());
    m.complete(false,false);
    assert(m.reserve() && m.publish() && m.take());
    m.complete(true,false);
    assert(!m.reserve() && m.consumeClose() && !m.consumeClose());

    for (auto stage : {Slot::empty,Slot::posting,Slot::ready,Slot::held,Slot::acknowledged}) {
        Slot s;
        if (stage!=Slot::empty) assert(s.reserve());
        if (stage!=Slot::empty && stage!=Slot::posting) assert(s.publish());
        if (stage==Slot::held || stage==Slot::acknowledged) {
            assert(s.take());
            s.complete(true,stage==Slot::held);
        }
        assert(s.drain()==stage);
        assert(!s.publish() && !s.take() && !s.reserve() && !s.consumeClose());
        s.finish(stage==Slot::held);
        assert(!s.reserve() && !s.consumeClose());
        assert(s.load()==(stage==Slot::held ? Slot::held : Slot::stopped));
    }
    for (int i=0;i<256;++i) {
        Slot s;
        std::atomic<bool> start{false};
        int data = 0;
        bool sent = false;
        std::thread writer([&] {
            assert(s.reserve());
            start.store(true);
            data = i+1;
            sent = s.publish();
        });
        while (!start.load()) std::this_thread::yield();
        auto old = s.drain();
        if (old==Slot::ready) assert(data==i+1);
        else assert(old==Slot::posting);
        s.finish(false);
        writer.join();
        assert(sent==(old==Slot::ready) && !s.reserve());
    }
    assert(Slot::canIdle(0,false) && Slot::canIdle(63,true));
    assert(!Slot::canIdle(1,false) && !Slot::canIdle(31,true) && !Slot::canIdle(63,false));
    puts("Close ownership, worker exit, reset acknowledgement and 256 publication races passed");
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "RothkoMaliCsfSync.h"
#include <cassert>
#include <cstdio>

using namespace RothkoMaliXnu;
struct Map {
    uintptr_t base = 0x10000000;
    uint64_t length = 0;
    unsigned calls = 0, releases = 0, cleans = 0;
    uintptr_t getVirtualAddress() const { return base; }
    uint64_t getLength() const { return length; }
    void release() { assert(releases < calls); ++releases; }
};

int main() {
    SyncBudget budget{};
    SyncStats stats{};
    constexpr uint64_t plane = 3263 * 4096;
    SyncMapping<Map> dst{}, fg{}, extra{};
    Map a{}, b{}, c{};
    auto sync = [&](SyncMapping<Map>& slot, Map& m, uint64_t off, uint64_t size, bool imported=true) {
        return slot.sync(budget, stats, imported, plane, off, size,
            [&](uint64_t start, uint64_t len) {
                assert(start == off && size == len && m.calls == m.releases);
                ++m.calls;
                m.length = len;
                return &m;
            }, [&](uintptr_t va, uint64_t len) {
                assert(va == m.base + (slot.full ? off : 0) && len == size);
                ++m.cleans;
            });
    };
    assert(sync(dst,a,0,plane) && sync(fg,b,0,plane));
    for (unsigned i=0; i<3; ++i) assert(sync(dst,a,0,plane));
    assert(stats.kept==2 && stats.hits==3 && !stats.dropped);
    assert(budget.used==2*plane && a.calls==1 && a.cleans==4 && b.cleans==1);
    assert(sync(extra,c,0,plane) && !extra.full && c.releases==1);
    assert(sync(dst,a,23,plane-23) && a.cleans==5);
    assert(!sync(dst,a,plane,1) && !sync(dst,a,UINT64_MAX,2) && !sync(dst,a,0,0));
    dst.drop(budget,stats);
    dst.drop(budget,stats);
    assert(stats.dropped==1 && a.releases==1 && budget.used==plane);
    assert(sync(extra,c,0,plane,false) && !extra.full);
    assert(sync(extra,c,4096,plane-4096) && !extra.full);
    c.base=0;
    assert(!sync(extra,c,0,plane) && !extra.full && c.releases==4);
    c.base=0x20000000;
    assert(sync(extra,c,0,plane) && extra.full);
    fg.drop(budget,stats);
    extra.drop(budget,stats);
    assert(!budget.used && stats.kept==stats.dropped && stats.kept==3);
    assert(a.calls==a.releases && b.calls==b.releases && c.calls==c.releases);
    puts("Full-screen BO sync, partial offsets, map pressure, invalid ranges and release passed");
}
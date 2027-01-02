// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <vector>
#include "LabSwipe.h"
#include "FocalTechStream.h"

using namespace RothkoSwipe;
int main()
{
    ConversionLog journal{};
    journal.frame(0, 0, 20);
    journal.commit(9, 1, 3, 1);
    journal.commit(1, 1220 * 2712 + 1, 3, 100);
    journal.commit(1, 1220 * 2712, 4, 100);
    journal.frame(1, 9792, UINT64_MAX);
    assert(!journal.read(0) && !journal.read(ConversionLog::count));
    journal.frame(1, 9792, 100);
    journal.frame(14, 9792, 180);
    journal.commit(8, 1220 * 2712, 3, 220);
    journal.frame(20, 8, 230);
    assert(journal.read(0) == ((uint64_t(0x01000000 | 9792) << 32) | 100));
    assert(journal.read(1) >> 32 == (0x0e000000 | 9792));
    assert(journal.read(2) >> 32 == (0x87c00000 | (1220 * 2712)));
    for (unsigned n = 4; n < 128; ++n) journal.frame(11, 0, n + 300);
    assert(uint32_t(journal.read(9)) == 309 && !journal.read(10));
    assert(journal.total(0) == 126 && journal.total(1) == 1 &&
           journal.total(2) == 1 && journal.total(3) == 124);
    ConversionLog live{};
    for (unsigned i = 1; i <= 40; ++i) {
        live.frame(1, 9792, 3*i);
        live.commit(i, 123, 3, 3*i+1);
        live.frame(i == 39 ? 21 : i == 40 ? 22 : 20, i, 3*i+2);
    }
    assert(uint32_t(live.read(23)) == 26 && !live.read(24));
    assert(live.total(0) == 40 && live.total(1) == 38 && live.total(2) == 0 &&
           live.total(3) == 2 && live.total(4) == 0);

    MapLabels labels;
    assert(labels.update(3) == 1 && labels.update(3) == 2);
    assert(labels.update(1) == 1 && labels.update(0) == 1);
    assert(labels.update(3) == 3 && labels.update(2) == 2);
    assert(labels.update(3) == 4 && labels.update(2) == 3);
    labels.next = 4095;
    assert(labels.update(3) == 4095 && !labels.update(3));
    assert(!Scan::due(0) && Scan::due(1) && Scan::due(6) && Scan::due(8) && !Scan::due(9));
    assert(!Scan::due(31) && Scan::due(32) && Scan::due(33) && !Scan::due(34) && !Scan::due(4096));
    for (unsigned i = 1; i < 4096; ++i) {
        if (!Scan::due(i)) continue;
        for (unsigned value = 0; value < 128; ++value) {
            const unsigned word = Scan::wire(i, value);
            assert((word >> 19) == 1 && (word & 4095) == i && ((word >> 12) & 127) == value);
        }
    }
    std::vector<uint32_t> rgb(width * height * 4);
    std::vector<uint16_t> thumb(width * height);
    Scan probe;
    auto read = [&](unsigned x, unsigned y) { return rgb.at(y * width * 2 + x); };
    for (unsigned i = 0; i < Scan::count; ++i) {
        unsigned pos = Scan::position(i);
        assert(pos < thumb.size() && !thumb[pos]);
        unsigned x = pos % width, y = pos / width;
        unsigned p = i < 126 ? 0xffffff : 0x61e575;
        rgb[4 * y * width + 2 * x] = p;
        thumb[pos] = Scan::rgb565(p);
    }
    unsigned split;
    assert(sizeof(probe) <= 600);
    for (bool half : {false, true}) {
        const uint64_t pitch = 2 * width * (half ? 8 : 4) + 64, bytes = pitch * height * 2;
        assert(Scan::safe(4, bytes, pitch, half));
        assert(!Scan::safe(0, bytes, pitch, half));
        assert(!Scan::safe(4, bytes - 1, pitch, half));
        assert(!Scan::safe(4, bytes, pitch - 65, half));
        assert(!Scan::safe(UINTPTR_MAX - bytes + 1, bytes, pitch, half));
    }
    probe.before(read);
    probe.capture(read, rgb.data(), 7, true, true);
    const unsigned expected = (7u << 19) | Scan::rgha | Scan::green | 0x3fff;
    assert(probe.compare(thumb.data(), split) == expected && !split);
    assert(probe.compare(nullptr, split) == (expected | Scan::unavailable) && split == Scan::noPreview);
    thumb[Scan::position(141)] = 0;
    assert(probe.compare(thumb.data(), split) == (expected | Scan::previewDiff) && split == Scan::previewHistory);
    thumb[Scan::position(141)] = Scan::rgb565(0x61e575);
    auto black = [](unsigned, unsigned) { return 0u; };
    probe.before(black);
    probe.capture(read, rgb.data(), 7, true, true);
    assert(probe.compare(thumb.data(), split) == expected && split == Scan::earlyOnly);
    probe.before(read);
    probe.capture(black, rgb.data(), 0, false, true);
    assert(probe.compare(thumb.data(), split) == (Scan::historyDiff | Scan::previewDiff));
    assert(split == Scan::lateOnly);
    probe.before(black);
    probe.capture(black, rgb.data(), 0, false, true);
    assert(probe.differences == Scan::historyOnly);
    probe.before(black);
    probe.capture([](unsigned, unsigned) { return 1u; }, rgb.data(), 0, false, true);
    assert(probe.differences == Scan::allDifferent);
    probe.capture([](unsigned, unsigned) { return 0u; }, rgb.data(), 0, false, false);
    assert(probe.differences == Scan::noEarly);
    assert(probe.flags == Scan::historyDiff);
    probe.capture([](unsigned, unsigned) { return 0xffffffu; }, rgb.data(), 0, false, false);
    assert(probe.flags == (Scan::historyDiff | 0x3fff));
    unsigned spring[] = {117, 30}, backboard[] = {117, 65};
    assert(current(117, spring, backboard) && !current(122, spring, backboard));
    assert(!stage(112) && stage(137) == 2 && stage(152) == 3 && !stage(200));
    for (unsigned lit : {87u, 92u, 97u, 117u, 122u, 127u, 132u}) {
        Schedule s;
        unsigned offered = 0, rejected = 0;
        for (unsigned t : {87u, 92u, 97u, 117u, 122u, 127u}) {
            if (!s.offer(t)) continue;
            assert(s.offer(t) == 1);
            offered += t >= lit;
            rejected += s.finish(t, t >= lit);
        }
        assert(offered == (lit <= 127) && rejected == (lit > 127));
        assert(s.offer(132) == (lit <= 127 ? 4u : 0u));
        assert(!s.matches(4, 0, 0) && !s.matches(4, 1, 2) && !s.matches(4, 2, 2));
        assert(s.matches(4, 1, 1) == (lit <= 127));
        assert(!s.finish(132, 0) && !s.offer(132));
        assert(s.offer(137) == 2 && s.offer(152) == 3);
    }
    for (unsigned pid : {0u, 1u, 30u}) {
        backboard[1] = pid;
        assert(!current(117, spring, backboard));
    }
    backboard[1] = 65;
    backboard[0] = 107;
    assert(!current(117, spring, backboard));
    std::vector<uint16_t> pixels(width * height);
    {
        StartupLock lock{};
        for (unsigned x = 208; x < 402; ++x) pixels[1345 * width + x] = 0xffff;
        lock.observe(pixels.data(), 1);
        assert(!lock.allow(1, 1, 1));
        auto clock = [&](uint16_t v) {
            for (unsigned y = 116; y < 208; y += 4)
                for (unsigned x = 146; x < 464; x += 4) pixels[y * width + x] = v;
        };
        clock(0xffff);
        lock.observe(pixels.data(), 2);
        lock.observe(pixels.data(), 3);
        clock(0x8410);
        lock.observe(pixels.data(), 4);
        assert(!lock.allow(1, 4, 4));
        // The F46ft clock fades before the first scheduled upward flick.
        // A flat fill (above), a moved clock, a colored fill and a missing bar
        // must never be mistaken for the dim copy of a confirmed clock.
        StartupLock dim{};
        clock(0);
        auto shape = [&](unsigned n, unsigned offset, uint16_t value) {
            for (unsigned i = offset; i < offset + n; ++i)
                pixels[(116 + 4 * (i / 80)) * width + 146 + 4 * (i % 80)] = value;
        };
        shape(647, 0, 0xffff);
        dim.observe(pixels.data(), 1);
        dim.observe(pixels.data(), 2);
        auto moved = dim, color = dim, noEdge = dim, gap = dim, sparse = dim;
        clock(0);
        shape(641, 0, 0x73ae);
        dim.observe(pixels.data(), 3);
        assert(dim.allow(1, 3, 3) && dim.allow(4, 3, 3));
        assert(!dim.allow(2, 3, 3) && !dim.allow(3, 3, 3) && !dim.allow(1, 3, 4));
        gap.observe(pixels.data(), 4);
        assert(!gap.allow(1, 4, 4));
        pixels[1345 * width + 240] = 0;
        noEdge.observe(pixels.data(), 3);
        assert(!noEdge.allow(1, 3, 3));
        pixels[1345 * width + 240] = 0xffff;
        shape(641, 0, 0x03e0);
        color.observe(pixels.data(), 3);
        assert(!color.allow(1, 3, 3));
        clock(0);
        shape(400, 0, 0x73ae);
        sparse.observe(pixels.data(), 3);
        assert(!sparse.allow(1, 3, 3));
        clock(0);
        shape(641, 700, 0x73ae);
        moved.observe(pixels.data(), 3);
        assert(!moved.allow(1, 3, 3));
        auto stale = lock, extra = lock, noBar = lock;
        clock(0);
        lock.observe(pixels.data(), 5);
        assert(lock.allow(1, 5, 5) && lock.allow(4, 5, 5));
        assert(!lock.allow(2, 5, 5) && !lock.allow(1, 4, 4) && !lock.allow(1, 5, 6));
        stale.observe(pixels.data(), 6);
        assert(!stale.allow(1, 6, 6));
        pixels[1000 * width + 100] = 1;
        extra.observe(pixels.data(), 5);
        assert(!extra.allow(1, 5, 5));
        pixels[1000 * width + 100] = 0;
        pixels[1345 * width + 240] = 0;
        noBar.observe(pixels.data(), 5);
        assert(!noBar.allow(1, 5, 5));
        pixels.assign(width * height, 0);
    }
    assert(!scene(nullptr, 1) && !scene(pixels.data(), 1));
    for (unsigned y = 116; y < 208; y++)
        for (unsigned x = 146; x < 464; x++) pixels[y * width + x] = 0xffff;
    assert(!scene(pixels.data(), 1));
    for (unsigned x = 208; x < 402; x++) pixels[1345 * width + x] = 0xffff;
    assert(scene(pixels.data(), 1) && !scene(pixels.data(), 2));
    for (unsigned y = 1256; y < 1308; y++)
        for (unsigned x = 0; x < width; x++) pixels[y * width + x] = 0x07e0;
    assert(!scene(pixels.data(), 1) && !scene(pixels.data(), 2));
    for (unsigned x = 208; x < 402; x++) pixels[1345 * width + x] = 0;
    assert(scene(pixels.data(), 2) && scene(pixels.data(), 3) && !scene(pixels.data(), 4));

    for (unsigned fault = 0; fault < 5; ++fault) {
        Player p;
        unsigned events = 0, last = 0, lifts = 0;
        auto send = [&](unsigned, unsigned, unsigned event) {
            ++events;
            lifts += event == 1;
            return true;
        };
        auto log = [&](unsigned step, unsigned result) { assert(step == 1); last = result; };
        p.tick(1, false, send, log, Player::Uncertain);
        assert(!events);
        p.tick(1, false, send, log);
        p.tick(1, false, send, log, Player::Uncertain);
        p.tick(1, false, send, log, Player::Idle);
        assert(events == 1 && p.sample == 1 && p.gap == 2);
        p.tick(fault == 4 ? 0 : 1, fault == 1, send, log,
               fault == 2 ? Player::Uncertain : fault == 3 ? Player::Idle : Player::Valid);
        assert(events == 2);
        if (fault) {
            assert(p.stopped && lifts == 1 && last == (fault == 1 ? 4u : fault == 4 ? 7u : 8u));
        } else {
            assert(!p.gap && p.sample == 2);
            for (unsigned i = 0; i < 40; ++i) p.tick(1, false, send, log);
            assert(!p.stopped && lifts == 1 && events == Player::moves + 2 && last == 2);
        }
    }
    for (unsigned cancel = 0; cancel <= 3; ++cancel) {
        Player replay;
        unsigned downs = 0, ups = 0, last = 0;
        auto send = [&](unsigned x, unsigned y, unsigned event) {
            if (event == 0) ++downs;
            if (event == 1) ++ups;
            if (replay.next == 4 && event != 1) {
                assert(x == 754 && y >= 1755 && y <= 2675);
                if (event == 2) assert(y < last);
                last = y;
            }
            return true;
        };
        auto log = [](unsigned, unsigned) {};
        for (unsigned i = 0; i < 50; ++i) replay.tick(1, false, send, log);
        for (unsigned i = 0; i < 70; ++i)
            replay.tick(cancel == 3 && i == 5 ? 0 : 4,
                        (cancel == 1 && !i) || (cancel == 2 && i == 5), send, log);
        assert(downs == (cancel == 1 ? 1u : 2u) && ups == downs);
        if (cancel) { assert(replay.stopped); continue; }
        assert(replay.next == 2 && last == 1755);
        for (unsigned request : {2u, 3u, 4u})
            for (unsigned i = 0; i < 50; ++i) replay.tick(request, false, send, log);
        assert(downs == 4 && ups == 4);
    }
    for (unsigned fail = 0; fail <= 6; fail++) {
        Player player{};
        RothkoFT::Finger hid{};
        unsigned starts = 0, lifts = 0, moves = 0, last = 0;
        unsigned oldX = 0, oldY = 0;
        bool once = false;
        auto send = [&](unsigned x, unsigned y, unsigned event) {
            if (!once && ((fail == 3 && event == 0) || (fail == 4 && event == 2) ||
                          (fail == 5 && event == 1))) {
                once = true;
                return false;
            }
            if (event == 1) {
                assert(hid.active == 0);
                if (fail == 6) return false;
                hid.active = -1;
                ++lifts;
                return true;
            }
            assert(x < 1220 && y < 2712);
            if (event == 0) {
                assert(hid.active < 0);
                ++starts;
            } else {
                assert(event == 2 && hid.active == 0);
                if (starts == 1) assert(x == oldX && y < oldY);
                if (starts == 2) assert(x < oldX && y == oldY);
                if (starts == 3) assert(x > oldX && y == oldY);
                ++moves;
            }
            RothkoTouch::Frame f{};
            f.count = 1;
            using Matrix = RothkoTouch::Matrix;
            f.points[0] = {Matrix::edge(x * 16, 1220, Matrix::nx),
                           Matrix::edge(y * 16, 2712, Matrix::ny), 0, uint8_t(event)};
            assert(hid.update(f) && hid.report[0] == 3 && hid.report[1] == 3);
            const unsigned reportY = hid.report[5] | (unsigned(hid.report[6]) << 8);
            if (starts == 1) {
                if (moves <= 2) assert(reportY == 32767);
                if (moves == 5) assert(reportY < 32767);
                if (moves == Player::moves) assert(y == 872);
            } else assert(reportY == 2040 * 16 * 32767u / (2712 * 16 - 1));
            oldX = x;
            oldY = y;
            return true;
        };
        auto log = [&](unsigned step, unsigned code) {
            assert(step == player.next);
            last = code;
        };
        player.tick(2, false, send, log);
        assert(!starts);
        for (unsigned second = 102; second <= 177; second += 5) {
            for (unsigned frame = 0; frame < 100; ++frame) {
                bool cut = second == 117 && frame == 12;
                player.tick((cut && fail == 2) || second == 132 ? 0 : stage(second), cut && fail == 1, send, log);
            }
        }
        if (fail == 0) {
            assert(starts == 3 && lifts == 3 && moves == 3 * Player::moves && last == 2);
        } else {
            assert(player.stopped && starts <= 1);
            assert(last == (fail == 1 ? 4u : fail == 2 ? 7u : fail == 6 ? 6u : 5u));
        }
        if (fail != 6) assert(starts == lifts && hid.active < 0);
    }
}

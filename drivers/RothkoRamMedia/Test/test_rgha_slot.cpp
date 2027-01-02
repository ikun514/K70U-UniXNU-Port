// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../RothkoPanel.h"
#include <cassert>
#include <cstring>
#include <thread>
#include <atomic>

using RothkoPanel::RghaSlot;

int main() {
    RghaSlot slot;
    unsigned pitch = 0, allocated = 0, stage = 0;
    uint8_t buf[2], input[2] = {3, 5};
    auto alloc = [&] { ++allocated; return buf; };
    auto copy = [&](uint8_t *dst, const void *src) {
        assert(!slot.take(pitch));
        std::memcpy(dst, src, sizeof buf);
    };
    auto report = [&](unsigned step, unsigned stride) {
        assert(!slot.take(pitch));
        assert(stride == (step == 1 ? 9792 : 9984));
        stage = step;
    };
    assert(!slot.take(pitch));
    assert(!slot.offer(nullptr, 9792, alloc, copy, report));
    assert(!slot.offer(input, 9792, []() -> uint8_t * { return nullptr; }, copy, report));
    assert(!slot.take(pitch) && !stage && !allocated);
    assert(slot.offer(input, 9792, alloc, copy, report));
    assert(allocated == 1 && stage == 1);
    input[0] = 9;
    assert(slot.offer(input, 9984, alloc, copy, report));
    input[0] = 11;
    assert(allocated == 1 && stage == 14);
    auto *out = slot.take(pitch);
    assert(out == buf && pitch == 9984 && out[0] == 9 && out[1] == 5);
    assert(!slot.offer(input, 9792, alloc, copy, report));
    assert(!slot.take(pitch) && out[0] == 9);
    slot.release();
    assert(slot.offer(input, 9792, alloc, copy, report) && stage == 1 && allocated == 2);
    assert(slot.take(pitch) == buf && buf[0] == 11 && pitch == 9792);
    slot.release();

    // Producer and consumer race on one persistent backing allocation. The
    // sequence number and its complement must always come from the same copy.
    uint32_t storage[64] = {};
    std::atomic<bool> done{false};
    auto produce = [&] {
        for (uint32_t n = 1; n <= 10000; ++n) {
            uint32_t row[64];
            for (unsigned i = 0; i < 64; ++i) row[i] = i % 2 ? ~n : n;
            while (!slot.offer(row, n, [&] { return reinterpret_cast<uint8_t *>(storage); },
                               [](void *d, const void *s) { std::memcpy(d, s, sizeof storage); },
                               [](unsigned, unsigned) {})) std::this_thread::yield();
        }
        done.store(true);
    };
    std::thread worker(produce);
    unsigned last = 0;
    while (!done.load() || last < 10000) {
        if (auto *p = slot.take(pitch)) {
            assert(p == reinterpret_cast<uint8_t *>(storage) && pitch > last);
            for (unsigned i = 0; i < 64; ++i) assert(storage[i] == (i % 2 ? ~pitch : pitch));
            last = pitch;
            slot.release();
        } else std::this_thread::yield();
    }
    worker.join();
    assert(!slot.take(pitch));
}

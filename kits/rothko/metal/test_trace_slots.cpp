// SPDX-License-Identifier: MIT
#include "RothkoTraceSlots.hpp"
#include <cassert>
#include <thread>

int main() {
    RothkoTrace::Labels<2> t;
    assert(!t.label(0));
    assert(t.label(1) == 1 && t.label(3) == 2);
    assert(t.label(1) == 1 && !t.label(5) && t.label(3) == 2);
    constexpr uint64_t a = 0x100001000ULL, b = 0x200001000ULL;
    const unsigned first = RothkoTrace::base(a);
    assert(first && first != RothkoTrace::base(b));
    assert(RothkoTrace::surface(b) == 1 && RothkoTrace::surface(a) == 2);
    RothkoTrace::Labels<16> shared;
    std::thread workers[8];
    for (auto &worker : workers)
        worker = std::thread([&] {
            for (unsigned i = 0; i < 1000; ++i) {
                const auto id = shared.label(a);
                assert(id == 0 || id == 1);
            }
        });
    for (auto &worker : workers) worker.join();
    assert(shared.label(a) == 1 && shared.label(b) == 2);
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
// Compile against NativeMaliMetal with the 24B156 patches through 0006.
#include "nm_mali_indirect.hpp"
#include <cassert>

using nm::mali::rt::read_indirect;

struct Buffer {
    uint8_t data[28]{};
    bool mapped = true, succeed = true;
    unsigned calls = 0;
    uint64_t length() const { return sizeof(data); }
    const uint8_t *contents() const { return mapped ? data : nullptr; }
    bool sync_gpu_to_cpu(uint64_t offset, uint64_t count) {
        ++calls;
        assert(offset + count == sizeof(data));
        if (!succeed) return false;
        for (uint32_t i = 0; i < count / 4; ++i) {
            const auto value = 100u + i;
            std::memcpy(data + offset + 4*i, &value, 4);
        }
        return true;
    }
};

template<size_t N>
static void exercise(uint64_t bytes) {
    Buffer b;
    uint32_t args[N]{};
    const auto offset = b.length() - bytes;
    assert(!read_indirect<true>(b, offset + 1, args, bytes));
    assert(!read_indirect<true>(b, UINT64_MAX, args, bytes));
    assert(!read_indirect<true>(b, 0, args, 0));
    assert(!read_indirect<true>(b, 0, args, sizeof(args) + 4));
    b.mapped = false;
    assert(!read_indirect<true>(b, offset, args, bytes));
    assert(!b.calls);
    b.mapped = true;
    b.succeed = false;
    std::memset(b.data, 0xff, sizeof(b.data));
    assert(!read_indirect<true>(b, offset, args, bytes));
    for (auto x : args) assert(x == 0);
    assert(read_indirect<false>(b, offset, args, bytes));
    assert(args[0] == UINT32_MAX);
    b.succeed = true;
    assert(read_indirect<true>(b, offset, args, bytes));
    assert(b.calls == 3);
    for (size_t i = 0; i < N; ++i)
        assert(args[i] == (i < bytes / 4 ? 100u+i : 0u));
}

int main() {
    exercise<2>(8);
    exercise<3>(12);
    exercise<5>(16);
    exercise<5>(20);
}

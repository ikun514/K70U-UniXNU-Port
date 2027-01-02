// SPDX-License-Identifier: MIT
#pragma once
#include <atomic>
#include <cstdint>

namespace RothkoTrace {
// Lab-only process-local labels. Equal base labels mean equal GPU base VAs,
// not necessarily equal subresources or lifetimes. Keep the two namespaces
// separate, never emit keys and never recycle slots while a trace is active.
template<unsigned Capacity>
class Labels {
    static_assert(Capacity != 0 && (Capacity & (Capacity - 1)) == 0);
    std::atomic<uint64_t> keys_[Capacity]{};
    std::atomic<unsigned> next_{1};
    std::atomic<unsigned> ids_[Capacity]{};
public:
    unsigned label(uint64_t key) {
        if (!key) return 0;
        const unsigned start = unsigned(key ^ (key >> 12) ^ (key >> 32));
        for (unsigned i = 0; i < Capacity; ++i) {
            const unsigned pos = (start + i) & (Capacity - 1);
            uint64_t found = keys_[pos].load(std::memory_order_relaxed);
            if (!found && keys_[pos].compare_exchange_strong(found, key, std::memory_order_relaxed)) {
                const unsigned id = next_.fetch_add(1, std::memory_order_relaxed);
                ids_[pos].store(id, std::memory_order_release);
                return id;
            }
            // A racing insertion may still be unpublished. Zero always means
            // unknown; never delay a render thread or mint a duplicate ID.
            if (found == key) return ids_[pos].load(std::memory_order_acquire);
        }
        return 0;
    }
};

inline unsigned surface(uint64_t id) {
    static Labels<128> ids;
    return ids.label(id);
}

inline unsigned base(uint64_t va) {
    static Labels<2048> ids;
    return ids.label(va);
}
} // namespace RothkoTrace

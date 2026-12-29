// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// Caller serializes with the UFS engine lock and supplies only in-range
// SystemOS reads. These bytes are untrusted. VerifiedPair still authenticates
// each requested block and its policy page before copying anything out.
namespace Rothko {
template<unsigned Sets>
struct SmallReadCache {
    static_assert(Sets && !(Sets & (Sets-1)), "power of two");
    static constexpr unsigned page = 4096, ways = 4;
    static constexpr unsigned bytes = ways * Sets * page;
    uint8_t *memory;
    uint64_t tags[Sets][ways];
    uint8_t victim[Sets];
    unsigned requests, hits, blocks;

    void start(uint8_t *buffer) {
        memory = buffer;
        __builtin_memset(tags, 0, sizeof(tags));
        __builtin_memset(victim, 0, sizeof(victim));
        requests = hits = blocks = 0;
    }
    unsigned find(unsigned set, uint64_t key) const {
        for (unsigned w = 0; w != ways; ++w)
            if (tags[set][w] == key + 1) return w;
        return ways;
    }
    uint8_t *address(unsigned set, unsigned w) {
        return memory + (set * ways + w) * page;
    }
    bool lookup(uint64_t first, unsigned count, uint8_t *out) {
        if (!memory || !count || count > 4 || !out || first > UINT32_MAX) return false;
        ++requests;
        blocks += count;
        uint8_t *src[4];
        for (unsigned j = 0; j != count; ++j) {
            const unsigned set = (first+j) & (Sets-1);
            const unsigned w = find(set, first+j);
            if (w == ways) return false;
            src[j] = address(set, w);
        }
        for (unsigned j = 0; j != count; ++j) __builtin_memcpy(out + j*page, src[j], page);
        ++hits;
        return true;
    }
    void fill(uint64_t first, unsigned count, const uint8_t *src) {
        if (!memory || !count || count > 4 || !src || first > UINT32_MAX) return;
        for (unsigned j = 0; j != count; ++j) {
            const unsigned set = (first+j) & (Sets-1);
            unsigned w = find(set, first+j);
            if (w == ways) w = victim[set]++ % ways;
            __builtin_memcpy(address(set, w), src + j*page, page);
            tags[set][w] = first+j+1;
        }
    }
};
} // namespace Rothko

// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace Rothko {
// Fixed numeric record stream, independent of ramoops. Never expose the
// general trace, user memory, MMIO or an address selected by the host.
struct GpuCapture {
    static constexpr unsigned capacity = 384;
    uint32_t data[2 + capacity*8 + 1]{};
    // 0 open, 1 sealing, 2 incomplete, otherwise immutable byte count.
    unsigned state = 0;
    // Published separately after a failed append wins the open -> incomplete
    // transition. The worker reads only this tag and reason, never partial data.
    unsigned loss = 0;
    unsigned firstLoss() const { return __atomic_load_n(&loss,__ATOMIC_ACQUIRE); }

    static unsigned code(const char *kind) {
        if (*kind != 'G' && *kind != 'M') return 0;
        const char *const names[] = {"GREF", "GQUEUE", "GRESULT", "GPIXEL", "GPRE",
            "GRESET", "GASEND", "GQUIET", "MSWAP", "MQUEUE", "GTILE", "MCOMMIT", "GSCAN",
            "GFIRST", "GFENCE", "GAPPEND", "GSOURCE", "GBLEND", "GWAIT", "GSTEP", "GSTREAM", "GOVER", "GWORK", "GCORES"};
        for (unsigned i = 0; i < sizeof(names)/sizeof(*names); ++i)
            if (!__builtin_strcmp(kind, names[i])) return i+1;
        return 0;
    }
    void reject(unsigned tag=0, unsigned reason=0) {
        unsigned open = 0;
        if (__atomic_compare_exchange_n(&state, &open, 2u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            __atomic_store_n(&loss,(tag<<8)|reason,__ATOMIC_RELEASE);
    }
    bool incomplete() const { return __atomic_load_n(&state, __ATOMIC_ACQUIRE) == 2; }

    // Single writer under the pmsg append lock. A complete terminal record
    // closes the array before releasing that lock. CRC runs outside it.
    bool append(unsigned tag, unsigned ticket, uint64_t a, uint64_t b, uint64_t c) {
        if (!tag || __atomic_load_n(&state, __ATOMIC_ACQUIRE)) return false;
        if (data[1] >= capacity) {
            reject(tag,6); // USB record capacity
            return false;
        }
        const uint32_t row[] = {tag, ticket, uint32_t(a), uint32_t(a>>32),
            uint32_t(b), uint32_t(b>>32), uint32_t(c), uint32_t(c>>32)};
        __builtin_memcpy(data + 2 + 8*data[1], row, sizeof(row));
        ++data[1];
        if (tag != 1 || a != 34 || b || c) return false;
        unsigned open = 0;
        return __atomic_compare_exchange_n(&state, &open, 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    }
    template<class Crc>
    void seal(Crc crc) {
        // Only the caller whose append returned true may finalize.
        const unsigned end = 2 + 8*data[1];
        data[0] = 0x31555047;
        data[end] = crc(data, end*4);
        __atomic_store_n(&state, (end+1)*4, __ATOMIC_RELEASE);
    }
    unsigned copy(uint8_t *out) const {
        const unsigned n = __atomic_load_n(&state, __ATOMIC_ACQUIRE);
        if (!out || n <= 2) return 0;
        __builtin_memcpy(out, data, n);
        return n;
    }
};
}

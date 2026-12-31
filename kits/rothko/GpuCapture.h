// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace Rothko {
// Fixed numeric record stream, independent of ramoops. Never expose the
// general trace, user memory, MMIO or an address selected by the host.
struct GpuCapture {
    static constexpr unsigned capacity = 384;
    uint32_t data[2 + capacity*8 + 1]{};
    unsigned size = 0, busy = 0, failed = 0;

    static unsigned code(const char *kind) {
        if (*kind != 'G' && *kind != 'M') return 0;
        const char *const names[] = {"GREF", "GQUEUE", "GRESULT", "GPIXEL", "GPRE",
            "GRESET", "GASEND", "GQUIET", "MSWAP", "MQUEUE", "GTILE", "MCOMMIT", "GSCAN",
            "GFIRST", "GFENCE", "GAPPEND", "GSOURCE", "GBLEND", "GWAIT", "GSTEP", "GSTREAM", "GOVER", "GWORK"};
        for (unsigned i = 0; i < sizeof(names)/sizeof(*names); ++i)
            if (!__builtin_strcmp(kind, names[i])) return i+1;
        return 0;
    }
    template<class Crc>
    void record(const char *kind, unsigned ticket, uint64_t a, uint64_t b, uint64_t c, Crc crc) {
        if (__atomic_load_n(&size, __ATOMIC_ACQUIRE)) return;
        const unsigned tag = code(kind);
        if (!tag) return;
        // Never wait in the display callback. Reject a concurrent or
        // over-capacity sample instead of returning an incomplete prefix.
        if (__atomic_exchange_n(&busy, 1u, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&failed, 1u, __ATOMIC_RELEASE);
            return;
        }
        if (!__atomic_load_n(&size, __ATOMIC_RELAXED)) {
            const unsigned start = 2 + 8*data[1];
            if (data[1] >= capacity) {
                __atomic_store_n(&failed, 1u, __ATOMIC_RELEASE);
            } else {
                const uint32_t row[] = {tag, ticket, uint32_t(a), uint32_t(a>>32),
                    uint32_t(b), uint32_t(b>>32), uint32_t(c), uint32_t(c>>32)};
                __builtin_memcpy(data + start, row, sizeof(row));
                ++data[1];
                if (tag == 1 && a == 34 && !b && !c) {
                    data[0] = 0x31555047; // GPU1
                    data[start+8] = crc(data, (start+8)*4);
                    __atomic_store_n(&size, (start+9)*4, __ATOMIC_RELEASE);
                }
            }
        }
        __atomic_store_n(&busy, 0u, __ATOMIC_RELEASE);
    }
    unsigned copy(uint8_t *out) const {
        const unsigned n = __atomic_load_n(&size, __ATOMIC_ACQUIRE);
        if (!out || !n || __atomic_load_n(&failed, __ATOMIC_ACQUIRE)) return 0;
        __builtin_memcpy(out, data, n);
        return n;
    }
};
}

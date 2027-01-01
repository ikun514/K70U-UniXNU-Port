// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "RothkoUfsEngine.h"
namespace Rothko {
// All arguments are compile-time constants, in 4 KiB LU2 blocks. Record
// and First are relative to Base. Limit is exclusive and absolute.
template<uint64_t Base, uint64_t Limit, uint32_t Record, uint32_t First, uint32_t Count>
struct VarExtent {
    static_assert(Base < Limit && Limit <= (1ULL << 32), "10-byte CDB");
    static_assert(Record < First && Count && uint64_t(First) + Count <= Limit - Base,
                  "marker and APFS must be disjoint and inside the partition");
    static constexpr uint32_t record = Record, first = First, count = Count;
    static constexpr unsigned batch = 32, bytes = batch * 4096;
    static bool cdb(uint8_t *c, bool write, bool meta, uint64_t block, unsigned n) {
        if (!n || n > batch || block >= count || n > count - block) return false;
        if (meta && (block || n != 1)) return false;
        uint32_t lba = uint32_t(Base + (meta ? record : first + block));
        c[0] = write ? 0x2a : 0x28;
        c[1] = write ? 8 : 0; // WRITE(10) with FUA
        c[2] = uint8_t(lba >> 24); c[3] = uint8_t(lba >> 16);
        c[4] = uint8_t(lba >> 8); c[5] = uint8_t(lba);
        c[6] = c[7] = c[9] = 0;
        c[8] = uint8_t(n);
        return true;
    }
};

// The dedicated Data partition must already exist. It is never carved out
// by XNU. Match only the K70U layout checked by dual_boot_budget.py.
// GPT header and table CRCs are checked by initLayout before this call.
struct DedicatedData : VarExtent<56798464, kApprovedUnixnuFirst, 0, 512, 256U * 262144> {
    static constexpr uint64_t capacity = 129155072;
    static constexpr uint64_t start = 56798464;
    static_assert(start + first + count == kApprovedUnixnuFirst, "dedicated Data bounds");
    static uint64_t word(const uint8_t *p) {
        uint64_t value;
        __builtin_memcpy(&value, p, sizeof(value));
        return value;
    }
    static bool zero(const uint8_t *p, unsigned size) {
        for (unsigned i = 0; i < size; ++i) if (p[i]) return false;
        return true;
    }
    static bool name(const uint8_t *row, const char *s) {
        for (unsigned i = 56; i < 128; i += 2) {
            if (row[i+1] || row[i] != uint8_t(*s)) return false;
            if (*s) ++s;
        }
        return !*s;
    }
    static bool layout(const uint8_t *header, const uint8_t *entries, uint64_t blocks) {
        if (blocks != capacity || word(header+8) != (92ULL << 32 | 65536) ||
            !zero(header+20, 4) || word(header+40) != 34 ||
            word(header+48) != capacity-9 || !zero(header+56, 16)) return false;
        // Rows 1..94 occupied, no aliases or overlaps. Only misc may start
        // before the declared first usable block on this MediaTek layout.
        if (!zero(entries+94*128, (128-94)*128)) return false;
        for (unsigned i = 0; i < 94; ++i) {
            const auto *e = entries + i*128;
            const uint64_t lo = word(e+32), hi = word(e+40);
            if (zero(e, 16) || zero(e+16, 16) || !e[56] ||
                lo < (i ? 34u : 8u) || lo > hi || hi >= capacity-8) return false;
            bool ended = false;
            for (unsigned k = 56; k < 128; k += 2) {
                if (e[k+1] || e[k] > 127 || (ended && e[k])) return false;
                if (!e[k]) ended = true;
            }
            for (unsigned j = 0; j < i; ++j) {
                const auto *prev = entries + j*128;
                if (!__builtin_memcmp(prev+16, e+16, 16) ||
                    !__builtin_memcmp(prev+56, e+56, 72) ||
                    (lo <= word(prev+40) && hi >= word(prev+32))) return false;
            }
        }
        const auto exact = [&](unsigned id, const char *label, uint64_t lo, uint64_t end) {
            const auto *e = entries + (id-1)*128;
            return name(e, label) && word(e+32) == lo && word(e+40) == end-1;
        };
        return exact(1,"misc",8,136) && exact(91,"userdata",2963712,start) &&
               exact(92,"flashinfo",kApprovedUnixnuLast+1,capacity-8) &&
               exact(93,"unixnu",kApprovedUnixnuFirst,kApprovedUnixnuLast+1) &&
               exact(94,"unixnu_data",start,kApprovedUnixnuFirst) &&
               !__builtin_memcmp(entries+92*128,entries+93*128,16) &&
               !word(entries+93*128+48);
    }
    // The three blocks between flashinfo and the 16 KiB replica stay empty.
    // The caller verifies both header CRCs before accepting this mirror.
    static bool mirror(const uint8_t *header, const uint8_t *entries, const uint8_t *tail) {
        const auto *alt = tail + 7*4096;
        return zero(tail, 3*4096) &&
               !__builtin_memcmp(entries, tail+3*4096, 4*4096) &&
               word(alt+24) == capacity-1 && word(alt+32) == 1 && word(alt+72) == capacity-5 &&
               !__builtin_memcmp(header, alt, 16) && !__builtin_memcmp(header+20, alt+20, 4) &&
               !__builtin_memcmp(header+40, alt+40, 32) &&
               !__builtin_memcmp(header+80, alt+80, 4096-80);
    }
    // The dedicated marker is immutable. There is no autoformat path.
    static bool cdb(uint8_t *c, bool write, bool meta, uint64_t block, unsigned n) {
        return !(write && meta) && VarExtent::cdb(c,write,meta,block,n);
    }
};

// Mutually exclusive layouts. Only the two small volumes overlap. Never infer a writable extent
// from media or boot arguments. A blank marker still requires a zero scan.
#if defined(ROTHKO_DEDICATED_DATA)
struct VarStore : DedicatedData {
    inline static constexpr char signature[4096] = "K70U-VAR-3/unixnu_data/512/262144/24B156";
#elif defined(ROTHKO_VAR_BYTES) && ROTHKO_VAR_BYTES == 4294967296ULL
struct VarStore : VarExtent<kApprovedUnixnuFirst, kApprovedUnixnuLast + 1,
                            16383U * 256, 16384U * 256, 4096U * 256> {
    inline static constexpr char signature[4096] = "K70U-VAR-2/16384/4096/24B156";
#else
struct VarStore : VarExtent<kApprovedUnixnuFirst, kApprovedUnixnuLast + 1,
                            17408U * 256, 17409U * 256, 2048U * 256> {
    inline static constexpr char signature[4096] = "K70U-VAR-1/17409/2048/24B156";
#endif
    static bool blank(const uint8_t *p, unsigned n) {
        for (unsigned i = 0; i < n; ++i) if (p[i]) return false;
        return true;
    }
    static bool checksum(const uint8_t *p) {
        constexpr uint64_t mod = 0xffffffffULL;
        uint64_t a = 0, b = 0;
        for (unsigned off = 8; off < 4096; off += 4) {
            uint32_t x;
            __builtin_memcpy(&x,p+off,4);
            a = (a+x) % mod;
            b = (b+a) % mod;
        }
        const uint64_t lo = mod - (a+b) % mod;
        const uint64_t hi = mod - (a+lo) % mod;
        return DedicatedData::word(p) == (lo | (hi << 32));
    }
    static bool container(const uint8_t *p) {
        static const uint8_t id[] = {0x7a,0xd6,0xbd,0x15,0x57,0xcf,0x4a,0x67,
                                    0x88,0,0x83,0x86,0xfe,0x88,0x81,0x23};
        uint64_t blocks;
        __builtin_memcpy(&blocks, p+40, 8);
#if defined(ROTHKO_DEDICATED_DATA)
        if (!checksum(p)) return false;
#endif
        return !__builtin_memcmp(p+32, "NXSB", 4) && p[36] == 0 && p[37] == 16 &&
               !p[38] && !p[39] && blocks == count && !__builtin_memcmp(p+72, id, 16);
    }
};
} // namespace Rothko

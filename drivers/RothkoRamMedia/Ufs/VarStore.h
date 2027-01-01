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

// Mutually exclusive, overlapping layouts. Never infer a writable extent
// from media or boot arguments. A blank marker still requires a zero scan.
#if defined(ROTHKO_VAR_BYTES) && ROTHKO_VAR_BYTES == 4294967296ULL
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
    static bool container(const uint8_t *p) {
        static const uint8_t id[] = {0x7a,0xd6,0xbd,0x15,0x57,0xcf,0x4a,0x67,
                                    0x88,0,0x83,0x86,0xfe,0x88,0x81,0x23};
        uint64_t blocks;
        __builtin_memcpy(&blocks, p+40, 8);
        return !__builtin_memcmp(p+32, "NXSB", 4) && p[36] == 0 && p[37] == 16 &&
               !p[38] && !p[39] && blocks == count && !__builtin_memcmp(p+72, id, 16);
    }
};
} // namespace Rothko

// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "RothkoUfsEngine.h"
namespace Rothko {
struct VarStore {
    // Relative to unixnu in 4096-byte LU2 blocks. The provisioning record
    // is outside the APFS provider and unreachable from block requests.
    static constexpr uint32_t record = 17408U * 256;
    static constexpr uint32_t first = record + 256;
    static constexpr uint32_t count = 2048U * 256;
    static constexpr unsigned batch = 32, bytes = batch * 4096;
    static bool cdb(uint8_t *c, bool write, bool meta, uint64_t block, unsigned n) {
        if (!n || n > batch || block >= count || n > count - block) return false;
        if (meta && (block || n != 1)) return false;
        uint32_t lba = uint32_t(kApprovedUnixnuFirst + (meta ? record : first + block));
        c[0] = write ? 0x2a : 0x28;
        c[1] = write ? 8 : 0; // WRITE(10) with FUA
        c[2] = uint8_t(lba >> 24); c[3] = uint8_t(lba >> 16);
        c[4] = uint8_t(lba >> 8); c[5] = uint8_t(lba);
        c[6] = c[7] = c[9] = 0;
        c[8] = uint8_t(n);
        return true;
    }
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
static_assert(VarStore::first + VarStore::count <= kApprovedUnixnuCount, "sdc93 bounds");
static_assert(kApprovedUnixnuLast < 0xffffffffULL, "10-byte CDB");
} // namespace Rothko

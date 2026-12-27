// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

struct RothkoDiskWindow {
    uint64_t firstLba;
    uint64_t blockCount;
};

struct RothkoUfsLayout {
    RothkoDiskWindow os;
    RothkoDiskWindow systemOs;
    bool valid;
};

// Approved MT6989 K70U lab partition window (4 KiB LU2 blocks, 1 MiB aligned start).
constexpr uint64_t kApprovedUnixnuFirst = 123907840ULL;
constexpr uint64_t kApprovedUnixnuLast  = 129150967ULL;
constexpr uint64_t kApprovedUnixnuCount = kApprovedUnixnuLast - kApprovedUnixnuFirst + 1ULL;

bool rothkoUfsInit(RothkoUfsLayout *out);
// Reads `blocks` (4096 B each) strictly inside window `which` (0 = OS, 1 = SystemOS).
bool rothkoUfsRead(unsigned which, uint64_t relBlock, uint32_t blocks, void *dst);

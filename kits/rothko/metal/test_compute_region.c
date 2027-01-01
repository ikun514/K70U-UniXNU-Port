// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "ComputeLinear.h"
#ifdef NDEBUG
#error "Region checks require assertions"
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint64_t code[512], words[21];
static const uint64_t dst = 0x200001000ULL, fg = 0x210000000ULL;

static size_t emit(RothkoBlendRect r, uint8_t inc) {
    return rothko_compute_region(code, words, 0x100000000ULL, dst, fg, 0x220000000ULL,
                                 4992, 4928, 4992*2712, 4928*2712, r, inc);
}

int main(void) {
    const RothkoBlendRect full = {0, 0, 1220, 2712}, corner = {1098, 2587, 122, 125};
    assert(emit(full, 1) == 21);
    uint64_t baseline[21], prior[512];
    assert(words[15] == 0x0400000000040001ULL);
    memcpy(baseline, words, sizeof(words));
    memcpy(prior, code, sizeof(code));
    assert(emit(full, 4) == 21);
    baseline[15] = 0x0400000000040004ULL;
    assert(!memcmp(baseline, words, sizeof(words)) && !memcmp(prior, code, sizeof(code)));
    assert(emit(corner, 4) == 21);
    assert(code[0x180/8] == dst + 2587*4992 + 1098*4);
    assert(code[0x188/8] == fg + 2587*4928 + 1098*4);
    assert(code[0x190/8] == ((125ULL << 32) | 61));
    assert(words[12] == rothko_csf_v12_move32(37, 8));
    assert(words[13] == rothko_csf_v12_move32(38, 32));
    const RothkoBlendRect invalid[] = {
        {1,0,2,1}, {0,0,3,1}, {0,0,0,1}, {0,0,4,0}, {1098,2587,124,125},
        {1098,2587,122,126}, {UINT32_MAX-1,0,2,2}, {0,UINT32_MAX,2,2}
    };
    for (size_t i = 0; i < sizeof(invalid)/sizeof(*invalid); ++i)
        assert(!emit(invalid[i], 4));
    assert(!emit(full, 0) && !emit(full, 5));
    assert(!rothko_compute_region(code, words, 4096, dst, fg, 8192, 4992, 4928,
                                  4992*2712-1, 4928*2712, full, 4));
    assert(!rothko_compute_region(code, words, 4096, UINT64_MAX-7, fg, 8192,
                                  4992, 4928, 4992*2712, 4928*2712, full, 1));
    puts("PASS G720 rectangle addresses, increments and edges");
}

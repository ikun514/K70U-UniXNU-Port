// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "../../../drivers/RothkoMaliCsf/RothkoMaliCsfDispatch.h"

// Requires a cleared shader page and 21 stream words. The C++ allocator
// starts executable VAs at 4 GiB, so preserve the upper FAU address bits.
static inline size_t rothko_compute_marker(uint64_t *code, uint64_t *stream,
                                          uint64_t kShaderVa, uint64_t kResultVa,
                                          uint64_t expected_marker) {
    size_t n = 0;
    for (unsigned r = 0; r < 4U; ++r) {
        code[r] = 0x0091c00000000080ULL | ((uint64_t)r << 40U) | r;
    }
    code[4] = 0x0061420428000000ULL; /* STORE.i64 [r0:r1], r2:r3 */
    code[5] = 0x0800c00000000000ULL; /* WAIT */
    code[6] = 0x7800c00000000000ULL; /* END */
    code[0x100U / 8U] = (1ULL << 48U) | 0x80000018U;
    code[0x108U / 8U] = kShaderVa;
    code[0x140U / 8U] = 31ULL << 32U;
    code[0x180U / 8U] = kResultVa;
    code[0x188U / 8U] = expected_marker;
    stream[n++] = rothko_csf_v12_enable_compute(1ULL);
    stream[n++] = rothko_csf_v12_set_sb_entry(3U, 0U);
    stream[n++] = rothko_csf_v12_move64(0U, 0ULL);
    stream[n++] = rothko_csf_v12_move32(8U, (uint32_t)(kShaderVa + 0x180ULL));
    stream[n++] = rothko_csf_v12_move32(9U, (2U << 24U) | (uint32_t)((kShaderVa + 0x180ULL) >> 32U));
    stream[n++] = rothko_csf_v12_move64(16U, kShaderVa + 0x100ULL);
    stream[n++] = rothko_csf_v12_move64(24U, kShaderVa + 0x140ULL);
    for (uint8_t r = 32U; r < 40U; ++r) {
        stream[n++] = rothko_csf_v12_move32(r, r >= 37U ? 1U : 0U);
    }
    stream[n++] = rothko_csf_v12_run_compute(4U, 1U);
    stream[n++] = rothko_csf_v12_wait_sb(8U);
    stream[n++] = rothko_csf_v12_set_sb_entry(3U, 2U);
    stream[n++] = rothko_csf_v12_move64(0U, kResultVa + 8ULL);
    stream[n++] = rothko_csf_v12_move64(2U, 1ULL);
    stream[n++] = rothko_csf_v12_sync_add32(2U);
    return n;
}

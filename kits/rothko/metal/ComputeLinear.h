// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "../../../drivers/RothkoMaliCsf/RothkoMaliCsfDispatch.h"

/* Reproduced with Mesa 44945d7 pan_shader_compile for G720 (0xc8700008, v12, 32 regs,
 * preload 0x3000000000000000, 32-byte FAU: dst_va, fg_va, w_pairs, h, dst_bpr, fg_bpr). */
static const uint64_t kOverLinearV12[64] = {
    0x00f0c00480c0853dULL, 0x00f0c0048140843cULL, 0x501fc03000003740ULL, 0x00b4c0011dc0c87cULL,
    0x00a0c100000a863dULL, 0x00a8c10000000041ULL, 0x0091c20000000041ULL, 0x0091c300000000c0ULL,
    0x0091c40000000080ULL, 0x0091c50000000081ULL, 0x01abc20000074244ULL, 0x00a0c100000a877dULL,
    0x00a8c00000004041ULL, 0x0091c100000000c0ULL, 0x0091c40000000082ULL, 0x0091c50000000083ULL,
    0x01abc00000074044ULL, 0x086084f428000002ULL, 0x106080f468000040ULL, 0x0090c60030100001ULL,
    0x0110c7000000ffc0ULL, 0x00a8c60000014607ULL, 0x0090c80030100000ULL, 0x00a8c70000014847ULL,
    0x0110c800ff00ffc0ULL, 0x00b4c90011c0ca05ULL, 0x00b4c5011008c045ULL, 0x00b4c9011008c049ULL,
    0x00a0c500000a0645ULL, 0x00a0c600000a4649ULL, 0x00b4c90011c0ca04ULL, 0x00b4c4011008c044ULL,
    0x00b4c9011008c049ULL, 0x00a0c400000a0744ULL, 0x00a0c700000a4749ULL, 0x0110c50080008045ULL,
    0x00b4c90011c0ca05ULL, 0x00b4c9011008c049ULL, 0x00a8c50000004945ULL, 0x0110c60080008046ULL,
    0x00b4c90011c0ca06ULL, 0x00b4c9011008c049ULL, 0x00a8c60000004946ULL, 0x0110c40080008044ULL,
    0x00b4c90011c0ca04ULL, 0x00b4c9011008c049ULL, 0x00a8c40000004944ULL, 0x0110c70080008047ULL,
    0x00b4c90011c0ca07ULL, 0x00b4c9011008c049ULL, 0x00a8c70000004947ULL, 0x00b4c50011c0ca45ULL,
    0x00b8c50300084645ULL, 0x00b4c40011c0ca44ULL, 0x00b8c40300484744ULL, 0x00a8c10000004541ULL,
    0x00a8c00000004440ULL, 0x50614004a8000042ULL, 0x7800c00000000000ULL, 0x0000000000000000ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
};

static uint32_t premul_px(uint32_t b, uint32_t g, uint32_t r, uint32_t a) {
    uint32_t bp = (b * a + 127U) / 255U;
    uint32_t gp = (g * a + 127U) / 255U;
    uint32_t rp = (r * a + 127U) / 255U;
    return (a << 24U) | (rp << 16U) | (gp << 8U) | bp;
}

static uint32_t over_ref(uint32_t bg, uint32_t fg) {
    uint32_t inv = 255U - (fg >> 24U);
    uint32_t out = fg;
    for (unsigned s = 0U; s < 32U; s += 8U) {
        out += ((((bg >> s) & 255U) * inv + 127U) / 255U) << s;
    }
    return out;
}

// Caller supplies a cleared shader page and space for 21 words.
static inline size_t rothko_compute_linear_x(uint64_t *code, uint64_t *stream, uint64_t kShaderVa,
                                           uint64_t kDstVa, uint64_t kFgVa, uint64_t kSyncVa,
                                           uint32_t kW, uint32_t kH, uint32_t dst_bpr, uint32_t kBpr,
                                           uint8_t increment) {
    for (size_t i = 0U; i < 64U; ++i) code[0x200U / 8U + i] = kOverLinearV12[i];
    code[0x120U / 8U] = ((1ULL << 48U) | 0x80000018U) | (0x3000ULL << 32U);
    code[0x128U / 8U] = kShaderVa + 0x200ULL;
    code[0x140U / 8U] = 31ULL << 32U;
    code[0x180U / 8U + 0] = kDstVa;
    code[0x180U / 8U + 1] = kFgVa;
    code[0x180U / 8U + 2] = (uint64_t)(kW / 2U) | ((uint64_t)kH << 32U);
    code[0x180U / 8U + 3] = (uint64_t)dst_bpr | ((uint64_t)kBpr << 32U);

    size_t n = 0U;
    stream[n++] = rothko_csf_v12_enable_compute(1ULL);
    stream[n++] = rothko_csf_v12_set_sb_entry(3U, 0U);
    stream[n++] = rothko_csf_v12_move64(0U, 0ULL);
    stream[n++] = rothko_csf_v12_move32(8U, (uint32_t)(kShaderVa + 0x180ULL));
    stream[n++] = rothko_csf_v12_move32(9U, (4U << 24U) | (uint32_t)((kShaderVa + 0x180ULL) >> 32U)); /* 4 quadwords = 32 B FAU */
    stream[n++] = rothko_csf_v12_move64(16U, kShaderVa + 0x120ULL);
    stream[n++] = rothko_csf_v12_move64(24U, kShaderVa + 0x140ULL);
    stream[n++] = rothko_csf_v12_move32(32U, 0U);
    stream[n++] = rothko_csf_v12_move32(33U, (3U << 10U) | 7U); /* 8x4 */
    stream[n++] = rothko_csf_v12_move32(34U, 0U);
    stream[n++] = rothko_csf_v12_move32(35U, 0U);
    stream[n++] = rothko_csf_v12_move32(36U, 0U);
    stream[n++] = rothko_csf_v12_move32(37U, ((kW / 2U) + 7U) / 8U); /* 77 -> 616 >= 610 */
    stream[n++] = rothko_csf_v12_move32(38U, (kH + 3U) / 4U);        /* 678 -> 2712 */
    stream[n++] = rothko_csf_v12_move32(39U, 1U);
    stream[n++] = rothko_csf_v12_run_compute(4U, increment);
    stream[n++] = rothko_csf_v12_wait_sb(8U);
    stream[n++] = rothko_csf_v12_set_sb_entry(3U, 2U);
    stream[n++] = rothko_csf_v12_move64(0U, kSyncVa + 8ULL);
    stream[n++] = rothko_csf_v12_move64(2U, 1ULL);
    stream[n++] = rothko_csf_v12_sync_add32(2U);
    return n;
}

static inline size_t rothko_compute_linear(uint64_t *code, uint64_t *stream, uint64_t shader,
                                           uint64_t dst, uint64_t fg, uint64_t sync,
                                           uint32_t w, uint32_t h, uint32_t dbpr, uint32_t fbpr) {
    return rothko_compute_linear_x(code, stream, shader, dst, fg, sync, w, h, dbpr, fbpr, 1);
}

typedef struct RothkoBlendRect {
    uint32_t x, y, width, height;
} RothkoBlendRect;

// Matched 1220x2712 BGRA planes. Each invocation updates exactly two pixels.
// Keep the pitch of each parent plane and reject partial pairs at either edge.
static inline size_t rothko_compute_region(uint64_t *code, uint64_t *stream, uint64_t shader,
                                          uint64_t dst, uint64_t fg, uint64_t sync,
                                          uint32_t dbpr, uint32_t fbpr, uint64_t dlen, uint64_t flen,
                                          RothkoBlendRect r, uint8_t increment) {
    if (!code || !stream || !dst || !fg || ((dst | fg | dbpr | fbpr) & 7) ||
        !r.width || !r.height || ((r.x | r.width) & 1) ||
        r.x >= 1220 || r.width > 1220 - r.x || r.y >= 2712 || r.height > 2712 - r.y ||
        dbpr < 4880 || fbpr < 4880 || dbpr > 16384 || fbpr > 16384 ||
        dlen < 2712ULL * dbpr || flen < 2712ULL * fbpr ||
        dst > UINT64_MAX - dlen || fg > UINT64_MAX - flen ||
        (increment != 1 && increment != 4)) return 0;
    return rothko_compute_linear_x(code, stream, shader, dst + r.y*dbpr + r.x*4,
                                    fg + r.y*fbpr + r.x*4, sync, r.width, r.height,
                                    dbpr, fbpr, increment);
}

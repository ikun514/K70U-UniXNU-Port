/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Phase-1 IOExternalMethod-shaped wire dispatcher and verified G720 v12 CSF
 * instruction encoder (matching kits/rothko/CsfCompute.h bit-for-bit).
 *
 * Keeps all selector size validation, reserved-slot rejection, and CSF packet
 * encoding in platform-independent C11 so the future XNU IOUserClient wrapper
 * only marshals IOBufferMemoryDescriptor / IOMemoryDescriptor and locking.
 */
#ifndef ROTHKO_MALI_CSF_DISPATCH_H
#define ROTHKO_MALI_CSF_DISPATCH_H

#include "RothkoMaliCsfKmd.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Optional OS callbacks for BO_ALLOC (selector 2) and BO_IMPORT (selector 13). */
typedef struct RothkoMaliAllocOps {
    void *ctx;
    int (*alloc_bo)(void *ctx, uint64_t bytes, uint32_t flags, uint32_t align_log2,
                    uint64_t *pa_base_out, void **os_cookie_out,
                    uint64_t (**page_pa_cb_out)(void *, uint64_t));
    int (*import_bo)(void *ctx, uint64_t user_va, uint64_t bytes, uint32_t flags,
                     uint64_t *pa_base_out, void **os_cookie_out,
                     uint64_t (**page_pa_cb_out)(void *, uint64_t));
} RothkoMaliAllocOps;

/* Strict 15-selector dispatcher. Returns ROTHKO_MALI_OK or negative error code.
 * Rejects reserved selectors (8..11, 19..21, >22) and mismatched struct sizes. */
int rothko_mali_dispatch(RothkoMaliClient *c,
                         const RothkoMaliAllocOps *alloc_ops,
                         uint32_t selector,
                         const void *in_buf,
                         size_t in_size,
                         void *out_buf,
                         size_t out_size,
                         size_t *out_written);

/* Hardware-verified MT6989 G720 v12 CSF 3.6 instruction encoders
 * (verified on real hardware across F46by..F46cz; zero speculative opcodes). */
static inline uint64_t rothko_csf_v12_word(uint8_t op, uint8_t reg, uint64_t imm48) {
    return ((uint64_t)op << 56U) | ((uint64_t)reg << 48U) | (imm48 & 0x0000FFFFFFFFFFFFULL);
}

static inline uint64_t rothko_csf_v12_nop(void) {
    return 0ULL;
}

static inline uint64_t rothko_csf_v12_move64(uint8_t reg, uint64_t val48) {
    return rothko_csf_v12_word(1U, reg, val48);
}

static inline uint64_t rothko_csf_v12_move32(uint8_t reg, uint32_t val32) {
    return rothko_csf_v12_word(2U, reg, (uint64_t)val32);
}

static inline uint64_t rothko_csf_v12_wait_sb(uint32_t sb_mask) {
    return rothko_csf_v12_word(3U, 0U, ((uint64_t)sb_mask << 16U));
}

/* X axis (bits 14..15 zero). The low field is the task increment. */
static inline uint64_t rothko_csf_v12_run_compute(uint8_t ep_limit, uint8_t task_increment) {
    return rothko_csf_v12_word(4U, 0U, ((uint64_t)ep_limit << 16U) | (uint64_t)task_increment);
}

static inline uint64_t rothko_csf_v12_set_sb_entry(uint8_t ep_sb, uint8_t wait_sb) {
    return rothko_csf_v12_word(28U, 0U, ((uint64_t)wait_sb << 32U) | (uint64_t)ep_sb);
}

static inline uint64_t rothko_csf_v12_enable_compute(uint64_t core_mask) {
    return rothko_csf_v12_word(34U, 0U, core_mask);
}

static inline uint64_t rothko_csf_v12_sync_add32(uint8_t signal_sb) {
    return rothko_csf_v12_word(37U, 0U, (uint64_t)signal_sb << 32U);
}

/* Encode the 21-word (168-byte) verified compute marker + SYNC_ADD32 sequence
 * matching RothkoCsf::Compute::marker()+finish() in kits/rothko/CsfCompute.h. */
int rothko_csf_v12_emit_marker_sync(uint64_t *dst,
                                    size_t dst_words,
                                    uint64_t shader_base_va,
                                    uint64_t uniform_va,
                                    uint64_t sync_va,
                                    size_t *words_written);

#ifdef __cplusplus
}
#endif

#endif /* ROTHKO_MALI_CSF_DISPATCH_H */

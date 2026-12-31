/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * 48-bit VA / 40-bit PA 4-level 4 KiB LPAE page table core for MT6989 G720 (v12).
 *
 * Fixes all four XringMaliCsfCore.c defects:
 *   1. Intermediate walk checks exact LPAE_TYPE_TABLE (never merely != 0).
 *   2. Rejects read==0 && write==0 (never encodes AP=00 privileged RW).
 *   3. Rejects L3 overwrite without prior unmap.
 *   4. Tracks per-table live entry counts and reclaims empty L3/L2/L1 tables.
 */
#ifndef ROTHKO_MALI_CSF_LPAE_H
#define ROTHKO_MALI_CSF_LPAE_H

#include "RothkoMaliCsfABI.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROTHKO_LPAE_ENTRIES_PER_TABLE 512U
#define ROTHKO_LPAE_PA_MASK           0x000000FFFFFFF000ULL /* 40-bit PA, 4 KiB aligned */
#define ROTHKO_LPAE_TYPE_MASK         0x3ULL
#define ROTHKO_LPAE_TYPE_INVALID      0x0ULL
#define ROTHKO_LPAE_TYPE_PAGE_L3      0x3ULL
#define ROTHKO_LPAE_TYPE_TABLE        0x3ULL

#define ROTHKO_LPAE_AP_SHIFT          6U
#define ROTHKO_LPAE_AP_RO             (0x3ULL << ROTHKO_LPAE_AP_SHIFT) /* EL0/GPU RO (AP_UNPRIV|AP_RDONLY, matches CsfTables.h) */
#define ROTHKO_LPAE_AP_RW             (0x1ULL << ROTHKO_LPAE_AP_SHIFT) /* EL0/GPU RW */
#define ROTHKO_LPAE_SH_INNER          (0x3ULL << 8U)
#define ROTHKO_LPAE_SH_OUTER          (0x2ULL << 8U)
#define ROTHKO_LPAE_AF                (1ULL << 10U)
#define ROTHKO_LPAE_NX                (1ULL << 54U)

typedef struct RothkoLpaeAttr {
    uint8_t read;
    uint8_t write;
    uint8_t exec;
    uint8_t share_inner;
    uint8_t memattr_idx; /* MT6989 0x4C88: 0 = WB, 1 = NC */
} RothkoLpaeAttr;

typedef struct RothkoLpaeOps {
    void *ctx;
    /* Allocate a zeroed, 4 KiB-aligned page table. Must fill *pa_out and return CPU ptr. */
    uint64_t *(*alloc_table)(void *ctx, uint64_t *pa_out);
    /* Return an empty table back to the caller's pool. */
    void (*free_table)(void *ctx, uint64_t pa, uint64_t *cpu);
    /* Translate a table PA previously returned by alloc_table back to CPU ptr. */
    uint64_t *(*pa_to_cpu)(void *ctx, uint64_t pa);
    /* Flush/clean a modified 4 KiB table page for GPU page-table walker visibility. */
    void (*flush_table)(void *ctx, uint64_t *cpu, size_t bytes);
} RothkoLpaeOps;

typedef struct RothkoLpaeTableMeta {
    uint64_t pa;
    uint64_t *cpu;
    uint16_t live_entries;
    uint8_t in_use;
} RothkoLpaeTableMeta;

typedef struct RothkoLpaeCtx {
    RothkoLpaeOps ops;
    uint64_t pgd_pa;
    uint64_t *pgd_cpu;
    RothkoLpaeTableMeta *meta;
    uint32_t max_tables;
    uint32_t used_tables;
    uint64_t mapped_pages;
} RothkoLpaeCtx;

int rothko_lpae_init(RothkoLpaeCtx *ctx,
                     const RothkoLpaeOps *ops,
                     RothkoLpaeTableMeta *meta_storage,
                     uint32_t max_tables);

void rothko_lpae_destroy(RothkoLpaeCtx *ctx);

int rothko_lpae_map_page(RothkoLpaeCtx *ctx,
                         uint64_t va,
                         uint64_t pa,
                         RothkoLpaeAttr attr);

int rothko_lpae_unmap_page(RothkoLpaeCtx *ctx, uint64_t va);

int rothko_lpae_translate(const RothkoLpaeCtx *ctx,
                          uint64_t va,
                          uint64_t *pa_out,
                          uint64_t *pte_out);

#ifdef __cplusplus
}
#endif

#endif /* ROTHKO_MALI_CSF_LPAE_H */

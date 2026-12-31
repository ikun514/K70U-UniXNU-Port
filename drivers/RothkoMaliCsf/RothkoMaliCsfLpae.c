/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "RothkoMaliCsfLpae.h"
#include <string.h>

static const uint32_t kShifts[4] = { 39U, 30U, 21U, 12U };

static int valid_pa(uint64_t pa) {
    return pa != 0ULL && (pa & ROTHKO_MALI_PAGE_MASK) == 0ULL &&
           pa < (1ULL << ROTHKO_MALI_PA_BITS);
}

static int valid_va(uint64_t va) {
    return (va & ROTHKO_MALI_PAGE_MASK) == 0ULL &&
           va < (1ULL << ROTHKO_MALI_VA_BITS);
}

static int find_meta(const RothkoLpaeCtx *ctx, uint64_t pa) {
    if (!ctx || !ctx->meta) return -1;
    for (uint32_t i = 0; i < ctx->max_tables; ++i) {
        if (ctx->meta[i].in_use && ctx->meta[i].pa == pa) {
            return (int)i;
        }
    }
    return -1;
}

static int alloc_meta_slot(RothkoLpaeCtx *ctx, uint64_t *pa_out, uint64_t **cpu_out) {
    if (!ctx || ctx->used_tables >= ctx->max_tables) return ROTHKO_MALI_ERR_NOMEM;
    int slot = -1;
    for (uint32_t i = 0; i < ctx->max_tables; ++i) {
        if (!ctx->meta[i].in_use) {
            slot = (int)i;
            break;
        }
    }
    if (slot < 0) return ROTHKO_MALI_ERR_NOMEM;

    uint64_t pa = 0ULL;
    uint64_t *cpu = ctx->ops.alloc_table(ctx->ops.ctx, &pa);
    if (!cpu || !valid_pa(pa)) {
        if (cpu && ctx->ops.free_table) {
            ctx->ops.free_table(ctx->ops.ctx, pa, cpu);
        }
        return ROTHKO_MALI_ERR_NOMEM;
    }
    memset(cpu, 0, ROTHKO_MALI_PAGE_SIZE);
    if (ctx->ops.flush_table) {
        ctx->ops.flush_table(ctx->ops.ctx, cpu, ROTHKO_MALI_PAGE_SIZE);
    }

    ctx->meta[slot].pa = pa;
    ctx->meta[slot].cpu = cpu;
    ctx->meta[slot].live_entries = 0U;
    ctx->meta[slot].in_use = 1U;
    ctx->used_tables++;
    *pa_out = pa;
    *cpu_out = cpu;
    return slot;
}

static void release_meta_slot(RothkoLpaeCtx *ctx, int slot) {
    if (!ctx || slot < 0 || (uint32_t)slot >= ctx->max_tables) return;
    if (!ctx->meta[slot].in_use) return;
    uint64_t pa = ctx->meta[slot].pa;
    uint64_t *cpu = ctx->meta[slot].cpu;
    ctx->meta[slot].pa = 0ULL;
    ctx->meta[slot].cpu = NULL;
    ctx->meta[slot].live_entries = 0U;
    ctx->meta[slot].in_use = 0U;
    if (ctx->used_tables > 0U) ctx->used_tables--;
    if (ctx->ops.free_table && cpu) {
        ctx->ops.free_table(ctx->ops.ctx, pa, cpu);
    }
}

int rothko_lpae_init(RothkoLpaeCtx *ctx,
                     const RothkoLpaeOps *ops,
                     RothkoLpaeTableMeta *meta_storage,
                     uint32_t max_tables) {
    if (!ctx || !ops || !ops->alloc_table || !ops->free_table ||
        !ops->pa_to_cpu || !meta_storage || max_tables < 4U) {
        return ROTHKO_MALI_ERR_INVAL;
    }
    memset(ctx, 0, sizeof(*ctx));
    memset(meta_storage, 0, sizeof(*meta_storage) * max_tables);
    ctx->ops = *ops;
    ctx->meta = meta_storage;
    ctx->max_tables = max_tables;

    uint64_t pa = 0ULL;
    uint64_t *cpu = NULL;
    int slot = alloc_meta_slot(ctx, &pa, &cpu);
    if (slot < 0) {
        memset(ctx, 0, sizeof(*ctx));
        return slot;
    }
    ctx->pgd_pa = pa;
    ctx->pgd_cpu = cpu;
    return ROTHKO_MALI_OK;
}

void rothko_lpae_destroy(RothkoLpaeCtx *ctx) {
    if (!ctx || !ctx->meta) return;
    for (uint32_t i = 0; i < ctx->max_tables; ++i) {
        if (ctx->meta[i].in_use) {
            release_meta_slot(ctx, (int)i);
        }
    }
    memset(ctx, 0, sizeof(*ctx));
}

int rothko_lpae_map_page(RothkoLpaeCtx *ctx,
                         uint64_t va,
                         uint64_t pa,
                         RothkoLpaeAttr attr) {
    if (!ctx || !ctx->pgd_cpu || ctx->used_tables == 0U || attr.memattr_idx > 7U) {
        return ROTHKO_MALI_ERR_INVAL;
    }
    /* Fix Xring defect #2: forbid r=0,w=0 which previously left AP=00 (privileged RW). */
    if (!attr.read && !attr.write) {
        return ROTHKO_MALI_ERR_PERM;
    }
    /* Write implies read in LPAE AP[2:1] encoding (01 = RW, 10 = RO). */
    if (attr.write && !attr.read) {
        return ROTHKO_MALI_ERR_PERM;
    }
    if (!valid_va(va) || !valid_pa(pa)) {
        return ROTHKO_MALI_ERR_RANGE;
    }

    int parent_slot = find_meta(ctx, ctx->pgd_pa);
    if (parent_slot < 0) return ROTHKO_MALI_ERR_FAULT;

    int created_slots[3] = { -1, -1, -1 };
    int parent_slots[3] = { -1, -1, -1 };
    uint32_t parent_idxs[3] = { 0U, 0U, 0U };
    uint32_t created_count = 0U;

    for (uint32_t lvl = 0U; lvl < 3U; ++lvl) {
        uint64_t *tbl = ctx->meta[parent_slot].cpu;
        uint32_t idx = (uint32_t)((va >> kShifts[lvl]) & 0x1FFULL);
        uint64_t ent = tbl[idx];
        uint64_t type = ent & ROTHKO_LPAE_TYPE_MASK;

        if (type == ROTHKO_LPAE_TYPE_INVALID) {
            if (ent != 0ULL) {
                /* Corrupt non-zero invalid descriptor. */
                goto fail_fault;
            }
            uint64_t child_pa = 0ULL;
            uint64_t *child_cpu = NULL;
            int child_slot = alloc_meta_slot(ctx, &child_pa, &child_cpu);
            if (child_slot < 0) {
                int err = child_slot;
                for (int k = (int)created_count - 1; k >= 0; --k) {
                    int ps = parent_slots[k];
                    ctx->meta[ps].cpu[parent_idxs[k]] = 0ULL;
                    ctx->meta[ps].live_entries--;
                    if (ctx->ops.flush_table) {
                        ctx->ops.flush_table(ctx->ops.ctx, ctx->meta[ps].cpu, ROTHKO_MALI_PAGE_SIZE);
                    }
                    release_meta_slot(ctx, created_slots[k]);
                }
                return err;
            }
            tbl[idx] = (child_pa & ROTHKO_LPAE_PA_MASK) | ROTHKO_LPAE_AF | ROTHKO_LPAE_TYPE_TABLE;
            ctx->meta[parent_slot].live_entries++;
            if (ctx->ops.flush_table) {
                ctx->ops.flush_table(ctx->ops.ctx, tbl, ROTHKO_MALI_PAGE_SIZE);
            }
            created_slots[created_count] = child_slot;
            parent_slots[created_count] = parent_slot;
            parent_idxs[created_count] = idx;
            created_count++;
            parent_slot = child_slot;
        } else if (type == ROTHKO_LPAE_TYPE_TABLE) {
            /* Fix Xring defect #1: require exact TABLE descriptor type (0x3). */
            uint64_t child_pa = ent & ROTHKO_LPAE_PA_MASK;
            int child_slot = find_meta(ctx, child_pa);
            if (child_slot < 0 || !ctx->ops.pa_to_cpu(ctx->ops.ctx, child_pa)) {
                goto fail_fault;
            }
            parent_slot = child_slot;
        } else {
            /* Unexpected block descriptor in 4 KiB-only L0..L2 table. */
            goto fail_fault;
        }
    }

    uint64_t *l3_tbl = ctx->meta[parent_slot].cpu;
    uint32_t l3_idx = (uint32_t)((va >> kShifts[3]) & 0x1FFULL);
    /* Fix Xring defect #3: never silently overwrite an existing L3 mapping. */
    if (l3_tbl[l3_idx] != 0ULL) {
        for (int k = (int)created_count - 1; k >= 0; --k) {
            int ps = parent_slots[k];
            ctx->meta[ps].cpu[parent_idxs[k]] = 0ULL;
            ctx->meta[ps].live_entries--;
            if (ctx->ops.flush_table) {
                ctx->ops.flush_table(ctx->ops.ctx, ctx->meta[ps].cpu, ROTHKO_MALI_PAGE_SIZE);
            }
            release_meta_slot(ctx, created_slots[k]);
        }
        return ROTHKO_MALI_ERR_EXISTS;
    }

    uint64_t pte = (pa & ROTHKO_LPAE_PA_MASK) |
                   ((uint64_t)(attr.memattr_idx & 7U) << 2U) |
                   ROTHKO_LPAE_AF |
                   ROTHKO_LPAE_TYPE_PAGE_L3;
    pte |= attr.write ? ROTHKO_LPAE_AP_RW : ROTHKO_LPAE_AP_RO;
    pte |= attr.share_inner ? ROTHKO_LPAE_SH_INNER : ROTHKO_LPAE_SH_OUTER;
    if (!attr.exec) {
        pte |= ROTHKO_LPAE_NX;
    }

    l3_tbl[l3_idx] = pte;
    ctx->meta[parent_slot].live_entries++;
    ctx->mapped_pages++;
    if (ctx->ops.flush_table) {
        ctx->ops.flush_table(ctx->ops.ctx, l3_tbl, ROTHKO_MALI_PAGE_SIZE);
    }
    return ROTHKO_MALI_OK;

fail_fault:
    for (int k = (int)created_count - 1; k >= 0; --k) {
        int ps = parent_slots[k];
        ctx->meta[ps].cpu[parent_idxs[k]] = 0ULL;
        ctx->meta[ps].live_entries--;
        if (ctx->ops.flush_table) {
            ctx->ops.flush_table(ctx->ops.ctx, ctx->meta[ps].cpu, ROTHKO_MALI_PAGE_SIZE);
        }
        release_meta_slot(ctx, created_slots[k]);
    }
    return ROTHKO_MALI_ERR_FAULT;
}

int rothko_lpae_unmap_page(RothkoLpaeCtx *ctx, uint64_t va) {
    if (!ctx || !ctx->pgd_cpu || ctx->used_tables == 0U) {
        return ROTHKO_MALI_ERR_INVAL;
    }
    if (!valid_va(va)) {
        return ROTHKO_MALI_ERR_RANGE;
    }

    int slots[4] = { find_meta(ctx, ctx->pgd_pa), -1, -1, -1 };
    uint32_t idxs[4] = { 0U, 0U, 0U, 0U };
    if (slots[0] < 0) return ROTHKO_MALI_ERR_FAULT;

    for (uint32_t lvl = 0U; lvl < 3U; ++lvl) {
        uint32_t idx = (uint32_t)((va >> kShifts[lvl]) & 0x1FFULL);
        uint64_t ent = ctx->meta[slots[lvl]].cpu[idx];
        if ((ent & ROTHKO_LPAE_TYPE_MASK) != ROTHKO_LPAE_TYPE_TABLE) {
            return ROTHKO_MALI_ERR_NOT_FOUND;
        }
        int child_slot = find_meta(ctx, ent & ROTHKO_LPAE_PA_MASK);
        if (child_slot < 0) return ROTHKO_MALI_ERR_FAULT;
        idxs[lvl] = idx;
        slots[lvl + 1] = child_slot;
    }

    uint32_t l3_idx = (uint32_t)((va >> kShifts[3]) & 0x1FFULL);
    uint64_t *l3_tbl = ctx->meta[slots[3]].cpu;
    if ((l3_tbl[l3_idx] & ROTHKO_LPAE_TYPE_MASK) != ROTHKO_LPAE_TYPE_PAGE_L3) {
        return ROTHKO_MALI_ERR_NOT_FOUND;
    }

    l3_tbl[l3_idx] = 0ULL;
    ctx->meta[slots[3]].live_entries--;
    ctx->mapped_pages--;
    if (ctx->ops.flush_table) {
        ctx->ops.flush_table(ctx->ops.ctx, l3_tbl, ROTHKO_MALI_PAGE_SIZE);
    }

    /* Fix Xring defect #4: reclaim empty L3 -> L2 -> L1 tables bottom-up. */
    for (int lvl = 3; lvl >= 1; --lvl) {
        if (ctx->meta[slots[lvl]].live_entries != 0U) break;
        int ps = slots[lvl - 1];
        uint32_t pidx = idxs[lvl - 1];
        ctx->meta[ps].cpu[pidx] = 0ULL;
        ctx->meta[ps].live_entries--;
        if (ctx->ops.flush_table) {
            ctx->ops.flush_table(ctx->ops.ctx, ctx->meta[ps].cpu, ROTHKO_MALI_PAGE_SIZE);
        }
        release_meta_slot(ctx, slots[lvl]);
    }
    return ROTHKO_MALI_OK;
}

int rothko_lpae_translate(const RothkoLpaeCtx *ctx,
                          uint64_t va,
                          uint64_t *pa_out,
                          uint64_t *pte_out) {
    if (!ctx || !ctx->pgd_cpu || ctx->used_tables == 0U || !pa_out) {
        return ROTHKO_MALI_ERR_INVAL;
    }
    if (va >= (1ULL << ROTHKO_MALI_VA_BITS)) {
        return ROTHKO_MALI_ERR_RANGE;
    }

    const uint64_t *tbl = ctx->pgd_cpu;
    for (uint32_t lvl = 0U; lvl < 3U; ++lvl) {
        uint32_t idx = (uint32_t)((va >> kShifts[lvl]) & 0x1FFULL);
        uint64_t ent = tbl[idx];
        if ((ent & ROTHKO_LPAE_TYPE_MASK) != ROTHKO_LPAE_TYPE_TABLE) {
            return ROTHKO_MALI_ERR_NOT_FOUND;
        }
        uint64_t child_pa = ent & ROTHKO_LPAE_PA_MASK;
        int child_slot = find_meta(ctx, child_pa);
        if (child_slot < 0) return ROTHKO_MALI_ERR_FAULT;
        tbl = ctx->meta[child_slot].cpu;
    }

    uint32_t l3_idx = (uint32_t)((va >> kShifts[3]) & 0x1FFULL);
    uint64_t pte = tbl[l3_idx];
    if ((pte & ROTHKO_LPAE_TYPE_MASK) != ROTHKO_LPAE_TYPE_PAGE_L3) {
        return ROTHKO_MALI_ERR_NOT_FOUND;
    }
    *pa_out = (pte & ROTHKO_LPAE_PA_MASK) | (va & ROTHKO_MALI_PAGE_MASK);
    if (pte_out) *pte_out = pte;
    return ROTHKO_MALI_OK;
}

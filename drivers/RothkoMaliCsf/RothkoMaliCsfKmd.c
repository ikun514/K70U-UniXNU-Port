/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "RothkoMaliCsfKmd.h"
#include <string.h>

static int is_pow2_u32(uint32_t x) {
    return x != 0U && (x & (x - 1U)) == 0U;
}

static int span_overflow(uint64_t base, uint64_t size, uint64_t *end_out) {
    if (base > UINT64_MAX - size) return 1;
    if (end_out) *end_out = base + size;
    return 0;
}

static RothkoMaliBo *find_bo(RothkoMaliClient *c, uint64_t handle, int include_freed) {
    if (!c || handle == 0ULL) return NULL;
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_BOS; ++i) {
        if (c->bos[i].in_use && c->bos[i].handle == handle) {
            if (!include_freed && c->bos[i].free_requested) return NULL;
            return &c->bos[i];
        }
    }
    return NULL;
}

static RothkoMaliGroup *find_group(RothkoMaliClient *c, uint64_t group_id, int include_destroying) {
    if (!c || group_id == 0ULL) return NULL;
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_GROUPS; ++i) {
        if (c->groups[i].in_use && c->groups[i].group_id == group_id) {
            if (!include_destroying && c->groups[i].destroying) return NULL;
            return &c->groups[i];
        }
    }
    return NULL;
}

static uint64_t bo_page_pa(const RothkoMaliBo *bo, uint64_t off) {
    if (bo->page_pa_cb) return bo->page_pa_cb(bo->os_cookie, off);
    if (bo->pa_base == 0ULL || off > UINT64_MAX - bo->pa_base) return 0ULL;
    return bo->pa_base + off;
}

/* Compute the highest global fence guaranteed finished across all live subqueues.
 * Any fence <= returned watermark has completed on every group/subqueue. */
static uint64_t safe_completed_watermark(const RothkoMaliClient *c) {
    uint64_t min_pending = UINT64_MAX;
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_GROUPS; ++i) {
        const RothkoMaliGroup *g = &c->groups[i];
        if (!g->in_use) continue;
        for (uint32_t q = 0; q < g->subqueue_count; ++q) {
            if (g->subq[q].submitted_fence > g->subq[q].completed_fence) {
                uint64_t next_needed = g->subq[q].completed_fence + 1ULL;
                if (next_needed < min_pending) min_pending = next_needed;
            }
        }
    }
    if (min_pending == UINT64_MAX) {
        return c->next_fence;
    }
    return min_pending > 0ULL ? (min_pending - 1ULL) : 0ULL;
}

static void unmap_vma_pages(RothkoMaliClient *c, const RothkoMaliVma *v) {
    for (uint64_t off = 0ULL; off < v->size; off += ROTHKO_MALI_PAGE_SIZE) {
        (void)rothko_lpae_unmap_page(&c->lpae, v->gpu_va + off);
    }
    if (c->hw.flush_as_tlb) {
        c->hw.flush_as_tlb(c->hw.ctx);
    }
}

static void sweep_retires(RothkoMaliClient *c, uint32_t *retired_bos_out, uint32_t *retired_vmas_out) {
    uint64_t safe = safe_completed_watermark(c);
    if (safe > c->last_retired_fence) c->last_retired_fence = safe;
    uint32_t rb = 0U, rv = 0U;

    /* 1. Complete deferred VMA unmaps whose last_fence <= safe watermark. */
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_VMAS; ++i) {
        RothkoMaliVma *v = &c->vmas[i];
        if (!v->in_use || !v->unmap_pending) continue;
        if (v->last_fence > c->last_retired_fence) continue;
        RothkoMaliBo *bo = find_bo(c, v->bo_handle, 1);
        if (bo && bo->quarantined) continue;
        unmap_vma_pages(c, v);
        if (bo && bo->vm_map_count > 0U) bo->vm_map_count--;
        memset(v, 0, sizeof(*v));
        rv++;
    }

    /* 2. Release deferred BOs once unmapped, CPU-unmapped, non-quarantined, and fenced. */
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_BOS; ++i) {
        RothkoMaliBo *bo = &c->bos[i];
        if (!bo->in_use || !bo->free_requested || bo->quarantined) continue;
        if (bo->cpu_map_count > 0U || bo->vm_map_count > 0U) continue;
        if (bo->last_fence > c->last_retired_fence) continue;
        void *cookie = bo->os_cookie;
        uint64_t bytes = bo->bytes;
        uint32_t flags = bo->flags;
        memset(bo, 0, sizeof(*bo));
        if (c->hw.release_bo) {
            c->hw.release_bo(c->hw.ctx, cookie, bytes, flags);
        }
        rb++;
    }

    /* 3. Reclaim destroyed tiler heaps once all prior fences have completed. */
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_TILER_HEAPS; ++i) {
        RothkoMaliTilerHeap *th = &c->tiler_heaps[i];
        if (!th->in_use || !th->free_requested || th->quarantined) continue;
        if (th->destroy_fence > c->last_retired_fence) continue;
        (void)rothko_lpae_unmap_page(&c->lpae, th->ctx_gpu_va);
        for (uint32_t ch = 0; ch < th->chunk_count; ++ch) {
            uint64_t base = th->first_chunk_gpu_va + (uint64_t)ch * th->chunk_size;
            for (uint64_t off = 0ULL; off < th->chunk_size; off += ROTHKO_MALI_PAGE_SIZE) {
                (void)rothko_lpae_unmap_page(&c->lpae, base + off);
            }
        }
        if (c->hw.flush_as_tlb) c->hw.flush_as_tlb(c->hw.ctx);
        if (c->hw.release_bo) {
            c->hw.release_bo(c->hw.ctx, th->ctx_cookie, ROTHKO_MALI_PAGE_SIZE,
                             ROTHKO_MALI_BO_FLAG_WRITE_COMBINE);
            for (uint32_t ch = 0; ch < th->chunk_count; ++ch) {
                c->hw.release_bo(c->hw.ctx, th->chunk_cookies[ch], th->chunk_size,
                                 ROTHKO_MALI_BO_FLAG_WRITE_COMBINE);
            }
        }
        memset(th, 0, sizeof(*th));
        rb++;
    }

    if (retired_bos_out) *retired_bos_out = rb;
    if (retired_vmas_out) *retired_vmas_out = rv;
}

static uint32_t count_deferred_retires(const RothkoMaliClient *c) {
    uint32_t n = 0U;
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_BOS; ++i) {
        if (c->bos[i].in_use && c->bos[i].free_requested) n++;
    }
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_VMAS; ++i) {
        if (c->vmas[i].in_use && c->vmas[i].unmap_pending) n++;
    }
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_TILER_HEAPS; ++i) {
        if (c->tiler_heaps[i].in_use && c->tiler_heaps[i].free_requested) n++;
    }
    return n;
}

static uint32_t count_quarantined_slots(const RothkoMaliClient *c) {
    uint32_t n = 0U;
    for (uint32_t i = 0; i < ROTHKO_MALI_CSG_SLOT_COUNT; ++i) {
        if (c->slots[i].quarantined) n++;
    }
    return n;
}

int rothko_mali_init(RothkoMaliClient *c,
                     const RothkoMaliHwOps *hw,
                     const RothkoLpaeOps *lpae_ops,
                     RothkoLpaeTableMeta *meta_storage,
                     uint32_t max_tables,
                     uint8_t hw_flags) {
    if (!c || !hw || !lpae_ops || !meta_storage) return ROTHKO_MALI_ERR_INVAL;
    memset(c, 0, sizeof(*c));
    c->hw = *hw;
    c->hw_flags = hw_flags;
    c->next_cpu_token = 1U;
    int rc = rothko_lpae_init(&c->lpae, lpae_ops, meta_storage, max_tables);
    if (rc != ROTHKO_MALI_OK) {
        memset(c, 0, sizeof(*c));
        return rc;
    }
    return ROTHKO_MALI_OK;
}

void rothko_mali_query_info(const RothkoMaliClient *c, RothkoMaliAbiDeviceInfo *out) {
    if (!c || !out) return;
    memset(out, 0, sizeof(*out));
    out->abi_version = ROTHKO_MALI_ABI_VERSION;
    out->gpu_id = ROTHKO_MALI_GPU_ID_G720;
    out->gpu_variant = ROTHKO_MALI_GPU_VARIANT_G720;
    out->arch = ROTHKO_MALI_GPU_ARCH_V12;
    out->page_size = ROTHKO_MALI_PAGE_SIZE;
    out->va_bits = ROTHKO_MALI_VA_BITS;
    out->pa_bits = ROTHKO_MALI_PA_BITS;
    out->flags = (uint32_t)c->hw_flags |
                 ROTHKO_MALI_DEV_FLAG_NON_COHERENT |
                 ROTHKO_MALI_DEV_FLAG_TILER_HEAP |
                 ROTHKO_MALI_DEV_FLAG_TIMESTAMP;
    out->shader_present = ROTHKO_MALI_MAX_CORES_MASK;
    out->va_start = ROTHKO_MALI_USER_VA_MIN;
    out->va_size = ROTHKO_MALI_USER_VA_MAX - ROTHKO_MALI_USER_VA_MIN;
    out->max_bo_bytes = ROTHKO_MALI_MAX_BO_BYTES;
    out->timestamp_frequency = ROTHKO_MALI_TIMESTAMP_HZ;
    out->cs_reg_count = 128U;
    out->max_subqueues = ROTHKO_MALI_GROUP_MAX_SUBQUEUES;
    out->csg_slots = ROTHKO_MALI_CSG_SLOT_COUNT;
    out->memattr_nc_idx = ROTHKO_MALI_MEMATTR_IDX_NC;
}

void rothko_mali_get_status(const RothkoMaliClient *c, RothkoMaliAbiStatus *out) {
    if (!c || !out) return;
    out->submissions = c->total_submissions;
    out->completions = c->total_completions;
    out->faults = c->total_faults;
    out->quarantined_slots = count_quarantined_slots(c);
    out->deferred_retires = count_deferred_retires(c);
}

int rothko_mali_bo_register(RothkoMaliClient *c,
                            uint64_t bytes,
                            uint32_t flags,
                            uint64_t pa_base,
                            void *os_cookie,
                            uint64_t (*page_pa_cb)(void *, uint64_t),
                            RothkoMaliAbiBoAllocReply *rep) {
    if (!c || !rep) return ROTHKO_MALI_ERR_INVAL;
    if (c->closing) return ROTHKO_MALI_ERR_CLOSING;
    if (flags & ~ROTHKO_MALI_BO_FLAGS_MASK) return ROTHKO_MALI_ERR_INVAL;
    if (bytes == 0ULL || (bytes & ROTHKO_MALI_PAGE_MASK) != 0ULL || bytes > ROTHKO_MALI_MAX_BO_BYTES) {
        return ROTHKO_MALI_ERR_UNALIGNED;
    }
    if (!page_pa_cb && (pa_base == 0ULL || (pa_base & ROTHKO_MALI_PAGE_MASK) != 0ULL)) {
        return ROTHKO_MALI_ERR_INVAL;
    }

    int slot = -1;
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_BOS; ++i) {
        if (!c->bos[i].in_use) { slot = (int)i; break; }
    }
    if (slot < 0) return ROTHKO_MALI_ERR_NOMEM;

    uint64_t handle = ++c->next_handle;
    RothkoMaliBo *bo = &c->bos[slot];
    memset(bo, 0, sizeof(*bo));
    bo->handle = handle;
    bo->bytes = bytes;
    bo->pa_base = pa_base;
    bo->flags = flags;
    bo->os_cookie = os_cookie;
    bo->page_pa_cb = page_pa_cb;
    bo->in_use = 1U;

    rep->handle = handle;
    rep->bytes = bytes;
    return ROTHKO_MALI_OK;
}

int rothko_mali_bo_cpu_map(RothkoMaliClient *c, const RothkoMaliAbiBoCpuMap *req,
                           RothkoMaliAbiBoCpuMapReply *rep) {
    if (!c || !req || !rep) return ROTHKO_MALI_ERR_INVAL;
    if (c->closing) return ROTHKO_MALI_ERR_CLOSING;
    RothkoMaliBo *bo = find_bo(c, req->handle, 0);
    if (!bo) return ROTHKO_MALI_ERR_NOT_FOUND;
    if (bo->cpu_map_token == 0U) {
        bo->cpu_map_token = c->next_cpu_token++;
        if (c->next_cpu_token == 0U) c->next_cpu_token = 1U;
    }
    bo->cpu_map_count++;
    rep->token = bo->cpu_map_token;
    rep->reserved = 0U;
    rep->bytes = bo->bytes;
    return ROTHKO_MALI_OK;
}

int rothko_mali_bo_cpu_unmap(RothkoMaliClient *c, const RothkoMaliAbiBoCpuUnmap *req) {
    if (!c || !req || req->reserved != 0U) return ROTHKO_MALI_ERR_INVAL;
    RothkoMaliBo *bo = find_bo(c, req->handle, 1);
    if (!bo || bo->cpu_map_count == 0U || bo->cpu_map_token != req->token) {
        return ROTHKO_MALI_ERR_NOT_FOUND;
    }
    bo->cpu_map_count--;
    sweep_retires(c, NULL, NULL);
    return ROTHKO_MALI_OK;
}

int rothko_mali_bo_cpu_sync(RothkoMaliClient *c, const RothkoMaliAbiBoCpuSync *req) {
    if (!c || !req || req->reserved != 0U) return ROTHKO_MALI_ERR_INVAL;
    if (req->direction != ROTHKO_MALI_SYNC_TO_DEVICE &&
        req->direction != ROTHKO_MALI_SYNC_FROM_DEVICE) {
        return ROTHKO_MALI_ERR_INVAL;
    }
    RothkoMaliBo *bo = find_bo(c, req->handle, 0);
    if (!bo) return ROTHKO_MALI_ERR_NOT_FOUND;
    if (req->size == 0ULL || req->offset > bo->bytes || req->size > bo->bytes - req->offset) {
        return ROTHKO_MALI_ERR_RANGE;
    }
    if (!c->hw.cache_sync) return ROTHKO_MALI_OK;
    return c->hw.cache_sync(c->hw.ctx, bo->os_cookie, req->offset, req->size, req->direction);
}

int rothko_mali_bo_free(RothkoMaliClient *c, const RothkoMaliAbiBoFree *req) {
    if (!c || !req) return ROTHKO_MALI_ERR_INVAL;
    RothkoMaliBo *bo = find_bo(c, req->handle, 0);
    if (!bo) return ROTHKO_MALI_ERR_NOT_FOUND;
    if (bo->cpu_map_count > 0U) return ROTHKO_MALI_ERR_BUSY;
    bo->free_requested = 1U;
    sweep_retires(c, NULL, NULL);
    return ROTHKO_MALI_OK;
}

int rothko_mali_vm_map(RothkoMaliClient *c, const RothkoMaliAbiVmMap *req,
                       RothkoMaliAbiVmMapReply *rep) {
    if (!c || !req || !rep || req->reserved != 0U) return ROTHKO_MALI_ERR_INVAL;
    if (c->closing) return ROTHKO_MALI_ERR_CLOSING;
    if (req->flags & ~ROTHKO_MALI_VM_FLAGS_MASK) return ROTHKO_MALI_ERR_INVAL;
    if (!(req->flags & (ROTHKO_MALI_VM_FLAG_READ | ROTHKO_MALI_VM_FLAG_WRITE))) {
        return ROTHKO_MALI_ERR_PERM;
    }
    if ((req->flags & ROTHKO_MALI_VM_FLAG_WRITE) && !(req->flags & ROTHKO_MALI_VM_FLAG_READ)) {
        return ROTHKO_MALI_ERR_PERM;
    }
    if (req->size == 0ULL || ((req->gpu_va | req->size | req->bo_offset) & ROTHKO_MALI_PAGE_MASK) != 0ULL) {
        return ROTHKO_MALI_ERR_UNALIGNED;
    }
    uint64_t va_end = 0ULL;
    if (span_overflow(req->gpu_va, req->size, &va_end) ||
        req->gpu_va < ROTHKO_MALI_USER_VA_MIN || va_end > ROTHKO_MALI_USER_VA_MAX) {
        return ROTHKO_MALI_ERR_RANGE;
    }
    RothkoMaliBo *bo = find_bo(c, req->handle, 0);
    if (!bo) return ROTHKO_MALI_ERR_NOT_FOUND;
    if (req->bo_offset > bo->bytes || req->size > bo->bytes - req->bo_offset) {
        return ROTHKO_MALI_ERR_RANGE;
    }

    int free_idx = -1;
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_VMAS; ++i) {
        RothkoMaliVma *v = &c->vmas[i];
        if (!v->in_use) {
            if (free_idx < 0) free_idx = (int)i;
            continue;
        }
        /* Reject overlap even against pending-unmap VMAs until retired. */
        uint64_t existing_end = v->gpu_va + v->size;
        if (req->gpu_va < existing_end && v->gpu_va < va_end) {
            return ROTHKO_MALI_ERR_EXISTS;
        }
    }
    if (free_idx < 0) return ROTHKO_MALI_ERR_NOMEM;

    /* The existing AS0 slot 0 maps SH_IS to Mali internal shareability.
     * Do not apply it to imported pages with unknown aliases. Lock the
     * policy for the whole BO lifetime, even across unmap and rebind. */
    const int wb = (req->flags & ROTHKO_MALI_VM_FLAG_GPU_WB) != 0;
    const uint8_t policy = wb ? ROTHKO_MALI_VM_FLAG_GPU_WB : ROTHKO_MALI_VM_FLAG_NON_CACHEABLE;
    if (wb && (req->flags & ROTHKO_MALI_VM_FLAG_NON_CACHEABLE)) return ROTHKO_MALI_ERR_INVAL;
    if (wb && (!(c->hw_flags & ROTHKO_MALI_DEV_FLAG_GPU_WB) || !c->hw.cache_sync ||
               (req->flags & ROTHKO_MALI_VM_FLAG_EXEC) ||
               (bo->flags & (ROTHKO_MALI_BO_FLAG_EXEC | ROTHKO_MALI_BO_FLAG_HOST_IMPORTED)))) {
        return ROTHKO_MALI_ERR_PERM;
    }
    if (bo->gpu_cache_policy && policy != bo->gpu_cache_policy) return ROTHKO_MALI_ERR_PERM;
    RothkoLpaeAttr attr;
    attr.read = (req->flags & ROTHKO_MALI_VM_FLAG_READ) ? 1U : 0U;
    attr.write = (req->flags & ROTHKO_MALI_VM_FLAG_WRITE) ? 1U : 0U;
    attr.exec = (req->flags & ROTHKO_MALI_VM_FLAG_EXEC) ? 1U : 0U;
    attr.share_inner = wb ? 1U : 0U;
    attr.memattr_idx = wb ? ROTHKO_MALI_MEMATTR_IDX_WB : ROTHKO_MALI_MEMATTR_IDX_NC;

    uint64_t mapped = 0ULL;
    for (; mapped < req->size; mapped += ROTHKO_MALI_PAGE_SIZE) {
        uint64_t pa = bo_page_pa(bo, req->bo_offset + mapped);
        int rc = rothko_lpae_map_page(&c->lpae, req->gpu_va + mapped, pa, attr);
        if (rc != ROTHKO_MALI_OK) {
            for (uint64_t rb = 0ULL; rb < mapped; rb += ROTHKO_MALI_PAGE_SIZE) {
                (void)rothko_lpae_unmap_page(&c->lpae, req->gpu_va + rb);
            }
            return rc;
        }
    }
    if (c->hw.flush_as_tlb) {
        c->hw.flush_as_tlb(c->hw.ctx);
    }

    RothkoMaliVma *v = &c->vmas[free_idx];
    v->gpu_va = req->gpu_va;
    v->size = req->size;
    v->bo_handle = bo->handle;
    v->bo_offset = req->bo_offset;
    v->last_fence = 0ULL;
    v->flags = req->flags;
    v->unmap_pending = 0U;
    v->in_use = 1U;
    bo->gpu_cache_policy = policy;
    bo->vm_map_count++;

    rep->gpu_va = req->gpu_va;
    return ROTHKO_MALI_OK;
}

int rothko_mali_vm_unmap(RothkoMaliClient *c, const RothkoMaliAbiVmUnmap *req) {
    if (!c || !req) return ROTHKO_MALI_ERR_INVAL;
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_VMAS; ++i) {
        RothkoMaliVma *v = &c->vmas[i];
        if (v->in_use && !v->unmap_pending && v->gpu_va == req->gpu_va && v->size == req->size) {
            v->unmap_pending = 1U;
            sweep_retires(c, NULL, NULL);
            return ROTHKO_MALI_OK;
        }
    }
    return ROTHKO_MALI_ERR_NOT_FOUND;
}

static int ensure_resident_slot(RothkoMaliClient *c, RothkoMaliGroup *grp) {
    if (grp->resident) return ROTHKO_MALI_OK;
    if (grp->quarantined) return ROTHKO_MALI_ERR_QUARANTINE;
    for (uint32_t s = 0; s < ROTHKO_MALI_CSG_SLOT_COUNT; ++s) {
        if (!c->slots[s].occupied && !c->slots[s].quarantined) {
            c->slots[s].occupied = 1U;
            c->slots[s].group_id = grp->group_id;
            c->slots[s].pin_count = 0U;
            grp->csg_slot = s;
            grp->resident = 1U;
            return ROTHKO_MALI_OK;
        }
    }
    return ROTHKO_MALI_ERR_BUSY;
}

int rothko_mali_evict_csg_slot(RothkoMaliClient *c, uint32_t csg_slot) {
    if (!c || csg_slot >= ROTHKO_MALI_CSG_SLOT_COUNT) return ROTHKO_MALI_ERR_INVAL;
    RothkoMaliCsgSlot *slot = &c->slots[csg_slot];
    if (slot->quarantined) return ROTHKO_MALI_ERR_QUARANTINE;
    if (!slot->occupied) return ROTHKO_MALI_OK;
    RothkoMaliGroup *grp = find_group(c, slot->group_id, 1);
    if (slot->pin_count > 0U || (grp && grp->pin_count > 0U)) {
        return ROTHKO_MALI_ERR_BUSY;
    }
    if (grp) {
        for (uint32_t q = 0; q < grp->subqueue_count; ++q) {
            if (grp->subq[q].submitted_fence > grp->subq[q].completed_fence) {
                return ROTHKO_MALI_ERR_BUSY;
            }
        }
    }
    if (c->hw.terminate_csg && c->hw.terminate_csg(c->hw.ctx, csg_slot, slot->group_id) != 0) {
        /* Fix Xring defect #5: NEVER drop resident/cb on failed firmware TERMINATE. */
        slot->quarantined = 1U;
        if (grp) {
            grp->quarantined = 1U;
            grp->state |= ROTHKO_MALI_GROUP_STATE_QUARANTINED | ROTHKO_MALI_GROUP_STATE_TIMEDOUT;
        }
        return ROTHKO_MALI_ERR_QUARANTINE;
    }
    if (grp) {
        grp->resident = 0U;
        grp->csg_slot = ~0U;
        for (uint32_t q = 0; q < grp->subqueue_count; ++q) {
            grp->subq[q].insert_off = 0ULL;
            grp->subq[q].extract_off = 0ULL;
        }
    }
    memset(slot, 0, sizeof(*slot));
    return ROTHKO_MALI_OK;
}

int rothko_mali_group_create(RothkoMaliClient *c, const RothkoMaliAbiGroupCreate *req,
                             RothkoMaliAbiGroupCreateReply *rep) {
    if (!c || !req || !rep || req->reserved != 0U) return ROTHKO_MALI_ERR_INVAL;
    if (c->closing) return ROTHKO_MALI_ERR_CLOSING;
    if (req->subqueue_count == 0U || req->subqueue_count > ROTHKO_MALI_GROUP_MAX_SUBQUEUES ||
        req->priority > 15U || (req->compute_core_mask & ~ROTHKO_MALI_MAX_CORES_MASK)) {
        return ROTHKO_MALI_ERR_INVAL;
    }
    uint32_t ring = req->ring_bytes ? req->ring_bytes : ROTHKO_MALI_DEFAULT_RING;
    if (ring < ROTHKO_MALI_PAGE_SIZE || ring > ROTHKO_MALI_DEFAULT_RING || !is_pow2_u32(ring)) {
        return ROTHKO_MALI_ERR_INVAL;
    }
    int idx = -1;
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_GROUPS; ++i) {
        if (!c->groups[i].in_use) { idx = (int)i; break; }
    }
    if (idx < 0) return ROTHKO_MALI_ERR_NOMEM;

    RothkoMaliGroup *g = &c->groups[idx];
    memset(g, 0, sizeof(*g));
    g->group_id = ++c->next_group_id;
    g->subqueue_count = req->subqueue_count;
    g->priority = req->priority;
    g->compute_core_mask = req->compute_core_mask ? req->compute_core_mask : ROTHKO_MALI_MAX_CORES_MASK;
    g->ring_bytes = ring;
    g->refcount = 1U;
    g->csg_slot = ~0U;
    g->in_use = 1U;
    for (uint32_t q = 0; q < g->subqueue_count; ++q) {
        g->subq[q].ring_bytes = ring;
    }

    rep->group_id = g->group_id;
    rep->fence_gpu_va = ROTHKO_MALI_KERN_GROUP_VA_BASE + (uint64_t)idx * 0x100000ULL;
    rep->fence_bytes = ROTHKO_MALI_PAGE_SIZE;
    rep->subqueue_count = g->subqueue_count;
    rep->reserved = 0U;
    return ROTHKO_MALI_OK;
}

RothkoMaliGroup *rothko_mali_group_acquire(RothkoMaliClient *c, uint64_t group_id) {
    RothkoMaliGroup *g = find_group(c, group_id, 0);
    if (!g) return NULL;
    g->refcount++;
    return g;
}

void rothko_mali_group_release(RothkoMaliClient *c, RothkoMaliGroup *grp) {
    if (!c || !grp || !grp->in_use || grp->refcount == 0U) return;
    grp->refcount--;
    if (grp->refcount == 0U && grp->destroying && !grp->resident && !grp->quarantined) {
        memset(grp, 0, sizeof(*grp));
    }
}

int rothko_mali_group_pin(RothkoMaliClient *c, uint64_t group_id) {
    RothkoMaliGroup *g = find_group(c, group_id, 0);
    if (!g) return ROTHKO_MALI_ERR_NOT_FOUND;
    g->pin_count++;
    if (g->resident && g->csg_slot < ROTHKO_MALI_CSG_SLOT_COUNT) {
        c->slots[g->csg_slot].pin_count++;
    }
    return ROTHKO_MALI_OK;
}

int rothko_mali_group_unpin(RothkoMaliClient *c, uint64_t group_id) {
    RothkoMaliGroup *g = find_group(c, group_id, 1);
    if (!g || g->pin_count == 0U) return ROTHKO_MALI_ERR_INVAL;
    g->pin_count--;
    if (g->resident && g->csg_slot < ROTHKO_MALI_CSG_SLOT_COUNT &&
        c->slots[g->csg_slot].pin_count > 0U) {
        c->slots[g->csg_slot].pin_count--;
    }
    return ROTHKO_MALI_OK;
}

int rothko_mali_group_destroy(RothkoMaliClient *c, const RothkoMaliAbiGroupDestroy *req) {
    if (!c || !req) return ROTHKO_MALI_ERR_INVAL;
    RothkoMaliGroup *g = find_group(c, req->group_id, 1);
    if (!g || g->destroying) return ROTHKO_MALI_ERR_NOT_FOUND;
    if (g->pin_count > 0U) return ROTHKO_MALI_ERR_BUSY;
    if (g->resident) {
        int erc = rothko_mali_evict_csg_slot(c, g->csg_slot);
        if (erc != ROTHKO_MALI_OK) {
            /* BUSY is retryable. Keep the group visible until work drains. */
            if (erc != ROTHKO_MALI_ERR_BUSY) g->destroying = 1U;
            return erc;
        }
    }
    g->destroying = 1U;
    rothko_mali_group_release(c, g);
    return ROTHKO_MALI_OK;
}

static RothkoMaliVma *find_stream_vma(RothkoMaliClient *c, uint64_t addr, uint32_t size) {
    uint64_t end = 0ULL;
    if (span_overflow(addr, size, &end)) return NULL;
    if (addr < ROTHKO_MALI_USER_VA_MIN || end > ROTHKO_MALI_USER_VA_MAX) return NULL;
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_VMAS; ++i) {
        RothkoMaliVma *v = &c->vmas[i];
        if (!v->in_use || v->unmap_pending) continue;
        if (!(v->flags & ROTHKO_MALI_VM_FLAG_READ)) continue;
        if (addr >= v->gpu_va && end <= v->gpu_va + v->size) return v;
    }
    return NULL;
}

int rothko_mali_group_submit(RothkoMaliClient *c,
                             const RothkoMaliAbiGroupSubmit *req,
                             const uint64_t *ref_bo_handles,
                             uint32_t ref_bo_count,
                             RothkoMaliAbiGroupSubmitReply *rep) {
    if (!c || !req || !rep) return ROTHKO_MALI_ERR_INVAL;
    if (c->closing) return ROTHKO_MALI_ERR_CLOSING;
    if (req->flags & ~ROTHKO_MALI_SUBMIT_FLAGS_MASK) return ROTHKO_MALI_ERR_INVAL;
    if (req->flags & ROTHKO_MALI_SUBMIT_FLAG_RENDER) {
        if (!(c->hw_flags & ROTHKO_MALI_DEV_FLAG_RENDER_EP) ||
            !(req->flags & ROTHKO_MALI_SUBMIT_FLAG_WAIT_SYNC) || !req->stream_size ||
            req->stream_size > ROTHKO_MALI_DEFAULT_RING ||
            (req->stream_addr & ROTHKO_MALI_PAGE_MASK)) return ROTHKO_MALI_ERR_INVAL;
        unsigned ready = 0;
        for (unsigned i = 0; i < ROTHKO_MALI_MAX_TILER_HEAPS; ++i) {
            const RothkoMaliTilerHeap *heap = &c->tiler_heaps[i];
            if (heap->in_use && !heap->free_requested && !heap->quarantined) ++ready;
        }
        if (!ready) return ROTHKO_MALI_ERR_INVAL;
    }
    if (ref_bo_count > 0U && !ref_bo_handles) return ROTHKO_MALI_ERR_INVAL;

    RothkoMaliGroup *g = find_group(c, req->group_id, 0);
    if (!g) return ROTHKO_MALI_ERR_NOT_FOUND;
    if (g->quarantined) return ROTHKO_MALI_ERR_QUARANTINE;
    if (g->state & ROTHKO_MALI_GROUP_STATE_FATAL_FAULT) return ROTHKO_MALI_ERR_FAULT;
    if (req->subqueue_idx >= g->subqueue_count) return ROTHKO_MALI_ERR_INVAL;
    if ((req->stream_size & 7U) != 0U || (req->stream_addr & 7ULL) != 0ULL) {
        return ROTHKO_MALI_ERR_UNALIGNED;
    }

    /* Fix Xring defect #3: stream_addr/size must sit inside one live readable user VMA. */
    RothkoMaliVma *stream_vma = NULL;
    RothkoMaliBo *stream_bo = NULL;
    if (req->stream_size > 0U) {
        uint32_t span = req->stream_size;
        if (c->hw_flags & ROTHKO_MALI_DEV_FLAG_HW_LIVE) {
            span = rothko_mali_stream_span(req->stream_size);
            if (!span || (req->stream_addr & ROTHKO_MALI_PAGE_MASK)) return ROTHKO_MALI_ERR_RANGE;
        }
        stream_vma = find_stream_vma(c, req->stream_addr, span);
        if (!stream_vma) return ROTHKO_MALI_ERR_RANGE;
        stream_bo = find_bo(c, stream_vma->bo_handle, 0);
        if (!stream_bo) return ROTHKO_MALI_ERR_NOT_FOUND;
    } else if (req->stream_addr != 0ULL) {
        return ROTHKO_MALI_ERR_INVAL;
    }

    /* Validate all referenced BOs before touching ring or fence state. */
    for (uint32_t i = 0; i < ref_bo_count; ++i) {
        if (!find_bo(c, ref_bo_handles[i], 0)) return ROTHKO_MALI_ERR_NOT_FOUND;
    }

    RothkoMaliSubqueue *sq = &g->subq[req->subqueue_idx];
    /* Fix Xring defect #4: fail cleanly with BUSY when ring has no free slot. */
    uint64_t used = sq->insert_off - sq->extract_off;
    if (used + ROTHKO_MALI_SUBMIT_PKT_BYTES > sq->ring_bytes) {
        return ROTHKO_MALI_ERR_BUSY;
    }

    int src = ensure_resident_slot(c, g);
    if (src != ROTHKO_MALI_OK) return src;

    uint64_t fence = c->next_fence + 1ULL;
    uint64_t ring_off = sq->insert_off & (uint64_t)(sq->ring_bytes - 1U);
    if (c->hw.enqueue_packet) {
        int erc = c->hw.enqueue_packet(c->hw.ctx, g->csg_slot, req->subqueue_idx,
                                       ring_off, req->stream_addr, req->stream_size,
                                       fence, req->latest_flush);
        if (erc != ROTHKO_MALI_OK) return erc;
    }

    c->next_fence = fence;
    sq->insert_off += ROTHKO_MALI_SUBMIT_PKT_BYTES;
    sq->submitted_fence = fence;
    c->total_submissions++;

    if (stream_vma && stream_bo) {
        if (fence > stream_vma->last_fence) stream_vma->last_fence = fence;
        if (fence > stream_bo->last_fence) stream_bo->last_fence = fence;
    }
    for (uint32_t i = 0; i < ref_bo_count; ++i) {
        RothkoMaliBo *bo = find_bo(c, ref_bo_handles[i], 0);
        if (bo && fence > bo->last_fence) bo->last_fence = fence;
        /* Keep every VMA backing a referenced BO pinned until this fence retires. */
        if (bo) {
            for (uint32_t vi = 0; vi < ROTHKO_MALI_MAX_VMAS; ++vi) {
                RothkoMaliVma *v = &c->vmas[vi];
                if (v->in_use && !v->unmap_pending && v->bo_handle == bo->handle &&
                    fence > v->last_fence) {
                    v->last_fence = fence;
                }
            }
        }
    }

    rep->fence = fence;
    rep->ring_insert_off = sq->insert_off;
    return ROTHKO_MALI_OK;
}

int rothko_mali_complete_and_retire(RothkoMaliClient *c,
                                    uint64_t group_id,
                                    uint32_t subq_idx,
                                    uint64_t completed_fence,
                                    uint64_t new_extract_off,
                                    uint32_t fault_flags,
                                    uint32_t *retired_bos_out,
                                    uint32_t *retired_vmas_out) {
    if (!c) return ROTHKO_MALI_ERR_INVAL;
    RothkoMaliGroup *g = find_group(c, group_id, 1);
    if (!g || subq_idx >= g->subqueue_count) return ROTHKO_MALI_ERR_NOT_FOUND;
    RothkoMaliSubqueue *sq = &g->subq[subq_idx];
    if (completed_fence > sq->submitted_fence ||
        new_extract_off < sq->extract_off || new_extract_off > sq->insert_off) {
        return ROTHKO_MALI_ERR_RANGE;
    }
    if (new_extract_off > sq->extract_off) {
        sq->extract_off = new_extract_off;
    }
    if (completed_fence > sq->completed_fence) {
        sq->completed_fence = completed_fence;
        c->total_completions++;
    }
    if (fault_flags) {
        g->state |= fault_flags;
        if (fault_flags & ROTHKO_MALI_GROUP_STATE_FATAL_FAULT) {
            g->fatal_queues |= (1U << subq_idx);
        }
        c->total_faults++;
    }
    sweep_retires(c, retired_bos_out, retired_vmas_out);
    return ROTHKO_MALI_OK;
}

int rothko_mali_group_get_state(const RothkoMaliClient *c,
                                const RothkoMaliAbiGroupGetState *req,
                                RothkoMaliAbiGroupGetStateReply *rep) {
    if (!c || !req || !rep) return ROTHKO_MALI_ERR_INVAL;
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_GROUPS; ++i) {
        if (c->groups[i].in_use && c->groups[i].group_id == req->group_id) {
            rep->state = c->groups[i].state;
            rep->fatal_queues = c->groups[i].fatal_queues;
            return ROTHKO_MALI_OK;
        }
    }
    return ROTHKO_MALI_ERR_NOT_FOUND;
}

uint64_t rothko_mali_tiler_encode_chunk_ptr(uint64_t next_chunk_va, uint32_t chunk_size) {
    if (next_chunk_va == 0ULL) return 0ULL;
    if ((next_chunk_va & ROTHKO_MALI_PAGE_MASK) != 0ULL ||
        (chunk_size & ROTHKO_MALI_PAGE_MASK) != 0U) {
        return 0ULL;
    }
    uint64_t enc_size = ((uint64_t)(chunk_size >> 12U)) & 0xFFFULL;
    return (next_chunk_va & ~0xFFFULL) | enc_size;
}

int rothko_mali_tiler_heap_create(
    RothkoMaliClient *c,
    void *alloc_ctx,
    int (*alloc_bo)(void *ctx, uint64_t bytes, uint32_t flags, uint32_t align_log2,
                    uint64_t *pa_base_out, void **os_cookie_out,
                    uint64_t (**page_pa_cb_out)(void *, uint64_t)),
    const RothkoMaliAbiTilerHeapCreate *req,
    RothkoMaliAbiTilerHeapCreateReply *rep) {
    if (!c || !req || !rep) return ROTHKO_MALI_ERR_INVAL;
    if (c->closing) return ROTHKO_MALI_ERR_CLOSING;
    if (!alloc_bo) return ROTHKO_MALI_ERR_PERM;
    if (req->chunk_size < ROTHKO_MALI_TILER_CHUNK_MIN ||
        req->chunk_size > ROTHKO_MALI_TILER_CHUNK_MAX ||
        (req->chunk_size & ROTHKO_MALI_PAGE_MASK) != 0U ||
        req->initial_chunks == 0U || req->max_chunks < req->initial_chunks) {
        return ROTHKO_MALI_ERR_INVAL;
    }

    int idx = -1;
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_TILER_HEAPS; ++i) {
        if (!c->tiler_heaps[i].in_use) { idx = (int)i; break; }
    }
    if (idx < 0) return ROTHKO_MALI_ERR_NOMEM;

    uint32_t count = req->initial_chunks;
    if (count > ROTHKO_MALI_TILER_MAX_CHUNKS) count = ROTHKO_MALI_TILER_MAX_CHUNKS;

    const uint64_t ctx_va = ROTHKO_MALI_KERN_TILER_VA_BASE +
                            (uint64_t)idx * ROTHKO_MALI_KERN_TILER_VA_STRIDE;
    const uint64_t first_chunk_va = ctx_va + 0x10000ULL;
    RothkoLpaeAttr nc_rw;
    nc_rw.read = 1U;
    nc_rw.write = 1U;
    nc_rw.exec = 0U;
    nc_rw.share_inner = 0U;
    nc_rw.memattr_idx = ROTHKO_MALI_MEMATTR_IDX_NC;

    uint64_t ctx_pa = 0ULL;
    void *ctx_cookie = NULL;
    uint64_t (*ctx_cb)(void *, uint64_t) = NULL;
    int rc = alloc_bo(alloc_ctx, ROTHKO_MALI_PAGE_SIZE, ROTHKO_MALI_BO_FLAG_WRITE_COMBINE,
                      12U, &ctx_pa, &ctx_cookie, &ctx_cb);
    if (rc != ROTHKO_MALI_OK) return rc;
    uint64_t pa0 = ctx_cb ? ctx_cb(ctx_cookie, 0ULL) : ctx_pa;
    rc = rothko_lpae_map_page(&c->lpae, ctx_va, pa0, nc_rw);
    if (rc != ROTHKO_MALI_OK) {
        if (c->hw.release_bo) c->hw.release_bo(c->hw.ctx, ctx_cookie, ROTHKO_MALI_PAGE_SIZE,
                                               ROTHKO_MALI_BO_FLAG_WRITE_COMBINE);
        return rc;
    }

    void *chunk_cookies[ROTHKO_MALI_TILER_MAX_CHUNKS];
    memset(chunk_cookies, 0, sizeof(chunk_cookies));
    uint32_t allocated_chunks = 0U;
    for (uint32_t ch = 0; ch < count; ++ch) {
        uint64_t ch_pa = 0ULL;
        void *ch_cookie = NULL;
        uint64_t (*ch_cb)(void *, uint64_t) = NULL;
        rc = alloc_bo(alloc_ctx, req->chunk_size, ROTHKO_MALI_BO_FLAG_WRITE_COMBINE,
                      12U, &ch_pa, &ch_cookie, &ch_cb);
        if (rc != ROTHKO_MALI_OK) goto fail_chunks;
        chunk_cookies[ch] = ch_cookie;
        allocated_chunks = ch + 1U;
        uint64_t ch_va = first_chunk_va + (uint64_t)ch * req->chunk_size;
        uint64_t mapped = 0ULL;
        for (; mapped < req->chunk_size; mapped += ROTHKO_MALI_PAGE_SIZE) {
            uint64_t p = ch_cb ? ch_cb(ch_cookie, mapped) : (ch_pa + mapped);
            rc = rothko_lpae_map_page(&c->lpae, ch_va + mapped, p, nc_rw);
            if (rc != ROTHKO_MALI_OK) {
                for (uint64_t u = 0ULL; u < mapped; u += ROTHKO_MALI_PAGE_SIZE) {
                    (void)rothko_lpae_unmap_page(&c->lpae, ch_va + u);
                }
                goto fail_chunks;
            }
        }
    }

    if (!c->hw.write_bo_qword && (c->hw_flags & ROTHKO_MALI_DEV_FLAG_RENDER_EP)) {
        rc = ROTHKO_MALI_ERR_PERM;
        goto fail_mapped;
    }
    if (c->hw.write_bo_qword) {
        /* HEAP_SET points to firmware-owned zeroed context, not a
         * rendering descriptor. NativeMaliMetal builds the latter in its
         * arena using first_heap_chunk_gpu_va. Leave the context page as
         * zeroed by the allocator, including the free list head. */
        for (uint32_t ch = 0; ch < count; ++ch) {
            uint64_t next_va = (ch + 1U < count)
                ? (first_chunk_va + (uint64_t)(ch + 1U) * req->chunk_size)
                : 0ULL;
            uint64_t hdr0 = rothko_mali_tiler_encode_chunk_ptr(next_va, req->chunk_size);
            if (c->hw.write_bo_qword(c->hw.ctx, chunk_cookies[ch], 0ULL, hdr0) != ROTHKO_MALI_OK) {
                rc = ROTHKO_MALI_ERR_FAULT;
                goto fail_mapped;
            }
        }
    }

    if (c->hw.flush_as_tlb) c->hw.flush_as_tlb(c->hw.ctx);

    {
        RothkoMaliTilerHeap *th = &c->tiler_heaps[idx];
        memset(th, 0, sizeof(*th));
        th->handle = ++c->next_tiler_handle;
        th->ctx_gpu_va = ctx_va;
        th->first_chunk_gpu_va = first_chunk_va;
        th->chunk_size = req->chunk_size;
        th->chunk_count = count;
        th->max_chunks = req->max_chunks;
        th->target_in_flight = req->target_in_flight;
        th->ctx_cookie = ctx_cookie;
        for (uint32_t ch = 0; ch < count; ++ch) th->chunk_cookies[ch] = chunk_cookies[ch];
        th->in_use = 1U;

        rep->handle = th->handle;
        rep->tiler_heap_ctx_gpu_va = ctx_va;
        rep->first_heap_chunk_gpu_va = first_chunk_va;
    }
    return ROTHKO_MALI_OK;

fail_mapped:
    for (uint32_t ch = 0; ch < count; ++ch) {
        uint64_t ch_va = first_chunk_va + (uint64_t)ch * req->chunk_size;
        for (uint64_t u = 0ULL; u < req->chunk_size; u += ROTHKO_MALI_PAGE_SIZE) {
            (void)rothko_lpae_unmap_page(&c->lpae, ch_va + u);
        }
    }
    goto release_all;

fail_chunks:
    for (uint32_t ch = 0; ch + 1U < allocated_chunks; ++ch) {
        uint64_t ch_va = first_chunk_va + (uint64_t)ch * req->chunk_size;
        for (uint64_t u = 0ULL; u < req->chunk_size; u += ROTHKO_MALI_PAGE_SIZE) {
            (void)rothko_lpae_unmap_page(&c->lpae, ch_va + u);
        }
    }
release_all:
    (void)rothko_lpae_unmap_page(&c->lpae, ctx_va);
    if (c->hw.release_bo) {
        for (uint32_t ch = 0; ch < allocated_chunks; ++ch) {
            c->hw.release_bo(c->hw.ctx, chunk_cookies[ch], req->chunk_size,
                             ROTHKO_MALI_BO_FLAG_WRITE_COMBINE);
        }
        c->hw.release_bo(c->hw.ctx, ctx_cookie, ROTHKO_MALI_PAGE_SIZE,
                         ROTHKO_MALI_BO_FLAG_WRITE_COMBINE);
    }
    return rc;
}

int rothko_mali_tiler_heap_destroy(RothkoMaliClient *c,
                                   const RothkoMaliAbiTilerHeapDestroy *req) {
    if (!c || !req || req->handle == 0ULL) return ROTHKO_MALI_ERR_INVAL;
    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_TILER_HEAPS; ++i) {
        RothkoMaliTilerHeap *th = &c->tiler_heaps[i];
        if (th->in_use && !th->free_requested && th->handle == req->handle) {
            th->destroy_fence = c->next_fence;
            th->free_requested = 1U;
            sweep_retires(c, NULL, NULL);
            return ROTHKO_MALI_OK;
        }
    }
    return ROTHKO_MALI_ERR_NOT_FOUND;
}

int rothko_mali_read_timestamp(const RothkoMaliClient *c,
                               RothkoMaliAbiTimestampReply *rep) {
    if (!c || !rep) return ROTHKO_MALI_ERR_INVAL;
    memset(rep, 0, sizeof(*rep));
    if (c->hw.read_timestamp) {
        return c->hw.read_timestamp(c->hw.ctx, &rep->timestamp, &rep->latest_flush);
    }
    rep->timestamp = c->total_submissions * 1000ULL + 1ULL;
    rep->latest_flush = (uint32_t)c->total_completions;
    return ROTHKO_MALI_OK;
}

int rothko_mali_client_close(RothkoMaliClient *c) {
    if (!c) return ROTHKO_MALI_ERR_INVAL;
    c->closing = 1U;
    int quarantined = 0;

    for (uint32_t i = 0; i < ROTHKO_MALI_MAX_GROUPS; ++i) {
        RothkoMaliGroup *g = &c->groups[i];
        if (!g->in_use) continue;
        g->destroying = 1U;
        if (g->resident) {
            if (rothko_mali_evict_csg_slot(c, g->csg_slot) != ROTHKO_MALI_OK) {
                quarantined = 1;
                /* Mark all BOs and tiler heaps quarantined so DMA cannot hit freed RAM. */
                for (uint32_t v = 0; v < ROTHKO_MALI_MAX_VMAS; ++v) {
                    if (c->vmas[v].in_use) {
                        RothkoMaliBo *bo = find_bo(c, c->vmas[v].bo_handle, 1);
                        if (bo) bo->quarantined = 1U;
                    }
                }
                for (uint32_t t = 0; t < ROTHKO_MALI_MAX_TILER_HEAPS; ++t) {
                    if (c->tiler_heaps[t].in_use) c->tiler_heaps[t].quarantined = 1U;
                }
            }
        }
        if (g->refcount > 0U && !g->quarantined) {
            rothko_mali_group_release(c, g);
        }
    }

    if (!quarantined) {
        for (uint32_t v = 0; v < ROTHKO_MALI_MAX_VMAS; ++v) {
            if (c->vmas[v].in_use) c->vmas[v].unmap_pending = 1U;
        }
        for (uint32_t b = 0; b < ROTHKO_MALI_MAX_BOS; ++b) {
            if (c->bos[b].in_use) {
                c->bos[b].cpu_map_count = 0U;
                c->bos[b].free_requested = 1U;
            }
        }
        for (uint32_t t = 0; t < ROTHKO_MALI_MAX_TILER_HEAPS; ++t) {
            if (c->tiler_heaps[t].in_use) {
                c->tiler_heaps[t].destroy_fence = c->last_retired_fence;
                c->tiler_heaps[t].free_requested = 1U;
            }
        }
        sweep_retires(c, NULL, NULL);
        rothko_lpae_destroy(&c->lpae);
        return ROTHKO_MALI_OK;
    }
    return ROTHKO_MALI_ERR_QUARANTINE;
}

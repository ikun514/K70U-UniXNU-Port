/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "RothkoMaliCsfDispatch.h"
#include <string.h>

static int check_io(const void *in_buf, size_t in_size, size_t expect_in,
                    void *out_buf, size_t out_size, size_t expect_out) {
    if (in_size != expect_in || out_size != expect_out) return ROTHKO_MALI_ERR_INVAL;
    if (expect_in > 0U && !in_buf) return ROTHKO_MALI_ERR_INVAL;
    if (expect_out > 0U && !out_buf) return ROTHKO_MALI_ERR_INVAL;
    return ROTHKO_MALI_OK;
}

int rothko_mali_dispatch(RothkoMaliClient *c,
                         const RothkoMaliAllocOps *alloc_ops,
                         uint32_t selector,
                         const void *in_buf,
                         size_t in_size,
                         void *out_buf,
                         size_t out_size,
                         size_t *out_written) {
    if (out_written) *out_written = 0U;
    if (!c) return ROTHKO_MALI_ERR_INVAL;

    int rc = ROTHKO_MALI_ERR_INVAL;
    size_t wrote = 0U;

    switch (selector) {
    case ROTHKO_MALI_METHOD_QUERY_DEVICE_INFO: {
        rc = check_io(in_buf, in_size, 0U, out_buf, out_size, sizeof(RothkoMaliAbiDeviceInfo));
        if (rc == ROTHKO_MALI_OK) {
            RothkoMaliAbiDeviceInfo info;
            rothko_mali_query_info(c, &info);
            memcpy(out_buf, &info, sizeof(info));
            wrote = sizeof(info);
        }
        break;
    }
    case ROTHKO_MALI_METHOD_BO_ALLOC: {
        rc = check_io(in_buf, in_size, sizeof(RothkoMaliAbiBoAlloc),
                      out_buf, out_size, sizeof(RothkoMaliAbiBoAllocReply));
        if (rc != ROTHKO_MALI_OK) break;
        if (!alloc_ops || !alloc_ops->alloc_bo) { rc = ROTHKO_MALI_ERR_PERM; break; }
        RothkoMaliAbiBoAlloc req;
        memcpy(&req, in_buf, sizeof(req));
        if (req.align_log2 < 12U || req.align_log2 > 21U ||
            (req.flags & ~ROTHKO_MALI_BO_FLAGS_MASK) ||
            (req.flags & ROTHKO_MALI_BO_FLAG_HOST_IMPORTED)) {
            rc = ROTHKO_MALI_ERR_INVAL;
            break;
        }
        if (req.bytes == 0ULL || (req.bytes & ROTHKO_MALI_PAGE_MASK) != 0ULL ||
            req.bytes > ROTHKO_MALI_MAX_BO_BYTES) {
            rc = ROTHKO_MALI_ERR_UNALIGNED;
            break;
        }
        uint64_t pa_base = 0ULL;
        void *cookie = NULL;
        uint64_t (*page_pa_cb)(void *, uint64_t) = NULL;
        rc = alloc_ops->alloc_bo(alloc_ops->ctx, req.bytes, req.flags, req.align_log2,
                                 &pa_base, &cookie, &page_pa_cb);
        if (rc != ROTHKO_MALI_OK) break;
        RothkoMaliAbiBoAllocReply rep;
        rc = rothko_mali_bo_register(c, req.bytes, req.flags, pa_base, cookie, page_pa_cb, &rep);
        if (rc != ROTHKO_MALI_OK) {
            if (c->hw.release_bo) c->hw.release_bo(c->hw.ctx, cookie, req.bytes, req.flags);
            break;
        }
        memcpy(out_buf, &rep, sizeof(rep));
        wrote = sizeof(rep);
        break;
    }
    case ROTHKO_MALI_METHOD_BO_FREE: {
        rc = check_io(in_buf, in_size, sizeof(RothkoMaliAbiBoFree), out_buf, out_size, 0U);
        if (rc == ROTHKO_MALI_OK) {
            RothkoMaliAbiBoFree req;
            memcpy(&req, in_buf, sizeof(req));
            rc = rothko_mali_bo_free(c, &req);
        }
        break;
    }
    case ROTHKO_MALI_METHOD_BO_CPU_MAP: {
        rc = check_io(in_buf, in_size, sizeof(RothkoMaliAbiBoCpuMap),
                      out_buf, out_size, sizeof(RothkoMaliAbiBoCpuMapReply));
        if (rc == ROTHKO_MALI_OK) {
            RothkoMaliAbiBoCpuMap req;
            RothkoMaliAbiBoCpuMapReply rep;
            memcpy(&req, in_buf, sizeof(req));
            rc = rothko_mali_bo_cpu_map(c, &req, &rep);
            if (rc == ROTHKO_MALI_OK) {
                memcpy(out_buf, &rep, sizeof(rep));
                wrote = sizeof(rep);
            }
        }
        break;
    }
    case ROTHKO_MALI_METHOD_BO_CPU_UNMAP: {
        rc = check_io(in_buf, in_size, sizeof(RothkoMaliAbiBoCpuUnmap), out_buf, out_size, 0U);
        if (rc == ROTHKO_MALI_OK) {
            RothkoMaliAbiBoCpuUnmap req;
            memcpy(&req, in_buf, sizeof(req));
            rc = rothko_mali_bo_cpu_unmap(c, &req);
        }
        break;
    }
    case ROTHKO_MALI_METHOD_VM_MAP: {
        rc = check_io(in_buf, in_size, sizeof(RothkoMaliAbiVmMap),
                      out_buf, out_size, sizeof(RothkoMaliAbiVmMapReply));
        if (rc == ROTHKO_MALI_OK) {
            RothkoMaliAbiVmMap req;
            RothkoMaliAbiVmMapReply rep;
            memcpy(&req, in_buf, sizeof(req));
            rc = rothko_mali_vm_map(c, &req, &rep);
            if (rc == ROTHKO_MALI_OK) {
                memcpy(out_buf, &rep, sizeof(rep));
                wrote = sizeof(rep);
            }
        }
        break;
    }
    case ROTHKO_MALI_METHOD_VM_UNMAP: {
        rc = check_io(in_buf, in_size, sizeof(RothkoMaliAbiVmUnmap), out_buf, out_size, 0U);
        if (rc == ROTHKO_MALI_OK) {
            RothkoMaliAbiVmUnmap req;
            memcpy(&req, in_buf, sizeof(req));
            rc = rothko_mali_vm_unmap(c, &req);
        }
        break;
    }
    case ROTHKO_MALI_METHOD_GET_STATUS: {
        rc = check_io(in_buf, in_size, 0U, out_buf, out_size, sizeof(RothkoMaliAbiStatus));
        if (rc == ROTHKO_MALI_OK) {
            RothkoMaliAbiStatus st;
            rothko_mali_get_status(c, &st);
            memcpy(out_buf, &st, sizeof(st));
            wrote = sizeof(st);
        }
        break;
    }
    case ROTHKO_MALI_METHOD_BO_IMPORT: {
        rc = check_io(in_buf, in_size, sizeof(RothkoMaliAbiBoImport),
                      out_buf, out_size, sizeof(RothkoMaliAbiBoAllocReply));
        if (rc != ROTHKO_MALI_OK) break;
        if (!alloc_ops || !alloc_ops->import_bo) { rc = ROTHKO_MALI_ERR_PERM; break; }
        RothkoMaliAbiBoImport req;
        memcpy(&req, in_buf, sizeof(req));
        if (req.reserved != 0U || req.user_va == 0ULL ||
            (req.user_va & ROTHKO_MALI_PAGE_MASK) != 0ULL ||
            req.bytes == 0ULL || (req.bytes & ROTHKO_MALI_PAGE_MASK) != 0ULL ||
            req.bytes > ROTHKO_MALI_MAX_BO_BYTES ||
            (req.flags & ~ROTHKO_MALI_BO_FLAGS_MASK)) {
            rc = ROTHKO_MALI_ERR_INVAL;
            break;
        }
        uint32_t flags = req.flags | ROTHKO_MALI_BO_FLAG_HOST_IMPORTED;
        uint64_t pa_base = 0ULL;
        void *cookie = NULL;
        uint64_t (*page_pa_cb)(void *, uint64_t) = NULL;
        rc = alloc_ops->import_bo(alloc_ops->ctx, req.user_va, req.bytes, flags,
                                  &pa_base, &cookie, &page_pa_cb);
        if (rc != ROTHKO_MALI_OK) break;
        RothkoMaliAbiBoAllocReply rep;
        rc = rothko_mali_bo_register(c, req.bytes, flags, pa_base, cookie, page_pa_cb, &rep);
        if (rc != ROTHKO_MALI_OK) {
            if (c->hw.release_bo) c->hw.release_bo(c->hw.ctx, cookie, req.bytes, flags);
            break;
        }
        memcpy(out_buf, &rep, sizeof(rep));
        wrote = sizeof(rep);
        break;
    }
    case ROTHKO_MALI_METHOD_GROUP_CREATE: {
        rc = check_io(in_buf, in_size, sizeof(RothkoMaliAbiGroupCreate),
                      out_buf, out_size, sizeof(RothkoMaliAbiGroupCreateReply));
        if (rc == ROTHKO_MALI_OK) {
            RothkoMaliAbiGroupCreate req;
            RothkoMaliAbiGroupCreateReply rep;
            memcpy(&req, in_buf, sizeof(req));
            rc = rothko_mali_group_create(c, &req, &rep);
            if (rc == ROTHKO_MALI_OK) {
                memcpy(out_buf, &rep, sizeof(rep));
                wrote = sizeof(rep);
            }
        }
        break;
    }
    case ROTHKO_MALI_METHOD_GROUP_DESTROY: {
        rc = check_io(in_buf, in_size, sizeof(RothkoMaliAbiGroupDestroy), out_buf, out_size, 0U);
        if (rc == ROTHKO_MALI_OK) {
            RothkoMaliAbiGroupDestroy req;
            memcpy(&req, in_buf, sizeof(req));
            rc = rothko_mali_group_destroy(c, &req);
        }
        break;
    }
    case ROTHKO_MALI_METHOD_GROUP_SUBMIT: {
        rc = check_io(in_buf, in_size, sizeof(RothkoMaliAbiGroupSubmit),
                      out_buf, out_size, sizeof(RothkoMaliAbiGroupSubmitReply));
        if (rc == ROTHKO_MALI_OK) {
            RothkoMaliAbiGroupSubmit req;
            RothkoMaliAbiGroupSubmitReply rep;
            memcpy(&req, in_buf, sizeof(req));
            rc = rothko_mali_group_submit(c, &req, NULL, 0U, &rep);
            if (rc == ROTHKO_MALI_OK) {
                memcpy(out_buf, &rep, sizeof(rep));
                wrote = sizeof(rep);
            }
        }
        break;
    }
    case ROTHKO_MALI_METHOD_GROUP_WAIT: {
        rc = check_io(in_buf, in_size, sizeof(RothkoMaliAbiGroupWait),
                      out_buf, out_size, sizeof(RothkoMaliAbiGroupWaitReply));
        if (rc == ROTHKO_MALI_OK) {
            RothkoMaliAbiGroupWait req;
            memcpy(&req, in_buf, sizeof(req));
            if (req.reserved != 0U) { rc = ROTHKO_MALI_ERR_INVAL; break; }
            RothkoMaliGroup *g = rothko_mali_group_acquire(c, req.group_id);
            if (!g) { rc = ROTHKO_MALI_ERR_NOT_FOUND; break; }
            if (req.subqueue_idx >= g->subqueue_count) {
                rothko_mali_group_release(c, g);
                rc = ROTHKO_MALI_ERR_INVAL;
                break;
            }
            RothkoMaliAbiGroupWaitReply rep;
            rep.completed_fence = g->subq[req.subqueue_idx].completed_fence;
            rep.group_state = g->state;
            rep.reserved = 0U;
            rothko_mali_group_release(c, g);
            memcpy(out_buf, &rep, sizeof(rep));
            wrote = sizeof(rep);
            rc = (rep.completed_fence >= req.fence) ? ROTHKO_MALI_OK : ROTHKO_MALI_ERR_TIMEOUT;
        }
        break;
    }
    case ROTHKO_MALI_METHOD_GROUP_GET_STATE: {
        rc = check_io(in_buf, in_size, sizeof(RothkoMaliAbiGroupGetState),
                      out_buf, out_size, sizeof(RothkoMaliAbiGroupGetStateReply));
        if (rc == ROTHKO_MALI_OK) {
            RothkoMaliAbiGroupGetState req;
            RothkoMaliAbiGroupGetStateReply rep;
            memcpy(&req, in_buf, sizeof(req));
            rc = rothko_mali_group_get_state(c, &req, &rep);
            if (rc == ROTHKO_MALI_OK) {
                memcpy(out_buf, &rep, sizeof(rep));
                wrote = sizeof(rep);
            }
        }
        break;
    }
    case ROTHKO_MALI_METHOD_TILER_HEAP_CREATE: {
        rc = check_io(in_buf, in_size, sizeof(RothkoMaliAbiTilerHeapCreate),
                      out_buf, out_size, sizeof(RothkoMaliAbiTilerHeapCreateReply));
        if (rc != ROTHKO_MALI_OK) break;
        if (!alloc_ops || !alloc_ops->alloc_bo) { rc = ROTHKO_MALI_ERR_PERM; break; }
        RothkoMaliAbiTilerHeapCreate req;
        RothkoMaliAbiTilerHeapCreateReply rep;
        memcpy(&req, in_buf, sizeof(req));
        rc = rothko_mali_tiler_heap_create(c, alloc_ops->ctx, alloc_ops->alloc_bo, &req, &rep);
        if (rc == ROTHKO_MALI_OK) {
            memcpy(out_buf, &rep, sizeof(rep));
            wrote = sizeof(rep);
        }
        break;
    }
    case ROTHKO_MALI_METHOD_TILER_HEAP_DESTROY: {
        rc = check_io(in_buf, in_size, sizeof(RothkoMaliAbiTilerHeapDestroy), out_buf, out_size, 0U);
        if (rc == ROTHKO_MALI_OK) {
            RothkoMaliAbiTilerHeapDestroy req;
            memcpy(&req, in_buf, sizeof(req));
            rc = rothko_mali_tiler_heap_destroy(c, &req);
        }
        break;
    }
    case ROTHKO_MALI_METHOD_READ_TIMESTAMP: {
        rc = check_io(in_buf, in_size, 0U, out_buf, out_size, sizeof(RothkoMaliAbiTimestampReply));
        if (rc == ROTHKO_MALI_OK) {
            RothkoMaliAbiTimestampReply rep;
            rc = rothko_mali_read_timestamp(c, &rep);
            if (rc == ROTHKO_MALI_OK) {
                memcpy(out_buf, &rep, sizeof(rep));
                wrote = sizeof(rep);
            }
        }
        break;
    }
    case ROTHKO_MALI_METHOD_BO_CPU_SYNC: {
        rc = check_io(in_buf, in_size, sizeof(RothkoMaliAbiBoCpuSync), out_buf, out_size, 0U);
        if (rc == ROTHKO_MALI_OK) {
            RothkoMaliAbiBoCpuSync req;
            memcpy(&req, in_buf, sizeof(req));
            rc = rothko_mali_bo_cpu_sync(c, &req);
        }
        break;
    }
    default:
        /* Reject reserved legacy slots (8..11) and unallocated selectors (>22). */
        rc = ROTHKO_MALI_ERR_INVAL;
        break;
    }

    if (out_written) *out_written = wrote;
    return rc;
}

int rothko_csf_v12_emit_marker_sync(uint64_t *dst,
                                    size_t dst_words,
                                    uint64_t shader_base_va,
                                    uint64_t uniform_va,
                                    uint64_t sync_va,
                                    size_t *words_written) {
    if (words_written) *words_written = 0U;
    if (!dst || dst_words < 21U) return ROTHKO_MALI_ERR_RANGE;
    if ((shader_base_va | uniform_va | sync_va) & 7ULL) return ROTHKO_MALI_ERR_UNALIGNED;
    /* move32(r8, uniform_va) encodes a 32-bit uniform VA (r9 holds fau_count << 24). */
    if (uniform_va > 0xFFFFFFFFULL) return ROTHKO_MALI_ERR_RANGE;

    size_t n = 0U;
    dst[n++] = rothko_csf_v12_enable_compute(1ULL);
    dst[n++] = rothko_csf_v12_set_sb_entry(3U, 0U);
    dst[n++] = rothko_csf_v12_move64(0U, 0ULL);
    dst[n++] = rothko_csf_v12_move32(8U, (uint32_t)uniform_va);
    dst[n++] = rothko_csf_v12_move32(9U, 2U << 24U);
    dst[n++] = rothko_csf_v12_move64(16U, shader_base_va + 0x100ULL);
    dst[n++] = rothko_csf_v12_move64(24U, shader_base_va + 0x140ULL);
    for (uint8_t r = 32U; r < 40U; ++r) {
        dst[n++] = rothko_csf_v12_move32(r, r >= 37U ? 1U : 0U);
    }
    dst[n++] = rothko_csf_v12_run_compute(4U, 1U);
    dst[n++] = rothko_csf_v12_wait_sb(8U);
    dst[n++] = rothko_csf_v12_set_sb_entry(3U, 2U);
    dst[n++] = rothko_csf_v12_move64(0U, sync_va);
    dst[n++] = rothko_csf_v12_move64(2U, 1ULL);
    dst[n++] = rothko_csf_v12_sync_add32(2U);

    if (words_written) *words_written = n; /* 21 words = 168 bytes (Compute::basicBytes) */
    return ROTHKO_MALI_OK;
}

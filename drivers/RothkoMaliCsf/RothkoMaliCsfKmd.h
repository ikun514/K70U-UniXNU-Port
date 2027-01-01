/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Platform-independent Phase-1 KMD core for MT6989 Immortalis-G720 (v12).
 *
 * Maps cleanly onto NativeMetal's GpuBackendPrimitives (allocate_or_import,
 * make_gpu_visible, make_cpu_visible, submit, wait, retire) while fixing
 * XringMaliCsf's five critical lifetime/bounds defects:
 *   1. Group refcounting across unlocked submit/wait (no raw-pointer UAF).
 *   2. Per-BO / per-VMA in-flight fence tracking + deferred retire queue.
 *   3. Strict stream_addr/stream_size validation within a live readable VMA.
 *   4. Ring-full returns ROTHKO_MALI_ERR_BUSY (never overwrites unread slots).
 *   5. CSG slot pin + failed-terminate quarantine (never reuses live slot).
 *
 * Concurrency: caller holds its platform mutex around state mutations,
 * releasing it only across wait/submit-doorbell after acquiring a group ref
 * via rothko_mali_group_acquire() / rothko_mali_group_release().
 */
#ifndef ROTHKO_MALI_CSF_KMD_H
#define ROTHKO_MALI_CSF_KMD_H

#include "RothkoMaliCsfABI.h"
#include "RothkoMaliCsfLpae.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROTHKO_MALI_MAX_BOS        64U
#define ROTHKO_MALI_MAX_VMAS       64U
#define ROTHKO_MALI_MAX_GROUPS     8U
#define ROTHKO_MALI_DEFAULT_RING   65536U

typedef struct RothkoMaliBo {
    uint64_t handle;
    uint64_t bytes;
    uint64_t pa_base;         /* representative PA for single-page host/mock tests */
    uint64_t last_fence;      /* highest global fence referencing this BO */
    uint32_t flags;
    uint32_t cpu_map_token;
    uint32_t cpu_map_count;
    uint32_t vm_map_count;
    uint8_t gpu_cache_policy; /* 0 until first successful map, then NC or GPU_WB */
    uint8_t free_requested;
    uint8_t quarantined;
    uint8_t in_use;
    void *os_cookie;
    /* Optional hook for multi-page backing storage: returns 4K-aligned PA at off. */
    uint64_t (*page_pa_cb)(void *os_cookie, uint64_t off);
} RothkoMaliBo;

typedef struct RothkoMaliVma {
    uint64_t gpu_va;
    uint64_t size;
    uint64_t bo_handle;
    uint64_t bo_offset;
    uint64_t last_fence;
    uint32_t flags;
    uint8_t unmap_pending;
    uint8_t in_use;
} RothkoMaliVma;

typedef struct RothkoMaliSubqueue {
    uint64_t insert_off;
    uint64_t extract_off;
    uint64_t submitted_fence;
    uint64_t completed_fence;
    uint32_t ring_bytes;
} RothkoMaliSubqueue;

typedef struct RothkoMaliGroup {
    uint64_t group_id;
    uint32_t subqueue_count;
    uint32_t priority;
    uint64_t compute_core_mask;
    uint32_t ring_bytes;
    uint32_t refcount;
    uint32_t pin_count;
    uint32_t csg_slot;
    uint32_t state;
    uint32_t fatal_queues;
    uint8_t resident;
    uint8_t destroying;
    uint8_t quarantined;
    uint8_t in_use;
    RothkoMaliSubqueue subq[ROTHKO_MALI_GROUP_MAX_SUBQUEUES];
} RothkoMaliGroup;

typedef struct RothkoMaliCsgSlot {
    uint64_t group_id;
    uint32_t pin_count;
    uint8_t occupied;
    uint8_t quarantined;
} RothkoMaliCsgSlot;

typedef struct RothkoMaliTilerHeap {
    uint64_t handle;
    uint64_t ctx_gpu_va;
    uint64_t first_chunk_gpu_va;
    uint64_t destroy_fence;
    uint32_t chunk_size;
    uint32_t chunk_count;
    uint32_t max_chunks;
    uint32_t target_in_flight;
    void *ctx_cookie;
    void *chunk_cookies[ROTHKO_MALI_TILER_MAX_CHUNKS];
    uint8_t free_requested;
    uint8_t quarantined;
    uint8_t in_use;
} RothkoMaliTilerHeap;

typedef struct RothkoMaliHwOps {
    void *ctx;
    /* Release OS backing storage once ref/map/fence barriers are all clear. */
    void (*release_bo)(void *ctx, void *os_cookie, uint64_t bytes, uint32_t flags);
    /* Flush GPU AS TLB after unmap/destroy. */
    void (*flush_as_tlb)(void *ctx);
    /* Flush/invalidate CPU cache for WB/imported BOs on non-coherent MT6989. */
    int (*cache_sync)(void *ctx, void *os_cookie, uint64_t offset, uint64_t size, uint32_t direction);
    /* Enqueue one CSF packet and ring doorbell. Must NOT block on a full ring. */
    int (*enqueue_packet)(void *ctx, uint32_t csg_slot, uint32_t subq_idx,
                          uint64_t ring_off, uint64_t stream_addr, uint32_t stream_size,
                          uint64_t fence, uint32_t latest_flush);
    /* Request firmware CSG STOP+TERMINATE. Return 0 iff firmware ACKed TERMINATE. */
    int (*terminate_csg)(void *ctx, uint32_t csg_slot, uint64_t group_id);
    /* Optional: write a 64-bit word into an allocated BO and clean to PoC (for tiler heap init). */
    int (*write_bo_qword)(void *ctx, void *os_cookie, uint64_t offset, uint64_t value);
    /* Optional: sample 13 MHz hardware timestamp + latest_flush counter. */
    int (*read_timestamp)(void *ctx, uint64_t *ts_out, uint32_t *latest_flush_out);
} RothkoMaliHwOps;

typedef struct RothkoMaliClient {
    RothkoMaliHwOps hw;
    RothkoLpaeCtx lpae;
    RothkoMaliBo bos[ROTHKO_MALI_MAX_BOS];
    RothkoMaliVma vmas[ROTHKO_MALI_MAX_VMAS];
    RothkoMaliGroup groups[ROTHKO_MALI_MAX_GROUPS];
    RothkoMaliCsgSlot slots[ROTHKO_MALI_CSG_SLOT_COUNT];
    RothkoMaliTilerHeap tiler_heaps[ROTHKO_MALI_MAX_TILER_HEAPS];
    uint64_t next_handle;
    uint64_t next_group_id;
    uint64_t next_tiler_handle;
    uint64_t next_fence;
    uint64_t last_retired_fence;
    uint64_t total_submissions;
    uint64_t total_completions;
    uint64_t total_faults;
    uint32_t next_cpu_token;
    uint8_t closing;
    uint8_t hw_flags;
} RothkoMaliClient;

int rothko_mali_init(RothkoMaliClient *c,
                     const RothkoMaliHwOps *hw,
                     const RothkoLpaeOps *lpae_ops,
                     RothkoLpaeTableMeta *meta_storage,
                     uint32_t max_tables,
                     uint8_t hw_flags);

void rothko_mali_query_info(const RothkoMaliClient *c, RothkoMaliAbiDeviceInfo *out);
void rothko_mali_get_status(const RothkoMaliClient *c, RothkoMaliAbiStatus *out);

int rothko_mali_bo_register(RothkoMaliClient *c,
                            uint64_t bytes,
                            uint32_t flags,
                            uint64_t pa_base,
                            void *os_cookie,
                            uint64_t (*page_pa_cb)(void *, uint64_t),
                            RothkoMaliAbiBoAllocReply *rep);

int rothko_mali_bo_free(RothkoMaliClient *c, const RothkoMaliAbiBoFree *req);
int rothko_mali_bo_cpu_map(RothkoMaliClient *c, const RothkoMaliAbiBoCpuMap *req,
                           RothkoMaliAbiBoCpuMapReply *rep);
int rothko_mali_bo_cpu_unmap(RothkoMaliClient *c, const RothkoMaliAbiBoCpuUnmap *req);
int rothko_mali_bo_cpu_sync(RothkoMaliClient *c, const RothkoMaliAbiBoCpuSync *req);

int rothko_mali_vm_map(RothkoMaliClient *c, const RothkoMaliAbiVmMap *req,
                       RothkoMaliAbiVmMapReply *rep);
int rothko_mali_vm_unmap(RothkoMaliClient *c, const RothkoMaliAbiVmUnmap *req);

int rothko_mali_group_create(RothkoMaliClient *c, const RothkoMaliAbiGroupCreate *req,
                             RothkoMaliAbiGroupCreateReply *rep);
RothkoMaliGroup *rothko_mali_group_acquire(RothkoMaliClient *c, uint64_t group_id);
void rothko_mali_group_release(RothkoMaliClient *c, RothkoMaliGroup *grp);
int rothko_mali_group_destroy(RothkoMaliClient *c, const RothkoMaliAbiGroupDestroy *req);
int rothko_mali_group_pin(RothkoMaliClient *c, uint64_t group_id);
int rothko_mali_group_unpin(RothkoMaliClient *c, uint64_t group_id);
int rothko_mali_evict_csg_slot(RothkoMaliClient *c, uint32_t csg_slot);

int rothko_mali_group_submit(RothkoMaliClient *c,
                             const RothkoMaliAbiGroupSubmit *req,
                             const uint64_t *ref_bo_handles,
                             uint32_t ref_bo_count,
                             RothkoMaliAbiGroupSubmitReply *rep);

/* Advance hardware completion for (group_id, subq_idx) using hardware CS_USER_EXTRACT
 * (extract_off) and reclaim safe deferred BOs/VMAs. */
int rothko_mali_complete_and_retire(RothkoMaliClient *c,
                                    uint64_t group_id,
                                    uint32_t subq_idx,
                                    uint64_t completed_fence,
                                    uint64_t new_extract_off,
                                    uint32_t fault_flags,
                                    uint32_t *retired_bos_out,
                                    uint32_t *retired_vmas_out);

int rothko_mali_group_get_state(const RothkoMaliClient *c,
                                const RothkoMaliAbiGroupGetState *req,
                                RothkoMaliAbiGroupGetStateReply *rep);

uint64_t rothko_mali_tiler_encode_chunk_ptr(uint64_t next_chunk_va, uint32_t chunk_size);

int rothko_mali_tiler_heap_create(
    RothkoMaliClient *c,
    void *alloc_ctx,
    int (*alloc_bo)(void *ctx, uint64_t bytes, uint32_t flags, uint32_t align_log2,
                    uint64_t *pa_base_out, void **os_cookie_out,
                    uint64_t (**page_pa_cb_out)(void *, uint64_t)),
    const RothkoMaliAbiTilerHeapCreate *req,
    RothkoMaliAbiTilerHeapCreateReply *rep);

int rothko_mali_tiler_heap_destroy(RothkoMaliClient *c,
                                   const RothkoMaliAbiTilerHeapDestroy *req);

int rothko_mali_read_timestamp(const RothkoMaliClient *c,
                               RothkoMaliAbiTimestampReply *rep);

int rothko_mali_client_close(RothkoMaliClient *c);

#ifdef __cplusplus
}
#endif

#endif /* ROTHKO_MALI_CSF_KMD_H */

/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * RothkoMaliCsf Phase-1 Kernel/User-Client Wire ABI (v1).
 *
 * Target: Redmi K70 Ultra (rothko, MT6989, Immortalis-G720 v12 / CSF 0.3,
 * 4 KiB pages, 48-bit GPU VA, 40-bit PA, non-coherent interconnect).
 *
 * Fixed-size, naturally aligned, little-endian structs with zero pointers.
 * Selector numbers align with the subset of XringMaliCsfABI v2 required by
 * NativeMetal GpuBackendPrimitives (legacy single-queue 8..11 dropped; tiler
 * heap/timestamp/scanout handoff 19..21, 23..24 deferred to Phase 2).
 */
#ifndef ROTHKO_MALI_CSF_ABI_H
#define ROTHKO_MALI_CSF_ABI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Diagnostic conversion limits, per process and per Metal connection. */
#define ROTHKO_MALI_RGHA_STARTUP 8U
#define ROTHKO_MALI_RGHA_EXTRA  32U
#define ROTHKO_MALI_ABI_VERSION          1U
#define ROTHKO_MALI_SERVICE_NAME         "RothkoMaliCsfService"
#define ROTHKO_MALI_ACCELERATOR_NAME     "RothkoCPUDisplay"
#define ROTHKO_MALI_METAL_CONNECT        0x4147U
#define ROTHKO_MALI_PAGE_SIZE            4096U
#define ROTHKO_MALI_DEFAULT_RING         65536U

/* CSF consumes a power-of-two span, even for a partial final page. */
static inline uint32_t rothko_mali_stream_span(uint32_t bytes) {
    if (!bytes || bytes > ROTHKO_MALI_DEFAULT_RING || (bytes & 7U)) return 0U;
    uint32_t span = ROTHKO_MALI_PAGE_SIZE;
    while (span < bytes) span <<= 1;
    /* F46ew/ex/fv stopped in the final cache line of 16/8/4 KiB rings.
     * Only advertise a larger ring when group_submit can validate the
     * entire new span against one VMA. Keep the real insert unchanged. */
    if (span < ROTHKO_MALI_DEFAULT_RING && span - bytes < 64U) span <<= 1;
    return span;
}
#define ROTHKO_MALI_PAGE_MASK            ((uint64_t)(ROTHKO_MALI_PAGE_SIZE - 1U))

/* Verified MT6989 / G720 hardware constants (kits/rothko/{BoardMeters,CsfAs0,CsfLayout}.h) */
#define ROTHKO_MALI_GPU_ID_G720          0xC8700008U
#define ROTHKO_MALI_GPU_VARIANT_G720     4U
#define ROTHKO_MALI_GPU_ARCH_V12         12U
#define ROTHKO_MALI_GPU_PHYS_BASE        0x13000000ULL
#define ROTHKO_MALI_AS_BASE_OFFSET       0x2000ULL
#define ROTHKO_MALI_DB_BASE_OFFSET       0x80000ULL /* TODO: verify MT6989 DB stride before MMIO wire-up */
#define ROTHKO_MALI_FW_BYTES             303104U
#define ROTHKO_MALI_SHARED_VA_BASE       0x04000000ULL
#define ROTHKO_MALI_SHARED_VA_END        0x0400C000ULL
#define ROTHKO_MALI_TIMESTAMP_HZ         13000000ULL

/* MT6989 AS0 MEMATTR (CsfAs0.h): [0] = WB (0x88), [1] = NC (0x4C).
 * NEVER copy XringMaliCsf's index 5: slot 5 in 0x4C88 is 0x00 (Device-nGnRnE). */
#define ROTHKO_MALI_MEMATTR_REG          0x4C88ULL
#define ROTHKO_MALI_MEMATTR_IDX_WB       0U
#define ROTHKO_MALI_MEMATTR_IDX_NC       1U
#define ROTHKO_MALI_AS_TRANSCFG          0x420001C6ULL /* (1<<30)|(2<<24)|((55-48)<<6)|6 */

#define ROTHKO_MALI_VA_BITS              48U
#define ROTHKO_MALI_PA_BITS              40U
/* Start user GPU VAs above MT6989 CSF 0.3 FW (0x00800000), shared (0x04000000),
 * CSG0 (0x04010000), and lab arena (0x08010000..0x08040000) windows. */
#define ROTHKO_MALI_USER_VA_MIN          0x0000000010000000ULL /* 256 MiB CSF guard */
#define ROTHKO_MALI_USER_VA_MAX          0x0000FC0000000000ULL
#define ROTHKO_MALI_KERN_TILER_VA_BASE   0x0000FC0000000000ULL
#define ROTHKO_MALI_KERN_TILER_VA_STRIDE 0x0000000010000000ULL /* 256 MiB per tiler heap */
#define ROTHKO_MALI_KERN_GROUP_VA_BASE   0x0000FE0000000000ULL
#define ROTHKO_MALI_TILER_CHUNK_MIN      (128U * 1024U)
#define ROTHKO_MALI_TILER_CHUNK_MAX      (8U * 1024U * 1024U)
#define ROTHKO_MALI_TILER_MAX_CHUNKS     8U
#define ROTHKO_MALI_MAX_TILER_HEAPS      4U
#define ROTHKO_MALI_MAX_BO_BYTES         (128ULL * 1024ULL * 1024ULL) /* sized for 7.5 GiB XNU window */
#define ROTHKO_MALI_GROUP_MAX_SUBQUEUES  4U
#define ROTHKO_MALI_CSG_SLOT_COUNT       8U
#define ROTHKO_MALI_FENCE_SLOT_BYTES     64U
#define ROTHKO_MALI_SUBMIT_PKT_BYTES     32U /* conservative 64-bit aligned CSF packet slot */
#define ROTHKO_MALI_MAX_CORES_MASK       0x007700BBULL /* verified MT6989 G720 12-core mask */

/* Phase-1 error codes (platform-independent; map to IOReturn at IOUserClient edge) */
enum {
    ROTHKO_MALI_OK             = 0,
    ROTHKO_MALI_ERR_INVAL      = -1,
    ROTHKO_MALI_ERR_UNALIGNED  = -2,
    ROTHKO_MALI_ERR_RANGE      = -3,
    ROTHKO_MALI_ERR_NOMEM      = -4,
    ROTHKO_MALI_ERR_NOT_FOUND  = -5,
    ROTHKO_MALI_ERR_EXISTS     = -6,
    ROTHKO_MALI_ERR_BUSY       = -7,
    ROTHKO_MALI_ERR_PERM       = -8,
    ROTHKO_MALI_ERR_TIMEOUT    = -9,
    ROTHKO_MALI_ERR_FAULT      = -10,
    ROTHKO_MALI_ERR_CLOSING    = -11,
    ROTHKO_MALI_ERR_QUARANTINE = -12
};

/* External method selectors (18 active Phase-1/2 selectors; 8..11 & 23..24 reserved) */
enum {
    ROTHKO_MALI_METHOD_QUERY_DEVICE_INFO  = 1U,
    ROTHKO_MALI_METHOD_BO_ALLOC           = 2U,
    ROTHKO_MALI_METHOD_BO_FREE            = 3U,
    ROTHKO_MALI_METHOD_BO_CPU_MAP         = 4U,
    ROTHKO_MALI_METHOD_BO_CPU_UNMAP       = 5U,
    ROTHKO_MALI_METHOD_VM_MAP             = 6U,
    ROTHKO_MALI_METHOD_VM_UNMAP           = 7U,
    ROTHKO_MALI_METHOD_GET_STATUS         = 12U,
    ROTHKO_MALI_METHOD_BO_IMPORT          = 13U,
    ROTHKO_MALI_METHOD_GROUP_CREATE       = 14U,
    ROTHKO_MALI_METHOD_GROUP_DESTROY      = 15U,
    ROTHKO_MALI_METHOD_GROUP_SUBMIT       = 16U,
    ROTHKO_MALI_METHOD_GROUP_WAIT         = 17U,
    ROTHKO_MALI_METHOD_GROUP_GET_STATE    = 18U,
    ROTHKO_MALI_METHOD_TILER_HEAP_CREATE  = 19U,
    ROTHKO_MALI_METHOD_TILER_HEAP_DESTROY = 20U,
    ROTHKO_MALI_METHOD_READ_TIMESTAMP     = 21U,
    ROTHKO_MALI_METHOD_BO_CPU_SYNC        = 22U,
    ROTHKO_MALI_METHOD_MAX                = 22U
};

/* Device feature flags */
enum {
    ROTHKO_MALI_DEV_FLAG_HW_LIVE      = (1U << 0),
    ROTHKO_MALI_DEV_FLAG_MCU_READY    = (1U << 1),
    ROTHKO_MALI_DEV_FLAG_NON_COHERENT = (1U << 2),
    ROTHKO_MALI_DEV_FLAG_HOST_IMPORT  = (1U << 3),
    ROTHKO_MALI_DEV_FLAG_TILER_HEAP   = (1U << 4),
    ROTHKO_MALI_DEV_FLAG_TIMESTAMP    = (1U << 5),
    ROTHKO_MALI_DEV_FLAG_GPU_WB       = (1U << 6),
    ROTHKO_MALI_DEV_FLAG_RENDER_EP    = (1U << 7)
};

/* BO flags */
enum {
    ROTHKO_MALI_BO_FLAG_CONTIGUOUS    = (1U << 0),
    ROTHKO_MALI_BO_FLAG_WRITE_COMBINE = (1U << 1),
    ROTHKO_MALI_BO_FLAG_EXEC          = (1U << 2),
    ROTHKO_MALI_BO_FLAG_HOST_IMPORTED = (1U << 3),
    ROTHKO_MALI_BO_FLAGS_MASK         = 0x0FU
};

/* VM mapping flags */
enum {
    ROTHKO_MALI_VM_FLAG_READ          = (1U << 0),
    ROTHKO_MALI_VM_FLAG_WRITE         = (1U << 1),
    ROTHKO_MALI_VM_FLAG_EXEC          = (1U << 2),
    ROTHKO_MALI_VM_FLAG_NON_CACHEABLE = (1U << 3),
    /* Opt-in, driver-owned non-executable data only. CPU sync remains mandatory. */
    ROTHKO_MALI_VM_FLAG_GPU_WB        = (1U << 4),
    ROTHKO_MALI_VM_FLAGS_MASK         = 0x1FU
};

/* Submit flags */
enum {
    ROTHKO_MALI_SUBMIT_FLAG_WAIT_SYNC = (1U << 0),
    ROTHKO_MALI_SUBMIT_FLAG_RENDER    = (1U << 1),
    ROTHKO_MALI_SUBMIT_FLAGS_MASK     = 0x03U
};

/* Group state flags */
enum {
    ROTHKO_MALI_GROUP_STATE_OK          = 0U,
    ROTHKO_MALI_GROUP_STATE_TIMEDOUT    = (1U << 0),
    ROTHKO_MALI_GROUP_STATE_FATAL_FAULT = (1U << 1),
    ROTHKO_MALI_GROUP_STATE_QUARANTINED = (1U << 2)
};

/* Cache sync direction (required on MT6989 COHERENCY_NONE for WB / imported BOs) */
enum {
    ROTHKO_MALI_SYNC_TO_DEVICE   = 0U,
    ROTHKO_MALI_SYNC_FROM_DEVICE = 1U
};

typedef struct RothkoMaliAbiDeviceInfo {
    uint32_t abi_version;
    uint32_t gpu_id;
    uint32_t gpu_variant;
    uint32_t arch;
    uint32_t page_size;
    uint32_t va_bits;
    uint32_t pa_bits;
    uint32_t flags;
    uint64_t shader_present;
    uint64_t va_start;
    uint64_t va_size;
    uint64_t max_bo_bytes;
    uint64_t timestamp_frequency;
    uint32_t cs_reg_count;
    uint32_t max_subqueues;
    uint32_t csg_slots;
    uint32_t memattr_nc_idx;
} RothkoMaliAbiDeviceInfo;

typedef struct RothkoMaliAbiBoAlloc {
    uint64_t bytes;
    uint32_t flags;
    uint32_t align_log2; /* 12..21 */
} RothkoMaliAbiBoAlloc;

typedef struct RothkoMaliAbiBoAllocReply {
    uint64_t handle;
    uint64_t bytes;
} RothkoMaliAbiBoAllocReply;

typedef struct RothkoMaliAbiBoImport {
    uint64_t user_va;
    uint64_t bytes;
    uint32_t flags;
    uint32_t reserved;
} RothkoMaliAbiBoImport;

typedef struct RothkoMaliAbiBoFree {
    uint64_t handle;
} RothkoMaliAbiBoFree;

typedef struct RothkoMaliAbiBoCpuMap {
    uint64_t handle;
} RothkoMaliAbiBoCpuMap;

typedef struct RothkoMaliAbiBoCpuMapReply {
    uint32_t token;
    uint32_t reserved;
    uint64_t bytes;
} RothkoMaliAbiBoCpuMapReply;

typedef struct RothkoMaliAbiBoCpuUnmap {
    uint64_t handle;
    uint32_t token;
    uint32_t reserved;
} RothkoMaliAbiBoCpuUnmap;

// XNU timed display lab only. No pointer or user-specified mapping.
// The foreground client can offer its own packed BO after GROUP_WAIT.
#define ROTHKO_MALI_RGHA_OFFER 0x5247U
#define ROTHKO_MALI_ICON_COUNTS 0x4943U
#define ROTHKO_MALI_ICON_V1_WORDS 48U
#define ROTHKO_MALI_ICON_V2_WORDS 56U
#define ROTHKO_MALI_ICON_V3_WORDS 72U
#define ROTHKO_MALI_ICON_V4_WORDS 88U
#define ROTHKO_MALI_ICON_WORDS 92U
typedef struct RothkoMaliAbiRghaOffer {
    uint64_t handle;
    uint32_t stage;
    uint32_t pitch;
} RothkoMaliAbiRghaOffer;

typedef struct RothkoMaliAbiBoCpuSync {
    uint64_t handle;
    uint64_t offset;
    uint64_t size;
    uint32_t direction;
    uint32_t reserved;
} RothkoMaliAbiBoCpuSync;

typedef struct RothkoMaliAbiVmMap {
    uint64_t handle;
    uint64_t gpu_va;
    uint64_t size;
    uint64_t bo_offset;
    uint32_t flags;
    uint32_t reserved;
} RothkoMaliAbiVmMap;

typedef struct RothkoMaliAbiVmMapReply {
    uint64_t gpu_va;
} RothkoMaliAbiVmMapReply;

typedef struct RothkoMaliAbiVmUnmap {
    uint64_t gpu_va;
    uint64_t size;
} RothkoMaliAbiVmUnmap;

typedef struct RothkoMaliAbiStatus {
    uint64_t submissions;
    uint64_t completions;
    uint64_t faults;
    uint32_t quarantined_slots;
    uint32_t deferred_retires;
} RothkoMaliAbiStatus;

typedef struct RothkoMaliAbiGroupCreate {
    uint32_t subqueue_count;
    uint32_t priority;
    uint64_t compute_core_mask; /* zero selects all, otherwise a subset of shader_present */
    uint32_t ring_bytes; /* 0 -> default 65536, else 4096..65536 power of 2 */
    uint32_t reserved;
} RothkoMaliAbiGroupCreate;

typedef struct RothkoMaliAbiGroupCreateReply {
    uint64_t group_id;
    uint64_t fence_gpu_va;
    uint64_t fence_bytes;
    uint32_t subqueue_count;
    uint32_t reserved;
} RothkoMaliAbiGroupCreateReply;

typedef struct RothkoMaliAbiGroupDestroy {
    uint64_t group_id;
} RothkoMaliAbiGroupDestroy;

typedef struct RothkoMaliAbiGroupSubmit {
    uint64_t group_id;
    uint64_t stream_addr;
    uint32_t stream_size;
    uint32_t subqueue_idx;
    uint32_t latest_flush;
    uint32_t flags;
} RothkoMaliAbiGroupSubmit;

typedef struct RothkoMaliAbiGroupSubmitReply {
    uint64_t fence;
    uint64_t ring_insert_off;
} RothkoMaliAbiGroupSubmitReply;

typedef struct RothkoMaliAbiGroupWait {
    uint64_t group_id;
    uint64_t fence;
    uint64_t timeout_ns;
    uint32_t subqueue_idx;
    uint32_t reserved;
} RothkoMaliAbiGroupWait;

typedef struct RothkoMaliAbiGroupWaitReply {
    uint64_t completed_fence;
    uint32_t group_state;
    uint32_t reserved;
} RothkoMaliAbiGroupWaitReply;

typedef struct RothkoMaliAbiGroupGetState {
    uint64_t group_id;
} RothkoMaliAbiGroupGetState;

typedef struct RothkoMaliAbiGroupGetStateReply {
    uint32_t state;
    uint32_t fatal_queues;
} RothkoMaliAbiGroupGetStateReply;

typedef struct RothkoMaliAbiTilerHeapCreate {
    uint32_t chunk_size;        /* 128 KiB..8 MiB, 4 KiB-aligned */
    uint32_t initial_chunks;    /* >= 1 (clamped to ROTHKO_MALI_TILER_MAX_CHUNKS) */
    uint32_t max_chunks;        /* >= initial_chunks */
    uint32_t target_in_flight;
} RothkoMaliAbiTilerHeapCreate;

typedef struct RothkoMaliAbiTilerHeapCreateReply {
    uint64_t handle;
    uint64_t tiler_heap_ctx_gpu_va;
    uint64_t first_heap_chunk_gpu_va;
} RothkoMaliAbiTilerHeapCreateReply;

typedef struct RothkoMaliAbiTilerHeapDestroy {
    uint64_t handle;
} RothkoMaliAbiTilerHeapDestroy;

typedef struct RothkoMaliAbiTimestampReply {
    uint64_t timestamp;
    uint32_t latest_flush;
    uint32_t reserved;
} RothkoMaliAbiTimestampReply;

#if defined(__cplusplus)
#define ROTHKO_MALI_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define ROTHKO_MALI_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#else
#define ROTHKO_MALI_STATIC_ASSERT(cond, msg)
#endif

ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiDeviceInfo) == 88, "DeviceInfo size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiBoAlloc) == 16, "BoAlloc size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiBoAllocReply) == 16, "BoAllocReply size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiBoImport) == 24, "BoImport size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiBoFree) == 8, "BoFree size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiBoCpuMap) == 8, "BoCpuMap size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiBoCpuMapReply) == 16, "BoCpuMapReply size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiBoCpuUnmap) == 16, "BoCpuUnmap size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiBoCpuSync) == 32, "BoCpuSync size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiVmMap) == 40, "VmMap size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiVmMapReply) == 8, "VmMapReply size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiVmUnmap) == 16, "VmUnmap size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiStatus) == 32, "Status size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiGroupCreate) == 24, "GroupCreate size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiGroupCreateReply) == 32, "GroupCreateReply size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiGroupDestroy) == 8, "GroupDestroy size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiGroupSubmit) == 32, "GroupSubmit size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiGroupSubmitReply) == 16, "GroupSubmitReply size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiGroupWait) == 32, "GroupWait size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiGroupWaitReply) == 16, "GroupWaitReply size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiGroupGetState) == 8, "GroupGetState size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiGroupGetStateReply) == 8, "GroupGetStateReply size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiTilerHeapCreate) == 16, "TilerHeapCreate size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiTilerHeapCreateReply) == 24, "TilerHeapCreateReply size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiTilerHeapDestroy) == 8, "TilerHeapDestroy size");
ROTHKO_MALI_STATIC_ASSERT(sizeof(RothkoMaliAbiTimestampReply) == 16, "TimestampReply size");

#ifdef __cplusplus
}
#endif

#endif /* ROTHKO_MALI_CSF_ABI_H */

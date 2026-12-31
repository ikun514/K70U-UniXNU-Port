// SPDX-License-Identifier: BSD-2-Clause-Patent
// Phase-1 C++17 client wrapper implementing NativeMetal's six GpuBackendPrimitives
// directly over the RothkoMaliCsf v1 15-selector wire dispatcher (rothko_mali_dispatch).
//
// Zero IOKit dependency here: callers inject a TransportFn that calls either
// rothko_mali_dispatch() directly (host loopback TDD) or IOConnectCallStructMethod()
// (on-device XNU Phase-2). Enforces MT6989 COHERENCY_NONE cache sync ordering.
#pragma once

#include "RothkoMaliCsfABI.h"
#include "RothkoMaliCsfDispatch.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rothko::mali {

struct GpuBuffer {
    uint64_t handle = 0;
    uint64_t gpu_va = 0;
    uint64_t bytes = 0;
    uint32_t cpu_token = 0;
    uint32_t vm_flags = 0;
    bool write_combine = false;
    bool imported = false;
};

struct TransportResult {
    int rc = ROTHKO_MALI_ERR_INVAL;
    size_t written = 0;
};

// Matches IOConnectCallStructMethod semantics: fixed input/output structs, no pointers.
class ITransport {
public:
    virtual ~ITransport() = default;
    virtual TransportResult call(uint32_t selector,
                                 const void *in_buf, size_t in_size,
                                 void *out_buf, size_t out_size) = 0;
};

// Host loopback transport calling rothko_mali_dispatch() directly in-process.
class LoopbackTransport final : public ITransport {
    RothkoMaliClient *client_;
    const RothkoMaliAllocOps *alloc_;
public:
    LoopbackTransport(RothkoMaliClient *client, const RothkoMaliAllocOps *alloc)
        : client_(client), alloc_(alloc) {}

    TransportResult call(uint32_t selector,
                         const void *in_buf, size_t in_size,
                         void *out_buf, size_t out_size) override {
        TransportResult r{};
        r.rc = rothko_mali_dispatch(client_, alloc_, selector,
                                    in_buf, in_size, out_buf, out_size, &r.written);
        return r;
    }
};

// Six-primitive client mapped to NativeMetal::GpuBackendPrimitives:
//   1. allocate_or_import()  -> BO_ALLOC / BO_IMPORT + VM_MAP (4 KiB, NC index 1)
//   2. make_gpu_visible()    -> BO_CPU_SYNC(TO_DEVICE) for WB/imported BOs
//   3. make_cpu_visible()    -> BO_CPU_SYNC(FROM_DEVICE) for WB/imported BOs
//   4. submit()              -> GROUP_SUBMIT (returns typed monotonic fence)
//   5. wait()                -> GROUP_WAIT
//   6. retire()              -> VM_UNMAP + BO_FREE (KMD defers until fence retires)
class Phase1Client {
    ITransport &tr_;
    RothkoMaliAbiDeviceInfo info_{};
    uint64_t group_id_ = 0;
    uint64_t next_va_ = ROTHKO_MALI_USER_VA_MIN;
    uint64_t wc_skipped_syncs_ = 0;
    uint64_t issued_syncs_ = 0;

    static uint64_t align_up_4k(uint64_t n) {
        return (n + ROTHKO_MALI_PAGE_MASK) & ~ROTHKO_MALI_PAGE_MASK;
    }

public:
    explicit Phase1Client(ITransport &tr) : tr_(tr) {}

    const RothkoMaliAbiDeviceInfo &device_info() const { return info_; }
    uint64_t group_id() const { return group_id_; }
    uint64_t wc_skipped_syncs() const { return wc_skipped_syncs_; }
    uint64_t issued_syncs() const { return issued_syncs_; }

    int open(uint32_t subqueues = 2U, uint32_t ring_bytes = 4096U) {
        auto r = tr_.call(ROTHKO_MALI_METHOD_QUERY_DEVICE_INFO,
                          nullptr, 0U, &info_, sizeof(info_));
        if (r.rc != ROTHKO_MALI_OK || r.written != sizeof(info_)) return ROTHKO_MALI_ERR_INVAL;
        if (info_.abi_version != ROTHKO_MALI_ABI_VERSION ||
            info_.gpu_id != ROTHKO_MALI_GPU_ID_G720 ||
            info_.arch != ROTHKO_MALI_GPU_ARCH_V12 ||
            info_.page_size != ROTHKO_MALI_PAGE_SIZE ||
            info_.memattr_nc_idx != ROTHKO_MALI_MEMATTR_IDX_NC) {
            return ROTHKO_MALI_ERR_FAULT;
        }
        RothkoMaliAbiGroupCreate gc{ subqueues, 0U, 0ULL, ring_bytes, 0U };
        RothkoMaliAbiGroupCreateReply gcr{};
        auto gr = tr_.call(ROTHKO_MALI_METHOD_GROUP_CREATE,
                           &gc, sizeof(gc), &gcr, sizeof(gcr));
        if (gr.rc != ROTHKO_MALI_OK || gr.written != sizeof(gcr)) return gr.rc;
        group_id_ = gcr.group_id;
        return ROTHKO_MALI_OK;
    }

    int close_group() {
        if (!group_id_) return ROTHKO_MALI_OK;
        RothkoMaliAbiGroupDestroy gd{ group_id_ };
        auto r = tr_.call(ROTHKO_MALI_METHOD_GROUP_DESTROY, &gd, sizeof(gd), nullptr, 0U);
        if (r.rc == ROTHKO_MALI_OK) group_id_ = 0;
        return r.rc;
    }

    // 1. allocate_or_import
    int allocate_and_map(uint64_t bytes, uint32_t bo_flags, uint32_t vm_flags, GpuBuffer &out) {
        out = {};
        if (bytes == 0ULL || (bytes & ROTHKO_MALI_PAGE_MASK) != 0ULL) return ROTHKO_MALI_ERR_UNALIGNED;
        if (bo_flags & ROTHKO_MALI_BO_FLAG_HOST_IMPORTED) return ROTHKO_MALI_ERR_INVAL;
        RothkoMaliAbiBoAlloc req{ bytes, bo_flags, 12U };
        RothkoMaliAbiBoAllocReply rep{};
        auto ar = tr_.call(ROTHKO_MALI_METHOD_BO_ALLOC, &req, sizeof(req), &rep, sizeof(rep));
        if (ar.rc != ROTHKO_MALI_OK || ar.written != sizeof(rep)) return ar.rc;

        const uint64_t gpu_va = next_va_;
        const uint64_t span = align_up_4k(bytes);
        if (gpu_va > ROTHKO_MALI_USER_VA_MAX || span > ROTHKO_MALI_USER_VA_MAX - gpu_va) {
            RothkoMaliAbiBoFree fr{ rep.handle };
            (void)tr_.call(ROTHKO_MALI_METHOD_BO_FREE, &fr, sizeof(fr), nullptr, 0U);
            return ROTHKO_MALI_ERR_RANGE;
        }
        RothkoMaliAbiVmMap vm{ rep.handle, gpu_va, bytes, 0ULL,
                               vm_flags | ROTHKO_MALI_VM_FLAG_NON_CACHEABLE, 0U };
        RothkoMaliAbiVmMapReply vmr{};
        auto mr = tr_.call(ROTHKO_MALI_METHOD_VM_MAP, &vm, sizeof(vm), &vmr, sizeof(vmr));
        if (mr.rc != ROTHKO_MALI_OK || mr.written != sizeof(vmr)) {
            RothkoMaliAbiBoFree fr{ rep.handle };
            (void)tr_.call(ROTHKO_MALI_METHOD_BO_FREE, &fr, sizeof(fr), nullptr, 0U);
            return mr.rc;
        }
        next_va_ = gpu_va + span;
        out.handle = rep.handle;
        out.gpu_va = vmr.gpu_va;
        out.bytes = rep.bytes;
        out.vm_flags = vm.flags;
        out.write_combine = (bo_flags & ROTHKO_MALI_BO_FLAG_WRITE_COMBINE) != 0U;
        out.imported = false;
        return ROTHKO_MALI_OK;
    }

    int import_and_map(uint64_t user_va, uint64_t bytes, uint32_t vm_flags, GpuBuffer &out) {
        out = {};
        RothkoMaliAbiBoImport req{ user_va, bytes, 0U, 0U };
        RothkoMaliAbiBoAllocReply rep{};
        auto ar = tr_.call(ROTHKO_MALI_METHOD_BO_IMPORT, &req, sizeof(req), &rep, sizeof(rep));
        if (ar.rc != ROTHKO_MALI_OK || ar.written != sizeof(rep)) return ar.rc;

        const uint64_t gpu_va = next_va_;
        const uint64_t span = align_up_4k(bytes);
        if (gpu_va > ROTHKO_MALI_USER_VA_MAX || span > ROTHKO_MALI_USER_VA_MAX - gpu_va) {
            RothkoMaliAbiBoFree fr{ rep.handle };
            (void)tr_.call(ROTHKO_MALI_METHOD_BO_FREE, &fr, sizeof(fr), nullptr, 0U);
            return ROTHKO_MALI_ERR_RANGE;
        }
        RothkoMaliAbiVmMap vm{ rep.handle, gpu_va, bytes, 0ULL,
                               vm_flags | ROTHKO_MALI_VM_FLAG_NON_CACHEABLE, 0U };
        RothkoMaliAbiVmMapReply vmr{};
        auto mr = tr_.call(ROTHKO_MALI_METHOD_VM_MAP, &vm, sizeof(vm), &vmr, sizeof(vmr));
        if (mr.rc != ROTHKO_MALI_OK || mr.written != sizeof(vmr)) {
            RothkoMaliAbiBoFree fr{ rep.handle };
            (void)tr_.call(ROTHKO_MALI_METHOD_BO_FREE, &fr, sizeof(fr), nullptr, 0U);
            return mr.rc;
        }
        next_va_ = gpu_va + span;
        out.handle = rep.handle;
        out.gpu_va = vmr.gpu_va;
        out.bytes = rep.bytes;
        out.vm_flags = vm.flags;
        out.write_combine = false;
        out.imported = true;
        return ROTHKO_MALI_OK;
    }

    // 2. make_gpu_visible (COHERENCY_NONE: always sync WB / imported BOs)
    int make_gpu_visible(const GpuBuffer &bo, uint64_t offset = 0ULL, uint64_t size = 0ULL) {
        if (!bo.handle) return ROTHKO_MALI_ERR_INVAL;
        if (bo.write_combine && !bo.imported) {
#if defined(__aarch64__)
            __asm__ volatile("dsb oshst" ::: "memory");
#endif
            wc_skipped_syncs_++;
            return ROTHKO_MALI_OK;
        }
        const uint64_t sz = size ? size : (bo.bytes - offset);
        RothkoMaliAbiBoCpuSync req{ bo.handle, offset, sz, ROTHKO_MALI_SYNC_TO_DEVICE, 0U };
        auto r = tr_.call(ROTHKO_MALI_METHOD_BO_CPU_SYNC, &req, sizeof(req), nullptr, 0U);
        if (r.rc == ROTHKO_MALI_OK) issued_syncs_++;
        return r.rc;
    }

    // 3. make_cpu_visible (COHERENCY_NONE: always sync WB / imported BOs)
    int make_cpu_visible(const GpuBuffer &bo, uint64_t offset = 0ULL, uint64_t size = 0ULL) {
        if (!bo.handle) return ROTHKO_MALI_ERR_INVAL;
        if (bo.write_combine && !bo.imported) {
#if defined(__aarch64__)
            __asm__ volatile("dmb osh" ::: "memory");
#endif
            wc_skipped_syncs_++;
            return ROTHKO_MALI_OK;
        }
        const uint64_t sz = size ? size : (bo.bytes - offset);
        RothkoMaliAbiBoCpuSync req{ bo.handle, offset, sz, ROTHKO_MALI_SYNC_FROM_DEVICE, 0U };
        auto r = tr_.call(ROTHKO_MALI_METHOD_BO_CPU_SYNC, &req, sizeof(req), nullptr, 0U);
        if (r.rc == ROTHKO_MALI_OK) issued_syncs_++;
        return r.rc;
    }

    // 4. submit
    int submit(uint32_t subq_idx, uint64_t stream_addr, uint32_t stream_size,
               uint32_t latest_flush, uint64_t &fence_out) {
        fence_out = 0;
        if (!group_id_) return ROTHKO_MALI_ERR_INVAL;
        RothkoMaliAbiGroupSubmit req{ group_id_, stream_addr, stream_size, subq_idx, latest_flush, 0U };
        RothkoMaliAbiGroupSubmitReply rep{};
        auto r = tr_.call(ROTHKO_MALI_METHOD_GROUP_SUBMIT, &req, sizeof(req), &rep, sizeof(rep));
        if (r.rc != ROTHKO_MALI_OK || r.written != sizeof(rep)) return r.rc;
        fence_out = rep.fence;
        return ROTHKO_MALI_OK;
    }

    // 5. wait
    int wait(uint32_t subq_idx, uint64_t fence, uint64_t timeout_ns, uint64_t &completed_out) {
        completed_out = 0;
        if (!group_id_) return ROTHKO_MALI_ERR_INVAL;
        RothkoMaliAbiGroupWait req{ group_id_, fence, timeout_ns, subq_idx, 0U };
        RothkoMaliAbiGroupWaitReply rep{};
        auto r = tr_.call(ROTHKO_MALI_METHOD_GROUP_WAIT, &req, sizeof(req), &rep, sizeof(rep));
        if (r.written == sizeof(rep)) completed_out = rep.completed_fence;
        return r.rc;
    }

    // 6. retire (safe to call while fence is in flight; KMD defers actual reclamation)
    int retire(GpuBuffer &bo) {
        if (!bo.handle) return ROTHKO_MALI_OK;
        RothkoMaliAbiVmUnmap unm{ bo.gpu_va, bo.bytes };
        auto ur = tr_.call(ROTHKO_MALI_METHOD_VM_UNMAP, &unm, sizeof(unm), nullptr, 0U);
        if (ur.rc != ROTHKO_MALI_OK) return ur.rc;
        RothkoMaliAbiBoFree fr{ bo.handle };
        auto br = tr_.call(ROTHKO_MALI_METHOD_BO_FREE, &fr, sizeof(fr), nullptr, 0U);
        if (br.rc != ROTHKO_MALI_OK) return br.rc;
        bo = {};
        return ROTHKO_MALI_OK;
    }

    int query_status(RothkoMaliAbiStatus &st) {
        auto r = tr_.call(ROTHKO_MALI_METHOD_GET_STATUS, nullptr, 0U, &st, sizeof(st));
        return (r.rc == ROTHKO_MALI_OK && r.written == sizeof(st)) ? ROTHKO_MALI_OK : ROTHKO_MALI_ERR_INVAL;
    }
};

} // namespace rothko::mali

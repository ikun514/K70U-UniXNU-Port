// SPDX-License-Identifier: BSD-2-Clause-Patent
// G720 NativeMaliMetal backend. The caller owns the open IOKit connection
// and mapper and must keep both alive until this object has been destroyed.
#pragma once

#include "RothkoMaliCsfTransport.hpp"
#include "nm_mali_runtime.hpp"

#if !defined(NM_TARGET_IOS_24B156) || PAN_ARCH != 12
#error "Build the Rothko backend with the 24B156 v12 patches"
#endif

namespace nm::mali::rt {

class RothkoComputeBackend final : public INmMaliBackend {
    using Bo = rothko::mali::RothkoTransportBo;
    rothko::mali::RothkoMaliTransport tr_;
    NmMaliCsfHwProps hw_{};
    Bo ring_{};
    std::mutex mutex_;
    // NativeMaliMetal passes the host page base, not a BO handle. A texture
    // view can share that base with another import of a different extent.
    struct Import {
        uint64_t base, handle, bytes;
        bool read_only;
    };
    std::vector<Import> imports_;
    bool ready_ = false;
    bool failed_ = false;

    bool allocate(uint64_t bytes, uint64_t align, bool exec, bool gpu_only,
                  NmGpuAllocation &out, bool gpu_wb = false) {
        std::lock_guard<std::mutex> guard(mutex_);
        out = {};
        if (!ready_ || failed_ || !bytes || bytes > tr_.device_info().max_bo_bytes ||
            !align || (align & (align - 1)) || align > ROTHKO_MALI_PAGE_SIZE) return false;
        Bo bo{};
        if (!(gpu_only ? tr_.alloc_bo_gpu_only(bytes, bo) : tr_.alloc_bo(bytes, exec, bo, gpu_wb)))
            return false;
        out = {bo.handle, bo.gpu_va, bo.cpu_ptr, bo.bytes, exec, false, false};
        return true;
    }

    bool sync(const NmGpuAllocation &bo, uint64_t off, uint64_t bytes, uint32_t dir) {
        std::lock_guard<std::mutex> guard(mutex_);
        if (!ready_ || failed_ || !bo.handle || !bytes || off > bo.size_bytes ||
            bytes > bo.size_bytes - off) return false;
        uint64_t base = 0;
        if (!tr_.bo_view_offset(bo.handle, bo.gpu_va, bo.size_bytes, base)) return false;
        if (tr_.bo_cpu_sync(bo.handle, base + off, bytes, dir)) return true;
        failed_ = true;
        return false;
    }

    bool sync_aliases(const uint64_t *aliases, uint32_t count, uint32_t direction) {
        if (!count) return true;
        std::lock_guard<std::mutex> guard(mutex_);
        if (!ready_ || failed_ || !aliases) return false;
        // Validate the entire request before starting any cache maintenance.
        // One full sync of the largest matching span covers smaller views.
        std::vector<const Import *> pending;
        for (uint32_t i = 0; i < count; ++i) {
            const Import *match = nullptr;
            for (const auto &bo : imports_) {
                if (bo.base != aliases[i] ||
                    (direction == ROTHKO_MALI_SYNC_FROM_DEVICE && bo.read_only)) continue;
                if (!match || match->bytes < bo.bytes) match = &bo;
            }
            if (!match) return false;
            if (std::find(pending.begin(), pending.end(), match) == pending.end())
                pending.push_back(match);
        }
        for (const auto *bo : pending) {
            if (!tr_.bo_cpu_sync(bo->handle, 0, bo->bytes, direction)) {
                failed_ = true;
                return false;
            }
        }
        return true;
    }

    // Upstream allocates streams at 64-byte alignment within a shared arena.
    // The live CSG requires a 4 KiB-aligned ring base. The driver validates
    // the full power-of-two span separately from the encoded insert offset.
    // Descriptors and shader addresses remain in the arena.
    bool run(uint32_t q, const NmMaliGpuArena &arena, uint64_t va, uint32_t bytes,
             std::string &err, bool render = false, uint64_t frag = 0, uint32_t fragBytes = 0) {
        std::lock_guard<std::mutex> guard(mutex_);
        const auto valid = [&](uint64_t start, uint32_t size) {
            return start >= arena.gpu_va_base && !(start & 7) && size && !(size & 7) &&
                   start - arena.gpu_va_base <= arena.used &&
                   size <= arena.used - (start - arena.gpu_va_base);
        };
        err.clear();
        if (!ready_ || failed_ || q >= 2 || !arena.cpu_base || !arena.gpu_va_base ||
            arena.capacity > UINT64_MAX - arena.gpu_va_base || arena.used > arena.capacity ||
            !valid(va, bytes) || bytes > ring_.bytes || fragBytes > ring_.bytes - bytes ||
            ((fragBytes || frag) && (!render || !valid(frag,fragBytes) ||
              (frag < va+bytes && va < frag+fragBytes)))) {
            err = "invalid Rothko queue, arena or stream extent";
            return false;
        }
        if (render && (!(tr_.device_info().flags & ROTHKO_MALI_DEV_FLAG_RENDER_EP) ||
                       !tr_.tiler_heap().handle || !tiler_heap_ctx_va() || !tiler_first_chunk_va())) {
            err = "G720 render endpoints or tiler heap unavailable";
            return false;
        }
        // The v12 split emitter ends VT with waits and releases its endpoints.
        // Append the fragment root immediately after it in the same CS and
        // CSG lifetime. No second group termination between tiling and FRAG.
        std::memcpy(ring_.cpu_ptr, arena.cpu_base + (va - arena.gpu_va_base), bytes);
        if (fragBytes)
            std::memcpy(ring_.cpu_ptr + bytes, arena.cpu_base + (frag - arena.gpu_va_base), fragBytes);
        const uint32_t total = bytes + fragBytes;
        const uint32_t flags = ROTHKO_MALI_SUBMIT_FLAG_WAIT_SYNC |
                               (render ? uint32_t(ROTHKO_MALI_SUBMIT_FLAG_RENDER) : 0u);
        uint64_t fence = 0, done = 0;
        if (!tr_.bo_cpu_sync(ring_.handle, 0, total, ROTHKO_MALI_SYNC_TO_DEVICE) ||
            !tr_.submit(q, ring_.gpu_va, total, 0, fence, flags) ||
            !tr_.wait(q, fence, 0, done)) {
            // Never overwrite a ring whose completion was not confirmed.
            failed_ = true;
            err = "Rothko ring sync, submit or completion failed";
            return false;
        }
        return true;
    }

public:
    RothkoComputeBackend(rothko::mali::ITransport &io, rothko::mali::IMemoryMapper &mapper)
        : tr_(io, &mapper) {}

    // Initialize once before publishing the backend to the runtime.
    bool open() {
        std::lock_guard<std::mutex> guard(mutex_);
        if (failed_ || ready_) return ready_ && !failed_;
        if (!tr_.open()) return false;
        const auto &info = tr_.device_info();
        constexpr uint32_t needed = ROTHKO_MALI_DEV_FLAG_HW_LIVE |
            ROTHKO_MALI_DEV_FLAG_MCU_READY | ROTHKO_MALI_DEV_FLAG_NON_COHERENT |
            ROTHKO_MALI_DEV_FLAG_TILER_HEAP;
        if ((info.flags & needed) != needed || info.max_subqueues < 2 ||
            info.shader_present != ROTHKO_MALI_MAX_CORES_MASK ||
            info.cs_reg_count != NM_MALI_CSF_REG_COUNT_V13 ||
            info.gpu_variant != NM_MALI_CSF_VARIANT_ROTHKO_G720 ||
            !tr_.create_group(2) || !tr_.create_tiler_heap(2097152U, 2U, 8U) ||
            !tr_.alloc_bo(ROTHKO_MALI_DEFAULT_RING, false, ring_)) {
            tr_.close();
            return false;
        }
        const auto props = tr_.make_hw_props();
        // Fixed limits mirror the patched v12 emitter defaults.
        hw_ = {props.gpu_id, props.gpu_variant, props.core_count, 1024, 2048, 16, 8,
               tr_.tiler_heap().chunk_size, props.cs_reg_count,
               NM_MALI_CSF_KERN_REG_COUNT_V13, props.core_id_range};
        ready_ = true;
        return true;
    }

    bool render_supported() {
        std::lock_guard<std::mutex> guard(mutex_);
        return ready_ && !failed_ && (tr_.device_info().flags & ROTHKO_MALI_DEV_FLAG_RENDER_EP);
    }
    const NmMaliCsfHwProps &hw_props() const override { return hw_; }
    uint64_t tiler_heap_ctx_va() const override { return tr_.tiler_heap().ctx_gpu_va; }
    uint64_t tiler_first_chunk_va() const override { return tr_.tiler_heap().first_chunk_gpu_va; }
    uint32_t tiler_chunk_size() const override { return tr_.tiler_heap().chunk_size; }
    std::string last_alloc_error() const override { return tr_.last_error(); }
    bool alloc_bo(uint64_t n, uint64_t align, bool exec, NmGpuAllocation &out) override {
        return allocate(n, align, exec, false, out);
    }
    // Same CPU mapping and explicit ownership transfers as alloc_bo.
    bool alloc_cached_data(uint64_t bytes, NmGpuAllocation &out) {
        return allocate(bytes, 64, false, false, out, true);
    }
    bool alloc_bo_gpu_only(uint64_t n, uint64_t align, NmGpuAllocation &out) override {
        return allocate(n, align, false, true, out);
    }
    void free_bo(const NmGpuAllocation &bo) override {
        std::lock_guard<std::mutex> guard(mutex_);
        if (!ready_ || failed_ || !bo.handle || bo.external || bo.handle == ring_.handle) return;
        if (tr_.free_bo(bo.handle)) {
            auto it = std::find_if(imports_.begin(), imports_.end(),
                                   [&](const Import &imp) { return imp.handle == bo.handle; });
            if (it != imports_.end()) imports_.erase(it);
        }
    }
    bool sync_cpu_to_gpu(const NmGpuAllocation &bo, uint64_t off, uint64_t n) override {
        return sync(bo, off, n, ROTHKO_MALI_SYNC_TO_DEVICE);
    }
    bool sync_gpu_to_cpu(const NmGpuAllocation &bo, uint64_t off, uint64_t n) override {
        return sync(bo, off, n, ROTHKO_MALI_SYNC_FROM_DEVICE);
    }
    bool submit_compute(const NmMaliGpuArena &a, const NmMaliCsfStreamOut &cs,
                        std::string &err) override {
        return run(0, a, cs.cs_gpu_va, cs.cs_bytes, err);
    }
    bool submit_batch_flags_on(uint32_t q, const NmMaliGpuArena &a, const NmMaliCsfBatchOut &b,
                               uint32_t flags, std::string &err) override {
        if ((!b.render_pass_count && (b.total_draw_count || !b.compute_op_count)) ||
            // Scoped sync is performed by the patched runtime before submission
            // and after the synchronous wait. It is not a KMD packet flag.
            (flags & ~(kBatchFlagGpuPrivate | kBatchFlagScopedImportSync))) {
            err = "Rothko requires an independent v12 batch";
            return false;
        }
        return run(q, a, b.cs_gpu_va, b.cs_bytes, err, b.render_pass_count != 0);
    }
    bool submit_batch_flags(const NmMaliGpuArena &a, const NmMaliCsfBatchOut &b,
                            uint32_t flags, std::string &err) override {
        return submit_batch_flags_on(0, a, b, flags, err);
    }
    bool submit_batch(const NmMaliGpuArena &a, const NmMaliCsfBatchOut &b,
                      std::string &err) override {
        return submit_batch_flags_on(0, a, b, 0, err);
    }
    bool submit_render(const NmMaliGpuArena &arena, const NmMaliCsfRenderPassOut &rp,
                       std::string &err) override {
        if (!rp.frag_cs_bytes || !rp.fbd_tagged_gpu_va ||
            (rp.emitted_draw_count && !rp.tiler_ctx_gpu_va)) {
            err = "missing G720 render pass descriptors or fragment stream";
            return false;
        }
        return run(0, arena, rp.vt_cs_gpu_va, rp.vt_cs_bytes, err, true,
                   rp.frag_cs_gpu_va, rp.frag_cs_bytes);
    }
    // The caller owns the backing pages through free_bo(). Do an initial
    // full clean before exposing the GPU VA. Later edits still require sync.
    bool import_host_bo(void *ptr, uint64_t bytes, bool read_only, NmGpuAllocation &out) override {
        std::lock_guard<std::mutex> guard(mutex_);
        out = {};
        if (!ready_ || failed_ || !(tr_.device_info().flags & ROTHKO_MALI_DEV_FLAG_HOST_IMPORT) ||
            bytes > tr_.device_info().max_bo_bytes || bytes > UINTPTR_MAX - reinterpret_cast<uintptr_t>(ptr))
            return false;
        Bo bo{};
        if (!tr_.import_bo(ptr, bytes, read_only, bo)) return false;
        if (!tr_.bo_cpu_sync(bo.handle, 0, bo.bytes, ROTHKO_MALI_SYNC_TO_DEVICE)) {
            tr_.free_bo(bo.handle);
            return false;
        }
        imports_.push_back({reinterpret_cast<uintptr_t>(ptr), bo.handle, bo.bytes, read_only});
        out = {bo.handle, bo.gpu_va, bo.cpu_ptr, bo.bytes, false, false, true};
        return true;
    }
    bool sync_written_aliases(const uint64_t *aliases, uint32_t count) override {
        return sync_aliases(aliases, count, ROTHKO_MALI_SYNC_FROM_DEVICE);
    }
    bool sync_dirty_aliases(const uint64_t *aliases, uint32_t count) override {
        return sync_aliases(aliases, count, ROTHKO_MALI_SYNC_TO_DEVICE);
    }
#if defined(ROTHKO_RGHA_LIVE)
    void rothko_icon_counts(const uint32_t *words, uint32_t count) override {
        std::lock_guard<std::mutex> guard(mutex_);
        if (ready_) (void)tr_.icon_counts(words, count);
    }
    void rothko_offer(uint64_t handle, uint32_t step, uint32_t pitch) override {
        std::lock_guard<std::mutex> guard(mutex_);
        if (ready_) (void)tr_.rgha_offer(handle, step, pitch);
    }
#endif
    bool scanout_write_begin(uint64_t, const uint64_t *, uint32_t) override { return false; }
    bool scanout_write_end(uint64_t, bool) override { return false; }
};

} // namespace nm::mali::rt

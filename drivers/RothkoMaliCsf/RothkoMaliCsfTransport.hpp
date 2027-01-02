// SPDX-License-Identifier: BSD-2-Clause-Patent
// NativeMaliMetal v12 transport adapter over RothkoMaliCsfABI v1.
//
// Bridges the subset of XringMaliTransport operations needed by Phase-1/2 compute
// workloads to RothkoMaliCsfService (4 KiB pages, 48-bit GPU VA >= 256 MiB,
// MT6989 MEMATTR idx 1 = NC, mandatory explicit PoC cache maintenance, and
// core_id_range = util_last_bit64(0x7700bb) = 23 for G720 MC12).
//
// Zero libdrm, zero Vulkan, zero PanVK, zero metal2vulkan.
// Host-testable via ITransport (LoopbackTransport) without iPhoneOS.sdk;
// on Darwin arm64e, compiles with IOKit dlopen (RothkoIoKitTransport).
#pragma once

#include "RothkoMaliCsfABI.h"
#include "RothkoMaliCsfClient.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(__APPLE__)
#include <dlfcn.h>
#include <mach/mach.h>
#endif

namespace rothko::mali {

static constexpr uint64_t kRothkoDefaultExecVaBase = 0x0000000100000000ULL;
static constexpr uint64_t kRothkoDefaultDataVaBase = 0x0000000200000000ULL;
static constexpr uint64_t kRothkoVaGranule         = 4096ULL;
static constexpr uint64_t kRothkoMaxChunkBytes     = 32ULL * 1024ULL * 1024ULL;
static constexpr uint32_t kRothkoG720CoreIdRange   = 23U; /* util_last_bit64(0x7700bb) */

struct RothkoHwProps {
    uint32_t gpu_id = ROTHKO_MALI_GPU_ID_G720;
    uint32_t gpu_variant = ROTHKO_MALI_GPU_VARIANT_G720;
    uint32_t arch = ROTHKO_MALI_GPU_ARCH_V12;
    uint32_t page_size = ROTHKO_MALI_PAGE_SIZE;
    uint32_t core_count = 12U;
    uint32_t core_id_range = kRothkoG720CoreIdRange;
    uint32_t memattr_nc_idx = ROTHKO_MALI_MEMATTR_IDX_NC;
    uint32_t cs_reg_count = 96U;
    uint64_t shader_present = ROTHKO_MALI_MAX_CORES_MASK;
    uint64_t timestamp_hz = ROTHKO_MALI_TIMESTAMP_HZ;
};

struct RothkoTransportBo {
    struct Chunk {
        uint64_t handle = 0;
        uint64_t gpu_va = 0;
        uint64_t bytes = 0;
        uint32_t cpu_token = 0;
        uint8_t *cpu_ptr = nullptr;
    };
    uint64_t handle = 0;
    uint64_t bytes = 0;
    uint32_t cpu_token = 0;
    uint8_t *cpu_ptr = nullptr;
    uint64_t gpu_va = 0;
    bool exec = false;
    bool imported = false;
    bool gpu_only = false;
    std::vector<Chunk> chunks;
};

struct RothkoTransportGroup {
    uint64_t group_id = 0;
    uint32_t subqueue_count = 0;
    uint64_t fence_gpu_va = 0;
    uint64_t fence_bytes = 0;
};

struct RothkoTransportTilerHeap {
    uint64_t handle = 0;
    uint64_t ctx_gpu_va = 0;
    uint64_t first_chunk_gpu_va = 0;
    uint32_t chunk_size = 0;
    uint32_t initial_chunks = 0;
    uint32_t max_chunks = 0;
};

// Optional CPU memory map hook (implemented by Darwin IOKit or host test harness).
class IMemoryMapper {
public:
    virtual ~IMemoryMapper() = default;
    virtual uint8_t *map_bo(uint32_t token, uint64_t expected_bytes) = 0;
    virtual void unmap_bo(uint32_t token, uint8_t *ptr, uint64_t bytes) = 0;
};

#if defined(__APPLE__)
class RothkoIoKitTransport final : public ITransport, public IMemoryMapper {
    using cf_dict_t = void *;
    using io_obj_t = uint32_t;
    void *lib_ = nullptr;
    io_obj_t conn_ = 0;
    char open_error_[96]{};
    cf_dict_t (*fn_matching_)(const char *) = nullptr;
    io_obj_t (*fn_get_svc_)(mach_port_t, cf_dict_t) = nullptr;
    kern_return_t (*fn_open_)(io_obj_t, mach_port_t, uint32_t, io_obj_t *) = nullptr;
    kern_return_t (*fn_close_)(io_obj_t) = nullptr;
    kern_return_t (*fn_release_)(io_obj_t) = nullptr;
    kern_return_t (*fn_call_)(io_obj_t, uint32_t, const void *, size_t, void *, size_t *) = nullptr;
    kern_return_t (*fn_map64_)(io_obj_t, uint32_t, mach_port_t, mach_vm_address_t *, mach_vm_size_t *, uint32_t) = nullptr;
    kern_return_t (*fn_unmap64_)(io_obj_t, uint32_t, mach_port_t, mach_vm_address_t) = nullptr;

    static int map_kr(kern_return_t kr) {
        if (kr == KERN_SUCCESS) return ROTHKO_MALI_OK;
        switch (static_cast<uint32_t>(kr)) {
        case 0xE00002C2u: return ROTHKO_MALI_ERR_INVAL;
        case 0xE00002D5u: return ROTHKO_MALI_ERR_BUSY;
        case 0xE00002D6u: return ROTHKO_MALI_ERR_TIMEOUT;
        case 0xE00002BDu: return ROTHKO_MALI_ERR_NOMEM;
        case 0xE00002F0u: return ROTHKO_MALI_ERR_NOT_FOUND;
        case 0xE00002E2u: return ROTHKO_MALI_ERR_PERM;
        default:          return ROTHKO_MALI_ERR_FAULT;
        }
    }

public:
    RothkoIoKitTransport() = default;
    RothkoIoKitTransport(const RothkoIoKitTransport &) = delete;
    RothkoIoKitTransport &operator=(const RothkoIoKitTransport &) = delete;
    ~RothkoIoKitTransport() override {
        close_service();
        if (lib_) dlclose(lib_);
    }

    // Copy the diagnostic before destroying this object or retrying the open.
    bool open_service(io_obj_t existing_service = 0u, const char **out_err = nullptr) {
        if (out_err) *out_err = nullptr;
        if (conn_) {
            if (out_err) *out_err = "IOKit connection already open";
            return false;
        }
        if (!lib_) {
            lib_ = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW | RTLD_LOCAL);
            if (!lib_) { if (out_err) *out_err = "dlopen(IOKit) failed"; return false; }
            fn_matching_ = reinterpret_cast<decltype(fn_matching_)>(dlsym(lib_, "IOServiceMatching"));
            fn_get_svc_  = reinterpret_cast<decltype(fn_get_svc_)>(dlsym(lib_, "IOServiceGetMatchingService"));
            fn_open_     = reinterpret_cast<decltype(fn_open_)>(dlsym(lib_, "IOServiceOpen"));
            fn_close_    = reinterpret_cast<decltype(fn_close_)>(dlsym(lib_, "IOServiceClose"));
            fn_release_  = reinterpret_cast<decltype(fn_release_)>(dlsym(lib_, "IOObjectRelease"));
            fn_call_     = reinterpret_cast<decltype(fn_call_)>(dlsym(lib_, "IOConnectCallStructMethod"));
            fn_map64_    = reinterpret_cast<decltype(fn_map64_)>(dlsym(lib_, "IOConnectMapMemory64"));
            fn_unmap64_  = reinterpret_cast<decltype(fn_unmap64_)>(dlsym(lib_, "IOConnectUnmapMemory64"));
            if (!fn_matching_ || !fn_get_svc_ || !fn_open_ || !fn_close_ || !fn_release_ ||
                !fn_call_ || !fn_map64_ || !fn_unmap64_) {
                dlclose(lib_);
                lib_ = nullptr;
                if (out_err) *out_err = "IOKit symbol lookup failed";
                return false;
            }
        }
        io_obj_t svc = existing_service;
        bool own_svc = false;
        if (!svc) {
            cf_dict_t m = fn_matching_(ROTHKO_MALI_SERVICE_NAME);
            svc = m ? fn_get_svc_(MACH_PORT_NULL, m) : 0u;
            own_svc = (svc != 0u);
        }
        if (!svc) { if (out_err) *out_err = "RothkoMaliCsfService absent"; return false; }
        // An accelerator port belongs to Metal. Never release it, substitute
        // a sibling service for it, or send selectors to a foreign provider.
        if (existing_service) {
            using Conforms = int (*)(io_obj_t, const char *);
            auto conforms = reinterpret_cast<Conforms>(dlsym(lib_, "IOObjectConformsTo"));
            if (!conforms || !conforms(svc, ROTHKO_MALI_ACCELERATOR_NAME)) {
                if (out_err) *out_err = "foreign Metal accelerator";
                return false;
            }
        }
        uint32_t type = existing_service ? ROTHKO_MALI_METAL_CONNECT : 0U;
        kern_return_t kr = fn_open_(svc, mach_task_self(), type, &conn_);
        if (own_svc) fn_release_(svc);
        if (kr != KERN_SUCCESS || !conn_) {
            conn_ = 0;
            if (out_err) {
                std::snprintf(open_error_, sizeof(open_error_),
                              "IOServiceOpen(%s,type=0x%x) kr=0x%08x",
                              existing_service ? ROTHKO_MALI_ACCELERATOR_NAME : ROTHKO_MALI_SERVICE_NAME,
                              static_cast<unsigned>(type), static_cast<unsigned>(kr));
                *out_err = open_error_;
            }
            return false;
        }
        return true;
    }

    void close_service() {
        if (conn_ && fn_close_) { fn_close_(conn_); conn_ = 0; }
    }

    TransportResult call(uint32_t selector, const void *in_buf, size_t in_size,
                         void *out_buf, size_t out_size) override {
        TransportResult r{};
        if (!conn_ || !fn_call_) { r.rc = ROTHKO_MALI_ERR_CLOSING; return r; }
        size_t got = out_size;
        kern_return_t kr = fn_call_(conn_, selector, in_buf, in_size, out_buf, &got);
        r.rc = map_kr(kr);
        r.written = (kr == KERN_SUCCESS) ? got : 0U;
        return r;
    }

    uint8_t *map_bo(uint32_t token, uint64_t expected_bytes) override {
        if (!conn_ || !fn_map64_ || !token) return nullptr;
        mach_vm_address_t addr = 0;
        mach_vm_size_t sz = 0;
        /* Always kIOMapAnywhere (Normal-WB), matching RothkoMaliCsfService.h. */
        if (fn_map64_(conn_, token, mach_task_self(), &addr, &sz, 1U) != KERN_SUCCESS ||
            !addr || sz != expected_bytes) {
            if (addr && fn_unmap64_) fn_unmap64_(conn_, token, mach_task_self(), addr);
            return nullptr;
        }
        return reinterpret_cast<uint8_t *>(static_cast<uintptr_t>(addr));
    }

    void unmap_bo(uint32_t token, uint8_t *ptr, uint64_t) override {
        if (conn_ && fn_unmap64_ && token && ptr) {
            fn_unmap64_(conn_, token, mach_task_self(),
                        static_cast<mach_vm_address_t>(reinterpret_cast<uintptr_t>(ptr)));
        }
    }
};
#endif

class RothkoMaliTransport {
    ITransport &tr_;
    IMemoryMapper *mapper_;
    RothkoMaliAbiDeviceInfo info_{};
    RothkoTransportGroup group_{};
    RothkoTransportTilerHeap tiler_heap_{};
    bool opened_ = false;
    mutable std::mutex mu_;
    uint64_t next_exec_va_ = kRothkoDefaultExecVaBase;
    uint64_t next_data_va_ = kRothkoDefaultDataVaBase;
    std::vector<std::pair<uint64_t, uint64_t>> free_exec_vas_;
    std::vector<std::pair<uint64_t, uint64_t>> free_data_vas_;
    std::unordered_map<uint64_t, RothkoTransportBo> bos_;
    std::string last_error_;

    static uint64_t align_4k(uint64_t n) {
        return (n + ROTHKO_MALI_PAGE_MASK) & ~ROTHKO_MALI_PAGE_MASK;
    }

    void set_err(const char *msg) {
        std::lock_guard<std::mutex> lk(mu_);
        last_error_ = msg ? msg : "";
    }

    uint64_t alloc_va(uint64_t bytes, bool exec) {
        std::lock_guard<std::mutex> lk(mu_);
        auto &free_list = exec ? free_exec_vas_ : free_data_vas_;
        for (size_t i = 0; i < free_list.size(); ++i) {
            if (free_list[i].second >= bytes) {
                uint64_t base = free_list[i].first;
                if (free_list[i].second == bytes) {
                    free_list.erase(free_list.begin() + static_cast<ptrdiff_t>(i));
                } else {
                    free_list[i].first += bytes;
                    free_list[i].second -= bytes;
                }
                return base;
            }
        }
        uint64_t &cursor = exec ? next_exec_va_ : next_data_va_;
        uint64_t base = cursor;
        cursor += bytes;
        return base;
    }

    void free_va(uint64_t base, uint64_t bytes, bool exec) {
        if (!base || !bytes) return;
        std::lock_guard<std::mutex> lk(mu_);
        auto &free_list = exec ? free_exec_vas_ : free_data_vas_;
        free_list.emplace_back(base, bytes);
    }

    void destroy_bo_internal(RothkoTransportBo &bo) {
        if (!bo.chunks.empty()) {
            for (auto it = bo.chunks.rbegin(); it != bo.chunks.rend(); ++it) {
                if (it->cpu_ptr && mapper_ && it->cpu_token) {
                    mapper_->unmap_bo(it->cpu_token, it->cpu_ptr, it->bytes);
                }
                if (it->gpu_va) {
                    RothkoMaliAbiVmUnmap vu{ it->gpu_va, it->bytes };
                    (void)tr_.call(ROTHKO_MALI_METHOD_VM_UNMAP, &vu, sizeof(vu), nullptr, 0U);
                }
                if (it->cpu_token) {
                    RothkoMaliAbiBoCpuUnmap cu{ it->handle, it->cpu_token, 0U };
                    (void)tr_.call(ROTHKO_MALI_METHOD_BO_CPU_UNMAP, &cu, sizeof(cu), nullptr, 0U);
                }
                if (it->handle) {
                    RothkoMaliAbiBoFree bf{ it->handle };
                    (void)tr_.call(ROTHKO_MALI_METHOD_BO_FREE, &bf, sizeof(bf), nullptr, 0U);
                }
            }
            if (bo.gpu_va) free_va(bo.gpu_va, bo.bytes, bo.exec);
        } else if (bo.handle) {
            if (bo.cpu_ptr && mapper_ && bo.cpu_token) {
                mapper_->unmap_bo(bo.cpu_token, bo.cpu_ptr, bo.bytes);
            }
            if (bo.gpu_va) {
                RothkoMaliAbiVmUnmap vu{ bo.gpu_va, bo.bytes };
                (void)tr_.call(ROTHKO_MALI_METHOD_VM_UNMAP, &vu, sizeof(vu), nullptr, 0U);
                free_va(bo.gpu_va, bo.bytes, bo.exec);
            }
            if (bo.cpu_token) {
                RothkoMaliAbiBoCpuUnmap cu{ bo.handle, bo.cpu_token, 0U };
                (void)tr_.call(ROTHKO_MALI_METHOD_BO_CPU_UNMAP, &cu, sizeof(cu), nullptr, 0U);
            }
            RothkoMaliAbiBoFree bf{ bo.handle };
            (void)tr_.call(ROTHKO_MALI_METHOD_BO_FREE, &bf, sizeof(bf), nullptr, 0U);
        }
        bo = {};
    }

public:
    explicit RothkoMaliTransport(ITransport &tr, IMemoryMapper *mapper = nullptr)
        : tr_(tr), mapper_(mapper) {}
    ~RothkoMaliTransport() { close(); }

    RothkoMaliTransport(const RothkoMaliTransport &) = delete;
    RothkoMaliTransport &operator=(const RothkoMaliTransport &) = delete;

    bool open(const char **out_err = nullptr) {
        if (opened_) return true;
        auto r = tr_.call(ROTHKO_MALI_METHOD_QUERY_DEVICE_INFO, nullptr, 0U, &info_, sizeof(info_));
        if (r.rc != ROTHKO_MALI_OK || r.written != sizeof(info_) ||
            info_.abi_version != ROTHKO_MALI_ABI_VERSION ||
            info_.gpu_id != ROTHKO_MALI_GPU_ID_G720 ||
            info_.arch != ROTHKO_MALI_GPU_ARCH_V12 ||
            info_.page_size != ROTHKO_MALI_PAGE_SIZE ||
            info_.memattr_nc_idx != ROTHKO_MALI_MEMATTR_IDX_NC) {
            if (out_err) *out_err = "QUERY_DEVICE_INFO failed or unexpected G720 v12 ABI";
            set_err("QUERY_DEVICE_INFO mismatch");
            return false;
        }
        std::lock_guard<std::mutex> lk(mu_);
        next_exec_va_ = kRothkoDefaultExecVaBase;
        next_data_va_ = kRothkoDefaultDataVaBase;
        free_exec_vas_.clear();
        free_data_vas_.clear();
        opened_ = true;
        return true;
    }

    void close() {
        if (!opened_) return;
        if (tiler_heap_.handle) {
            RothkoMaliAbiTilerHeapDestroy td{ tiler_heap_.handle };
            (void)tr_.call(ROTHKO_MALI_METHOD_TILER_HEAP_DESTROY, &td, sizeof(td), nullptr, 0U);
            tiler_heap_ = {};
        }
        if (group_.group_id) {
            RothkoMaliAbiGroupDestroy gd{ group_.group_id };
            (void)tr_.call(ROTHKO_MALI_METHOD_GROUP_DESTROY, &gd, sizeof(gd), nullptr, 0U);
            group_ = {};
        }
        std::unordered_map<uint64_t, RothkoTransportBo> leftover;
        {
            std::lock_guard<std::mutex> lk(mu_);
            leftover.swap(bos_);
            free_exec_vas_.clear();
            free_data_vas_.clear();
            opened_ = false;
        }
        for (auto &kv : leftover) destroy_bo_internal(kv.second);
    }

    const RothkoMaliAbiDeviceInfo &device_info() const { return info_; }
    const RothkoTransportGroup &group() const { return group_; }
    const RothkoTransportTilerHeap &tiler_heap() const { return tiler_heap_; }
    std::string last_error() const {
        std::lock_guard<std::mutex> lk(mu_);
        return last_error_;
    }

    RothkoHwProps make_hw_props() const {
        RothkoHwProps hw{};
        hw.gpu_id = info_.gpu_id;
        hw.gpu_variant = info_.gpu_variant;
        hw.arch = info_.arch;
        hw.page_size = info_.page_size;
        hw.shader_present = info_.shader_present;
        hw.core_count = static_cast<uint32_t>(__builtin_popcountll(info_.shader_present));
        hw.core_id_range = info_.shader_present
            ? static_cast<uint32_t>(64U - __builtin_clzll(info_.shader_present))
            : kRothkoG720CoreIdRange;
        hw.memattr_nc_idx = info_.memattr_nc_idx;
        if (info_.cs_reg_count) hw.cs_reg_count = info_.cs_reg_count;
        if (info_.timestamp_frequency) hw.timestamp_hz = info_.timestamp_frequency;
        return hw;
    }

    bool alloc_bo_gpu_only(uint64_t min_bytes, RothkoTransportBo &out) {
        out = {};
        if (!opened_ || !min_bytes) { set_err("gpu_only: invalid state/size"); return false; }
        const uint64_t total = align_4k(min_bytes);
        const uint64_t base_va = alloc_va(total, false);
        std::vector<RothkoTransportBo::Chunk> chunks;
        uint64_t off = 0;
        while (off < total) {
            const uint64_t chunk_sz = std::min<uint64_t>(kRothkoMaxChunkBytes, total - off);
            RothkoMaliAbiBoAlloc req{ chunk_sz, ROTHKO_MALI_BO_FLAG_WRITE_COMBINE, 12U };
            RothkoMaliAbiBoAllocReply rep{};
            auto ar = tr_.call(ROTHKO_MALI_METHOD_BO_ALLOC, &req, sizeof(req), &rep, sizeof(rep));
            if (ar.rc != ROTHKO_MALI_OK || !rep.handle || rep.bytes != chunk_sz) {
                if (rep.handle) {
                    RothkoMaliAbiBoFree bf{ rep.handle };
                    (void)tr_.call(ROTHKO_MALI_METHOD_BO_FREE, &bf, sizeof(bf), nullptr, 0U);
                }
                for (auto it = chunks.rbegin(); it != chunks.rend(); ++it) {
                    RothkoMaliAbiVmUnmap vu{ it->gpu_va, it->bytes };
                    (void)tr_.call(ROTHKO_MALI_METHOD_VM_UNMAP, &vu, sizeof(vu), nullptr, 0U);
                    RothkoMaliAbiBoFree bf{ it->handle };
                    (void)tr_.call(ROTHKO_MALI_METHOD_BO_FREE, &bf, sizeof(bf), nullptr, 0U);
                }
                free_va(base_va, total, false);
                set_err("gpu_only: BO_ALLOC failed");
                return false;
            }
            RothkoMaliAbiVmMap vm{
                rep.handle, base_va + off, rep.bytes, 0ULL,
                ROTHKO_MALI_VM_FLAG_READ | ROTHKO_MALI_VM_FLAG_WRITE | ROTHKO_MALI_VM_FLAG_NON_CACHEABLE,
                0U
            };
            RothkoMaliAbiVmMapReply vr{};
            auto mr = tr_.call(ROTHKO_MALI_METHOD_VM_MAP, &vm, sizeof(vm), &vr, sizeof(vr));
            if (mr.rc != ROTHKO_MALI_OK || vr.gpu_va != base_va + off) {
                RothkoMaliAbiBoFree bf{ rep.handle };
                (void)tr_.call(ROTHKO_MALI_METHOD_BO_FREE, &bf, sizeof(bf), nullptr, 0U);
                for (auto it = chunks.rbegin(); it != chunks.rend(); ++it) {
                    RothkoMaliAbiVmUnmap vu{ it->gpu_va, it->bytes };
                    (void)tr_.call(ROTHKO_MALI_METHOD_VM_UNMAP, &vu, sizeof(vu), nullptr, 0U);
                    RothkoMaliAbiBoFree cbf{ it->handle };
                    (void)tr_.call(ROTHKO_MALI_METHOD_BO_FREE, &cbf, sizeof(cbf), nullptr, 0U);
                }
                free_va(base_va, total, false);
                set_err("gpu_only: VM_MAP failed");
                return false;
            }
            chunks.push_back(RothkoTransportBo::Chunk{ rep.handle, vr.gpu_va, rep.bytes, 0U, nullptr });
            off += rep.bytes;
        }
        out.handle = chunks[0].handle;
        out.bytes = total;
        out.gpu_va = base_va;
        out.gpu_only = true;
        out.chunks = std::move(chunks);
        std::lock_guard<std::mutex> lk(mu_);
        bos_[out.handle] = out;
        return true;
    }

    bool alloc_bo(uint64_t min_bytes, bool exec, RothkoTransportBo &out, bool gpu_wb = false) {
        out = {};
        if (!opened_ || !min_bytes || !mapper_) { set_err("alloc_bo: invalid state/mapper"); return false; }
        if (gpu_wb && (exec || !(info_.flags & ROTHKO_MALI_DEV_FLAG_GPU_WB))) {
            set_err("alloc_bo: GPU write-back unavailable for this allocation");
            return false;
        }
        const uint64_t aligned = align_4k(min_bytes);
        RothkoMaliAbiBoAlloc req{
            aligned,
            ROTHKO_MALI_BO_FLAG_WRITE_COMBINE | (exec ? static_cast<uint32_t>(ROTHKO_MALI_BO_FLAG_EXEC) : 0U),
            12U
        };
        RothkoMaliAbiBoAllocReply rep{};
        auto ar = tr_.call(ROTHKO_MALI_METHOD_BO_ALLOC, &req, sizeof(req), &rep, sizeof(rep));
        if (ar.rc != ROTHKO_MALI_OK || !rep.handle || rep.bytes != aligned) {
            set_err("alloc_bo: BO_ALLOC failed");
            return false;
        }
        RothkoMaliAbiBoCpuMap cm{ rep.handle };
        RothkoMaliAbiBoCpuMapReply cr{};
        auto mr = tr_.call(ROTHKO_MALI_METHOD_BO_CPU_MAP, &cm, sizeof(cm), &cr, sizeof(cr));
        if (mr.rc != ROTHKO_MALI_OK || !cr.token || cr.bytes != rep.bytes) {
            RothkoMaliAbiBoFree bf{ rep.handle };
            (void)tr_.call(ROTHKO_MALI_METHOD_BO_FREE, &bf, sizeof(bf), nullptr, 0U);
            set_err("alloc_bo: BO_CPU_MAP failed");
            return false;
        }
        uint8_t *cpu_ptr = mapper_->map_bo(cr.token, rep.bytes);
        if (!cpu_ptr) {
            RothkoMaliAbiBoCpuUnmap cu{ rep.handle, cr.token, 0U };
            (void)tr_.call(ROTHKO_MALI_METHOD_BO_CPU_UNMAP, &cu, sizeof(cu), nullptr, 0U);
            RothkoMaliAbiBoFree bf{ rep.handle };
            (void)tr_.call(ROTHKO_MALI_METHOD_BO_FREE, &bf, sizeof(bf), nullptr, 0U);
            set_err("alloc_bo: map_bo failed");
            return false;
        }
        const uint64_t gpu_va = alloc_va(rep.bytes, exec);
        RothkoMaliAbiVmMap vm{
            rep.handle, gpu_va, rep.bytes, 0ULL,
            ROTHKO_MALI_VM_FLAG_READ | static_cast<uint32_t>(exec ? ROTHKO_MALI_VM_FLAG_EXEC : ROTHKO_MALI_VM_FLAG_WRITE) |
                (gpu_wb ? ROTHKO_MALI_VM_FLAG_GPU_WB : ROTHKO_MALI_VM_FLAG_NON_CACHEABLE),
            0U
        };
        RothkoMaliAbiVmMapReply vr{};
        auto vr_res = tr_.call(ROTHKO_MALI_METHOD_VM_MAP, &vm, sizeof(vm), &vr, sizeof(vr));
        if (vr_res.rc != ROTHKO_MALI_OK || vr.gpu_va != gpu_va) {
            free_va(gpu_va, rep.bytes, exec);
            mapper_->unmap_bo(cr.token, cpu_ptr, rep.bytes);
            RothkoMaliAbiBoCpuUnmap cu{ rep.handle, cr.token, 0U };
            (void)tr_.call(ROTHKO_MALI_METHOD_BO_CPU_UNMAP, &cu, sizeof(cu), nullptr, 0U);
            RothkoMaliAbiBoFree bf{ rep.handle };
            (void)tr_.call(ROTHKO_MALI_METHOD_BO_FREE, &bf, sizeof(bf), nullptr, 0U);
            set_err("alloc_bo: VM_MAP failed");
            return false;
        }
        out.handle = rep.handle;
        out.bytes = rep.bytes;
        out.cpu_token = cr.token;
        out.cpu_ptr = cpu_ptr;
        out.gpu_va = vr.gpu_va;
        out.exec = exec;
        std::lock_guard<std::mutex> lk(mu_);
        bos_[out.handle] = out;
        return true;
    }

    bool import_bo(void *user_va, uint64_t bytes, bool read_only, RothkoTransportBo &out) {
        out = {};
        const uint64_t uva = reinterpret_cast<uint64_t>(user_va);
        if (!opened_ || !user_va || !bytes || (uva & ROTHKO_MALI_PAGE_MASK) || (bytes & ROTHKO_MALI_PAGE_MASK)) {
            set_err("import_bo: invalid arg/alignment");
            return false;
        }
        RothkoMaliAbiBoImport req{ uva, bytes, ROTHKO_MALI_BO_FLAG_HOST_IMPORTED, 0U };
        RothkoMaliAbiBoAllocReply rep{};
        auto ir = tr_.call(ROTHKO_MALI_METHOD_BO_IMPORT, &req, sizeof(req), &rep, sizeof(rep));
        if (ir.rc != ROTHKO_MALI_OK || !rep.handle || rep.bytes != bytes) {
            set_err("import_bo: BO_IMPORT failed");
            return false;
        }
        const uint64_t gpu_va = alloc_va(rep.bytes, false);
        RothkoMaliAbiVmMap vm{
            rep.handle, gpu_va, rep.bytes, 0ULL,
            ROTHKO_MALI_VM_FLAG_READ | (read_only ? 0U : static_cast<uint32_t>(ROTHKO_MALI_VM_FLAG_WRITE)) |
                ROTHKO_MALI_VM_FLAG_NON_CACHEABLE,
            0U
        };
        RothkoMaliAbiVmMapReply vr{};
        auto vr_res = tr_.call(ROTHKO_MALI_METHOD_VM_MAP, &vm, sizeof(vm), &vr, sizeof(vr));
        if (vr_res.rc != ROTHKO_MALI_OK || vr.gpu_va != gpu_va) {
            free_va(gpu_va, rep.bytes, false);
            RothkoMaliAbiBoFree bf{ rep.handle };
            (void)tr_.call(ROTHKO_MALI_METHOD_BO_FREE, &bf, sizeof(bf), nullptr, 0U);
            set_err("import_bo: VM_MAP failed");
            return false;
        }
        out.handle = rep.handle;
        out.bytes = rep.bytes;
        out.cpu_ptr = static_cast<uint8_t *>(user_va);
        out.gpu_va = vr.gpu_va;
        out.imported = true;
        std::lock_guard<std::mutex> lk(mu_);
        bos_[out.handle] = out;
        return true;
    }

    bool free_bo(uint64_t handle) {
        RothkoTransportBo bo{};
        {
            std::lock_guard<std::mutex> lk(mu_);
            auto it = bos_.find(handle);
            if (it == bos_.end()) return false;
            bo = std::move(it->second);
            bos_.erase(it);
        }
        destroy_bo_internal(bo);
        return true;
    }

    bool rgha_offer(uint64_t handle, uint32_t stage, uint32_t pitch) const {
        if (!opened_) return false;
        RothkoMaliAbiRghaOffer req{handle, stage, pitch};
        return tr_.call(ROTHKO_MALI_RGHA_OFFER, &req, sizeof(req), nullptr, 0U).rc == ROTHKO_MALI_OK;
    }

    bool icon_counts(const uint32_t *words, uint32_t count) const {
        if (!opened_ || !words || count != ROTHKO_MALI_ICON_WORDS) return false;
        return tr_.call(ROTHKO_MALI_ICON_COUNTS, words, count * sizeof(*words), nullptr, 0U).rc == ROTHKO_MALI_OK;
    }

    // Metal heap allocations and texture views can start inside a BO.
    // BO_CPU_SYNC takes an offset relative to the kernel handle, not the view.
    bool bo_view_offset(uint64_t handle, uint64_t va, uint64_t bytes, uint64_t &offset) const {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = bos_.find(handle);
        if (it == bos_.end() || !bytes) return false;
        const auto &bo = it->second;
        if (va < bo.gpu_va || bytes > bo.bytes || va - bo.gpu_va > bo.bytes - bytes) return false;
        offset = va - bo.gpu_va;
        return true;
    }

    /* Always issues BO_CPU_SYNC (never skipped on WC-flagged BOs; matches RothkoMaliCsfService.h). */
    bool bo_cpu_sync(uint64_t handle, uint64_t offset, uint64_t size, uint32_t direction) const {
        if (!opened_ || !handle) return false;
        if (!size) return true;
        std::vector<RothkoTransportBo::Chunk> chunks;
        {
            std::lock_guard<std::mutex> lk(mu_);
            auto it = bos_.find(handle);
            if (it != bos_.end()) chunks = it->second.chunks;
        }
        if (chunks.empty()) {
            RothkoMaliAbiBoCpuSync req{ handle, offset, size, direction, 0U };
            return tr_.call(ROTHKO_MALI_METHOD_BO_CPU_SYNC, &req, sizeof(req), nullptr, 0U).rc == ROTHKO_MALI_OK;
        }
        uint64_t base = 0;
        const uint64_t end = (size > UINT64_MAX - offset) ? UINT64_MAX : (offset + size);
        bool all_ok = true;
        for (const auto &ch : chunks) {
            const uint64_t ch_end = base + ch.bytes;
            if (ch_end > offset && base < end) {
                const uint64_t ov0 = std::max(offset, base);
                const uint64_t ov1 = std::min(end, ch_end);
                RothkoMaliAbiBoCpuSync req{ ch.handle, ov0 - base, ov1 - ov0, direction, 0U };
                if (tr_.call(ROTHKO_MALI_METHOD_BO_CPU_SYNC, &req, sizeof(req), nullptr, 0U).rc != ROTHKO_MALI_OK) {
                    all_ok = false;
                }
            }
            base = ch_end;
        }
        return all_ok;
    }

    bool create_group(uint32_t subqueues = 2U, uint32_t ring_bytes = ROTHKO_MALI_DEFAULT_RING) {
        if (!opened_) return false;
        if (group_.group_id) return true;
        RothkoMaliAbiGroupCreate req{ subqueues, 0U, info_.shader_present, ring_bytes, 0U };
        RothkoMaliAbiGroupCreateReply rep{};
        auto r = tr_.call(ROTHKO_MALI_METHOD_GROUP_CREATE, &req, sizeof(req), &rep, sizeof(rep));
        if (r.rc != ROTHKO_MALI_OK || r.written != sizeof(rep) || !rep.group_id) {
            set_err("create_group failed");
            return false;
        }
        group_.group_id = rep.group_id;
        group_.subqueue_count = rep.subqueue_count;
        group_.fence_gpu_va = rep.fence_gpu_va;
        group_.fence_bytes = rep.fence_bytes;
        return true;
    }

    bool create_tiler_heap(uint32_t chunk_size = 2097152U,
                           uint32_t initial_chunks = 4U,
                           uint32_t max_chunks = 8U,
                           uint32_t target_in_flight = 65535U) {
        if (!opened_) return false;
        if (tiler_heap_.handle) return true;
        RothkoMaliAbiTilerHeapCreate req{ chunk_size, initial_chunks, max_chunks, target_in_flight };
        RothkoMaliAbiTilerHeapCreateReply rep{};
        auto r = tr_.call(ROTHKO_MALI_METHOD_TILER_HEAP_CREATE, &req, sizeof(req), &rep, sizeof(rep));
        if (r.rc != ROTHKO_MALI_OK || r.written != sizeof(rep) || !rep.handle) {
            set_err("create_tiler_heap failed");
            return false;
        }
        tiler_heap_.handle = rep.handle;
        tiler_heap_.ctx_gpu_va = rep.tiler_heap_ctx_gpu_va;
        tiler_heap_.first_chunk_gpu_va = rep.first_heap_chunk_gpu_va;
        tiler_heap_.chunk_size = chunk_size;
        tiler_heap_.initial_chunks = initial_chunks;
        tiler_heap_.max_chunks = max_chunks;
        return true;
    }

    bool destroy_tiler_heap() {
        if (!opened_ || !tiler_heap_.handle) return false;
        RothkoMaliAbiTilerHeapDestroy req{ tiler_heap_.handle };
        auto r = tr_.call(ROTHKO_MALI_METHOD_TILER_HEAP_DESTROY, &req, sizeof(req), nullptr, 0U);
        if (r.rc != ROTHKO_MALI_OK) return false;
        tiler_heap_ = {};
        return true;
    }

    bool read_timestamp(uint64_t &ts_out, uint32_t *latest_flush_out = nullptr) const {
        ts_out = 0;
        if (!opened_) return false;
        RothkoMaliAbiTimestampReply rep{};
        auto r = tr_.call(ROTHKO_MALI_METHOD_READ_TIMESTAMP, nullptr, 0U, &rep, sizeof(rep));
        if (r.rc != ROTHKO_MALI_OK || r.written != sizeof(rep)) return false;
        ts_out = rep.timestamp;
        if (latest_flush_out) *latest_flush_out = rep.latest_flush;
        return true;
    }

    bool submit(uint32_t subq_idx, uint64_t stream_addr, uint32_t stream_size,
                uint32_t latest_flush, uint64_t &fence_out, uint32_t flags = 0U) {
        fence_out = 0;
        if (!opened_ || !group_.group_id) return false;
        RothkoMaliAbiGroupSubmit req{ group_.group_id, stream_addr, stream_size, subq_idx, latest_flush, flags };
        RothkoMaliAbiGroupSubmitReply rep{};
        auto r = tr_.call(ROTHKO_MALI_METHOD_GROUP_SUBMIT, &req, sizeof(req), &rep, sizeof(rep));
        if (r.rc != ROTHKO_MALI_OK || r.written != sizeof(rep) || !rep.fence) return false;
        fence_out = rep.fence;
        return true;
    }

    bool submit_sync(uint32_t subq_idx, uint64_t stream_addr, uint32_t stream_size,
                     uint32_t latest_flush, uint64_t &fence_out) {
        return submit(subq_idx, stream_addr, stream_size, latest_flush, fence_out,
                      ROTHKO_MALI_SUBMIT_FLAG_WAIT_SYNC);
    }

    bool wait(uint32_t subq_idx, uint64_t fence, uint64_t timeout_ns, uint64_t &completed_out) {
        completed_out = 0;
        if (!opened_ || !group_.group_id) return false;
        RothkoMaliAbiGroupWait req{ group_.group_id, fence, timeout_ns, subq_idx, 0U };
        RothkoMaliAbiGroupWaitReply rep{};
        auto r = tr_.call(ROTHKO_MALI_METHOD_GROUP_WAIT, &req, sizeof(req), &rep, sizeof(rep));
        if (r.written == sizeof(rep)) completed_out = rep.completed_fence;
        return r.rc == ROTHKO_MALI_OK && r.written == sizeof(rep) &&
               rep.group_state == ROTHKO_MALI_GROUP_STATE_OK && completed_out >= fence;
    }

    bool query_status(RothkoMaliAbiStatus &st) const {
        auto r = tr_.call(ROTHKO_MALI_METHOD_GET_STATUS, nullptr, 0U, &st, sizeof(st));
        return r.rc == ROTHKO_MALI_OK && r.written == sizeof(st);
    }
};

} // namespace rothko::mali

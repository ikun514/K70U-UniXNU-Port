// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
// XNU IOService + IOUserClient wrapper around the host-verified RothkoMaliCsf
// Phase-1 C11 core (ABI v1, 4 KiB 48-bit LPAE, fenced KMD, 15-selector dispatch).
//
// Sibling service "RothkoMaliCsf" — does NOT override IOAcceleratorES, does NOT
// bypass launch constraints, and does NOT write to QuartzCore shared cache.
// Compiled only when ROTHKO_LAB_MALI_CSF is enabled on the kernel build.
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOUserClient.h>
#include <kern/clock.h>
#include <kern/task.h>
#include <kern/task_ref.h>
#include "RothkoMaliCsfDispatch.h"
#include "RothkoMaliCsfSync.h"

namespace RothkoMaliXnu {

// IOKit owns whole CPU pages. GPU PTEs and imported byte ranges use 4 KiB.
static constexpr uint64_t kMaliPaLimit  = (1ULL << ROTHKO_MALI_PA_BITS);
static constexpr uint64_t kCpuPage = 1ULL << ARM_PGSHIFT;
static_assert(kCpuPage == 16384 && kCpuPage == 4 * ROTHKO_MALI_PAGE_SIZE,
              "expected 16 KiB XNU and 4 KiB Mali translations");
static constexpr uint64_t kMaliPaMask40 = (kMaliPaLimit - 1) & ~(kCpuPage - 1);
static constexpr uint32_t kMaxTables    = 256U;
static constexpr uint32_t kCacheLine    = 64U;

static SyncBudget syncBudget{};

struct BoCookie {
    IOMemoryDescriptor *desc = nullptr;
    uint64_t bytes = 0ULL;
    uint32_t flags = 0U;
    uint8_t prepared = 0U;
    uint8_t read_only = 0U;
    uint8_t write_combine = 0U;
    SyncMapping<IOMemoryMap> mapping{};
};

struct TableCookie {
    IOBufferMemoryDescriptor *desc = nullptr;
    uint64_t pa = 0ULL;
    uint64_t *cpu = nullptr;
    uint8_t in_use = 0U;
};

static inline void clean_range(uintptr_t start, size_t size, uint32_t direction) {
    if (!start || !size) return;
#if defined(__aarch64__)
    uint64_t ctr = 0ULL;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    const uintptr_t line = static_cast<uintptr_t>(4U) << ((ctr >> 16U) & 15U);
    const uintptr_t mask = line - 1U;
    const uintptr_t aligned = start & ~mask;
    const uintptr_t end = (start + size + mask) & ~mask;
    for (uintptr_t a = aligned; a < end; a += line) {
        if (direction == ROTHKO_MALI_SYNC_TO_DEVICE) {
            __asm__ volatile("dc cvac, %0" :: "r"(a) : "memory");
        } else {
            __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
#else
    (void)start; (void)size; (void)direction;
#endif
}

static inline uint64_t bo_page_pa_lookup(void *os_cookie, uint64_t off) {
    auto *b = static_cast<BoCookie *>(os_cookie);
    if (!b || !b->desc || (off & ROTHKO_MALI_PAGE_MASK) != 0ULL || off >= b->bytes) return 0ULL;
    IOByteCount seg_len = 0;
    addr64_t pa = b->desc->getPhysicalSegment(static_cast<IOByteCount>(off), &seg_len, kIOMemoryMapperNone);
    if (!pa || (pa & ROTHKO_MALI_PAGE_MASK) != 0ULL || seg_len < ROTHKO_MALI_PAGE_SIZE ||
        pa >= kMaliPaLimit || ROTHKO_MALI_PAGE_SIZE > kMaliPaLimit - pa) {
        return 0ULL;
    }
    return static_cast<uint64_t>(pa);
}

static inline void release_bo_cookie(BoCookie *b) {
    if (!b) return;
    if (b->desc) {
        if (b->prepared) b->desc->complete();
        b->desc->release();
    }
    IODeleteData(b, BoCookie, 1);
}

// Optional hardware bridge injected by the GPUEB/CSF platform provider.
struct HwBridge {
    void *ctx = nullptr;
    void (*flush_as_tlb)(void *ctx) = nullptr;
    int (*enqueue_packet)(void *ctx, uint32_t csg_slot, uint32_t subq_idx,
                          uint64_t ring_off, uint64_t stream_addr, uint32_t stream_size,
                          uint64_t fence, uint32_t latest_flush) = nullptr;
    int (*submit_live)(void *client_handle, uint64_t pgd_pa, uint64_t group_id,
                       uint64_t core_mask, uint32_t csg_slot, uint32_t subq_idx,
                       uint64_t stream_addr, uint32_t stream_size, uint64_t fence, bool render) = nullptr;
    int (*close_live)(void *client_handle) = nullptr;
    uint32_t (*latest_flush_live)(void) = nullptr;
    int (*terminate_csg)(void *ctx, uint32_t csg_slot, uint64_t group_id) = nullptr;
    uint8_t hw_flags = 0U;
};

} // namespace RothkoMaliXnu

extern "C" uint64_t rothkoLaunchdTime(void);
extern "C" int proc_selfpid(void);
extern "C" unsigned rothkoTrace35(const char *, unsigned long long, unsigned long long, unsigned long long);

#if defined(ROTHKO_LAB_SWIPE) && defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_MALI_METAL)
extern "C" void rothkoRghaEvent(unsigned, unsigned);
extern "C" void rothkoIconCounts(const uint32_t *);
extern "C" bool rothkoOfferRgha(const void *, unsigned);
#endif

class RothkoMaliUserClient final : public IOUserClient {
    OSDeclareDefaultStructors(RothkoMaliUserClient)

    task_t owner_ = nullptr;
    IOLock *lock_ = nullptr;
    RothkoMaliClient *kmd_ = nullptr;
    RothkoLpaeTableMeta *meta_ = nullptr;
    RothkoMaliXnu::TableCookie *tables_ = nullptr;
    RothkoMaliXnu::HwBridge bridge_{};
    RothkoMaliXnu::SyncStats syncStats_{};
    bool kmd_ready_ = false;
    bool kmd_quarantined_ = false;
    bool live_busy_ = false;
    bool live_session_opened_ = false;
    bool closing_ = false;
    uint64_t observedFence_ = 0, completedUs_ = 0, observedGroup_ = 0;
    uint32_t observedQueue_ = 0;
#if defined(ROTHKO_LAB_SWIPE) && defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_MALI_METAL)
    uint64_t rghaFence_ = 0;
    bool rghaRetired_ = false;
    unsigned rghaReports_ = 0;
    unsigned iconReports_ = 0;
    IOReturn reportIcons(IOExternalMethodArguments *args) {
        uint32_t words[ROTHKO_MALI_ICON_WORDS]{};
        const auto bytes = args->structureInputSize;
        if (iconReports_ >= 4096 || kmd_quarantined_ || !live_session_opened_ ||
            !getProvider() || !getProvider()->metaCast("RothkoCPUDisplay") ||
            !args->structureInput ||
            (bytes != sizeof(words) && bytes != ROTHKO_MALI_ICON_V1_WORDS * sizeof(uint32_t)) ||
            args->structureOutputSize != 0 || args->scalarInputCount ||
            args->scalarOutputCount) return kIOReturnBadArgument;
        __builtin_memcpy(words, args->structureInput, bytes);
        for (auto value : words) if (value > 50000000U) return kIOReturnBadArgument;
        ++iconReports_;
        rothkoIconCounts(words);
        return kIOReturnSuccess;
    }

    // This is an input-only method on the Metal accelerator. Accept a
    // single, exact-size private allocation after a matching completed
    // compute job. The display reader also compares the entire visible frame.
    IOReturn offerRgha(IOExternalMethodArguments *args) {
        if (rghaReports_ >= 8 || kmd_quarantined_ || !live_session_opened_ ||
            !getProvider() || !getProvider()->metaCast("RothkoCPUDisplay") ||
            !args->structureInput || args->structureInputSize != sizeof(RothkoMaliAbiRghaOffer) ||
            args->structureOutputSize != 0) return kIOReturnBadArgument;
        RothkoMaliAbiRghaOffer req{};
        __builtin_memcpy(&req, args->structureInput, sizeof(req));
        if (req.stage < 1 || req.stage > 11 || (req.stage == 1) != (req.handle != 0))
            return kIOReturnBadArgument;
        ++rghaReports_;
        if (!req.handle) {
            rothkoRghaEvent(req.stage, 0);
            return kIOReturnSuccess;
        }
        if (!rghaRetired_ || req.pitch < 1220U * 8U || req.pitch > 16384U || (req.pitch & 7U))
            return kIOReturnNotReady;
        rghaRetired_ = false;
        constexpr uint64_t bytes = 1220ULL * 2712ULL * 4ULL;
        constexpr uint64_t rounded = (bytes + 4095ULL) & ~4095ULL;
        for (const auto &bo : kmd_->bos) {
            if (bo.handle != req.handle || !bo.in_use || bo.free_requested || bo.quarantined ||
                !bo.cpu_map_count || !bo.vm_map_count || bo.bytes != rounded ||
                bo.flags != ROTHKO_MALI_BO_FLAG_WRITE_COMBINE) continue;
            // Only alloc_bo_cb creates such a cookie. BO_IMPORT always
            // sets HOST_IMPORTED, and its descriptor is never downcast.
            auto *cookie = static_cast<RothkoMaliXnu::BoCookie *>(bo.os_cookie);
            if (!cookie || !cookie->desc || cookie->read_only || !cookie->prepared ||
                cookie->flags != bo.flags || cookie->bytes != rounded ||
                cookie->desc->getLength() != rounded) break;
            auto *buffer = static_cast<IOBufferMemoryDescriptor *>(cookie->desc);
            const auto *data = buffer->getBytesNoCopy();
            if (!data) break;
            const bool accepted = rothkoOfferRgha(data, req.pitch);
            if (!accepted) rothkoRghaEvent(12, req.pitch);
            return accepted ? kIOReturnSuccess : kIOReturnBusy;
        }
        rothkoRghaEvent(13, req.pitch);
        return kIOReturnBadArgument;
    }
#endif

    // Called with lock_ held. A later completion must never be charged to
    // an older wait. Record at most the first successful observation.
    void observeWait(uint64_t group, uint32_t queue, uint64_t fence) {
        if (fence && fence == observedFence_ && group == observedGroup_ && queue == observedQueue_) {
            rothkoTrace35("MRETURN", fence, completedUs_, rothkoLaunchdTime());
            observedFence_ = 0;
        }
    }

    static bool permitted(task_t task) {
        return task && task == current_task() &&
            clientHasPrivilege(task, kIOClientPrivilegeForeground) == kIOReturnSuccess;
    }

    static IOReturn to_io_return(int rc) {
        switch (rc) {
        case ROTHKO_MALI_OK:             return kIOReturnSuccess;
        case ROTHKO_MALI_ERR_INVAL:      return kIOReturnBadArgument;
        case ROTHKO_MALI_ERR_UNALIGNED:  return kIOReturnNotAligned;
        case ROTHKO_MALI_ERR_RANGE:      return kIOReturnBadArgument;
        case ROTHKO_MALI_ERR_NOMEM:      return kIOReturnNoMemory;
        case ROTHKO_MALI_ERR_NOT_FOUND:  return kIOReturnNotFound;
        case ROTHKO_MALI_ERR_EXISTS:     return kIOReturnBusy;
        case ROTHKO_MALI_ERR_BUSY:       return kIOReturnBusy;
        case ROTHKO_MALI_ERR_PERM:       return kIOReturnNotPrivileged;
        case ROTHKO_MALI_ERR_TIMEOUT:    return kIOReturnTimeout;
        case ROTHKO_MALI_ERR_FAULT:      return kIOReturnIOError;
        case ROTHKO_MALI_ERR_CLOSING:    return kIOReturnAborted;
        case ROTHKO_MALI_ERR_QUARANTINE: return kIOReturnNotReady;
        default:                         return kIOReturnError;
        }
    }

    static uint64_t *lpae_alloc_cb(void *ctx, uint64_t *pa_out) {
        auto *self = static_cast<RothkoMaliUserClient *>(ctx);
        int idx = -1;
        for (uint32_t i = 0; i < RothkoMaliXnu::kMaxTables; ++i) {
            if (!self->tables_[i].in_use) { idx = static_cast<int>(i); break; }
        }
        if (idx < 0) return nullptr;
        auto *desc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
            kernel_task,
            static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
            RothkoMaliXnu::kCpuPage, RothkoMaliXnu::kMaliPaMask40);
        if (!desc) return nullptr;
        if (desc->prepare(kIODirectionInOut) != kIOReturnSuccess) {
            desc->release();
            return nullptr;
        }
        IOByteCount seg_len = 0;
        addr64_t pa = desc->getPhysicalSegment(0, &seg_len, kIOMemoryMapperNone);
        auto *cpu = static_cast<uint64_t *>(desc->getBytesNoCopy());
        if (!cpu || !pa || (pa & ROTHKO_MALI_PAGE_MASK) != 0ULL || seg_len < ROTHKO_MALI_PAGE_SIZE ||
            pa >= RothkoMaliXnu::kMaliPaLimit) {
            desc->complete();
            desc->release();
            return nullptr;
        }
        self->tables_[idx] = { desc, static_cast<uint64_t>(pa), cpu, 1U };
        *pa_out = static_cast<uint64_t>(pa);
        return cpu;
    }

    static void lpae_free_cb(void *ctx, uint64_t pa, uint64_t *cpu) {
        auto *self = static_cast<RothkoMaliUserClient *>(ctx);
        for (uint32_t i = 0; i < RothkoMaliXnu::kMaxTables; ++i) {
            auto &t = self->tables_[i];
            if (t.in_use && t.pa == pa && t.cpu == cpu) {
                if (t.desc) {
                    t.desc->complete();
                    t.desc->release();
                }
                t = {};
                return;
            }
        }
    }

    static uint64_t *lpae_pa_to_cpu_cb(void *ctx, uint64_t pa) {
        auto *self = static_cast<RothkoMaliUserClient *>(ctx);
        for (uint32_t i = 0; i < RothkoMaliXnu::kMaxTables; ++i) {
            if (self->tables_[i].in_use && self->tables_[i].pa == pa) return self->tables_[i].cpu;
        }
        return nullptr;
    }

    static void lpae_flush_cb(void *, uint64_t *cpu, size_t bytes) {
        RothkoMaliXnu::clean_range(reinterpret_cast<uintptr_t>(cpu), bytes, ROTHKO_MALI_SYNC_TO_DEVICE);
    }

    static void hw_release_bo_cb(void *ctx, void *cookie, uint64_t, uint32_t) {
        auto *b = static_cast<RothkoMaliXnu::BoCookie *>(cookie);
        auto *self = static_cast<RothkoMaliUserClient *>(ctx);
        if (b) b->mapping.drop(RothkoMaliXnu::syncBudget, self->syncStats_);
        RothkoMaliXnu::release_bo_cookie(b);
    }

    static void hw_flush_tlb_cb(void *ctx) {
        auto *self = static_cast<RothkoMaliUserClient *>(ctx);
        if (self->bridge_.flush_as_tlb) self->bridge_.flush_as_tlb(self->bridge_.ctx);
    }

    static int hw_cache_sync_cb(void *ctx, void *cookie, uint64_t offset, uint64_t size, uint32_t direction) {
        auto *b = static_cast<RothkoMaliXnu::BoCookie *>(cookie);
        if (!b || !b->desc || offset > b->bytes || size > b->bytes - offset) return ROTHKO_MALI_ERR_RANGE;
        /* Always maintain PoC even for WC-flagged BOs: IOBufferMemoryDescriptor holds a
         * Normal-WB kernel mapping, and G720 AS0 uses NC (attr_idx=1). */
        auto *self = static_cast<RothkoMaliUserClient *>(ctx);
        const bool imported = (b->flags & ROTHKO_MALI_BO_FLAG_HOST_IMPORTED) != 0;
        const bool ok = b->mapping.sync(RothkoMaliXnu::syncBudget, self->syncStats_,
            imported, b->bytes, offset, size,
            [b](uint64_t start, uint64_t length) {
                return b->desc->createMappingInTask(kernel_task, 0, kIOMapAnywhere, start, length);
            },
            [direction](uintptr_t va, uint64_t length) {
                RothkoMaliXnu::clean_range(va, static_cast<size_t>(length), direction);
            });
        return ok ? ROTHKO_MALI_OK : ROTHKO_MALI_ERR_NOMEM;
    }

    static int hw_enqueue_cb(void *ctx, uint32_t csg_slot, uint32_t subq_idx,
                             uint64_t ring_off, uint64_t stream_addr, uint32_t stream_size,
                             uint64_t fence, uint32_t latest_flush) {
        auto *self = static_cast<RothkoMaliUserClient *>(ctx);
        if (self->bridge_.submit_live) {
            if (self->live_busy_) return ROTHKO_MALI_ERR_BUSY;
            if (!self->kmd_ || !self->kmd_->lpae.pgd_pa ||
                stream_addr < ROTHKO_MALI_USER_VA_MIN ||
                (stream_addr & ROTHKO_MALI_PAGE_MASK) != 0ULL ||
                stream_size == 0U || stream_size > ROTHKO_MALI_DEFAULT_RING) {
                return ROTHKO_MALI_ERR_RANGE;
            }
            RothkoMaliGroup *g = rothko_mali_group_acquire(self->kmd_, self->live_group_id_);
            if (!g) return ROTHKO_MALI_ERR_INVAL;
            const uint64_t core_mask = g->compute_core_mask;
            rothko_mali_group_release(self->kmd_, g);
            if (!core_mask || (core_mask & ~ROTHKO_MALI_MAX_CORES_MASK))
                return ROTHKO_MALI_ERR_INVAL;
            self->retain();
            self->live_busy_ = true;
#if defined(ROTHKO_LAB_SWIPE) && defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_MALI_METAL)
            self->rghaRetired_ = false;
            self->rghaFence_ = (!self->live_render_ && stream_size == 176) ? fence : 0;
#endif
            const int rc = self->bridge_.submit_live(self, self->kmd_->lpae.pgd_pa,
                                                     self->live_group_id_, core_mask,
                                                     csg_slot, subq_idx,
                                                     stream_addr, stream_size, fence, self->live_render_);
            if (rc != ROTHKO_MALI_OK) {
                self->live_busy_ = false;
                self->release();
            } else if (!self->live_session_opened_) {
                // Separate from the in-flight job reference. Keep the
                // IOUserClient and its lock alive until AS0 has drained.
                self->retain();
                self->live_session_opened_ = true;
            }
            return rc;
        }
        if (!self->bridge_.enqueue_packet) return ROTHKO_MALI_ERR_PERM;
        return self->bridge_.enqueue_packet(self->bridge_.ctx, csg_slot, subq_idx,
                                            ring_off, stream_addr, stream_size, fence, latest_flush);
    }

    uint64_t live_group_id_ = 0ULL;
    bool live_render_ = false;

    static bool is_readonly_selector(uint32_t sel) {
        return sel == ROTHKO_MALI_METHOD_QUERY_DEVICE_INFO ||
               sel == ROTHKO_MALI_METHOD_GET_STATUS ||
               sel == ROTHKO_MALI_METHOD_GROUP_WAIT ||
               sel == ROTHKO_MALI_METHOD_GROUP_GET_STATE ||
               sel == ROTHKO_MALI_METHOD_READ_TIMESTAMP;
    }

    static int hw_terminate_cb(void *ctx, uint32_t csg_slot, uint64_t group_id) {
        auto *self = static_cast<RothkoMaliUserClient *>(ctx);
        if (!self->bridge_.terminate_csg) return 0;
        return self->bridge_.terminate_csg(self->bridge_.ctx, csg_slot, group_id);
    }

    static int hw_write_bo_qword_cb(void *, void *cookie, uint64_t offset, uint64_t value) {
        auto *b = static_cast<RothkoMaliXnu::BoCookie *>(cookie);
        if (!b || !b->desc || (offset & 7ULL) != 0ULL || offset + 8ULL > b->bytes) {
            return ROTHKO_MALI_ERR_RANGE;
        }
        const uint64_t page_off = offset & ~ROTHKO_MALI_PAGE_MASK;
        const uint64_t in_page = offset & ROTHKO_MALI_PAGE_MASK;
        IOMemoryMap *m = b->desc->createMappingInTask(kernel_task, 0, kIOMapAnywhere,
                                                      page_off, ROTHKO_MALI_PAGE_SIZE);
        if (!m) return ROTHKO_MALI_ERR_NOMEM;
        const uintptr_t va = static_cast<uintptr_t>(m->getVirtualAddress()) + static_cast<uintptr_t>(in_page);
        *reinterpret_cast<volatile uint64_t *>(va) = value;
        RothkoMaliXnu::clean_range(va, sizeof(uint64_t), ROTHKO_MALI_SYNC_TO_DEVICE);
        m->release();
        return ROTHKO_MALI_OK;
    }

    static int hw_read_timestamp_cb(void *ctx, uint64_t *ts_out, uint32_t *latest_flush_out) {
        if (!ts_out || !latest_flush_out) return ROTHKO_MALI_ERR_INVAL;
        auto *self = static_cast<RothkoMaliUserClient *>(ctx);
        uint64_t cnt = 0ULL;
#if defined(__aarch64__)
        __asm__ volatile("isb\n mrs %0, cntpct_el0" : "=r"(cnt));
#endif
        *ts_out = cnt;
        *latest_flush_out = self->bridge_.latest_flush_live ? self->bridge_.latest_flush_live() : 0U;
        return ROTHKO_MALI_OK;
    }

    static int alloc_bo_cb(void *, uint64_t bytes, uint32_t flags, uint32_t,
                           uint64_t *pa_base_out, void **os_cookie_out,
                           uint64_t (**page_pa_cb_out)(void *, uint64_t)) {
        IOOptionBits opts = kIODirectionInOut;
        if (flags & ROTHKO_MALI_BO_FLAG_CONTIGUOUS) opts |= kIOMemoryPhysicallyContiguous;
        constexpr uint64_t mask = RothkoMaliXnu::kCpuPage - 1;
        if (!bytes || bytes > UINT64_MAX - mask) return ROTHKO_MALI_ERR_RANGE;
        const uint64_t capacity = (bytes + mask) & ~mask;
        auto *desc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
            kernel_task, opts, static_cast<mach_vm_size_t>(capacity), RothkoMaliXnu::kMaliPaMask40);
        if (!desc) return ROTHKO_MALI_ERR_NOMEM;
        // Clear even the unused tail of the last CPU mapping. The transport
        // requires IOConnectMapMemory64 to report the logical size exactly.
        void *cpu = desc->getBytesNoCopy();
        if (!cpu) { desc->release(); return ROTHKO_MALI_ERR_NOMEM; }
        bzero(cpu, static_cast<size_t>(capacity));
        RothkoMaliXnu::clean_range(reinterpret_cast<uintptr_t>(cpu), static_cast<size_t>(capacity),
                                   ROTHKO_MALI_SYNC_FROM_DEVICE);
        desc->setLength(static_cast<IOByteCount>(bytes));
        if (desc->getLength() != bytes) { desc->release(); return ROTHKO_MALI_ERR_RANGE; }
        if (desc->prepare(kIODirectionInOut) != kIOReturnSuccess) {
            desc->release();
            return ROTHKO_MALI_ERR_NOMEM;
        }
        for (uint64_t off = 0; off < bytes; off += ROTHKO_MALI_PAGE_SIZE) {
            IOByteCount seg_len = 0;
            addr64_t pa = desc->getPhysicalSegment(static_cast<IOByteCount>(off), &seg_len, kIOMemoryMapperNone);
            if (!pa || (pa & ROTHKO_MALI_PAGE_MASK) != 0ULL || seg_len < ROTHKO_MALI_PAGE_SIZE ||
                pa >= RothkoMaliXnu::kMaliPaLimit) {
                desc->complete();
                desc->release();
                return ROTHKO_MALI_ERR_RANGE;
            }
        }
        auto *cookie = IONewData(RothkoMaliXnu::BoCookie, 1);
        if (!cookie) { desc->complete(); desc->release(); return ROTHKO_MALI_ERR_NOMEM; }
        *cookie = { desc, bytes, flags, 1U, 0U,
                    static_cast<uint8_t>((flags & ROTHKO_MALI_BO_FLAG_WRITE_COMBINE) ? 1U : 0U) };
        *pa_base_out = 0ULL;
        *os_cookie_out = cookie;
        *page_pa_cb_out = RothkoMaliXnu::bo_page_pa_lookup;
        return ROTHKO_MALI_OK;
    }

    static int import_bo_cb(void *ctx, uint64_t user_va, uint64_t bytes, uint32_t flags,
                            uint64_t *pa_base_out, void **os_cookie_out,
                            uint64_t (**page_pa_cb_out)(void *, uint64_t)) {
        auto *self = static_cast<RothkoMaliUserClient *>(ctx);
        if (!self->owner_ || self->owner_ != current_task()) return ROTHKO_MALI_ERR_PERM;
        uint8_t ro = 0U;
        IOMemoryDescriptor *desc = IOMemoryDescriptor::withAddressRange(
            static_cast<mach_vm_address_t>(user_va), static_cast<mach_vm_size_t>(bytes),
            kIODirectionInOut, self->owner_);
        if (!desc) return ROTHKO_MALI_ERR_NOMEM;
        if (desc->prepare(kIODirectionInOut) != kIOReturnSuccess) {
            desc->release();
            desc = IOMemoryDescriptor::withAddressRange(
                static_cast<mach_vm_address_t>(user_va), static_cast<mach_vm_size_t>(bytes),
                kIODirectionOut, self->owner_);
            if (!desc) return ROTHKO_MALI_ERR_NOMEM;
            if (desc->prepare(kIODirectionOut) != kIOReturnSuccess) {
                desc->release();
                return ROTHKO_MALI_ERR_PERM;
            }
            ro = 1U;
        }
        for (uint64_t off = 0; off < bytes; off += ROTHKO_MALI_PAGE_SIZE) {
            IOByteCount seg_len = 0;
            addr64_t pa = desc->getPhysicalSegment(static_cast<IOByteCount>(off), &seg_len, kIOMemoryMapperNone);
            if (!pa || (pa & ROTHKO_MALI_PAGE_MASK) != 0ULL || seg_len < ROTHKO_MALI_PAGE_SIZE ||
                pa >= RothkoMaliXnu::kMaliPaLimit) {
                desc->complete();
                desc->release();
                return ROTHKO_MALI_ERR_RANGE;
            }
        }
        auto *cookie = IONewData(RothkoMaliXnu::BoCookie, 1);
        if (!cookie) { desc->complete(); desc->release(); return ROTHKO_MALI_ERR_NOMEM; }
        *cookie = { desc, bytes, flags, 1U, ro, 0U };
        *pa_base_out = 0ULL;
        *os_cookie_out = cookie;
        *page_pa_cb_out = RothkoMaliXnu::bo_page_pa_lookup;
        return ROTHKO_MALI_OK;
    }

public:
    bool bind(task_t task, void *security, OSDictionary *properties, RothkoMaliXnu::HwBridge bridge) {
        if (owner_ || !permitted(task) || !initWithTask(task, security, 0, properties)) return false;
        lock_ = IOLockAlloc();
        if (!lock_) return false;
        kmd_ = IONewData(RothkoMaliClient, 1);
        meta_ = IONewData(RothkoLpaeTableMeta, RothkoMaliXnu::kMaxTables);
        tables_ = IONewData(RothkoMaliXnu::TableCookie, RothkoMaliXnu::kMaxTables);
        if (!kmd_ || !meta_ || !tables_) {
            if (tables_) { IODeleteData(tables_, RothkoMaliXnu::TableCookie, RothkoMaliXnu::kMaxTables); tables_ = nullptr; }
            if (meta_) { IODeleteData(meta_, RothkoLpaeTableMeta, RothkoMaliXnu::kMaxTables); meta_ = nullptr; }
            if (kmd_) { IODeleteData(kmd_, RothkoMaliClient, 1); kmd_ = nullptr; }
            IOLockFree(lock_);
            lock_ = nullptr;
            return false;
        }
        bzero(kmd_, sizeof(*kmd_));
        bzero(meta_, sizeof(*meta_) * RothkoMaliXnu::kMaxTables);
        bzero(tables_, sizeof(*tables_) * RothkoMaliXnu::kMaxTables);
        bridge_ = bridge;
        RothkoMaliHwOps hops = {
            this, hw_release_bo_cb, hw_flush_tlb_cb, hw_cache_sync_cb,
            hw_enqueue_cb, hw_terminate_cb, hw_write_bo_qword_cb, hw_read_timestamp_cb
        };
        RothkoLpaeOps lops = { this, lpae_alloc_cb, lpae_free_cb, lpae_pa_to_cpu_cb, lpae_flush_cb };
        if (rothko_mali_init(kmd_, &hops, &lops, meta_, RothkoMaliXnu::kMaxTables, bridge_.hw_flags) != ROTHKO_MALI_OK) {
            IODeleteData(tables_, RothkoMaliXnu::TableCookie, RothkoMaliXnu::kMaxTables); tables_ = nullptr;
            IODeleteData(meta_, RothkoLpaeTableMeta, RothkoMaliXnu::kMaxTables); meta_ = nullptr;
            IODeleteData(kmd_, RothkoMaliClient, 1); kmd_ = nullptr;
            IOLockFree(lock_);
            lock_ = nullptr;
            return false;
        }
        task_reference(task);
        owner_ = task;
        kmd_ready_ = true;
        return true;
    }

    bool drainAndCloseLiveSession() {
        if (!lock_) return true;
        bool need_live_close = false;
        IOLockLock(lock_);
        if (closing_) {
            IOLockUnlock(lock_);
            return false;
        }
        closing_ = true;
        if (live_busy_) {
            AbsoluteTime deadline = 0;
            clock_interval_to_deadline(15000U, kMillisecondScale, &deadline);
            while (live_busy_) {
                if (IOLockSleepDeadline(lock_, &live_busy_, deadline, THREAD_UNINT) != THREAD_AWAKENED) {
                    break;
                }
            }
        }
        if (!live_busy_ && live_session_opened_ && bridge_.close_live) {
            need_live_close = true;
            live_session_opened_ = false;
        } else if (live_busy_ || live_session_opened_) {
            kmd_quarantined_ = true;
        }
        IOLockUnlock(lock_);

        if (need_live_close) {
            const int lrc = bridge_.close_live(this);
            if (lrc != 0) {
                IOLockLock(lock_);
                kmd_quarantined_ = true;
                IOLockUnlock(lock_);
            } else {
                // Only a confirmed close balances the resident reference.
                release();
            }
        }
        return true;
    }

    void free() override {
        drainAndCloseLiveSession();
        if (lock_) {
            IOLockLock(lock_);
            if (kmd_ready_ && kmd_ && !kmd_quarantined_) {
                const int rc = rothko_mali_client_close(kmd_);
                if (rc == ROTHKO_MALI_OK) {
                    kmd_ready_ = false;
                } else {
                    kmd_quarantined_ = true;
                }
            }
            IOLockUnlock(lock_);
            IOLockFree(lock_);
            lock_ = nullptr;
        }
        if (!kmd_quarantined_) {
            if (tables_) { IODeleteData(tables_, RothkoMaliXnu::TableCookie, RothkoMaliXnu::kMaxTables); tables_ = nullptr; }
            if (meta_) { IODeleteData(meta_, RothkoLpaeTableMeta, RothkoMaliXnu::kMaxTables); meta_ = nullptr; }
            if (kmd_) { IODeleteData(kmd_, RothkoMaliClient, 1); kmd_ = nullptr; }
        }
        if (owner_) {
            task_deallocate(owner_);
            owner_ = nullptr;
        }
        IOUserClient::free();
    }

    void liveLock() {
        if (lock_) IOLockLock(lock_);
    }

    void liveUnlock() {
        if (lock_) IOLockUnlock(lock_);
    }

    int liveMapPage(uint64_t va, uint64_t pa, uint8_t rd, uint8_t wr, uint8_t ex, uint8_t attr_idx) {
        if (!kmd_ready_ || !kmd_) return ROTHKO_MALI_ERR_CLOSING;
        RothkoLpaeAttr attr{};
        attr.read = rd;
        attr.write = wr;
        attr.exec = ex;
        attr.share_inner = 0U;
        attr.memattr_idx = attr_idx;
        return rothko_lpae_map_page(&kmd_->lpae, va, pa, attr);
    }

    int liveUnmapPage(uint64_t va) {
        if (!kmd_ready_ || !kmd_) return ROTHKO_MALI_ERR_CLOSING;
        return rothko_lpae_unmap_page(&kmd_->lpae, va);
    }

    int liveTranslate(uint64_t va, uint64_t *pa_out, uint64_t *pte_out) {
        if (!kmd_ready_ || !kmd_) return ROTHKO_MALI_ERR_CLOSING;
        return rothko_lpae_translate(&kmd_->lpae, va, pa_out, pte_out);
    }

    void completeLive(uint64_t group_id, uint32_t subq_idx, uint64_t fence, uint32_t fault_flags) {
        if (lock_) {
            IOLockLock(lock_);
            if (kmd_ready_ && kmd_) {
                uint64_t extract = 0ULL;
                RothkoMaliGroup *g = rothko_mali_group_acquire(kmd_, group_id);
                if (g) {
                    if (subq_idx < g->subqueue_count) extract = g->subq[subq_idx].insert_off;
                    rothko_mali_group_release(kmd_, g);
                }
                uint32_t rb = 0U, rv = 0U;
                const int rc = rothko_mali_complete_and_retire(
                    kmd_, group_id, subq_idx, fence, extract, fault_flags, &rb, &rv);
#if defined(ROTHKO_LAB_SWIPE) && defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_MALI_METAL)
                rghaRetired_ = rc == ROTHKO_MALI_OK && !fault_flags && fence && fence == rghaFence_;
                rghaFence_ = 0;
#endif
                rothkoTrace35("MLIVECMP", static_cast<unsigned long long>(rc < 0 ? -rc : 0),
                              fence, fault_flags);
            }
            if (fault_flags & ROTHKO_MALI_GROUP_STATE_QUARANTINED) {
                kmd_quarantined_ = true;
            }
            live_busy_ = false;
            live_group_id_ = 0ULL;
            observedFence_ = !fault_flags && fence <= 8 ? fence : 0;
            if (observedFence_) {
                observedGroup_ = group_id;
                observedQueue_ = subq_idx;
                completedUs_ = rothkoLaunchdTime();
            }
            IOLockWakeup(lock_, &live_busy_, false);
            IOLockUnlock(lock_);
        }
        release();
    }

    IOReturn clientClose() override {
        if (!drainAndCloseLiveSession()) return kIOReturnBusy;
        if (lock_) {
            IOLockLock(lock_);
            if (kmd_ready_ && kmd_) {
                if (!kmd_quarantined_) {
                    const int rc = rothko_mali_client_close(kmd_);
                    rothkoTrace35("MALICLOSE", static_cast<unsigned long long>(rc < 0 ? -rc : 0),
                                  kmd_->total_submissions, kmd_->total_completions);
                    rothkoTrace35("MSYNCMAP", syncStats_.kept, syncStats_.hits, syncStats_.dropped);
                    if (rc == ROTHKO_MALI_OK) kmd_ready_ = false;
                    else kmd_quarantined_ = true;
                } else {
                    rothkoTrace35("MALICLOSE", 12ULL,
                                  kmd_->total_submissions, kmd_->total_completions);
                }
            }
            IOLockUnlock(lock_);
        }
        terminate();
        return kIOReturnSuccess;
    }

    IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory) override {
        if (!memory || !options || !type) return kIOReturnBadArgument;
        *memory = nullptr;
        if (!lock_ || !permitted(owner_)) return kIOReturnNotPrivileged;
        IOReturn rc = kIOReturnNotFound;
        IOLockLock(lock_);
        if (kmd_ready_ && kmd_) {
            for (uint32_t i = 0; i < ROTHKO_MALI_MAX_BOS; ++i) {
                const auto &bo = kmd_->bos[i];
                if (bo.in_use && !bo.free_requested && bo.cpu_map_token == type && bo.cpu_map_count > 0U) {
                    auto *cookie = static_cast<RothkoMaliXnu::BoCookie *>(bo.os_cookie);
                    if (cookie && cookie->desc) {
                        cookie->desc->retain();
                        *memory = cookie->desc;
                        /* Keep user and kernel mappings both Normal-WB (matching IOBufferMemoryDescriptor)
                         * to avoid ARM64 mismatched cacheability aliases; explicit BO_CPU_SYNC maintains PoC. */
                        *options = kIOMapDefaultCache;
                        if (cookie->read_only) *options |= kIOMapReadOnly;
                        rc = kIOReturnSuccess;
                    }
                    break;
                }
            }
        }
        IOLockUnlock(lock_);
        return rc;
    }

    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
                            IOExternalMethodDispatch *, OSObject *, void *) override {
        if (!args || !lock_) return kIOReturnBadArgument;
        const uint64_t entryUs = selector == ROTHKO_MALI_METHOD_GROUP_SUBMIT
            ? rothkoLaunchdTime() : 0;
        if (!permitted(owner_)) {
            args->scalarOutputCount = 0;
            args->structureOutputSize = 0;
            args->structureOutputDescriptorSize = 0;
            return kIOReturnNotPrivileged;
        }
        if (args->scalarInputCount || args->scalarOutputCount ||
            args->structureInputDescriptor || args->structureOutputDescriptor) {
            return kIOReturnBadArgument;
        }
        IOLockLock(lock_);
        if (!kmd_ready_ || !kmd_) {
            IOLockUnlock(lock_);
            return kIOReturnNotOpen;
        }
        if (closing_) {
            IOLockUnlock(lock_);
            return kIOReturnAborted;
        }
        if (live_busy_ && !is_readonly_selector(selector)) {
            IOLockUnlock(lock_);
            return kIOReturnBusy;
        }
#if defined(ROTHKO_LAB_SWIPE) && defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_MALI_METAL)
        if (selector == ROTHKO_MALI_RGHA_OFFER || selector == ROTHKO_MALI_ICON_COUNTS) {
            const IOReturn result = selector == ROTHKO_MALI_RGHA_OFFER ? offerRgha(args) : reportIcons(args);
            IOLockUnlock(lock_);
            return result;
        }
#endif
        const uint64_t lockedUs = entryUs ? rothkoLaunchdTime() : 0;
        RothkoMaliAbiGroupSubmit sreq{};
        bool have_sreq = false;
        if (selector == ROTHKO_MALI_METHOD_GROUP_SUBMIT &&
            args->structureInput && args->structureInputSize == sizeof(RothkoMaliAbiGroupSubmit)) {
            memcpy(&sreq, args->structureInput, sizeof(sreq));
            live_group_id_ = sreq.group_id;
            live_render_ = (sreq.flags & ROTHKO_MALI_SUBMIT_FLAG_RENDER) != 0;
            have_sreq = true;
        }
        RothkoMaliAbiGroupWait wreq{};
        if (selector == ROTHKO_MALI_METHOD_GROUP_WAIT &&
            args->structureInput && args->structureInputSize == sizeof(wreq)) {
            memcpy(&wreq, args->structureInput, sizeof(wreq));
            if (live_busy_ && wreq.reserved == 0U && wreq.timeout_ns > 0ULL) {
                const uint64_t wait_us = wreq.timeout_ns >= 5000000000ULL
                    ? 5000000ULL : (wreq.timeout_ns + 999ULL) / 1000ULL;
                AbsoluteTime deadline = 0;
                clock_interval_to_deadline(static_cast<uint32_t>(wait_us), kMicrosecondScale, &deadline);
                while (live_busy_ && kmd_ready_ && !closing_) {
                    bool done = false;
                    RothkoMaliGroup *g = rothko_mali_group_acquire(kmd_, wreq.group_id);
                    if (!g || wreq.subqueue_idx >= g->subqueue_count) {
                        if (g) rothko_mali_group_release(kmd_, g);
                        break;
                    }
                    done = (g->subq[wreq.subqueue_idx].completed_fence >= wreq.fence);
                    rothko_mali_group_release(kmd_, g);
                    if (done) break;
                    if (IOLockSleepDeadline(lock_, &live_busy_, deadline, THREAD_ABORTSAFE) != THREAD_AWAKENED) {
                        break;
                    }
                }
            }
        }
        if (selector == ROTHKO_MALI_METHOD_VM_MAP &&
            args->structureInput && args->structureInputSize == sizeof(RothkoMaliAbiVmMap)) {
            RothkoMaliAbiVmMap req{};
            memcpy(&req, args->structureInput, sizeof(req));
            if (req.flags & ROTHKO_MALI_VM_FLAG_WRITE) {
                for (uint32_t i = 0; i < ROTHKO_MALI_MAX_BOS; ++i) {
                    const auto &bo = kmd_->bos[i];
                    if (bo.in_use && !bo.free_requested && bo.handle == req.handle) {
                        auto *cookie = static_cast<RothkoMaliXnu::BoCookie *>(bo.os_cookie);
                        if (cookie && cookie->read_only) {
                            IOLockUnlock(lock_);
                            return kIOReturnNotPrivileged;
                        }
                        break;
                    }
                }
            }
        }
        RothkoMaliAllocOps aops = { this, alloc_bo_cb, import_bo_cb };
        size_t wrote = 0;
        int rc = rothko_mali_dispatch(kmd_, &aops, selector,
                                      args->structureInput, args->structureInputSize,
                                      args->structureOutput, args->structureOutputSize,
                                      &wrote);
        args->structureOutputSize = static_cast<uint32_t>(wrote);
        RothkoMaliAbiGroupSubmitReply srep{};
        if (rc == ROTHKO_MALI_OK && have_sreq && bridge_.submit_live) {
            if (args->structureOutput && wrote == sizeof(srep)) {
                memcpy(&srep, args->structureOutput, sizeof(srep));
                if (srep.fence && srep.fence <= 8)
                    rothkoTrace35("MENTRY", srep.fence, entryUs, lockedUs);
            }
        }
        if (rc == ROTHKO_MALI_OK && have_sreq &&
            (sreq.flags & ROTHKO_MALI_SUBMIT_FLAG_WAIT_SYNC) && bridge_.submit_live) {
            AbsoluteTime deadline = 0;
            clock_interval_to_deadline(5000U, kMillisecondScale, &deadline);
            while (live_busy_ && kmd_ready_) {
                if (IOLockSleepDeadline(lock_, &live_busy_, deadline, THREAD_ABORTSAFE) != THREAD_AWAKENED) {
                    break;
                }
            }
            if (live_busy_ || !kmd_ready_) {
                rc = ROTHKO_MALI_ERR_TIMEOUT;
            } else {
                RothkoMaliGroup *g = rothko_mali_group_acquire(kmd_, sreq.group_id);
                if (!g || sreq.subqueue_idx >= g->subqueue_count) {
                    if (g) rothko_mali_group_release(kmd_, g);
                    rc = ROTHKO_MALI_ERR_NOT_FOUND;
                } else {
                    const uint64_t cmp = g->subq[sreq.subqueue_idx].completed_fence;
                    const uint32_t gst = g->state;
                    rothko_mali_group_release(kmd_, g);
                    if (cmp < srep.fence) rc = ROTHKO_MALI_ERR_TIMEOUT;
                    else if (gst & ROTHKO_MALI_GROUP_STATE_FATAL_FAULT) rc = ROTHKO_MALI_ERR_FAULT;
                    else observeWait(sreq.group_id, sreq.subqueue_idx, srep.fence);
                }
            }
        }
        if (rc == ROTHKO_MALI_OK && selector == ROTHKO_MALI_METHOD_GROUP_WAIT &&
            bridge_.submit_live && args->structureInputSize == sizeof(RothkoMaliAbiGroupWait)) {
            observeWait(wreq.group_id, wreq.subqueue_idx, wreq.fence);
        }
        if (rc != ROTHKO_MALI_OK) {
            static uint32_t sErrLogged = 0U;
            const uint32_t n = __atomic_fetch_add(&sErrLogged, 1U, __ATOMIC_RELAXED);
            if (n < 8U) rothkoTrace35("MLIVE", 91ULL, selector, static_cast<unsigned long long>(rc < 0 ? -rc : 0));
        }
        IOLockUnlock(lock_);
        return to_io_return(rc);
    }
};
OSDefineMetaClassAndStructors(RothkoMaliUserClient, IOUserClient)

// Keep the caller identity and foreground checks common to both providers.
static inline IOReturn rothkoOpenMaliClient(IOService *provider, RothkoMaliXnu::HwBridge bridge,
        task_t task, void *security, UInt32 type, OSDictionary *properties, IOUserClient **out) {
    if (!out) return kIOReturnBadArgument;
    *out = nullptr;
    if (type != 0U && type != ROTHKO_MALI_METAL_CONNECT) return kIOReturnBadArgument;
    if (!task || task != current_task()) {
        return kIOReturnNotPrivileged;
    }
    const bool fg = IOUserClient::clientHasPrivilege(task, kIOClientPrivilegeForeground) == kIOReturnSuccess;
    rothkoTrace35("MLIVE", 90ULL, static_cast<unsigned long long>(proc_selfpid()),
                  (static_cast<unsigned long long>(type) << 8) | (fg ? 1ULL : 0ULL));
    if (!fg) {
        return kIOReturnNotPrivileged;
    }
    auto *client = new RothkoMaliUserClient;
    if (!client) return kIOReturnNoMemory;
    if (!client->bind(task, security, properties, bridge) || !client->attach(provider)) {
        client->release();
        return kIOReturnError;
    }
    if (!client->start(provider)) {
        client->detach(provider);
        client->release();
        return kIOReturnError;
    }
#if defined(ROTHKO_LAB_MALI_METAL)
    if (type == ROTHKO_MALI_METAL_CONNECT) client->setProperty("NativeSandboxGrant", kOSBooleanTrue);
#endif
    *out = client;
    return kIOReturnSuccess;
}

class RothkoMaliCsfService final : public IOService {
    OSDeclareDefaultStructors(RothkoMaliCsfService)
    RothkoMaliXnu::HwBridge bridge_{};

public:
    void setBridge(RothkoMaliXnu::HwBridge b) { bridge_ = b; }

    IOReturn newUserClient(task_t t, void *s, UInt32 type, OSDictionary *p, IOUserClient **out) override {
        return rothkoOpenMaliClient(this, bridge_, t, s, type, p, out);
    }
    IOReturn newUserClient(task_t t, void *s, UInt32 type, IOUserClient **out) override {
        return rothkoOpenMaliClient(this, bridge_, t, s, type, nullptr, out);
    }
};
OSDefineMetaClassAndStructors(RothkoMaliCsfService, IOService)

static inline bool rothkoStartMaliCsfService(IOService *provider, RothkoMaliXnu::HwBridge bridge = {}) {
    bridge.hw_flags |= ROTHKO_MALI_DEV_FLAG_HOST_IMPORT;
    auto *service = new RothkoMaliCsfService;
    if (!service) return false;
    service->setBridge(bridge);
    bool inited = service->init();
#if defined(ROTHKO_LAB_MALI_LIVE)
    if (inited) service->setProperty("NativeSandboxGrantProcess", "rothko-mali-smok");
#endif
    bool attached = inited && service->attach(provider);
    if (!attached || !service->start(provider)) {
        if (attached) service->detach(provider);
        service->release();
        rothkoTrace35("MALISVC", 0, 0, 0);
        return false;
    }
    service->registerService();
    service->release();
    rothkoTrace35("MALISVC", 1, bridge.hw_flags, ROTHKO_MALI_ABI_VERSION);
    return true;
}

#if defined(ROTHKO_LAB_MALI_LIVE)
extern "C" {
int rothkoMaliLivePost(void *client, uint64_t pgd_pa, uint64_t group_id,
                       uint64_t core_mask, uint32_t csg_slot, uint32_t subq_idx,
                       uint64_t stream_addr, uint32_t stream_size, uint64_t fence, bool render);
int rothkoMaliLiveClose(void *client);
uint32_t rothkoMaliLiveLatestFlush(void);
void rothkoMaliLiveLock(void *client) {
    static_cast<RothkoMaliUserClient *>(client)->liveLock();
}
void rothkoMaliLiveUnlock(void *client) {
    static_cast<RothkoMaliUserClient *>(client)->liveUnlock();
}
int rothkoMaliLiveMap(void *client, uint64_t va, uint64_t pa,
                      uint8_t rd, uint8_t wr, uint8_t ex, uint8_t attr_idx) {
    return static_cast<RothkoMaliUserClient *>(client)->liveMapPage(va, pa, rd, wr, ex, attr_idx);
}
int rothkoMaliLiveUnmap(void *client, uint64_t va) {
    return static_cast<RothkoMaliUserClient *>(client)->liveUnmapPage(va);
}
int rothkoMaliLiveTranslate(void *client, uint64_t va, uint64_t *pa_out, uint64_t *pte_out) {
    return static_cast<RothkoMaliUserClient *>(client)->liveTranslate(va, pa_out, pte_out);
}
void rothkoMaliLiveComplete(void *client, uint64_t group_id, uint32_t subq_idx,
                            uint64_t fence, uint32_t fault_flags) {
    static_cast<RothkoMaliUserClient *>(client)->completeLive(group_id, subq_idx, fence, fault_flags);
}
}
#endif

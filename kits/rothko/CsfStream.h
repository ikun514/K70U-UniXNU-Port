// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "CsfSubmit.h"

namespace RothkoCsf {
// One active CSG. Commands never wrap. Reuse CPU images only after display
// retirement. Per-swap signals are single-use even when the images rotate.
struct FrameStream {
    using C = Compute;
    static constexpr unsigned limit = C::frames;
    static constexpr unsigned budgetUs = limit==3 ? 450000 : 4000000;
    static_assert(limit<=24 && C::slots==3);
    struct Frame {
        unsigned offered = 0, available = 0, retired = 0;
    } frames[limit]{};
    uint64_t images[C::slots][C::height*C::pairs]{};
    uint64_t *pixels(unsigned i) { return images[C::slot(i)]; }
    const uint64_t *pixels(unsigned i) const { return images[C::slot(i)]; }
    unsigned completed = 0, reason = 0;

    // Only the worker knows its start time. Gate the first crop before
    // touching pixels so a late SpringBoard start cannot stall scanout.
    static constexpr uint64_t warmup = 60000000, deadline = 140000000;
    uint64_t opensAt = 0;
    void arm(uint64_t workerBegin) {
        __atomic_store_n(&opensAt, workerBegin + warmup, __ATOMIC_RELEASE);
    }
    bool accepts(uint64_t now) const {
        const auto start = __atomic_load_n(&opensAt, __ATOMIC_ACQUIRE);
        return start && now >= start && now-start < deadline-warmup;
    }
    static unsigned index(const C &job, unsigned seq) {
        if (!job.surface.published() || seq < job.surface.frame) return limit;
        const unsigned i = seq - job.surface.frame;
        return i < limit ? i : limit;
    }
    void offer(C &job, const void *p, uint64_t bytes, uint64_t stride, unsigned seq, uint64_t now) {
        if (!job.surface.published()) {
            if (!accepts(now)) return;
            if (seq <= 49-limit) job.surface.offer(p,bytes,stride,seq);
            return;
        }
        const unsigned i = index(job,seq);
        if (!i || i>=limit || __atomic_load_n(&frames[i].offered,__ATOMIC_ACQUIRE) ||
            !__atomic_load_n(&frames[i-1].retired,__ATOMIC_ACQUIRE)) return;
        auto &next = job.more[C::slot(i)-1];
        if (i>=C::slots) {
            if (!__atomic_load_n(&frames[i-2].retired,__ATOMIC_ACQUIRE) ||
                !next.published() || next.frame+2!=seq) return;
            __atomic_store_n(&next.ready,0u,__ATOMIC_RELEASE);
        }
#if defined(ROTHKO_LAB_GPU_OVER)
        const bool ok = next.offer(p,bytes,stride,seq,&job.source(i-1),i);
#else
        const bool ok = next.offer(p,bytes,stride,seq);
#endif
        if (ok) __atomic_store_n(&frames[i].offered,1u,__ATOMIC_RELEASE);
    }
    bool retire(const C &job, unsigned seq) {
        const unsigned i = index(job,seq);
        if (i >= limit || !__atomic_load_n(&frames[i].available,__ATOMIC_ACQUIRE) ||
            __atomic_load_n(&frames[i].retired,__ATOMIC_ACQUIRE) ||
            job.source(i).frame != seq) return false;
        return !__atomic_exchange_n(&frames[i].retired,1u,__ATOMIC_RELEASE);
    }

    // Only the worker calls this, after group shutdown. The last display
    // callback can still be running when CS0 is terminated.
    bool allRetired() const {
        if (reason || completed != limit) return false;
        for (const auto &frame : frames)
            if (!__atomic_load_n(&frame.retired,__ATOMIC_ACQUIRE)) return false;
        return true;
    }

    // Called after the preceding dispatch's SYNC_ADD, GPU flush, readback
    // and display retirement. Leave counters, guards and live code intact.
    bool stage(uint8_t *cpu, unsigned bytes, const C &job, unsigned i) const {
        if (!cpu || (uintptr_t(cpu)&7) || !i || i >= limit || i != completed ||
            !__atomic_load_n(&frames[i-1].retired,__ATOMIC_ACQUIRE) ||
            !__atomic_load_n(&frames[i].offered,__ATOMIC_ACQUIRE) ||
            !job.source(i).published() || job.source(i).frame != job.surface.frame+i ||
            !job.resultOff || (job.resultOff&4095) || job.resultOff > bytes ||
            bytes-job.resultOff < Arena::resultBytes || !job.publish(cpu,bytes,i)) return false;
        auto *out = cpu+job.resultOff;
        for (unsigned y=0; y<C::height; ++y)
            __builtin_memcpy(out+C::offset(y,0), job.source(i).input()+y*C::width, C::width*4);
        return true;
    }

    template<class Bus>
    bool run(Bus &b, Submit &s, const C &job) {
        if (reason || completed || !job.surface.published() || s.extract != job.end()) return false;
        const auto start = b.now();
        auto good = [&]() {
            return b.now()-start < budgetUs && b.status() == 1 && !b.fault() &&
                   !(b.load(Submit::so) >> 30);
        };
        for (unsigned i=0; i<limit; ++i) {
            const auto &src = job.source(i);
            const unsigned end = (i+1)*C::tileStart + C::imageBytes;
            reason = 1;
            if (i) {
                for (unsigned n=0; !__atomic_load_n(&frames[i].offered,__ATOMIC_ACQUIRE); ++n) {
                    if (n >= 450 || !good()) return false;
                    b.pause();
                }
                reason = 2;
                if (!good() || !src.published() || src.frame != job.surface.frame+i ||
                    b.read64(job.groupOff+0xf000) != s.extract ||
                    b.read64(job.resultOff+0x108) != i || !b.stage(*this,job,i) ||
                    !good() || !s.submit(b,job,end)) return false;
            }
            reason = 3;
            for (unsigned n=0;; ++n) {
                if (n >= 2000 || !good()) return false;
                const uint64_t count = b.read64(job.resultOff+0x108);
                if (count == i+1) break;
                if (count != i) return false;
                b.delay();
            }
            const uint64_t synced = b.now();
            reason = 4;
            if (!b.flush() || !good() || s.extract != end ||
                b.read64(job.groupOff+0xf000) != end ||
                b.read64(job.resultOff+0x108) != i+1 ||
                b.read64(job.resultOff+0x100) != C::expected) return false;
            reason = 5;
            auto expected = [&](unsigned x, unsigned y) { return src.expected(x,y); };
            if (!s.readImage(b,job,pixels(i),expected) || !good()) return false;
            const uint64_t checked = b.now();
            if (synced < s.insertedAt || checked < synced) return false;
            b.work(src.frame, synced-s.insertedAt, checked-synced);
            b.confirm(src.frame,end,i+1,s.rows,s.guards);
            __atomic_store_n(&frames[i].available,1u,__ATOMIC_RELEASE);
            // The last verified output has its own CPU allocation. No
            // subsequent GPU write needs to reuse its inputs. End the CSG
            // now and wait for GSCAN separately at the GPUEB release gate.
            if (i+1 == limit) {
                ++completed;
                break;
            }
            reason = 6;
            for (unsigned n=0; !__atomic_load_n(&frames[i].retired,__ATOMIC_ACQUIRE); ++n) {
                if (n >= (limit==3 ? 64u : 180u) || !good()) return false;
                b.pause();
            }
            ++completed;
        }
        reason = 0;
        return true;
    }
};
} // namespace RothkoCsf

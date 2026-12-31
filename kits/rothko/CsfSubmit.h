// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "CsfCompute.h"
#include "CsfInterface.h"

namespace RothkoCsf {
// Compute only on the first group/stream. The firmware describes
// slots, but cannot supply a CPU address or select another buffer.
struct Submit {
    static constexpr unsigned in = Interface::input, out = Interface::output;
    static constexpr unsigned gi = 0x3000, go = 0x7000, si = 0x3400, so = 0x7200;
    enum : unsigned { none, layout, config, start, running, extracted, completed, failed };
    // CSF 3.6 has a 32-bit endpoint_req. Its low byte caps compute
    // cores independently of the sparse allow_compute bitmap.
    static constexpr unsigned present = 0x7700bb;
#if defined(ROTHKO_LAB_GPU_ALL_CORES)
#if !defined(ROTHKO_LAB_GPU_BAND)
#error "Multicore experiment requires the bounded band stream"
#endif
    static constexpr unsigned computeLimit = __builtin_popcount(present);
    static_assert(computeLimit==12);
#else
    static constexpr unsigned computeLimit = 1;
#endif
    unsigned peakReady = 0;
    unsigned phase = none, extract = 0, seen = 0, count = 0;
    uint64_t value = 0;
    unsigned firstExtract = 0;
    uint64_t firstValue = 0, firstCount = 0;
    unsigned fencePolls = 0;
    uint64_t fenceSync = 0;
    unsigned published = 0;
#if defined(ROTHKO_LAB_GPU_STREAM)
    uint64_t insertedAt = 0;
#endif
    bool terminated = false;
    unsigned rows = 0, guards = 0;
    uint64_t pixels[Compute::height * Compute::pairs]{};
    template<class Bus>
    static bool wait(Bus &b, unsigned off, uint32_t mask, uint32_t want) {
        for (unsigned i = 0; i < 5000; ++i) {
            if (b.status() != 1 || b.fault()) return false;
            if ((b.load(off) & mask) == want) return true;
            b.delay();
        }
        return false;
    }
    template<class Bus>
    static void notify(Bus &b, bool stream) {
        if (stream) b.put(gi+8, b.load(go+8) ^ 1);
        b.put(in+8, b.load(out+8) ^ 1);
        b.ring();
    }
    template<class Bus>
    bool submit(Bus &b, const Compute &job, unsigned end) {
        phase = running;
#if defined(ROTHKO_LAB_GPU_STREAM)
        // Timestamp each doorbell independently, including the first tile
        // submitted before entering FrameStream. Prefix timing is discarded.
        insertedAt = b.now();
#endif
        b.insert(job, end);
        notify(b, true);
        for (unsigned i = 0; i < 20000; ++i) {
            if (b.status() != 1 || b.fault() || (b.load(so) >> 30)) {
                phase = failed;
                return false;
            }
            const unsigned ready = b.shaderReady();
            seen |= ready;
#if defined(ROTHKO_LAB_GPU_BAND)
            // A single simultaneous observation, never the union of samples.
            // Ready cores can still be idle.
            if (ready != peakReady && __builtin_popcount(ready) > __builtin_popcount(peakReady))
                peakReady = ready;
#endif
            const uint64_t pos = b.read64(job.groupOff+0xf000);
            if (pos < extract || pos > end) { phase = failed; return false; }
            extract = unsigned(pos);
            if (extract == end) return true;
            b.delay();
        }
        phase = failed;
        return false;
    }
    template<class Bus>
    bool firstFence(Bus &b, const Compute &job) {
        // EXTRACT tracks command consumption. Wait for the endpoint's
        // independent SYNC_ADD before publishing any more work to CS0.
        // The marker itself can remain in GPU L2 until the final clean.
        while (fencePolls < 5000) {
            if (b.status() != 1 || b.fault() || (b.load(so) >> 30)) return false;
            ++fencePolls;
            fenceSync = b.read64(job.resultOff+0x148);
            if (fenceSync) return fenceSync == 1 &&
                b.read64(job.groupOff+0xf000) == Compute::basicBytes;
            b.delay();
        }
        return false;
    }
    template<class Bus>
    void run(Bus &b, const Compute &job) {
        if (phase != none) return;
        phase = layout;
        constexpr unsigned va = 0x04000000;
        const auto cores = b.cores();
        if (b.load(0) != 0x03060000 || job.insert != job.end() || cores != present ||
            b.load(0x1004) != va+gi || b.load(0x1008) != va+go ||
            b.load(0x100c) != 0x6c00 || b.load(0x1010) != 0x6c00 ||
            b.load(0x1040) != 0x7107f ||
            b.load(0x1014) != 8 || b.load(0x1018) != 12 ||
            b.load(0x1044) != va+si || b.load(0x1048) != va+so ||
            (b.load(go) & 7) || (b.load(so) & 7)) return;
        phase = config;
        // CSF 3.6 needs the progress timer, core allocation and poweroff
        // timer only. Preserve the acknowledged PING and unrelated fields.
        constexpr unsigned mask = 0xe;
        const unsigned req = (b.load(in) & ~mask) | (~b.load(out) & mask);
        b.put(in+0x10, 10000);
        b.put(in+0x14, 1300000);
        b.put(in+0x18, cores);
        b.put(in+0x1c, 0);
        b.put(in, req);
        b.ring();
        if (!wait(b, out, mask, req & mask)) return;
        phase = start;
        auto addr = [&](unsigned off, uint32_t low) { b.put(off, low); b.put(off+4, 0); };
        addr(si+0x10, Compute::ring);
        b.put(si+0x18, 65536);
        addr(si+0x30, Compute::user);
        addr(si+0x38, Compute::user+4096);
        b.put(si+4, 1 << 8);
        b.put(si, 0x1501);
        addr(gi+0x20, cores);
        addr(gi+0x28, 0);
        b.put(gi+0x30, 0);
        b.put(gi+0x34, computeLimit);
        addr(gi+0x40, Compute::group);
        addr(gi+0x48, Compute::group+0x7000);
        b.put(gi+0x50, 0);
        b.put(gi+0x54, 1);
        const unsigned groupReq = (~b.load(go) & 0x10) | 1;
        b.put(gi, groupReq);
        notify(b, true);
        if (wait(b, go, 0x17, groupReq) && wait(b, so, 7, 1)) {
            // The second INSERT follows an acknowledged prefix and a
            // cache-cleaned append. Never patch live shader descriptors.
            bool ready = true;
            if (job.paired()) {
                ready = submit(b, job, Compute::basicBytes);
                firstExtract = extract;
                if (ready && !firstFence(b, job)) {
                    phase = failed;
                    ready = false;
                }
#if defined(ROTHKO_LAB_GPU_PAIR)
                if (ready) {
                    if (b.publish(job)) published = Compute::imageBytes;
                    else {
                        phase = failed;
                        ready = false;
                    }
                }
#endif
            }
            if (ready && submit(b, job, job.insert)) {
#if defined(ROTHKO_LAB_GPU_STREAM)
                phase = b.stream(*this, job) ? extracted : failed;
#else
                phase = extracted;
#endif
            }
        }
        if (b.status() == 1 && !b.fault()) {
            b.put(gi, groupReq & ~7u);
            notify(b, false);
            terminated = wait(b, go, 7, 0);
        }
    }
    template<class Bus, class Expected>
    bool readImage(Bus &b, const Compute &job, uint64_t *dst, Expected expected) {
        using C = Compute;
#if defined(ROTHKO_LAB_GPU_SURFACE)
        if (!job.surface.published()) return false;
#endif
        rows = guards = 0;
#if defined(ROTHKO_LAB_GPU_STREAM)
        // SYNC_ADD and GPU flush precede this read. The next dispatch
        // cannot reuse the tile until all pixels and guards are checked.
        const unsigned first = job.resultOff + C::image - 8;
        const auto *view = b.beginImage(first,C::height*C::stride);
        if (!view) return false;
        auto read = [&](unsigned off) { return view[(off-first)/8]; };
#else
        auto read = [&](unsigned off) { return b.read64(off); };
#endif
        for (unsigned y = 0; y < C::height; ++y) {
            const unsigned row = job.resultOff+C::offset(y,0);
            if (read(row-8) == C::guard &&
                read(row+C::width*4) == C::guard) guards |= 1u << y;
            bool match = true;
            for (unsigned p = 0; p < C::pairs; ++p) {
                const auto pair = read(row+p*8);
                dst[y*C::pairs+p] = pair;
                if (uint32_t(pair) != expected(2*p,y) ||
                    uint32_t(pair >> 32) != expected(2*p+1,y)) match = false;
            }
            if (match) rows |= 1u << y;
        }
        return rows == (1u << C::height)-1 && guards == rows;
    }

    // CPU checks only after the GPU cache clean. Reaching the end of the
    // stream alone is insufficient evidence of a shader write.
    template<class Bus>
    void verify(Bus &b, const Compute &job) {
        if (phase < running) return;
        value = b.read64(job.resultOff+0x100);
        const uint64_t sync = b.read64(job.resultOff+0x108);
        count = unsigned(sync);
        if (job.paired()) {
            firstValue = b.read64(job.resultOff+0x140);
            firstCount = b.read64(job.resultOff+0x148);
            if (published != Compute::imageBytes || !fencePolls || fenceSync != 1 || firstExtract != Compute::basicBytes ||
                firstValue != Compute::firstExpected ||
                firstCount != 1) return;
        }
#if defined(ROTHKO_LAB_GPU_STREAM)
        constexpr unsigned target = Compute::frames;
#else
        constexpr unsigned target = 1;
#endif
        if (phase != extracted || !terminated || sync != target || value != Compute::expected) return;
        if (job.offscreen) {
#if defined(ROTHKO_LAB_GPU_STREAM)
            auto expected = [&](unsigned x, unsigned y) { return job.source(Compute::frames-1).expected(x,y); };
#else
            auto expected = [&](unsigned x, unsigned y) { return job.expectedPixel(x,y); };
#endif
            if (!readImage(b, job, pixels, expected)) return;
        }
        phase = completed;
    }
};
} // namespace RothkoCsf

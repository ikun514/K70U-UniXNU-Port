// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "CsfTables.h"

namespace RothkoCsf {
// Use a single caller-owned allocation. Device pages are 4 KiB and the
// allocator rounds to 16 KiB. The unused tail stays zero and unmapped.
// A CPU mapping and a contiguous bus address are separate inputs.
struct Arena {
#if defined(ROTHKO_LAB_GPU_BAND)
    static constexpr unsigned resultPages = 29;
#else
    static constexpr unsigned resultPages = 1;
#endif
    static constexpr unsigned resultBytes = resultPages*pageSize;
    static constexpr uint32_t resultVA = 0x08020000, shaderVA = resultVA+resultBytes;
    static constexpr unsigned granule = 16384;
private:
    Layout layout{};
    unsigned tablePages = 0, length = 0;
    const uint8_t *blob = nullptr;
    uint32_t size = 0;
public:
    unsigned tables() const { return tablePages; }
    unsigned bytes() const { return length; }

    // Resolve the firmware interface window inside the staged data area.
    // The shared segment can follow ordinary or protected segments.
    bool sharedRange(unsigned &offset, unsigned &bytes) const {
        if (!length) return false;
        unsigned start = tablePages;
        for (unsigned i = 0; i < layout.count; ++i) {
            const auto &s = layout.segments[i];
            if (s.secure()) continue;
            if (s.flags & sharedFlag) {
                if (uint64_t(start) + s.pages() > length/pageSize) return false;
                offset = start*pageSize;
                bytes = s.pages()*pageSize;
                return true;
            }
            start += s.pages();
        }
        return false;
    }

    // The caller retains the source bytes unchanged until stage() completes.
    bool plan(const uint8_t *source, uint32_t sourceSize, bool compute = false) {
        blob = source;
        size = sourceSize;
        tablePages = length = 0;
        if (!layout.parse(blob, size)) return false;
        if (compute) {
            // Fixed buffers only. Non-cacheable data, read-only command ring,
            // writable non-executable result, read-only shader. No protected job.
            if (!append(0x04010000, 16, 3) || !append(0x08010000, 16, 1) ||
                !append(resultVA, resultPages, 3) || !append(shaderVA, 1, 5)) return false;
        }
        // The metadata uses 32-bit VAs, so the L0 root needs one L1.
        // Count distinct L2 and L3 pages even for unsorted segments.
        tablePages = 2;
        for (unsigned i = 0; i < layout.count; ++i) {
            const auto &s = layout.segments[i];
            if (s.secure()) continue;
            for (unsigned shift = 30; shift >= 21; shift -= 9) {
                for (unsigned key = s.start >> shift; key <= (s.end-1) >> shift; ++key) {
                    bool seen = false;
                    for (unsigned j = 0; j < i; ++j) {
                        const auto &prev = layout.segments[j];
                        if (!prev.secure() && (prev.start >> shift) <= key &&
                            key <= ((prev.end-1) >> shift)) { seen = true; break; }
                    }
                    if (!seen) ++tablePages;
                }
            }
        }
        length = ((tablePages + layout.pages)*pageSize + granule-1) & ~(granule-1);
        return true;
    }

    // Resolve an exact range within one ordinary segment. Offsets are
    // relative to the beginning of the same CPU allocation as stage().
    bool resolve(uint32_t va, unsigned count, unsigned &offset) const {
        if (!length || !count) return false;
        unsigned idx = tablePages;
        for (unsigned i = 0; i < layout.count; ++i) {
            const auto &s = layout.segments[i];
            if (s.secure()) continue;
            if (va >= s.start && va < s.end && count <= s.end-va) {
                offset = idx*pageSize + (va-s.start);
                return offset <= length && count <= length-offset;
            }
            idx += s.pages();
        }
        return false;
    }

    // The firmware source is immutable and separate from the destination.
    // No cache maintenance, GPU binding, or execution is implied by success.
    template<class Attributes>
    bool stage(void *cpu, uint64_t bus,
               uint64_t contiguous, Attributes attributes) const {
        if (!cpu || !blob || !length || !bus || contiguous < length ||
            uint64_t(tablePages) + layout.pages > length/pageSize ||
            (uintptr_t(cpu) & (pageSize-1)) || (bus & (pageSize-1)) ||
            bus >= Tables::limit || length > Tables::limit-bus) return false;
        const auto dst = uintptr_t(cpu), src = uintptr_t(blob);
        if (src < dst ? dst-src < size : src-dst < length) return false;
        __builtin_memset(cpu, 0, length);
        Tables tables{static_cast<Tables::Page *>(cpu), tablePages, 0, bus, 0};
        auto *data = static_cast<uint8_t *>(cpu) + tablePages*pageSize;
        if (tables.build(layout, attributes) && tables.used == tablePages &&
            tables.populate(layout, blob, size, [data](unsigned i) {
                return reinterpret_cast<uint8_t (*)[pageSize]>(data + i*pageSize);
            })) return true;
        __builtin_memset(cpu, 0, length);
        return false;
    }
private:
    bool append(uint32_t start, unsigned n, uint32_t flags) {
        const uint32_t end = start + n*pageSize;
        if (layout.count >= 16 || (n > 16 && !(start == resultVA && n == resultPages)) || end <= start) return false;
        for (unsigned i = 0; i < layout.count; ++i)
            if (start < layout.segments[i].end && layout.segments[i].start < end) return false;
        layout.segments[layout.count++] = {start, end, flags, 0, 0};
        layout.pages += n;
        return true;
    }
};
} // namespace RothkoCsf

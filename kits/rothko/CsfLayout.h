// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// MT6989 CSF 0.3. No MMIO, GPU page-table attributes or physical addresses.
// Keep protected ranges reserved. Only build an ordinary-memory staging plan.
namespace RothkoCsf {
constexpr unsigned pageSize = 4096;
constexpr unsigned protectedFlag = 1u << 5, sharedFlag = 1u << 30;
// CSF binary interface header, flags[4:3]. The requested cache mode is
// distinct from the AS_MEMATTR index selected for a given interconnect.
enum class CacheMode : uint8_t { none, cached, uncachedCoherent, cachedCoherent };
struct Segment {
    uint32_t start, end, flags, src, length;
    unsigned pages() const { return (end-start)/pageSize; }
    CacheMode cacheMode() const { return static_cast<CacheMode>((flags >> 3) & 3); }
    bool secure() const { return (flags & protectedFlag) != 0; }
};
struct Layout {
    Segment segments[16];
    unsigned count, pages, protectedPages, sharedPages;

    static uint32_t get(const uint8_t *p) {
        return p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t(p[3]) << 24);
    }

    bool parse(const uint8_t *blob, uint32_t size) {
        *this = {};
        if (!blob || size < 20 || get(blob) != 0xc3f13a6e || blob[4] != 3 || blob[5])
            return false;
        const uint32_t limit = get(blob+16);
        if (limit > size || limit < 20 || (limit & 3)) return false;
        Layout tmp{};
        bool execution = false;
        for (uint32_t pos = 20; pos < limit;) {
            const auto tag = get(blob+pos);
            const unsigned type = tag & 255, length = (tag >> 8) & 255;
            if (length < 4 || length % 4 || length > limit-pos) return false;
            const auto *p = blob + pos + 4;
            pos += length;
            if (type) {
                if (type > 4 && type != 6 && !(tag >> 31)) return false;
                continue;
            }
            if (length < 24 || tmp.count >= 16) return false;
            const auto flags = get(p), start = get(p+4), end = get(p+8);
            const auto src = get(p+12), last = get(p+16);
            if (start >= end || ((start | end) & 4095) || last < src ||
                last > size || last-src > end-start || (src != last && src < limit))
                return false;
            for (unsigned i = 0; i < tmp.count; ++i)
                if (start < tmp.segments[i].end && tmp.segments[i].start < end)
                    return false;
            Segment &s = tmp.segments[tmp.count++];
            s = {start, end, flags, src, last-src};
            if (s.secure()) tmp.protectedPages += s.pages();
            else tmp.pages += s.pages();
            if (flags & sharedFlag) {
                if (tmp.sharedPages || s.secure() || start != 0x04000000 ||
                    end != 0x0400c000 || (flags & 7) != 3) return false;
                tmp.sharedPages = s.pages();
            }
            if (flags & 4) {
                if (s.secure() || !s.length || (flags & 2)) return false;
                if (start == 0x00800000 && end == 0x00820000) execution = true;
            }
        }
        if (!execution || !tmp.sharedPages || tmp.pages + tmp.protectedPages > 4096)
            return false;
        *this = tmp;
        return true;
    }

    // Writes only to caller-owned scratch memory. A protected VA is never
    // presented to the consumer. Callers bind real pages separately.
    bool stage(const uint8_t *blob, uint32_t size, unsigned index, unsigned page,
               uint8_t (&out)[pageSize]) const {
        if (!blob || index >= count || index >= 16) return false;
        const Segment &s = segments[index];
        if (s.secure() || page >= s.pages() || s.src > size || s.length > size-s.src)
            return false;
        const unsigned offset = page * pageSize;
        unsigned n = offset < s.length ? s.length-offset : 0;
        if (n > pageSize) n = pageSize;
        if (n) __builtin_memcpy(out, blob + s.src + offset, n);
        __builtin_memset(out+n, 0, pageSize-n);
        return true;
    }
};
} // namespace RothkoCsf

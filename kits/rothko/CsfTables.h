// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "CsfLayout.h"

namespace RothkoCsf {
// F46au reports 48 VA bits, 40 PA bits and AS0 present. Build into
// caller-owned ordinary memory. No AS configuration, cache maintenance or
// MMIO. The caller supplies memory attributes and a page-aligned GPU-visible
// range for the tables followed by the independently staged data pages.
struct Tables {
    static constexpr uint64_t limit = 1ULL << 40;
    static constexpr uint64_t pageMask = (limit - 1) & ~4095ULL;
    static constexpr uint64_t xn = 1ULL << 54;
    static constexpr uint64_t ro = 1ULL << 7;
    struct Page { uint64_t entry[512]; };
    static_assert(sizeof(Page) == pageSize, "GPU page size");

    Page *pool;
    unsigned capacity, used;
    uint64_t base;
    unsigned mapped;

    Page *child(uint64_t desc) const {
        const auto pa = desc & pageMask;
        if ((desc & ~pageMask) != 0x403 || pa < base ||
            (pa-base)/pageSize >= used) return nullptr;
        return &pool[(pa-base)/pageSize];
    }

    uint64_t lookup(uint64_t va) const {
        if (va >> 48 || !used) return 0;
        const Page *table = pool;
        for (unsigned shift = 39; shift > 12; shift -= 9) {
            table = child(table->entry[(va >> shift) & 511]);
            if (!table) return 0;
        }
        return table->entry[(va >> 12) & 511];
    }

    // Populate backing pages in the same order as fill(). The provider
    // receives an index into the data area, not a firmware-supplied address.
    template<class DataPage>
    bool populate(const Layout &layout, const uint8_t *blob, uint32_t size, DataPage page) const {
        if (!used || !mapped || mapped != layout.pages || layout.count > 16) return false;
        unsigned n = 0;
        for (unsigned i = 0; i < layout.count; ++i) {
            const Segment &s = layout.segments[i];
            if (s.secure()) continue;
            for (unsigned j = 0; j < s.pages(); ++j) {
                const auto leaf = lookup(uint64_t(s.start) + uint64_t(j)*pageSize);
                if (n >= mapped || (leaf & pageMask) != base+(uint64_t(capacity)+n)*pageSize ||
                    bool(leaf & xn) == bool(s.flags & 4) ||
                    bool(leaf & ro) == bool(s.flags & 2)) return false;
                auto *target = page(n++);
                if (!target || !layout.stage(blob, size, i, j, *target)) return false;
            }
        }
        return n == mapped;
    }

    // Attribute callback returns only AttrIndx[4:2] and SH[9:8].
    template<class Attributes>
    bool build(const Layout &layout, Attributes attributes) {
        used = mapped = 0;
        if (!pool || !capacity || !layout.pages || layout.count > 16 ||
            (base & 4095) || base >= limit ||
            uint64_t(capacity) + layout.pages > (limit-base)/pageSize) return false;
        pool[used++] = {};
        if (fill(layout, attributes) && mapped == layout.pages) return true;
        // Partial tables must never be reachable via a failed build.
        pool[0] = {};
        used = mapped = 0;
        return false;
    }

private:
    template<class Attributes>
    bool fill(const Layout &layout, Attributes attributes) {
        for (unsigned i = 0; i < layout.count; ++i) {
            const Segment &s = layout.segments[i];
            if (s.secure()) continue;
            const uint64_t attr = attributes(s);
            if ((attr & ~0x31cULL) || !(s.flags & 1) || (s.flags & 6) == 6 ||
                s.end <= s.start || ((s.start | s.end) & 4095)) return false;
            const uint64_t flags = 0x443 | attr | ((s.flags & 2) ? 0 : ro) |
                                   ((s.flags & 4) ? 0 : xn);
            for (uint64_t va = s.start; va < s.end; va += pageSize) {
                Page *table = pool;
                for (unsigned shift = 39; shift > 12; shift -= 9) {
                    auto &link = table->entry[(va >> shift) & 511];
                    if (!link) {
                        if (used == capacity) return false;
                        pool[used] = {};
                        link = (base + uint64_t(used++)*pageSize) | 0x403;
                    }
                    table = child(link);
                    if (!table) return false;
                }
                auto &leaf = table->entry[(va >> 12) & 511];
                if (leaf || mapped >= layout.pages) return false;
                leaf = (base + (uint64_t(capacity)+mapped)*pageSize) | flags;
                ++mapped;
            }
        }
        return true;
    }
};
} // namespace RothkoCsf

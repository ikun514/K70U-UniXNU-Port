// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "CsfArena.h"
#include "CsfAs0.h"
#include "CsfCompute.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
using namespace RothkoCsf;
static uint8_t input[1024*1024];
static uint8_t page[pageSize];
static Tables::Page pool[32];
static uint8_t backing[4096][pageSize];
alignas(pageSize) static uint8_t arena[1024*1024];

// Use synthetic addresses above 4 GiB and a test AttrIndx. Neither is a
// choice of device allocation, AS_MEMATTR, or SMMU configuration.
static void walk(const Layout &layout, const uint8_t *blob, unsigned size) {
    // Distinct test slots for all four firmware modes. These have no
    // device cache semantics until AS_MEMATTR and coherency are configured.
    auto attributes = [](const Segment &s) {
        return 4u * static_cast<unsigned>(s.cacheMode());
    };
    unsigned modes[4]{};
    Tables tables{pool, 32, 0, 0x180000000ULL, 0};
    assert(tables.build(layout, attributes));
    const unsigned capacity = tables.used;
    tables.capacity = capacity;
    assert(tables.build(layout, attributes));
    assert(tables.populate(layout, blob, size, [](unsigned index) {
        assert(index < 4096);
        return &backing[index];
    }));
    unsigned pageIndex = 0;
    for (unsigned i = 0; i < layout.count; ++i) {
        const auto &s = layout.segments[i];
        for (unsigned j = 0; j < s.pages(); ++j) {
            const uint64_t va = uint64_t(s.start) + j*pageSize;
            const auto desc = tables.lookup(va);
            if (s.secure()) { assert(!desc); continue; }
            assert(((desc >> 2) & 7) == ((s.flags >> 3) & 3));
            ++modes[static_cast<unsigned>(s.cacheMode())];
            assert((desc & Tables::pageMask) == tables.base + (capacity+pageIndex)*pageSize);
            const unsigned dataIndex = unsigned(((desc & Tables::pageMask)-tables.base)/pageSize)-capacity;
            assert(layout.stage(blob, size, i, j, page));
            assert(!memcmp(page, backing[dataIndex], pageSize));
            assert(bool(desc & Tables::ro) == !(s.flags & 2));
            assert(bool(desc & Tables::xn) == !(s.flags & 4));
            assert(tables.lookup(va + pageSize-1) == desc);
            ++pageIndex;
        }
    }
    printf("normal_pages none=%u cached=%u uncached_coherent=%u cached_coherent=%u\n",
           modes[0], modes[1], modes[2], modes[3]);
    assert(pageIndex == layout.pages && !tables.lookup(1ULL << 48));
    printf("table_pages=%u mapped=%u excluded=%u total_bytes=%u\n",
           capacity, pageIndex, layout.protectedPages, (capacity+pageIndex)*pageSize);
    Arena plan{};
    assert(plan.plan(blob, size) && plan.tables() == capacity && plan.bytes() <= sizeof(arena));
    assert(plan.bytes() % 16384 == 0 && plan.bytes() >= (capacity+pageIndex)*pageSize);
    assert(!plan.stage(arena, tables.base, plan.bytes()-1, attributes));
    memset(arena, 0x5a, plan.bytes());
    assert(plan.stage(arena, tables.base, plan.bytes(), attributes));
    unsigned offset, length;
    assert(plan.sharedRange(offset, length));
    assert((tables.lookup(0x04000000) & Tables::pageMask) == tables.base + offset);
    assert(length == 12*pageSize && offset+length <= plan.bytes());
    assert(!memcmp(arena, pool, capacity*pageSize));
    assert(!memcmp(arena + capacity*pageSize, backing, pageIndex*pageSize));
    for (unsigned n = (capacity+pageIndex)*pageSize; n < plan.bytes(); ++n) assert(!arena[n]);
    printf("contiguous_bytes=%u xnu_pages=%u\n", plan.bytes(), plan.bytes()/16384);
    assert(plan.stage(arena, tables.base, plan.bytes(), As0::attributes));
    Tables staged{reinterpret_cast<Tables::Page *>(arena), capacity, capacity, tables.base, pageIndex};
    for (unsigned i = 0; i < layout.count; ++i) {
        const auto &s = layout.segments[i];
        for (unsigned j = 0; j < s.pages(); ++j) {
            const auto desc = staged.lookup(s.start + j*pageSize);
            if (s.secure()) { assert(!desc); continue; }
            const auto slot = (desc >> 2) & 7;
            assert(slot < 2 && ((As0::memattr >> (slot*8)) & 255) ==
                   ((s.flags & 24) == 8 ? 0x88 : 0x4c));
        }
    }
    Arena job{};
    Compute compute{};
    assert(job.plan(blob, size, true) && job.bytes() <= sizeof(arena));
    assert(job.stage(arena, tables.base, job.bytes(), As0::attributes));
    assert(compute.prepare(job, arena));
    Tables jt{reinterpret_cast<Tables::Page *>(arena), job.tables(), job.tables(),
              tables.base, pageIndex+34};
    unsigned ignored;
    assert(!job.resolve(0x03000000, 1, ignored));
    assert(!job.resolve(Compute::shader+4092, 8, ignored));
    const auto exec = jt.lookup(Compute::shader);
    const auto out = jt.lookup(Compute::result);
    assert((exec & Tables::ro) && !(exec & Tables::xn));
    assert((out & Tables::xn) && !(out & Tables::ro));
    assert((jt.lookup(Compute::ring) & (Tables::ro | Tables::xn)) == (Tables::ro | Tables::xn));
    auto *ring = reinterpret_cast<uint64_t *>(arena + compute.ringOff);
    assert(ring[15] == 0x0400000000040001ULL && ring[20] == 0x2500000200000000ULL);
    auto *code = reinterpret_cast<uint64_t *>(arena + compute.shaderOff);
    assert(code[3] == 0x0091c30000000083ULL && code[0x180/8] == Compute::result + 0x100);
    printf("compute tables=%u bytes=%u insert=%u\n", job.tables(), job.bytes(), compute.insert);
    assert(compute.insert == 168 && !compute.offscreen);
    constexpr bool wide = Compute::scale == 2;
#if defined(ROTHKO_LAB_GPU_AIR)
    assert(wide && compute.prepare(job, arena, true) && compute.insert == Compute::tileStart+224);
#if defined(ROTHKO_LAB_GPU_PAIR)
    assert(compute.insert == 480 && compute.paired());
    assert(code[0x1a0/8] == Compute::result + 0x140 && code[0x1a8/8] == Compute::firstExpected);
    assert(ring[3] == (0x0208000000000000ULL | (Compute::shader+0x1a0)));
    assert(ring[18] == (0x0100000000000000ULL | (Compute::result+0x148)));
    assert(ring[20] == 0x2500000200000000ULL);
    for (unsigned i = 21; i < 32; ++i) assert(!ring[i]);
    for (unsigned i = 32; i < 60; ++i) assert(!ring[i]);
    assert(!compute.publish(arena, compute.ringOff + 65535));
    ring[59] = 1;
    assert(!compute.publish(arena, job.bytes()) && !ring[32]);
    ring[59] = 0;
    assert(compute.publish(arena, job.bytes()) && !compute.publish(arena, job.bytes()));
    assert(!memcmp(&ring[32], compute.tail, sizeof(compute.tail)));
    assert(!ring[31] && !ring[60]);
    assert(ring[32+3] == (0x0208000000000000ULL | (Compute::shader+0x180)));
    assert(ring[32+25] == (0x0100000000000000ULL | (Compute::result+0x108)));
#endif
    assert(code[0x120/8] == 0x0001068080000018ULL);
    assert(code[0x128/8] == Compute::shader+0x200);
    assert(memcmp(code+0x200/8, airTile, sizeof(airTile)) == 0);
    auto *tile = ring + Compute::tileStart/8;
    assert(tile[18] == 0x0108000000000000ULL);
    assert(tile[19] == 0x0221000000000c07ULL);
    assert(tile[20] == 0x0225000000000002ULL && tile[21] == 0x0226000000000006ULL);
    assert(tile[22] == tile[15] && tile[23] == tile[16]);
#else
    assert(compute.prepare(job, arena, true) && compute.insert == (wide ? 9392 : 2480));
    assert(code[12] == 0x00a0c20000000302ULL && code[13] == (wide ? 0x0110c30008000002ULL : 0x0110c30010000002ULL));
#endif
    assert(ring[Compute::tileStart/8+17] == (0x0110000000000000ULL | (Compute::shader+0x120)));
    auto *output = reinterpret_cast<uint64_t *>(arena + compute.resultOff);
#if !defined(ROTHKO_LAB_GPU_AIR)
    auto *uniforms = wide ? ring : code;
#endif
    for (unsigned y = 0; y < Compute::height; ++y) {
        assert(output[(0x200+y*Compute::stride)/8] == Compute::guard);
        assert(output[(0x200+(y+1)*Compute::stride-8)/8] == Compute::guard);
        for (unsigned p = 0; p < Compute::pairs; ++p) {
#if defined(ROTHKO_LAB_GPU_AIR)
#if defined(ROTHKO_LAB_GPU_BLEND) && !defined(ROTHKO_LAB_GPU_SURFACE)
            const uint64_t bg = ((p/2 ^ y/4) & 1) ? 0xffd9411fffd9411fULL : 0xff189aceff189aceULL;
            assert(output[(0x208+144*y+8*p)/8] == bg);
            for (unsigned x = 2*p; x < 2*p+2; ++x) {
                const unsigned v = Compute::pixel(x,y);
                assert((v >> 24) == 255 && ((v >> 16) & 255) == (8*x+((bg >> 16)&255))/2);
                assert(((v >> 8) & 255) == (10*y+((bg >> 8)&255))/2);
                assert((v & 255) == (240-8*y+(bg&255))/2);
            }
#else
            assert(output[(0x208+144*y+8*p)/8] == 0);
#endif
#else
            unsigned i = y*Compute::pairs+p, u = (wide ? 0x4000 : 0x200)+i*32;
            assert(ring[18+i*3] == (0x0208000000000000ULL | ((wide ? Compute::ring : Compute::shader)+u)));
            assert(ring[19+i*3] == ring[15] && ring[20+i*3] == ring[16]);
            unsigned off = 0x208+Compute::stride*y+8*p;
            assert(uniforms[u/8] == Compute::result+off && output[off/8] == 0);
            uint64_t in = uniforms[u/8+1];
            uint32_t first = uint32_t(in)+uint32_t(in>>32);
            assert(first == Compute::pixel(2*p,y) && first+Compute::redStep == Compute::pixel(2*p+1,y));
#endif
        }
    }
    assert(ring[compute.insert/8-1] == 0x2500000200000000ULL);
    --tables.capacity;
    assert(!tables.build(layout, attributes) && !tables.lookup(0x800000));
    tables.base = Tables::limit - pageSize;
    assert(!tables.build(layout, attributes));
}
int main(int argc, char **)
{
    Layout l{};
    uint32_t image[] = {
        0xc3f13a6e, 3, 0, 0, 92,
        24 << 8, 5, 0x800000, 0x820000, 92, 96,
        24 << 8, 3 | sharedFlag, 0x4000000, 0x400c000, 0, 0,
        24 << 8, 3 | protectedFlag, 0x5000000, 0x5001000, 0, 0, 0xaabbccdd
    };
    const auto *bytes = reinterpret_cast<const uint8_t *>(image);
    assert(l.parse(bytes, sizeof(image)) && l.pages == 44 && l.protectedPages == 1);
    walk(l, bytes, sizeof(image));
    assert(l.stage(bytes, sizeof(image), 0, 0, page));
    assert(!memcmp(page, image+23, 4) && !page[4]);
    assert(l.stage(bytes, sizeof(image), 0, 1, page) && !page[0]);
    assert(!l.stage(bytes, sizeof(image), 2, 0, page));
    // Unsorted ordinary pages within one existing 2 MiB window.
    image[6] |= 1 << 3;
    image[12] |= 3 << 3;
    image[18] = 3 | (2 << 3);
    image[19] = 0x830000;
    image[20] = 0x831000;
    assert(l.parse(bytes, sizeof(image)));
    walk(l, bytes, sizeof(image));
    image[19] = 0x810000;
    assert(!l.parse(bytes, sizeof(image)) && l.count == 0);
    if (argc == 1) return 0;
#ifdef _WIN32
    _setmode(0, _O_BINARY);
#endif
    const size_t size = fread(input, 1, sizeof(input), stdin);
    if (size == sizeof(input) || ferror(stdin) || !l.parse(input, size)) return 1;
    walk(l, input, unsigned(size));
    unsigned staged = 0;
    for (unsigned i = 0; i < l.count; ++i) {
        const auto &s = l.segments[i];
        for (unsigned j = 0; j < s.pages(); ++j) {
            memset(page, 0x55, sizeof(page));
            const bool ok = l.stage(input, size, i, j, page);
            if (s.secure()) {
                if (ok || page[0] != 0x55) return 2;
                continue;
            }
            if (!ok) return 3;
            for (unsigned k = 0; k < pageSize; ++k) {
                const unsigned off = j*pageSize+k;
                if (page[k] != (off < s.length ? input[s.src+off] : 0)) return 4;
            }
            ++staged;
        }
    }
    printf("segments=%u staged=%u protected=%u shared=%u\n",
           l.count, staged, l.protectedPages, l.sharedPages);
    return staged == l.pages ? 0 : 5;
}

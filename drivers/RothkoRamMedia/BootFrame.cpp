// SPDX-License-Identifier: BSD-2-Clause-Patent
// Optional, one-shot XNU console output on the lab phone.
#include <mach/mach_types.h>
#include <console/video_console.h>
#include <pexpert/pexpert.h>
#include "RothkoPanel.h"

extern "C" vm_offset_t ml_io_map(vm_offset_t, vm_size_t);
extern "C" vm_offset_t ml_io_map_wcomb(vm_offset_t, vm_size_t);
extern "C" vm_offset_t ml_vtophys(vm_offset_t);

extern "C" unsigned rothkoTrace35(const char *, unsigned long long, unsigned long long, unsigned long long);

namespace {
#include <pexpert/AppleBoot.h>
using namespace RothkoPanel;
struct Ports {
    volatile uint32_t *banks[4], *units[3], *control;
    static volatile uint32_t *map(uintptr_t pa) {
        return reinterpret_cast<volatile uint32_t *>(ml_io_map(pa, 4096));
    }
    bool setup() {
        control = map(0x1420a000);
        if (!control) return false;
        for (unsigned i = 0; i < 4; ++i) {
            banks[i] = map(0x14001000 + 0x200000 * i);
            if (!banks[i]) return false;
        }
        for (unsigned i = 0; i < 3; ++i) {
            units[i] = map(0x14402000 + 4096 * i);
            if (!units[i]) return false;
        }
        return true;
    }
    // Record only public geometry and fixed address classes. No framebuffer
    // contents, unknown physical addresses or acknowledgement writes.
    void inspect() {
        rothkoTrace35("DSIMODE", dsi(0x14) & 3, dsi(12) >> 31, 0);
        for (unsigned b = 0; b < 4; ++b)
            rothkoTrace35("MUTEX", b, reg(b, 0x2c) & 7, reg(b, 0x30));
        unsigned units = reg(2, 0x30) & 7;
        for (unsigned j = 0; j < 3; ++j) {
            if (!(units & (1U << j))) continue;
            unsigned mask = ovl(j, 0x2c);
            rothkoTrace35("OVERLAY", j, ovl(j, 12) & 1, mask);
            if (!(ovl(j, 12) & 1) || !mask || mask > 3) continue;
            unsigned size = ovl(j, 32);
            rothkoTrace35("EXTENT", j, size & 65535, size >> 16);
            for (unsigned l = 0; l < 2; ++l) {
                if (!(mask & (1U << l))) continue;
                unsigned r = l * 32, id = 2 * j + l;
                unsigned lo = ovl(j, r + 0xf40), hi = ovl(j, r + 0xf4c) & 15;
                unsigned layer = hi ? 0 : lo == base ? 1 : lo == second ? 2 : 0;
                rothkoTrace35("LAYER", id, layer, ovl(j, r + 0x44) & 65535);
                rothkoTrace35("FORMAT", id, (ovl(j, r + 0x30) >> 12) & 15,
                              ((ovl(j, r + 0x40) & 15) << 1) | (ovl(j, r + 0x38) == dim));
            }
        }
    }
    uint32_t reg(unsigned b, unsigned off) { return banks[b][off / 4]; }
    uint32_t ovl(unsigned j, unsigned off) { return units[j][off / 4]; }
    uint32_t dsi(unsigned off) { return control[off / 4]; }
    void enable(unsigned bank) { banks[bank][0x20 / 4] = 1; }
    void start(unsigned value) { control[0] = value; }
    void barrier() { __asm__ volatile("dsb sy" ::: "memory"); }
    uint64_t ticks() {
        uint64_t t;
        __asm__ volatile("isb\nmrs %0, cntpct_el0" : "=r"(t));
        return t;
    }
};
} // namespace

extern "C" struct vc_info vinfo;

extern "C" void rothkoBootFrame(unsigned phase)
{
    static unsigned phases, attempted;
    if (__atomic_fetch_or(&phases, phase, __ATOMIC_RELAXED) & phase) return;
    rothkoTrace35("DISPLAY", phase, 0, 0);
    PE_Video video = {};
    if (PE_current_console(&video)) return;
    rothkoTrace35("GOP", video.v_width, video.v_height, video.v_rowBytes);
    rothkoTrace35("SCANOUT", video.v_baseAddr == base, video.v_depth, vinfo.v_physaddr == base);
    if (video.v_baseAddr != base || video.v_width != width || video.v_height != height ||
        video.v_rowBytes != pitch || video.v_depth != 32 || video.v_rotate || video.v_offset) return;
    uintptr_t va = vinfo.v_baseaddr;
    if (va && (vinfo.v_physaddr != base || vinfo.v_width != width || vinfo.v_height != height ||
        vinfo.v_rowbytes != pitch || vinfo.v_depth != 32 || vinfo.v_rotate)) return;
    if (!va && !vinfo.v_physaddr) va = ml_io_map_wcomb(base, bytes);
    rothkoTrace35("FBMAP", vinfo.v_width, vinfo.v_rowbytes, va && !(va & 4095));
    if (!va || (va & 4095)) return;
    for (unsigned i = 0; i < bytes; i += 4096) {
        if (ml_vtophys(va + i) != base + i) {
            rothkoTrace35("FBPAGE", i / 4096, 0, 0);
            return;
        }
    }
    Ports ports;
    if (!ports.setup()) {
        rothkoTrace35("CHECKFB", 0, 0, 0);
        return;
    }
    ports.inspect();
    // One bounded wait for a frame already in flight. Never clear a status bit.
    auto start = ports.ticks();
    unsigned polls = 0;
    while ((ports.dsi(12) & busy) && polls < 250000 && ports.ticks() - start < 650000)
        ++polls;
    bool valid = ready(ports);
    rothkoTrace35("DSIEND", phase, ports.dsi(12) >> 31, ports.ticks() - start);
    rothkoTrace35("CHECKFB", 1, polls, valid);
    // Phase 2 compares late state without drawing again.
    if (__atomic_load_n(&attempted, __ATOMIC_ACQUIRE)) return;
    if (!valid) {
        rothkoTrace35("PANEL", 0, 0, 0);
        return;
    }
    uintptr_t va2 = ml_io_map_wcomb(second, secondBytes);
    if (!va2 || (va2 & 4095)) {
        rothkoTrace35("MIRROR", 0, 0, 0);
        return;
    }
    for (unsigned i = 0; i < secondBytes; i += 4096) {
        if (ml_vtophys(va2 + i) != second + i) {
            rothkoTrace35("MIRROR", 0, i / 4096, 0);
            return;
        }
    }
    if (!ready(ports) || __atomic_exchange_n(&attempted, 1U, __ATOMIC_RELEASE)) return;
    auto *pixels = reinterpret_cast<volatile uint32_t *>(va);
    unsigned ink = render(pixels, gAppleBootPict);
    ports.barrier();
    auto *other = reinterpret_cast<volatile uint32_t *>(va2);
    unsigned copied = mirror(pixels, other);
    ports.barrier();
    unsigned visible = 0, mirrored = 0;
    for (unsigned y = (height - 384) / 2; y < (height + 384) / 2; ++y)
        for (unsigned x = (width - 384) / 2; x < (width + 384) / 2; ++x) {
            if (other[y * width + x] & 0xffffff) ++mirrored;
            if (pixels[y * (pitch / 4) + x] & 0xffffff) ++visible;
        }
    rothkoTrace35("MIRROR", 1, copied, mirrored);
    unsigned state = visible && visible == ink && copied == ink && mirrored == ink ? submit(ports) : 0;
    rothkoTrace35("PANEL", ink, visible, state);
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
// Optional, one-shot XNU console output on the lab phone.
#include <mach/mach_types.h>
#include <console/video_console.h>
#include <pexpert/pexpert.h>
#include "RothkoPanel.h"

extern "C" vm_offset_t ml_io_map(vm_offset_t, vm_size_t);
extern "C" vm_offset_t ml_io_map_wcomb(vm_offset_t, vm_size_t);
extern "C" vm_offset_t ml_vtophys(vm_offset_t);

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
extern "C" unsigned rothkoTrace35(const char *, unsigned long long, unsigned long long, unsigned long long);

extern "C" void rothkoBootFrame(void)
{
    static unsigned once;
    if (__atomic_exchange_n(&once, 1U, __ATOMIC_RELAXED)) return;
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
    if (!ports.setup() || !ready(ports)) {
        rothkoTrace35("PANEL", 0, 0, 0);
        return;
    }
    auto *pixels = reinterpret_cast<volatile uint32_t *>(va);
    unsigned ink = render(pixels, gAppleBootPict);
    ports.barrier();
    unsigned visible = 0;
    for (unsigned y = (height - 384) / 2; y < (height + 384) / 2; ++y)
        for (unsigned x = (width - 384) / 2; x < (width + 384) / 2; ++x)
            if (pixels[y * (pitch / 4) + x] & 0xffffff) ++visible;
    unsigned state = visible && visible == ink ? submit(ports) : 0;
    rothkoTrace35("PANEL", ink, visible, state);
}

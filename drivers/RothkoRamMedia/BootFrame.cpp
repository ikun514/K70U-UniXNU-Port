// SPDX-License-Identifier: BSD-2-Clause-Patent
// Optional, one-shot XNU console output on the lab phone.
#include <mach/mach_types.h>
#include <console/video_console.h>
#include <pexpert/pexpert.h>
#include "RothkoPanel.h"
#if __has_include("RothkoSwap.h")
#include "NativeLegacyRequest.h"
#if __has_include("UfsConfig.h")
#include "UfsConfig.h"
#endif
#if defined(ROTHKO_LAB_ECM)
extern "C" void rothkoPreview(const void *, uint64_t, unsigned, const uint8_t *);
#endif
#if defined(ROTHKO_DISPLAY_AB) || defined(ROTHKO_LAB_DAMAGE)
extern "C" uint64_t rothkoLaunchdTime();
#endif
#if defined(ROTHKO_LAB_GPU_TILE)
#include "ScanoutTile.h"
#if defined(ROTHKO_LAB_GPU_SURFACE)
void rothkoOfferSurface(const void *, uint64_t, uint64_t, unsigned);
const uint64_t *rothkoTakeSurface(const void *, uint64_t, uint64_t, unsigned, unsigned &, unsigned &);
#else
const uint64_t *rothkoTakeTile();
#endif
#endif
extern "C" bool rothkoSampleCommit(unsigned);
#if defined(ROTHKO_LAB_DAMAGE)
extern "C" uint64_t rothkoTouchDown();
#endif
#define ROTHKO_SCANOUT 1
#endif

extern "C" vm_offset_t ml_io_map(vm_offset_t, vm_size_t);
extern "C" vm_offset_t ml_io_map_wcomb(vm_offset_t, vm_size_t);
extern "C" vm_offset_t ml_vtophys(vm_offset_t);

extern "C" unsigned rothkoTrace35(const char *, unsigned long long, unsigned long long, unsigned long long);

// Initialized kernel data, never in a bootloader scratch page or pstore.
extern "C" {
volatile uint32_t rothkoDisplayHandoff[29] = {0x524b4453};
}

namespace {
#include <pexpert/AppleBoot.h>
using namespace RothkoPanel;

#if defined(ROTHKO_DISPLAY_AB)
static unsigned frameAttribute(uintptr_t va)
{
    uint64_t saved, par;
    // As in APPATTR, keep AT and PAR on the same core. Only expose Attr.
    __asm__ volatile("mrs %0, daif\n\tmsr daifset, #7\n\t"
                     "at s1e1r, %2\n\tisb sy\n\tmrs %1, par_el1\n\tmsr daif, %0"
                     : "=&r"(saved), "=&r"(par) : "r"(va) : "memory");
    return (par & 1) ? 256 : static_cast<unsigned>(par >> 56);
}
#endif
struct Ports {
    volatile uint32_t *banks[4], *units[3], *control, *mm, *disp, *ovlsys, *spm;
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
        mm = map(0x14000000);
        disp = map(0x14200000);
        ovlsys = map(0x14400000);
        spm = map(0x1c001000);
        return mm && disp && ovlsys && spm;
    }
    static void dump(unsigned stage, const volatile uint32_t *v) {
        rothkoTrace35("DSISNAP", stage, v[0] == 1, 0);
        if (v[0] != 1) return;
        rothkoTrace35("DSISTART", v[1], v[2], v[3]);
        rothkoTrace35("DSICON", v[4], v[5], v[6]);
        rothkoTrace35("DSICMD", v[7], v[8], v[9]);
        rothkoTrace35("DSIFSM", v[10], v[11], v[12]);
        rothkoTrace35("OVLDMA", v[13], v[14], v[15]);
        rothkoTrace35("OVLDMAB", v[16], 0, 0);
        rothkoTrace35("DISPCG", v[17], v[18], 0);
        rothkoTrace35("DSICG", v[19], v[20], 0);
        rothkoTrace35("OVLCG", v[21], 0, 0);
        rothkoTrace35("DISPPWR", v[22], v[23], v[24]);
        rothkoTrace35("DISPPWRB", v[25], 0, 0);
        rothkoTrace35("DSISYNC", v[26], v[27], v[28]);
    }
    void snapshot(unsigned stage) {
        uint32_t values[] = {
            1,
            control[0x0 / 4],
            control[0x8 / 4],
            control[0xc / 4],
            control[0x10 / 4],
            control[0x14 / 4],
            control[0x18 / 4],
            control[0x1c / 4],
            control[0x60 / 4],
            control[0x6c / 4],
            control[0x160 / 4],
            control[0x164 / 4],
            control[0xc / 4],
            units[0][0xc / 4],
            units[0][0x2c / 4],
            units[0][0xc0 / 4],
            units[0][0xe0 / 4],
            mm[0x100 / 4],
            mm[0x110 / 4],
            disp[0x100 / 4],
            disp[0x110 / 4],
            ovlsys[0x100 / 4],
            spm[0xe8c / 4],
            spm[0xe98 / 4],
            spm[0xe9c / 4],
            spm[0xea0 / 4],
            banks[1][0x20 / 4],
            banks[1][0x2c / 4],
            banks[1][0x30 / 4],
        };
        static_assert(sizeof(values) == sizeof(rothkoDisplayHandoff), "handoff register count");
        dump(stage, values);
    }
#if defined(ROTHKO_LAB_BACKLIGHT)
    // Reuse the handoff mappings. Read only, no W0C acknowledgements.
    void lightSample(unsigned stage) {
        const unsigned start = dsi(0), status = dsi(12), fsm = dsi(0x160);
        const unsigned mutex = reg(1,0x20), cg = disp[0x100/4], power = spm[0xe9c/4];
        rothkoTrace35("DSIPATH", stage, (uint64_t(start) << 32) | status, fsm);
        rothkoTrace35("DSIGATE", stage, (uint64_t(mutex) << 32) | cg, power);
    }
#endif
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
    void dsiWrite(unsigned off, unsigned value) { control[off / 4] = value; }
    void start(unsigned value) { control[0] = value; }
    void barrier() { __asm__ volatile("dsb sy" ::: "memory"); }
    uint64_t ticks() {
        uint64_t t;
        __asm__ volatile("isb\nmrs %0, cntpct_el0" : "=r"(t));
        return t;
    }
};
#if defined(ROTHKO_SCANOUT)
Ports live;
volatile uint32_t *primaryPixels, *packedPixels;
unsigned panelReady, copying, sequence, presented;
#endif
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
    if (phase == 1) Ports::dump(0, rothkoDisplayHandoff);
    ports.snapshot(phase);
    ports.inspect();
    // One bounded wait for a frame already in flight. Never clear a status bit.
    unsigned mode = ports.dsi(0x14);
    unsigned con = ports.dsi(0x10);
    unsigned startReg = ports.dsi(0);
    bool initial = (ports.dsi(12) & busy) != 0;
    auto start = ports.ticks();
    unsigned polls = 0;
    while ((ports.dsi(12) & busy) && polls < 250000 && ports.ticks() - start < handoffTicks)
        ++polls;
    auto elapsed = ports.ticks() - start;
    unsigned finalBusy = ports.dsi(12) >> 31;
    bool held = initial && finalBusy && polls && elapsed >= handoffTicks &&
        ports.dsi(0x14) == mode && ports.dsi(0x10) == con && ports.dsi(0) == startReg;
    bool firmware = phase == 1 && held && rothkoDisplayHandoff[0] == 1 &&
        rothkoDisplayHandoff[1] == 1 && rothkoDisplayHandoff[4] == 0 &&
        rothkoDisplayHandoff[5] == 0 && rothkoDisplayHandoff[6] == 0x1023c &&
        firmwareHandoff(ports);
    bool valid = firmware || ready(ports, held);
    rothkoTrace35("DSIEND", phase, finalBusy, elapsed);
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
    if (__atomic_exchange_n(&attempted, 1U, __ATOMIC_ACQ_REL)) return;
    if (firmware ? !firmwareHandoff(ports) : !ready(ports, held)) return;
    rothkoTrace35("FRAMEPATH", phase, firmware, ports.dsi(12));
#if defined(ROTHKO_DISPLAY_AB)
    rothkoTrace35("FBATTR", va == vinfo.v_baseaddr, frameAttribute(va), frameAttribute(va2));
#endif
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
    unsigned state = visible && visible == ink && copied == ink && mirrored == ink ? submit(ports, held, firmware) : 0;
#if defined(ROTHKO_SCANOUT)
    if (state && firmware) {
        live = ports;
        primaryPixels = pixels;
        packedPixels = other;
        __atomic_store_n(&panelReady, 1u, __ATOMIC_RELEASE);
    }
#endif
    ports.snapshot(phase + 2);
    rothkoTrace35("PANEL", ink, visible, state);
}

#if defined(ROTHKO_SCANOUT)
unsigned rothkoPresentationCount() { return __atomic_load_n(&presented, __ATOMIC_ACQUIRE); }

bool rothkoPanelReady()
{
    return __atomic_load_n(&panelReady, __ATOMIC_ACQUIRE) && firmwareHandoff(live);
}

#if defined(ROTHKO_LAB_BACKLIGHT)
static unsigned pendingLight, lightDetail, lightHeader, lightStatus;
extern "C" bool rothkoLight(unsigned op, unsigned *result)
{
    if (op != 146) {
        unsigned expected = 0;
        if (!lightLevel(op) || !rothkoPresentationCount() ||
            !__atomic_compare_exchange_n(&pendingLight, &expected, op, false,
                                         __ATOMIC_RELEASE, __ATOMIC_RELAXED)) return false;
    }
    result[0] = lightLevel(__atomic_load_n(&pendingLight, __ATOMIC_ACQUIRE));
    result[1] = __atomic_load_n(&lightDetail, __ATOMIC_ACQUIRE);
    result[2] = __atomic_load_n(&lightHeader, __ATOMIC_RELAXED);
    result[3] = __atomic_load_n(&lightStatus, __ATOMIC_RELAXED);
    return true;
}
#endif

// The source is held by the caller until both stores and the command submit finish.
bool rothkoPresent(const void *source, uint64_t length, uint64_t stride, unsigned &tile, RothkoPanel::LayerHistory *delta, uint32_t format)
{
    const bool isRgha = format == 0x52476841;
#if !defined(ROTHKO_LAB_DAMAGE)
    (void)delta;
#endif
    tile = 0;
    if (!rothkoPanelReady()) { rothkoTrace35("MOBILE", 19, 1, 0); return false; }
    if (__atomic_exchange_n(&copying, 1u, __ATOMIC_ACQUIRE)) {
        rothkoTrace35("MOBILE", 19, 2, 0);
        return false;
    }
#if defined(ROTHKO_LAB_DAMAGE)
    static TouchWindow touch;
    const auto down = rothkoTouchDown();
    const auto entered = down ? rothkoLaunchdTime() : 0;
    const unsigned observation = touch.begin(down,entered);
#endif
    unsigned state = 0, ink = 0;
#if defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_GPU_BAND)
    bool remembered = false;
#endif
    const bool sample = rothkoSampleCommit(sequence + 1);
#if defined(ROTHKO_DISPLAY_AB)
    static uint64_t previous;
    const bool legacy = sequence < 24 && !(sequence & 1);
    const auto entry = rothkoLaunchdTime();
    const uint64_t gap = previous ? entry - previous : 0;
    uint64_t start = 0, first = 0, secondDone = 0, counted = 0, checked = 0, submitted = 0;
#endif
    bool copied = firmwareHandoff(live);
#if defined(ROTHKO_LAB_GPU_SURFACE)
    if (copied && sample && !isRgha) rothkoOfferSurface(source, length, stride, sequence+1);
#endif
#if defined(ROTHKO_DISPLAY_AB)
    start = rothkoLaunchdTime();
    if (copied) copied = native_legacy_copy_pixels(primaryPixels, bytes, pitch,
                                                  source, length, stride, width, height);
    if (copied) {
        live.barrier();
        first = rothkoLaunchdTime();
        if (legacy) ink = mirror(primaryPixels, packedPixels);
        else
            copied = native_legacy_copy_pixels(packedPixels, secondBytes, packed,
                                                source, length, stride, width, height);
        live.barrier();
    }
#else
    if (copied) {
#if defined(ROTHKO_LAB_DAMAGE)
        const auto started = rothkoLaunchdTime();
#if defined(ROTHKO_LAB_GPU_STREAM) && !defined(ROTHKO_LAB_GPU_BAND)
        // Keep the initial stream directly comparable. A successful
        // overlay would invalidate the new history on each of these swaps.
        const bool track = delta && sequence >= 3;
#else
        const bool track = delta != nullptr;
#endif
        if (track) {
            if (isRgha)
                copied = sample ? copyLayers<true,true,true>(primaryPixels,packedPixels,source,length,stride,ink,delta)
                                : copyLayers<false,true,true>(primaryPixels,packedPixels,source,length,stride,ink,delta);
            else
                copied = sample ? copyLayers<true,true>(primaryPixels,packedPixels,source,length,stride,ink,delta)
                                : copyLayers<false,true>(primaryPixels,packedPixels,source,length,stride,ink,delta);
        } else
#endif
        {
#if defined(ROTHKO_LAB_DAMAGE)
            if (delta) delta->written = secondBytes;
#endif
            if (isRgha)
                copied = sample ? copyLayers<true,false,true>(primaryPixels, packedPixels, source, length, stride, ink)
                                : copyLayers<false,false,true>(primaryPixels, packedPixels, source, length, stride, ink);
            else
                copied = sample ? copyLayers<true>(primaryPixels, packedPixels, source, length, stride, ink)
                                : copyLayers<false>(primaryPixels, packedPixels, source, length, stride, ink);
        }
        if (copied) live.barrier();
#if defined(ROTHKO_LAB_DAMAGE)
        if (sample && sequence < 48)
            rothkoTrace35("MDIRTY",sequence+1,delta ? delta->written : UINT32_MAX,rothkoLaunchdTime()-started);
#endif
    }
#endif
    if (copied) {
#if defined(ROTHKO_DISPLAY_AB)
        secondDone = rothkoLaunchdTime();
        if (!legacy && sample) ink = sourceInk(source, stride);
        counted = rothkoLaunchdTime();
        if (sequence < 2 || sequence == 16 || sequence == 17) {
            unsigned different = 0, readback = 0;
            unsigned x0 = width, y0 = height, x1 = 0, y1 = 0, bottom = 0;
            for (unsigned y = 0; y < height; ++y) {
                for (unsigned x = 0; x < width; ++x) {
                    uint32_t pixel = packedPixels[y * width + x];
                    if (pixel & 0xffffff) {
                        ++readback;
                        if (x < x0) x0 = x;
                        if (x > x1) x1 = x;
                        if (y < y0) y0 = y;
                        if (y > y1) y1 = y;
                        if (y >= height - 128) ++bottom;
                    }
                    if (pixel != primaryPixels[y * (pitch / 4) + x]) ++different;
                }
            }
            rothkoTrace35("MREAD", sequence + 1, readback, different);
            if (readback) rothkoTrace35("MBOX", sequence + 1,
                (uint64_t(x0) << 48) | (uint64_t(y0) << 32) | (x1 << 16) | y1, bottom);
        }
        checked = rothkoLaunchdTime();
#endif
#if defined(ROTHKO_LAB_GPU_TILE)
        if (sample && ink) {
            unsigned x = RothkoTile::left, y = RothkoTile::top;
#if defined(ROTHKO_LAB_GPU_SURFACE)
            if (const auto *pixels = rothkoTakeSurface(source, length, stride, sequence+1, x, y)) {
#else
            if (const auto *pixels = rothkoTakeTile()) {
#endif
                unsigned a, b;
#if defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_GPU_BAND)
                const auto blitStart = rothkoLaunchdTime();
#endif
                const bool matches = RothkoTile::composite(live, pixels,
                    {primaryPixels, bytes, pitch, x, y}, {packedPixels, secondBytes, packed, x, y}, a, b);
#if defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_GPU_BAND)
                const auto blitTime = rothkoLaunchdTime()-blitStart;
#endif
                rothkoTrace35("GTILE", sequence+1, a, b);
                if (matches) {
                    tile = sequence+1;
#if defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_GPU_BAND)
                    static_assert(RothkoTile::width == width && RothkoTile::height == 12 &&
                                  RothkoTile::zoom == 1);
                    const auto historyStart = rothkoLaunchdTime();
                    remembered = delta && !x && rememberBand(*delta,y,pixels);
                    rothkoTrace35("MBLIT",sequence+1,blitTime,rothkoLaunchdTime()-historyStart);
#endif
                } else {
                    // Restore both ordinary copies before allowing DSI to run.
                    const bool restored = native_legacy_copy_pixels(primaryPixels, bytes, pitch,
                        source, length, stride, width, height) &&
                        native_legacy_copy_pixels(packedPixels, secondBytes, packed,
                        source, length, stride, width, height);
                    live.barrier();
                    if (!restored) {
                        __atomic_store_n(&copying, 0u, __ATOMIC_RELEASE);
                        return false;
                    }
                }
            }
        }
#endif
        bool stopped = false;
#if defined(ROTHKO_LAB_BACKLIGHT)
        if (const unsigned op = __atomic_load_n(&pendingLight, __ATOMIC_ACQUIRE)) {
            unsigned header = 0, status = 0;
            live.lightSample(0);
            const auto lightStart = live.ticks();
            bool drain = false;
            unsigned rc = setLight(live, op, header, status, &drain);
            const auto lightTicks = live.ticks() - lightStart;
            live.lightSample(1);
            rothkoTrace35("DSIDRAIN", lightLevel(op), drain, live.dsi(0x160));
            stopped = rc >= 3;
            __atomic_store_n(&lightHeader, header, __ATOMIC_RELAXED);
            __atomic_store_n(&lightStatus, status, __ATOMIC_RELAXED);
            __atomic_store_n(&lightDetail, (lightLevel(op) << 8) | rc, __ATOMIC_RELEASE);
            rothkoTrace35("DSILIGHT", lightLevel(op), rc, status);
            rothkoTrace35("DSIWAIT", lightLevel(op), rc, lightTicks);
            const auto before = live.ticks();
            state = submit(live, true, true, stopped);
            const auto duration = live.ticks() - before;
            live.lightSample(2);
            rothkoTrace35("DSIPULSE", lightLevel(op), state, duration);
            __atomic_store_n(&pendingLight, 0u, __ATOMIC_RELEASE);
        } else
#endif
        {
#if defined(ROTHKO_LAB_BACKLIGHT)
            if (!sequence && drainFirstFrame(live)) {
                stopped = true;
                rothkoTrace35("DSIDRAIN", 0, 1, live.dsi(0x160));
            }
#endif
            state = submit(live, true, true, stopped);
        }
#if defined(ROTHKO_DISPLAY_AB)
        submitted = rothkoLaunchdTime();
#endif
    }
    ++sequence;
#if defined(ROTHKO_LAB_DAMAGE)
    if (observation) {
        const auto finished = rothkoLaunchdTime();
        if (finished>=entered && finished-down<=UINT32_MAX) {
            const uint64_t key = (uint64_t(sequence)<<16) | (observation<<8) | state;
            const uint64_t times = ((entered-down)<<32) | (finished-down);
            rothkoTrace35("MTOUCH",key,down,times);
        }
    }
    // Invalidate on a partial pulse or any untracked GPU write.
    if (delta) {
#if defined(ROTHKO_LAB_GPU_BAND)
        delta->finish(state,remembered ? 0 : tile);
        if (remembered && delta->valid)
            rothkoTrace35("MBAND",sequence,RothkoTile::area,delta->rgb);
#else
        delta->finish(state,tile);
#if defined(ROTHKO_LAB_GPU_STREAM)
        if (sequence <= 3) delta->valid = false;
#endif
#endif
    }
#endif
    // A partial DSI pulse cannot retire a GPU tile.
    if (state != 3) tile = 0;
    if (sample) rothkoTrace35("MCOMMIT", sequence, ink, state);
    if (state) {
        __atomic_store_n(&presented, sequence, __ATOMIC_RELEASE);
#if defined(ROTHKO_LAB_ECM)
        // The validated BGRA surface is still held here.
        static_assert(width == 1220 && height == 2712, "preview geometry");
        const uint8_t *changed = nullptr;
#if defined(ROTHKO_LAB_DAMAGE) && !defined(ROTHKO_DISPLAY_AB) && !defined(ROTHKO_LAB_GPU_TILE)
        // Tile overlays may change the history without changing the source.
        if (delta && delta->valid) changed = delta->previewRows;
#endif
        const void *previewSrc = (isRgha && delta && delta->words)
            ? static_cast<const void *>(delta->words) : source;
        const uint64_t previewStride = isRgha ? packed : stride;
        if (!isRgha || (delta && delta->words))
            rothkoPreview(previewSrc, previewStride, sequence, changed);
#endif
    }
#if defined(ROTHKO_DISPLAY_AB)
    if (state && sequence <= 48) {
        const auto finish = rothkoLaunchdTime();
        const uint64_t key = (uint64_t(sequence) << 1) | legacy;
        rothkoTrace35("MCPY", key, ((first-start) << 32) | (secondDone-first),
                      ((counted-secondDone) << 32) | (submitted-checked));
        // Tail includes MCOMMIT tracing and the optional USB preview.
        rothkoTrace35("MTAIL", key, (gap << 32) | (checked-counted), finish-submitted);
    }
    previous = rothkoLaunchdTime();
#endif
    __atomic_store_n(&copying, 0u, __ATOMIC_RELEASE);
    return state != 0;
}
#endif

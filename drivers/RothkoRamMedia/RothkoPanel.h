// SPDX-License-Identifier: BSD-2-Clause-Patent
// Single N12 36 command-mode submit. Use only the inherited group and layers.
// Register layout from RothkoDisplayDxe 68e275f and the b1720a device trace.
#pragma once
#include <stdint.h>
#include "RothkoFp16Srgb.h"

namespace RothkoPanel {
constexpr unsigned width = 1220, height = 2712, pitch = 4992;
constexpr unsigned dim = width | (height << 16);
constexpr uintptr_t base = 0xfd91f000;
constexpr unsigned bytes = height * pitch;
constexpr uintptr_t second = 0xfe612000;
constexpr unsigned packed = width * 4, secondBytes = height * packed;
static_assert(base + bytes <= second && second + secondBytes <= 0xfffff000,
              "both layers inside N12 reserved memory");
constexpr unsigned busy = 1U << 31;

// One timed-lab candidate. An unclaimed conversion may outlive a lock-screen
// idle period. Allow the next fenced conversion to reuse that storage. A
// consumer owns the bytes exclusively until it records its result and frees
// them. Never wait on the other side of the display swap.
class RghaSlot {
    enum : unsigned { Empty, Owned, Ready };
    unsigned state = Empty;
    uint8_t *bytes = nullptr;
    unsigned pitch = 0;
public:
    template<class Allocate, class Copy, class Report>
    bool offer(const void *src, unsigned stride, Allocate allocate, Copy copy, Report report) {
        unsigned previous = __atomic_load_n(&state, __ATOMIC_RELAXED);
        if (!src || previous == Owned ||
            !__atomic_compare_exchange_n(&state, &previous, Owned, false,
                                         __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return false;
        if (previous == Empty) bytes = allocate();
        if (!bytes) {
            __atomic_store_n(&state, Empty, __ATOMIC_RELEASE);
            return false;
        }
        copy(bytes, src);
        pitch = stride;
        report(previous == Ready ? 14u : 1u, stride);
        __atomic_store_n(&state, Ready, __ATOMIC_RELEASE);
        return true;
    }

    uint8_t *take(unsigned &stride) {
        unsigned ready = Ready;
        if (!__atomic_compare_exchange_n(&state, &ready, Owned, false,
                                         __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return nullptr;
        stride = pitch;
        auto *out = bytes;
        bytes = nullptr;
        return out;
    }

    // Only the caller that received a non-null pointer from take() may release.
    void release() { __atomic_store_n(&state, Empty, __ATOMIC_RELEASE); }
};

// The inherited rothko physical counter runs at 13 MHz. These waits cover
// distinct events. Never use the post-pulse deadline to qualify DCS writes.
constexpr unsigned ticksPerUs = 13;
constexpr unsigned handoffTicks = 50000 * ticksPerUs;
constexpr unsigned submitTicks = 50000 * ticksPerUs;
constexpr unsigned rdmaTicks = 16667 * ticksPerUs;
constexpr unsigned idleTicks = 100000 * ticksPerUs;
constexpr unsigned commandTicks = 20000 * ticksPerUs;

// On the N12 36 the inherited engine can keep INTSTA[31] high across
// multiple working command frames. See Silicium-Rothko 966c370 PushFrame.
// Only permit that case after a bounded observation in the same mode.
template<class Ports> bool ready(Ports &io, bool inheritedBusy = false, bool zeroCon = false)
{
    if ((io.dsi(0x14) & 0x100003) || (zeroCon ? io.dsi(0x10) != 0 : (io.dsi(0x10) & 7) != 2)) return false;
    if ((io.dsi(0) & ~1U) || (!inheritedBusy && (io.dsi(12) & busy))) return false;
    // Recheck the unique single-mode display mutex (group 0, banks 0..2).
    unsigned selected = 0, units = 0;
    for (unsigned g = 0; g < 10; ++g) {
        unsigned banks = 0, mode = 0, side = 0, overlays = 0;
        for (unsigned b = 0; b < 4; ++b) {
            unsigned p = g * 32;
            unsigned m = io.reg(b, p + 0x30);
            if (!m && !io.reg(b, p + 0x34)) continue;
            banks |= 1U << b;
            mode |= io.reg(b, p + 0x2c) & 7;
            if (b == 1) side = m & 0x8000;
            if (b >= 2) overlays |= m & 7;
        }
        if (!side || !overlays || mode) continue;
        if (g || banks != 7) return false;
        ++selected;
        units = overlays;
    }
    if (selected != 1) return false;
    unsigned matches = 0;
    for (unsigned j = 0; j < 3; ++j) {
        if (!(units & (1U << j))) continue;
        if (!(io.ovl(j, 12) & 1)) continue;
        unsigned layers = io.ovl(j, 0x2c);
        if (!layers) continue;
        if (j || layers != 3 || io.ovl(j, 32) != dim) return false;
        for (unsigned l = 0; l < 2; ++l) {
            uintptr_t expected = l ? second : base;
            unsigned r = l * 32;
            if ((io.ovl(j, r + 0xf4c) & 15) || io.ovl(j, r + 0xf40) != expected) return false;
            if (io.ovl(j, r + 0x38) != dim || (io.ovl(j, r + 0x30) & 0xf000) != 0x2000 ||
                (io.ovl(j, r + 0x40) & 15) || (io.ovl(j, r + 0x44) & 65535) != (l ? packed : pitch))
                return false;
            ++matches;
        }
    }
    return matches == 2;
}

// F44r/s: the inherited command path reads CON=0 even after DSI_EN.
// Reproduce RothkoDisplayDxe PushFrame only for the measured dual-layer state.
template<class Ports> bool firmwareHandoff(Ports &io, bool stopped = false)
{
    return io.dsi(0) == (stopped ? 0u : 1u) && io.dsi(8) == 0 && io.dsi(0x10) == 0 &&
           io.dsi(0x14) == 0 && io.dsi(0x18) == 0x1023c &&
           io.dsi(0x1c) == 0x2c0504c4 && io.dsi(0x60) == 0x8001 &&
           io.dsi(0x6c) == 0x50000 && io.ovl(0, 0xc0) == 1 &&
           io.ovl(0, 0xe0) == 1 && ready(io, true, true);
}

// N12 inherited type-1 memory write, waiting on the upstream data path.
// Old TE/FRAME_DONE bits are sticky. They cannot prove completion.
template<class Ports> bool waitingData(Ports &io)
{
    return io.dsi(12) == 0x800a5014 && io.dsi(0x160) == 0x01000008 &&
           io.dsi(0xd00) == 0x002c3909 && !io.reg(1, 0x20);
}

// Retire the one inherited type-1 transfer before the first live frame.
// No DCS command or queue edits. The caller resumes the original submission
// with START low, even if the same inherited state persists at the deadline.
template<class Ports> bool drainFirstFrame(Ports &io)
{
    if (!firmwareHandoff(io) || !waitingData(io)) return false;
    io.start(0);
    io.barrier();
    if (firmwareHandoff(io, true) && waitingData(io)) {
        for (unsigned b = 0; b < 3; ++b) io.enable(b);
        io.barrier();
        const auto start = io.ticks();
        for (unsigned i = 0; i < 250000 && (io.dsi(12) & busy); ++i)
            if (io.ticks() - start >= rdmaTicks) break;
    }
    return true;
}

// N12 36 normal brightness range only. Do not enter peak HDR or panel-off.
// One DCS transaction under the same lock as the next display submission.
// MT6989 CMDQ0/1 are at 0xd00/0xd04, separate from VM command RAM.
constexpr unsigned lightLevel(unsigned op)
{
    return op == 147 ? 512 : op == 148 ? 1500 : op == 149 ? 3000 : 0;
}

template<class Ports> unsigned setLight(Ports &io, unsigned op, unsigned &header, unsigned &status, bool *drain = nullptr)
{
    const unsigned level = lightLevel(op);
    if (!level || !firmwareHandoff(io)) return 1;
    header = io.dsi(0xd00);
    status = io.dsi(12);
    if (header != 0x002c3909) return 2;
    const unsigned prev = io.dsi(0xd04);
    const unsigned size = io.dsi(0x60);
    io.start(0);
    io.barrier();
    // START low alone did not retire the inherited type-1 command.
    // Supply a single mutex trigger without immediately queuing another
    // memory write. This never substitutes for BUSY falling before DCS.
    if (drain && waitingData(io) && firmwareHandoff(io, true)) {
        *drain = true;
        for (unsigned b = 0; b < 3; ++b) io.enable(b);
        io.barrier();
    }
    // MT6989 mtk_dsi_poll_for_idle allows 100000 one-us polls. Bound
    // wall time as well, since MMIO and preemption add to each interval.
    const auto begin = io.ticks();
    for (unsigned i = 0; i < 100000; ++i) {
        status = io.dsi(12);
        const auto now = io.ticks();
        if (now - begin >= idleTicks) return 3;
        if (!(status & busy)) break;
        for (unsigned spin = 0; io.ticks() - now < ticksPerUs; ++spin)
            if (spin == 1024) return 3; // stalled counter, never send DCS
    }
    if ((status & busy) || !firmwareHandoff(io, true) || io.dsi(0xd00) != header ||
        io.dsi(0xd04) != prev) return 3;
    // INTSTA is write-zero-to-clear. Consume only an old CMD_DONE.
    if (status & 2) io.dsiWrite(12, status & ~2u);
    io.barrier();
    if (io.dsi(12) & (busy | 2)) return 4;
    const unsigned data = 0x51 | (level & 0xff00) | ((level & 255) << 16);
    io.dsiWrite(0xd04, data);
    io.dsiWrite(0xd00, 0x00033902);
    io.dsiWrite(0x60, 0x8002);
    io.barrier();
    io.start(1);
    io.barrier();
    io.start(0);
    io.barrier();
    const auto commandStart = io.ticks();
    do {
        status = io.dsi(12);
        if ((status & (busy | 2)) == 2) break;
    } while (io.ticks() - commandStart < commandTicks);
    io.dsiWrite(0xd04, prev);
    io.dsiWrite(0xd00, header);
    io.dsiWrite(0x60, size);
    io.barrier();
    // START remains low until the regular mutex and frame pulse.
    return (status & (busy | 2)) == 2 ? 5 : 6;
}

// Use the boot picture from the selected XNU tree. Never touch stride padding.
inline unsigned render(volatile uint32_t *pixels, const unsigned char (&picture)[128 * 128])
{
    unsigned ink = 0;
    constexpr unsigned scale = 3, size = 128 * scale;
    for (unsigned y = 0; y < height; ++y) {
        volatile uint32_t *row = pixels + y * (pitch / 4);
        unsigned dy = y - (height - size) / 2;
        for (unsigned x = 0; x < width; ++x) {
            unsigned dx = x - (width - size) / 2;
            unsigned gray = 0;
            if (dx < size && dy < size) {
                unsigned sample = picture[dy / scale * 128 + dx / scale];
                gray = sample >= 80 ? 255 : sample ? ((sample - 1) * 255 + 39) / 79 : 0;
                if (gray) ++ink;
            }
            row[x] = 0xff000000U | (gray * 0x010101);
        }
    }
    return ink;
}

// Both scanout layers consume the same visible BGRA row. Keep aligned
// volatile device stores, and sample RGB from the same words being sent.
// One history per display, owned by the serialized swap path. Never compare
// with the device mappings, which have expensive and platform-specific reads.
struct LayerHistory {
    uint64_t *words;
    unsigned written;
    bool valid;
    unsigned rgb = 0;
    bool counted = false;
    // The USB thumbnail samples every other source row. Any changed
    // visible burst on such a row requires a fresh RGB565 conversion.
    uint8_t previewRows[height / 2]{};
    void finish(unsigned pulse, unsigned overlay) { valid = words && pulse == 3 && !overlay; }
};

// The gated display consumer owns at most three extra read-only map
// references. Never reuse addresses here. Every frame must obtain its own
// map from IOKit, which validates compatibility and descriptor lifetime.
template<class Map>
struct RecentScanouts {
    Map *held[3]{};
    void clear() {
        for (auto &p : held) {
            Map *old = p;
            p = nullptr;
            if (old) old->release();
        }
    }
    // Transfer one caller-owned reference. Return 2 for a compatible map
    // returned by IOKit, 1 for a new mapping, or 0 for a bypass.
    unsigned finish(Map *current, bool keep) {
        if (!keep || !current || current->getLength() < secondBytes ||
            current->getLength() > (32U << 20)) {
            clear();
            if (current) current->release();
            return 0;
        }
        unsigned index = 0;
        while (index < 3 && held[index] != current) ++index;
        const bool hit = index < 3;
        if (!hit) index = 2;
        Map *old = held[index];
        while (index) {
            held[index] = held[index-1];
            --index;
        }
        held[0] = current;
        if (old) old->release();
        return hit ? 2 : 1;
    }
};

// Display owner only. Observe up to 16 submissions begun after each
// accepted down, for at most two seconds. Never wait for input or a frame.
struct TouchWindow {
    uint64_t down = 0;
    unsigned samples = 0;
    unsigned begin(uint64_t stamp, uint64_t now) {
        if (!stamp || stamp>now || now-stamp>=2000000 || stamp<down) return 0;
        if (stamp!=down) {
            down=stamp;
            samples=0;
        }
        return samples<16 ? ++samples : 0;
    }
};

inline unsigned nonblack(uint64_t pair)
{
    return ((pair & 0xffffff) != 0) + (((pair >> 32) & 0xffffff) != 0);
}

// Called only after the two scanout copies match the verified GPU output.
// copyLayers left a complete snapshot of the CPU source with valid=false.
// Patch just the replaced rows. Only finish() can publish the new history.
inline bool rememberBand(LayerHistory &history, unsigned top, const uint64_t *pixels)
{
    constexpr unsigned rows = 12, words = rows*(packed/8);
    if (history.valid || !history.words || !pixels || top > height-rows ||
        !history.counted || history.rgb > width*height) return false;
    auto *old = history.words + top*(packed/8);
    unsigned before = 0, after = 0;
    for (unsigned i=0; i<words; ++i) {
        before += nonblack(old[i]);
        after += nonblack(pixels[i]);
    }
    if (history.rgb < before || history.rgb-before > width*(height-rows)) return false;
    history.rgb = history.rgb-before+after;
    __builtin_memcpy(old, pixels, words*sizeof(*old));
    return true;
}

// Use a fixed width for both the main loop and short tail. For adjacent
// sampled frames the cached count covers the old pixels in unchanged blocks.
template<unsigned n, bool sample, bool differential>
// Keep the unchanged-block path inside the row loop. Outlining this
// helper can spill callee-saved registers for every 64-byte comparison.
__attribute__((always_inline)) inline void copyBurst(volatile uint64_t *p, volatile uint64_t *q, const uint8_t *line,
                      LayerHistory *history, unsigned offset, bool compare, bool reuse,
                      unsigned &total)
{
    uint64_t words[n];
    __builtin_memcpy(words, line, sizeof(words));
    if (differential) {
        auto *previous = history->words + offset;
        if (compare) {
            uint64_t changed = 0;
            for (unsigned i = 0; i < n; ++i) changed |= previous[i] ^ words[i];
            if (!changed) {
                if (sample && !reuse)
                    for (unsigned i = 0; i < n; ++i) total += nonblack(words[i]);
                return;
            }
            if (sample && reuse)
                for (unsigned i = 0; i < n; ++i) total -= nonblack(previous[i]);
        }
        __builtin_memcpy(previous, words, sizeof(words));
        history->written += sizeof(words);
    }
    if (sample)
        for (unsigned i = 0; i < n; ++i) total += nonblack(words[i]);
    for (unsigned i = 0; i < n; ++i) p[i] = words[i];
    for (unsigned i = 0; i < n; ++i) q[i] = words[i];
}

inline void convertRghaRow(const uint8_t *line, uint8_t *out)
{
    for (unsigned x = 0; x < width; ++x) {
        uint16_t px[4];
        __builtin_memcpy(px, line + static_cast<uint64_t>(x) * 8ULL, sizeof(px));
        uint8_t *dst = out + x * 4U;
        dst[0] = kFp16ToSrgb[px[2]];
        dst[1] = kFp16ToSrgb[px[1]];
        dst[2] = kFp16ToSrgb[px[0]];
        dst[3] = fp16LinearAlphaU8(px[3]);
    }
}

// Timed pilot. Compare every byte with the *current* IOSurface, including
// transparent colors. Neither frame numbers nor a few sampled pixels prove
// that an asynchronous offer belongs to this swap.
inline bool matchesPackedRgha(const uint8_t *src, uint64_t bytesIn, uint64_t stride,
                              const uint8_t *bgra, uint64_t offeredBytes)
{
    if (!src || !bgra || stride < width * 8 || stride % 8 || stride > bytesIn / height ||
        bytesIn > UINTPTR_MAX - reinterpret_cast<uintptr_t>(src) || offeredBytes != secondBytes ||
        offeredBytes > UINTPTR_MAX - reinterpret_cast<uintptr_t>(bgra)) return false;
    for (unsigned y = 0; y < height; ++y) {
        const auto *row = src + stride * y;
        for (unsigned x = 0; x < width; ++x) {
            uint16_t c[4];
            __builtin_memcpy(c, row + x * 8, sizeof(c));
            if (bgra[0] != kFp16ToSrgb[c[2]] || bgra[1] != kFp16ToSrgb[c[1]] ||
                bgra[2] != kFp16ToSrgb[c[0]] || bgra[3] != fp16LinearAlphaU8(c[3])) return false;
            bgra += 4;
        }
    }
    return true;
}

template<bool sample, bool differential = false, bool rgha = false>
inline bool copyLayers(volatile uint32_t *primary, volatile uint32_t *secondary,
                       const void *source, uint64_t length, uint64_t stride, unsigned &ink,
                       LayerHistory *history = nullptr)
{
    static_assert(!(pitch % 8) && !(packed % 8), "aligned N12 rows");
    constexpr uint64_t minStride = static_cast<uint64_t>(width) * (rgha ? 8ULL : 4ULL);
    const auto a = reinterpret_cast<uintptr_t>(primary);
    const auto b = reinterpret_cast<uintptr_t>(secondary);
    const auto src = reinterpret_cast<uintptr_t>(source);
    ink = 0;
    bool compare = false;
    if (differential) {
        if (!history) return false;
        compare = history->valid;
        history->valid = false;
        history->written = 0;
    }
    if (!a || !b || !src || ((a | b) & 7) || stride < minStride || stride > length / height ||
        a > UINTPTR_MAX - bytes || b > UINTPTR_MAX - secondBytes ||
        length > UINTPTR_MAX - src || (a < b + secondBytes && b < a + bytes) ||
        (src < a + bytes && a < src + length) || (src < b + secondBytes && b < src + length))
        return false;
    if (differential) {
        const auto last = reinterpret_cast<uintptr_t>(history->words);
        if (!last || (last&7) || last > UINTPTR_MAX-secondBytes ||
            (last < a+bytes && a < last+secondBytes) ||
            (last < b+secondBytes && b < last+secondBytes) ||
            (last < src+length && src < last+secondBytes)) return false;
    }
    const bool reuse = sample && differential && compare && history->counted;
    unsigned total = reuse ? history->rgb : 0;
    // Serialized by rothkoPresent's atomic copying gate; keep off kernel stack.
    alignas(8) static uint8_t converted[rgha ? packed : 8];
    for (unsigned y = 0; y < height; ++y) {
        const uint8_t *line = static_cast<const uint8_t *>(source) + y * stride;
        if (rgha) {
            convertRghaRow(line, converted);
            line = converted;
        }
        auto *p = reinterpret_cast<volatile uint64_t *>(primary + y * (pitch / 4));
        auto *q = reinterpret_cast<volatile uint64_t *>(secondary + y * width);
        const unsigned before = differential ? history->written : 0;
        constexpr unsigned tail = packed / 8 % 8;
        static_assert(tail == 2, "N12 visible row has a 16-byte tail");
        constexpr unsigned end = packed / 8 - tail;
        for (unsigned x = 0; x < end; x += 8)
            copyBurst<8,sample,differential>(p+x,q+x,line+8*x,history,
                                             y*(packed/8)+x,compare,reuse,total);
        copyBurst<tail,sample,differential>(p+end,q+end,line+8*end,history,
                                            y*(packed/8)+end,compare,reuse,total);
        if (differential && !(y & 1))
            history->previewRows[y/2] = history->written != before;
    }
    if (differential) {
        history->counted = sample;
        history->rgb = total;
    }
    ink = total;
    return true;
}

// Count RGB only, skipping source row padding. Both copy operations
// validate the mapped surface before this pass. The source can be unaligned.
inline unsigned sourceInk(const void *source, uint64_t stride)
{
    unsigned ink = 0;
    const auto *row = static_cast<const uint8_t *>(source);
    for (unsigned y = 0; y < height; ++y) {
        const auto *line = row + y * stride;
        for (unsigned x = 0; x < width; ++x) {
            uint32_t pixel;
            __builtin_memcpy(&pixel, line + 4 * x, sizeof(pixel));
            ink += (pixel & 0xffffff) != 0;
        }
    }
    return ink;
}

inline unsigned mirror(const volatile uint32_t *src, volatile uint32_t *dst)
{
    unsigned ink = 0;
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            uint32_t pixel = src[y * (pitch / 4) + x];
            dst[y * width + x] = pixel;
            if (pixel & 0xffffff) ++ink;
        }
    }
    return ink;
}

template<class Ports> unsigned submit(Ports &io, bool inheritedBusy = false, bool firmware = false, bool stopped = false)
{
    io.barrier();
    if (firmware) {
        if (!inheritedBusy || !firmwareHandoff(io, stopped)) return 0;
    } else if (!ready(io, inheritedBusy)) return 0;
    bool initial = (io.dsi(12) & busy) != 0;
    if (initial && !inheritedBusy) return 0;
    const bool dataWait = firmware && initial && waitingData(io);
    for (unsigned b = 0; b < 3; ++b) io.enable(b);
    io.barrier();
    io.start(0);
    io.barrier();
    io.start(1);
    io.barrier();
    bool rise = false;
    auto start = io.ticks();
    for (unsigned i = 0; i < 250000; ++i) {
        if (io.dsi(12) & busy) rise = true;
        else if (initial) return 4; // Observed a fall without a new rising edge.
        else if (rise) return 3;
        if (!(i & 63)) {
            const auto elapsed = io.ticks() - start;
            // Bound observation of the unchanged inherited wait to one
            // 60 Hz period. Result 5 still explicitly means unconfirmed.
            if (elapsed >= submitTicks ||
                (dataWait && elapsed >= rdmaTicks && waitingData(io))) break;
        }
    }
    if (initial) return 5; // No completion evidence. Never retry in this call.
    return rise ? 2 : 1;
}
} // namespace RothkoPanel

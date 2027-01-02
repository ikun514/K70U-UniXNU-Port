// SPDX-License-Identifier: MIT
#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>

// Lab-only transport. Sizes describe candidate textures, never app identities.
// Keep the order in sync with ICON_FIELDS in usb_debug.py (four words per op).
namespace RothkoIcons {
enum Bin : unsigned {
    Surface, Small, NearSize, Surface204,
    Direct, Shadow, Failed, Half,
    Row1632, Row1664, Other64, OtherRow,
    SourceSampled, SourceColor, SourceAlpha, Bgra,
    Buffer, Buffer204, BufferShadow, BufferFailed,
    UploadIOS, UploadBuffer, SkipSeed, UploadFailed,
    CopySampled, CopyColor, CopyAlpha, CopyPadded,
    SampleBinding, SmallBinding, NearBinding, Binding204,
    BoundHalf, BoundBgra, Misaligned, HasOffset,
    Load, Clear, DontCare, Discard,
    DisplayDraw, Partial, Display204, Partial204,
    NoCopy, NoCopy204, Offscreen204, Completed,
    Prepared, Expanded, Prepared204, Expanded204,
    Draw204, Scissor204, Top608, Bottom672,
    Fmt0, Fmt24, Fmt48, Fmt72,
    Fmt96, OutOfRange, ViewOverride, Swizzled,
    Tiled, NativePitch, Baked, MissingVa,
    Rgba8, R8, Rg8, Packed10,
    Count
};
inline std::atomic<uint32_t> totals[Count]{};
inline void add(Bin bin) { totals[bin].fetch_add(1, std::memory_order_relaxed); }

inline bool square(uint64_t w, uint64_t h) { return w == 204 && h == 204; }
inline bool classify(uint64_t w, uint64_t h, bool binding) {
    add(binding ? SampleBinding : Surface);
    if (w != h) return false;
    if (w == 204) {
        add(binding ? Binding204 : Surface204);
        return true;
    }
    if (w >= 28 && w <= 128) add(binding ? SmallBinding : Small);
    if (w > 128 && w <= 256) add(binding ? NearBinding : NearSize);
    return false;
}

// Five 24-bit masks cover all pinned v12 formats (0..110). Record only
// descriptor properties for sampled 204x204 textures, never a VA or pixel.
template<class Binding> inline void descriptor(const Binding &b, uint32_t fmt) {
    if (fmt < 120) {
        totals[Fmt0 + fmt / 24].fetch_or(1u << (fmt % 24), std::memory_order_relaxed);
    } else {
        add(OutOfRange);
    }
    if (b.view_format && b.view_format != b.format) add(ViewOverride);
    if (b.has_swizzle) add(Swizzled);
    if (b.tiling) add(Tiled);
    if (!b.row_stride_bytes) add(NativePitch);
    if (b.baked_sampled) add(Baked);
    if (!b.gpu_va) add(MissingVa);
}

// Count actual framebuffer preparations, never the shader-key query. A 204
// binding does not identify a specific icon. The two edges are source pixels
// from the F46fs Home crop, with an exclusive bottom.
template<class Pass> inline void bounds(const Pass &pass, bool expanded) {
    add(Prepared);
    if (expanded) add(Expanded);
    bool found = false;
    for (uint32_t i = 0; i < pass.draw_count; ++i) {
        const auto &draw = pass.draws[i];
        const auto &fs = draw.fs_bindings;
        for (uint32_t j = 0; fs.textures && j < fs.texture_count; ++j) {
            const auto &t = fs.textures[j];
            if (t.is_storage || !square(t.width, t.height)) continue;
            found = true;
            add(Draw204);
            if (draw.use_custom_scissor && draw.scissor_w && draw.scissor_h &&
                draw.scissor_x < pass.width && draw.scissor_y < pass.height) {
                const auto right = uint64_t(draw.scissor_x) + draw.scissor_w;
                const auto bottom = uint64_t(draw.scissor_y) + draw.scissor_h;
                if (draw.scissor_x || draw.scissor_y || right < pass.width || bottom < pass.height)
                    add(Scissor204);
                // Require overlap with the measured calendar's horizontal range.
                if (draw.scissor_x < 836 && right > 700) {
                    if (draw.scissor_y == 608) add(Top608);
                    if (bottom == 672) add(Bottom672);
                }
            }
            break;
        }
    }
    if (found) add(Prepared204);
    if (found && expanded) add(Expanded204);
}

struct Attempt {
    bool pending;
    Bin failure;
    void done() { pending = false; }
    ~Attempt() { if (pending) add(failure); }
};

// Only probe already accessible, flat 204x204 RGBA16Float rows. Five sample
// positions produce two booleans. No channel values or pointers leave here.
inline void center(const void *base, uint64_t pitch, uint64_t span, bool copy) {
    if (!base || pitch < 1632 || pitch > 8192 || 203 * pitch + 1632 > span) return;
    bool color = false, alpha = false;
    for (unsigned k = 0; k < 5; ++k) {
        const unsigned x = k == 4 ? 102 : (k & 1) ? 110 : 94;
        const unsigned y = k == 4 ? 102 : (k & 2) ? 110 : 94;
        uint16_t v[4];
        std::memcpy(v, static_cast<const uint8_t *>(base) + y * pitch + 8 * x, sizeof v);
        color |= ((v[0] | v[1] | v[2]) & 0x7fff) != 0;
        alpha |= (v[3] & 0x7fff) != 0;
    }
    add(copy ? CopySampled : SourceSampled);
    if (color) add(copy ? CopyColor : SourceColor);
    if (alpha) add(copy ? CopyAlpha : SourceAlpha);
}

template<class Backend> inline void publish(Backend &backend) {
    const auto n = totals[Completed].fetch_add(1, std::memory_order_relaxed) + 1;
    if (n > 1024 && (n > 50176 || n % 16 != 0)) return;
    uint32_t words[Count];
    for (unsigned i = 0; i < Count; ++i) words[i] = totals[i].load(std::memory_order_relaxed);
    backend.rothko_icon_counts(words, Count);
}
} // namespace RothkoIcons

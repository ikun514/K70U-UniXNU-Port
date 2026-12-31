// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
#if defined(ROTHKO_LAB_GPU_OVER)
#include "OverTile.h"
#endif

namespace RothkoTile {
// One immutable snapshot shared by the serial display producer and CSF worker.
// No surface pointer or IOSurface descriptor survives the display callback.
struct SurfaceTile {
#if defined(ROTHKO_LAB_GPU_OVER)
    using Layers = RothkoCsf::OverTile;
    static constexpr unsigned w = Layers::width, h = Layers::height, count = w*h;
    Layers layers{};
    const uint32_t *input() const { return layers.pixels; }

    // Fade the current opaque IOSurface over the preceding unmodified crop.
    // On the first swap the backdrop is black. Retain the original crop for
    // the display-side freshness check and next frame, never the IOSurface.
    bool stage(const SurfaceTile *previous, unsigned step) {
#if defined(ROTHKO_LAB_GPU_RECYCLE)
        constexpr unsigned steps = 24;
#else
        constexpr unsigned steps = 3;
#endif
        if (step>=steps || bool(previous)!=bool(step)) return false;
        // Give each recycled foreground a different alpha even for static
        // crops. readImage checks the preserved plane, including black pixels.
        const unsigned alpha = step < 2 ? 96 + step*64 : 224 + (step-2);
        for (unsigned i=0; i<count; ++i) {
            layers.pixels[i] = previous ? previous->pixels[i] : 0xff000000;
            unsigned fg = alpha<<24;
            for (unsigned shift=0; shift<24; shift+=8)
                fg |= ((((pixels[i]>>shift)&255)*alpha+127)/255)<<shift;
            layers.pixels[count+i] = fg;
        }
        layers.ready = true;
        return true;
    }
#else
    static constexpr unsigned w = 32, h = 24, count = w*h;
    const uint32_t *input() const { return pixels; }
#endif
    static constexpr unsigned columns = 1220, lines = 2712;
    unsigned ready = 0, frame = 0, left = 0, top = 0, visible = 0;
    uint32_t pixels[count]{};

    static bool valid(const void *p, uint64_t bytes, uint64_t stride) {
        return p && stride >= columns*4 && stride <= bytes/lines &&
               bytes <= UINTPTR_MAX - uintptr_t(p);
    }
    static uint32_t color(const void *p, uint64_t stride, unsigned x, unsigned y) {
        uint32_t value;
        __builtin_memcpy(&value, static_cast<const uint8_t *>(p)+y*stride+4*x, 4);
        // Display is opaque, regardless of the source alpha byte.
        return value | 0xff000000u;
    }
    bool published() const { return __atomic_load_n(&ready, __ATOMIC_ACQUIRE); }

    // Called under the display copy guard. Skip blank input, including black
    // frames before the lock screen. Probe every 32 columns before copying a crop.
    bool offer(const void *p, uint64_t bytes, uint64_t stride, unsigned seq
#if defined(ROTHKO_LAB_GPU_OVER)
               , const SurfaceTile *previous = nullptr, unsigned step = 0
#endif
               ) {
        if (!seq || seq > 48 || published() || !valid(p,bytes,stride)) return false;
#if defined(ROTHKO_LAB_GPU_OVER)
        if (previous && (!previous->published() || previous->frame+1!=seq ||
            previous->left>columns-w || previous->top>lines-h)) return false;
        const unsigned startY = previous ? previous->top : 0, startX = previous ? previous->left : 0;
        const unsigned endY = previous ? startY+h : lines, endX = previous ? startX+w : columns;
        const bool pinned = previous;
#else
        constexpr unsigned startY = 0, startX = 0, endY = lines, endX = columns;
        constexpr bool pinned = false;
#endif
        for (unsigned y=startY; y+h<=endY; y+=h) {
            for (unsigned x=startX; x+w<=endX; x+=w) {
                if (!pinned) {
                    unsigned probe = 16;
                    while (probe < w && !(color(p,stride,x+probe,y+h/2) & 0xffffff)) probe += 32;
                    if (probe >= w) continue;
                }
                unsigned ink = 0, different = 0;
                for (unsigned j=0; j<h; ++j) {
                    for (unsigned i=0; i<w; ++i) {
                        auto v = color(p,stride,x+i,y+j);
                        pixels[j*w+i] = v;
                        ink += (v & 0xffffff) != 0;
                        different += v != pixels[0];
                    }
                }
                if (!pinned && !different) continue;
#if defined(ROTHKO_LAB_GPU_OVER)
                if (!stage(previous,step)) return false;
                if (!pinned) {
                    // A value of 1 is nonblack but rounds to 0 at alpha 96.
                    // Only publish a first crop with a visible contribution.
                    unsigned rgb = 0;
                    for (unsigned k=0; k<count; ++k) rgb |= layers.pixels[count+k];
                    if (!(rgb & 0xffffff)) {
                        layers.ready = false;
                        continue;
                    }
                }
#endif
                left=x; top=y; frame=seq; visible=ink;
                __atomic_store_n(&ready, 1u, __ATOMIC_RELEASE);
                return true;
            }
        }
        return false;
    }
    bool matches(const void *p, uint64_t bytes, uint64_t stride) const {
        if (!published() || !valid(p,bytes,stride) || left > columns-w || top > lines-h) return false;
        for (unsigned j=0; j<h; ++j)
            for (unsigned i=0; i<w; ++i)
                if (pixels[j*w+i] != color(p,stride,left+i,top+j)) return false;
        return true;
    }
    // Only the submitting frame may wait. A timed out result is never
    // replayed on an unrelated swap, even if its RGB values happen to match.
    static constexpr unsigned budgetUs = 32000;
    template<class Clock>
    bool awaitResult(Clock &clock, const unsigned *done, unsigned seq, unsigned &elapsed) const {
        elapsed = 0;
        if (!published() || frame != seq) return false;
        const auto start = clock.now();
        for (unsigned attempt = 0; ; ++attempt) {
            const bool finished = __atomic_load_n(done, __ATOMIC_ACQUIRE) != 0;
            const uint64_t delta = clock.now() - start;
            elapsed = delta > UINT32_MAX ? UINT32_MAX : unsigned(delta);
            if (delta >= budgetUs) return false;
            if (finished) return true;
            if (attempt >= 32) return false;
            clock.pause();
        }
    }

    // Independent bytewise oracle for the compiled packed-integer blend.
    uint32_t expected(unsigned x, unsigned y) const {
#if defined(ROTHKO_LAB_GPU_OVER)
        return layers.expected(x,y);
#else
        const uint32_t bg = pixels[y*w+x];
        return 0xff000000u | (((bg & 255) + 240 - y*8)/2) |
               (((((bg >> 8) & 255) + y*10)/2) << 8) |
               (((((bg >> 16) & 255) + x*8)/2) << 16);
#endif
    }
};
}

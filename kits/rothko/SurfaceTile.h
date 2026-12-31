// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace RothkoTile {
// One immutable snapshot shared by the serial display producer and CSF worker.
// No surface pointer or IOSurface descriptor survives the display callback.
struct SurfaceTile {
    static constexpr unsigned w = 32, h = 24, count = w*h;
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
    // frames before the lock screen. Limit the search to one probe per tile.
    bool offer(const void *p, uint64_t bytes, uint64_t stride, unsigned seq) {
        if (!seq || seq > 48 || published() || !valid(p,bytes,stride)) return false;
        for (unsigned y=0; y+h<=lines; y+=h) {
            for (unsigned x=0; x+w<=columns; x+=w) {
                if (!(color(p,stride,x+w/2,y+h/2) & 0xffffff)) continue;
                unsigned ink = 0, different = 0;
                for (unsigned j=0; j<h; ++j) {
                    for (unsigned i=0; i<w; ++i) {
                        auto v = color(p,stride,x+i,y+j);
                        pixels[j*w+i] = v;
                        ink += (v & 0xffffff) != 0;
                        different += v != pixels[0];
                    }
                }
                if (!different) continue;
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
        const uint32_t bg = pixels[y*w+x];
        return 0xff000000u | (((bg & 255) + 240 - y*8)/2) |
               (((((bg >> 8) & 255) + y*10)/2) << 8) |
               (((((bg >> 16) & 255) + x*8)/2) << 16);
    }
};
}

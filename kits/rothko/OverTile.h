// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace RothkoCsf {
// Retain both inputs through verification. Call only on owned, mapped rows.
// The shader uses 12 destination and 12 read-only foreground rows.
struct OverTile {
#if defined(ROTHKO_LAB_GPU_BAND)
    static constexpr unsigned width = 1220, height = 12;
#else
    static constexpr unsigned width = 32, height = 12;
#endif
    uint32_t pixels[2*width*height]{};
    bool ready = false;

    struct Plane {
        const void *base;
        uint64_t length, stride;
        bool valid() const {
            return base && length <= UINTPTR_MAX - uintptr_t(base) &&
                   stride >= width*4 && length >= width*4 &&
                   stride <= (length-width*4)/(height-1);
        }
    };

    static bool premultiplied(uint32_t pixel) {
        const unsigned a = pixel>>24;
        return (pixel&255) <= a && ((pixel>>8)&255) <= a && ((pixel>>16)&255) <= a;
    }

    bool bind(Plane dst, Plane src) {
        if (ready || !dst.valid() || !src.valid()) return false;
        for (unsigned y=0; y<height*2; ++y) {
            const Plane &p = y<height ? dst : src;
            auto *row = pixels+y*width;
            __builtin_memcpy(row, static_cast<const uint8_t *>(p.base)+(y%height)*p.stride,width*4);
            for (unsigned x=0; x<width; ++x)
                if (!premultiplied(row[x])) return false;
        }
        ready = true;
        return true;
    }

    uint32_t expected(unsigned x, unsigned y) const {
        const auto bg = pixels[y*width+x];
        if (y>=height) return bg; // source must survive byte-for-byte
        const auto fg = pixels[(height+y)*width+x];
        uint32_t out = fg;
        for (unsigned i=0; i<32; i+=8)
            out += ((((bg>>i)&255)*(255-(fg>>24))+127)/255)<<i;
        return out;
    }
};
}

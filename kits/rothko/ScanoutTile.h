// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// A single opaque G720 layer on the two N12 scanout copies. The caller
// keeps the original IOSurface read-only and owns both copies until submit.
namespace RothkoTile {
#if defined(ROTHKO_LAB_GPU_BAND)
constexpr unsigned width = 1220, height = 12, pairs = width*height/2;
#elif defined(ROTHKO_LAB_GPU_OVER)
constexpr unsigned width = 32, height = 12, pairs = width*height/2;
#else
constexpr unsigned width = 32, height = 24, pairs = width*height/2;
#endif
#if defined(ROTHKO_LAB_GPU_SURFACE)
constexpr unsigned zoom = 1, left = 0, top = 0;
#else
constexpr unsigned zoom = 4, left = 64, top = 256;
#endif
constexpr unsigned area = width*height*zoom*zoom;

struct Target {
    volatile uint32_t *data;
    unsigned bytes, stride, originX = left, originY = top;
    bool fits() const {
        return data && !(uintptr_t(data) & 3) && !(stride & 3) &&
               stride && uint64_t(originX)+width*zoom <= stride/4 &&
               uint64_t(originY)+height*zoom <= bytes/stride;
    }
    volatile uint32_t &at(unsigned x, unsigned y) const {
        return data[(originY+y)*(stride/4)+originX+x];
    }
};

inline uint32_t color(const uint64_t *pixels, unsigned x, unsigned y) {
    const unsigned index = y/zoom*width + x/zoom;
    return uint32_t(pixels[index/2] >> ((index&1)*32));
}

template<class Bus>
bool composite(Bus &bus, const uint64_t *pixels, const Target &a, const Target &b,
               unsigned &primary, unsigned &packed) {
    primary = packed = 0;
    if (!pixels || !a.fits() || !b.fits() || a.data == b.data) return false;
#if defined(ROTHKO_LAB_GPU_BAND)
    // Same aligned 64-bit N12 transactions as the CPU layer copy. Read
    // every pair once per target, counting errors independently per pixel.
    static_assert(zoom==1 && width==1220 && height==12);
    using Pair = uint64_t __attribute__((may_alias));
    if ((uintptr_t(pixels) | uintptr_t(&a.at(0,0)) | uintptr_t(&b.at(0,0)) |
         a.stride | b.stride) & 7) return false;
    for (unsigned y=0; y<height; ++y) {
        auto *p = reinterpret_cast<volatile Pair *>(&a.at(0,y));
        auto *q = reinterpret_cast<volatile Pair *>(&b.at(0,y));
        const auto *src = pixels+y*(width/2);
        for (unsigned i=0; i<width/2; ++i) p[i]=src[i];
        for (unsigned i=0; i<width/2; ++i) q[i]=src[i];
    }
    bus.barrier();
    auto check = [&](const Target &target) {
        unsigned matches = 0;
        for (unsigned y=0; y<height; ++y) {
            const auto *p = reinterpret_cast<const volatile Pair *>(&target.at(0,y));
            const auto *src = pixels+y*(width/2);
            for (unsigned i=0; i<width/2; ++i) {
                const uint64_t diff = p[i]^src[i];
                matches += (uint32_t(diff)==0) + ((diff>>32)==0);
            }
        }
        return matches;
    };
    primary = check(a);
    packed = check(b);
#else
    for (unsigned y=0; y<height*zoom; ++y) {
        for (unsigned x=0; x<width*zoom; ++x) {
            const auto v = color(pixels, x, y);
            a.at(x,y) = v;
            b.at(x,y) = v;
        }
    }
    bus.barrier();
    for (unsigned y=0; y<height*zoom; ++y) {
        for (unsigned x=0; x<width*zoom; ++x) {
            const auto v = color(pixels, x, y);
            primary += a.at(x,y) == v;
            packed += b.at(x,y) == v;
        }
    }
#endif
    return primary == area && packed == area;
}
}

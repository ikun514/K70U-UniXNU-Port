// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "CsfArena.h"
#if defined(ROTHKO_LAB_GPU_OVER)
#if !defined(ROTHKO_LAB_GPU_BLEND) || (defined(ROTHKO_LAB_GPU_SURFACE) && !defined(ROTHKO_LAB_GPU_STREAM))
#error "Two-plane dispatch requires its own paired blend inputs"
#endif
#include "OverTile.h"
#endif
#if defined(ROTHKO_LAB_GPU_SURFACE)
#if !defined(ROTHKO_LAB_GPU_BLEND)
#error "Surface input requires the reviewed blend"
#endif
#include "SurfaceTile.h"
#endif
#if defined(ROTHKO_LAB_GPU_BLEND)
#if !defined(ROTHKO_LAB_GPU_PAIR)
#error "The blend requires a paired AIR submission"
#endif
#if defined(ROTHKO_LAB_GPU_BAND)
#if !defined(ROTHKO_LAB_GPU_OVER) || !defined(ROTHKO_LAB_GPU_STREAM) || !defined(ROTHKO_LAB_GPU_SURFACE)
#error "Band dispatch requires the two-plane surface stream"
#endif
#include "CsfBand.h"
#elif defined(ROTHKO_LAB_GPU_OVER)
#include "CsfOver.h"
#else
#include "CsfBlend.h"
#endif
#elif defined(ROTHKO_LAB_GPU_AIR)
#include "CsfAir.h"
#endif

namespace RothkoCsf {
// Fixed Valhall programs. No host-provided instructions,
// virtual addresses or data. All addresses are local to the lab allocation.
struct Compute {
    static constexpr uint32_t group = 0x04010000, user = group+0xe000;
    static constexpr uint32_t ring = 0x08010000, result = Arena::resultVA;
    static constexpr uint32_t shader = Arena::shaderVA;
    static constexpr uint64_t expected = 0x4b37305543534631ULL;
    unsigned groupOff = 0, ringOff = 0, resultOff = 0, shaderOff = 0;
    // One 64-bit store per two BGRA8 pixels. Each row has an 8-byte
    // guard on either side. Keep the old marker and sync on their own line.
#if defined(ROTHKO_LAB_GPU_TILE)
    static constexpr unsigned scale = 2;
#else
    static constexpr unsigned scale = 1;
#endif
#if defined(ROTHKO_LAB_GPU_OVER)
    static constexpr unsigned width = OverTile::width;
#else
    static constexpr unsigned width = 16*scale;
#endif
    static constexpr unsigned height = 12*scale, pairs = width/2;
    // The wide profile places uniforms past the submitted commands in
    // the existing read-only, non-executable 64 KiB ring mapping.
    static constexpr unsigned uniformBase = scale == 2 ? 0x4000 : 0x200;
    static constexpr unsigned uniformVA = scale == 2 ? ring : shader;
    static constexpr unsigned redStep = 0x100000 / scale;
    static constexpr unsigned stride = width*4+16, image = 0x208;
    static constexpr unsigned basicBytes = 168;
#if defined(ROTHKO_LAB_GPU_PAIR)
#if !defined(ROTHKO_LAB_GPU_AIR)
#error "The paired queue probe requires the fixed AIR tile"
#endif
    // Append the second stream after the live fence. Keep it in
    // a fresh 256-byte window (a G925 precaution, not a G720 ABI claim).
    static constexpr unsigned tileStart = 256;
#else
    static constexpr unsigned tileStart = 0;
#endif
    static constexpr uint64_t firstExpected = 0x4b37305543534630ULL;
#if defined(ROTHKO_LAB_GPU_AIR)
    static constexpr unsigned imageBytes = basicBytes + 7*8;
#if defined(ROTHKO_LAB_GPU_OVER)
    static constexpr unsigned programBytes = 896, dispatchHeight = OverTile::height;
    static_assert(width == OverTile::width && height == dispatchHeight*2);
#if !defined(ROTHKO_LAB_GPU_SURFACE)
    OverTile layers{};
#endif
#else
    static constexpr unsigned dispatchHeight = height;
#if defined(ROTHKO_LAB_GPU_BLEND)
    static constexpr unsigned programBytes = 512;
#else
    static constexpr unsigned programBytes = 384;
#endif
#endif
    static_assert(scale == 2 && result == 0x08020000 && image == 0x208 &&
                  height == 24 && sizeof(airTile) == programBytes,
                  "fixed AIR binding");
#if defined(ROTHKO_LAB_GPU_BAND)
    static_assert(stride == 4896 && pairs == 610 && shader == 0x0803d000);
#else
    static_assert(stride == 144,
                  "fixed AIR store bounds and geometry");
#endif
#else
    static constexpr unsigned imageBytes = basicBytes+8+height*pairs*24;
#endif
    static constexpr uint64_t guard = 0x5a96c33c6996a55aULL;
    static constexpr unsigned offset(unsigned y, unsigned pair) {
        return image + y*stride + pair*8;
    }
    static constexpr uint32_t background(unsigned x, unsigned y) {
        return ((x/4 ^ y/4) & 1) ? 0xffd9411fu : 0xff189aceu;
    }
    static constexpr uint32_t pixel(unsigned x, unsigned y) {
        const uint32_t src = 0xff000000u | (x*redStep) | (y*(20/scale) << 8) | (240-y*(16/scale));
#if defined(ROTHKO_LAB_GPU_BLEND)
        const uint32_t dst = background(x,y);
        return (src & dst) + (((src ^ dst) & 0xfefefefeu) >> 1);
#else
        return src;
#endif
    }
#if !defined(ROTHKO_LAB_GPU_AIR)
    static_assert(uniformBase+height*pairs*32 <= (scale == 2 ? 65536 : 4096));
#endif
    static_assert(image-8+height*stride <= Arena::resultBytes && height < 32 &&
                  tileStart+imageBytes < (scale == 2 ? uniformBase : 65536) &&
                  (!tileStart || (basicBytes <= tileStart && !(tileStart % 256))),
                  "fixed gradient fits the existing mappings");
#if defined(ROTHKO_LAB_GPU_SURFACE)
    static_assert(width == RothkoTile::SurfaceTile::w && dispatchHeight == RothkoTile::SurfaceTile::h);
    RothkoTile::SurfaceTile surface{};
#if defined(ROTHKO_LAB_GPU_STREAM)
#if defined(ROTHKO_LAB_GPU_RECYCLE)
#if !defined(ROTHKO_LAB_GPU_BAND)
#error "Recycling requires the two-plane band"
#endif
    static constexpr unsigned frames = 24;
#else
    static constexpr unsigned frames = 3;
#endif
    // Retain the admission snapshot, then alternate the other two slots.
    // The previous source remains available while staging its successor.
    static constexpr unsigned slots = 3;
    static constexpr unsigned slot(unsigned i) { return i ? 1+(i-1)%2 : 0; }
    RothkoTile::SurfaceTile more[slots-1]{};
    const RothkoTile::SurfaceTile &source(unsigned i) const { return i ? more[slot(i)-1] : surface; }
    static_assert(tileStart * frames + imageBytes < uniformBase && imageBytes < tileStart);
#endif
    bool bindSurface(uint8_t *cpu, unsigned size) const {
        if (!surface.published() || !cpu || (uintptr_t(cpu) & 7) || !paired() ||
            (resultOff & 4095) || !resultOff || resultOff > size || size-resultOff < Arena::resultBytes) return false;
        auto *out = reinterpret_cast<uint64_t *>(cpu + resultOff);
        for (unsigned y=0; y<height; ++y) {
            if (out[(offset(y,0)-8)/8] != guard || out[offset(y,pairs)/8] != guard) return false;
            for (unsigned p=0; p<pairs; ++p)
                if (out[offset(y,p)/8]) return false;
        }
        for (unsigned y=0; y<height; ++y)
            __builtin_memcpy(cpu + resultOff + offset(y,0), surface.input() + y*width, width*4);
        return true;
    }
#endif
    uint32_t expectedPixel(unsigned x, unsigned y) const {
#if defined(ROTHKO_LAB_GPU_SURFACE)
        return surface.expected(x,y);
#elif defined(ROTHKO_LAB_GPU_OVER)
        return layers.expected(x,y);
#else
        return pixel(x,y);
#endif
    }
    bool offscreen = false;
    unsigned insert = 0;
    bool paired() const { return tileStart && offscreen; }
    unsigned end() const { return offscreen ? tileStart+imageBytes : basicBytes; }
#if defined(ROTHKO_LAB_GPU_PAIR)
    // Hold the second stream outside the GPU mapping until the first sync.
    uint64_t tail[imageBytes/8]{};
    bool publish(uint8_t *cpu, unsigned size, unsigned slot = 0) const {
#if defined(ROTHKO_LAB_GPU_STREAM)
        if (slot >= frames) return false;
#else
        if (slot) return false;
#endif
        if (!paired() || !cpu || (uintptr_t(cpu) & 7) || (ringOff & 4095) ||
            ringOff > size || size-ringOff < 65536 || insert != end() ||
            !tail[0] || tail[imageBytes/8-1] != 0x2500000200000000ULL) return false;
        auto *dst = reinterpret_cast<volatile uint64_t *>(cpu + ringOff + tileStart*(slot+1));
        // Padding between INSERTs must be zero (CS NOPs).
        if (slot) {
            const auto *pad = dst - (tileStart-imageBytes)/8;
            for (unsigned i = 0; i < (tileStart-imageBytes)/8; ++i)
                if (pad[i]) return false;
        }
        for (unsigned i = 0; i < imageBytes/8; ++i)
            if (dst[i]) return false;
        for (unsigned i = 0; i < imageBytes/8; ++i) dst[i] = tail[i];
        return true;
    }
#endif
#if defined(ROTHKO_LAB_GPU_AIR)
    // Shared with the host NativeMaliMetal adapter. The compiled tile owns
    // a fixed buffer and local shape. Never emit a partial dispatch.
    template<class Emit>
    static bool emitAir(Emit &emit, unsigned gx, unsigned gy, unsigned gz,
                        unsigned lx, unsigned ly, unsigned lz) {
        if (gx != (pairs+7)/8 || gy != dispatchHeight/4 || gz != 1 || lx != 8 || ly != 4 || lz != 1)
            return false;
        emit(1, 16, shader + 0x120);
        emit(1, 8, 0); // no FAU constants
        emit(2, 33, ((ly-1) << 10) | (lx-1));
        emit(2, 37, gx);
        emit(2, 38, gy);
        emit(4, 0, (4 << 16) | 1);
        emit(3, 0, 8 << 16);
        return true;
    }
#endif
    bool prepare(const Arena &a, uint8_t *cpu, bool gradient = false) {
        insert = 0;
        offscreen = gradient;
#if defined(ROTHKO_LAB_GPU_OVER) && !defined(ROTHKO_LAB_GPU_SURFACE)
        if (!gradient || !layers.ready) return false;
#endif
        if (!cpu || (uintptr_t(cpu) & 7) || !a.resolve(group, 65536, groupOff) ||
            !a.resolve(ring, 65536, ringOff) || !a.resolve(result, Arena::resultBytes, resultOff) ||
            !a.resolve(shader, 4096, shaderOff)) return false;
        auto *code = reinterpret_cast<uint64_t *>(cpu + shaderOff);
        // MOV.i32 r0..3, u0..3. STORE.i64 [r0:r1], r2:r3. Wait, end.
        for (unsigned r = 0; r < 4; ++r)
            code[r] = 0x0091c00000000080ULL | (uint64_t(r) << 40) | r;
        code[4] = 0x0061420428000000ULL;
        code[5] = 0x0800c00000000000ULL;
        code[6] = 0x7800c00000000000ULL;
        code[0x100/8] = (1ULL << 48) | 0x80000018u;
        code[0x108/8] = shader;
        code[0x140/8] = 31ULL << 32;
        code[0x180/8] = result + 0x100;
        code[0x188/8] = expected;
        auto *out = reinterpret_cast<uint64_t *>(cpu + resultOff);
        if (out[0x100/8] || out[0x108/8]) return false;
        auto *q = reinterpret_cast<uint64_t *>(cpu + ringOff);
        unsigned n = 0;
        auto emit = [&](unsigned op, unsigned reg, uint64_t value) {
            const uint64_t word = (uint64_t(op) << 56) | (uint64_t(reg) << 48) | value;
#if defined(ROTHKO_LAB_GPU_PAIR)
            if (paired() && n >= tileStart/8) {
                if (n < (tileStart+imageBytes)/8) tail[n-tileStart/8] = word;
                ++n;
                return;
            }
#endif
            q[n++] = word;
        };
        auto marker = [&](unsigned uniforms) {
            emit(34, 0, 1); // request compute
            emit(28, 0, 3); // endpoint scoreboard
            emit(1, 0, 0);
            emit(2, 8, shader + uniforms);
            emit(2, 9, 2 << 24);
            emit(1, 16, shader + 0x100);
            emit(1, 24, shader + 0x140);
            for (unsigned r = 32; r < 40; ++r) emit(2, r, r >= 37 ? 1 : 0);
            emit(4, 0, (4 << 16) | 1);
            emit(3, 0, 8 << 16); // wait for endpoint
        };
        auto finish = [&](unsigned sync) {
            emit(28, 0, (2ULL << 32) | 3);
            emit(1, 0, result + sync);
            emit(1, 2, 1);
            emit(37, 0, 2ULL << 32); // independent completion counter
        };
        if (paired()) {
            if (out[0x140/8] || out[0x148/8]) return false;
            code[0x1a0/8] = result + 0x140;
            code[0x1a8/8] = firstExpected;
            marker(0x1a0);
            finish(0x148);
            if (n*8 != basicBytes) return false;
            while (n < tileStart/8) q[n++] = 0; // CS NOP
            for (unsigned i = tileStart/8; i < end()/8; ++i)
                if (q[i]) return false;
        }
        marker(0x180);
        if (offscreen) {
            for (unsigned y = 0; y < height; ++y) {
                out[(offset(y,0)-8)/8] = guard;
                out[offset(y,pairs)/8] = guard;
                for (unsigned p = 0; p < pairs; ++p) {
                    if (out[offset(y,p)/8]) return false;
#if defined(ROTHKO_LAB_GPU_OVER) && !defined(ROTHKO_LAB_GPU_SURFACE)
                    __builtin_memcpy(&out[offset(y,p)/8],layers.pixels+y*width+2*p,8);
#elif defined(ROTHKO_LAB_GPU_BLEND) && !defined(ROTHKO_LAB_GPU_SURFACE)
                    out[offset(y,p)/8] = background(2*p,y) | (uint64_t(background(2*p+1,y)) << 32);
#endif
                }
            }
#if defined(ROTHKO_LAB_GPU_AIR)
            // v12 Shader Program, 32 registers, preload r55/r57/r58.
            // Keep the marker program, descriptors and local storage intact.
            constexpr unsigned binary = 0x200;
            static_assert(binary + sizeof(airTile) <= 4096);
            for (unsigned i = 0; i < sizeof(airTile)/8; ++i)
                code[binary/8+i] = airTile[i];
            code[0x120/8] = code[0x100/8] | (0x680ULL << 32);
            code[0x128/8] = shader + binary;
            if (!emitAir(emit,(pairs+7)/8,dispatchHeight/4,1,8,4,1)) return false;
#else
            // Second program, same register footprint. Mesa Valhall encoding:
            // combine column and row uniforms, advance red for pixel 2.
            for (unsigned r = 0; r < 4; ++r) code[8+r] = code[r];
            code[12] = 0x00a0c20000000302ULL; // IADD.u32 r2, r2, r3
            code[13] = 0x0110c30000000002ULL | (uint64_t(redStep) << 8); // IADD_IMM.i32
            for (unsigned r = 0; r < 3; ++r) code[14+r] = code[4+r];
            code[0x120/8] = code[0x100/8];
            code[0x128/8] = shader + 64;
            emit(1, 16, shader + 0x120);
            auto *uniforms = scale == 2 ? q : code;
            for (unsigned y = 0; y < height; ++y) {
                for (unsigned p = 0; p < pairs; ++p) {
                    unsigned dst = offset(y,p);
                    unsigned u = uniformBase + (y*pairs+p)*32;
                    uniforms[u/8] = result + dst;
                    uniforms[u/8+1] = (uint64_t(pixel(0,y)) << 32) | (2*p*redStep);
                    emit(2, 8, uniformVA + u);
                    emit(4, 0, (4 << 16) | 1);
                    emit(3, 0, 8 << 16);
                }
            }
#endif
        }
        finish(0x108);
        insert = n*8;
        return insert == end();
    }
};
} // namespace RothkoCsf

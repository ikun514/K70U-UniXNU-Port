// SPDX-License-Identifier: BSD-2-Clause-Patent
// Compile with the staged runtime headers. No device, driver or Mesa link needed.
#include "RothkoRghaSurface.hpp"
#include <cassert>
#ifdef NDEBUG
#error Surface checks require assertions
#endif

namespace {
struct Texture {
    uint64_t off = 4096, bytes = off + 9792 * 2712;
    unsigned bpr = 9792, w = 1220, rotation_ = 0;
    bool complete = true, surface = true, view = false, swizzle = false;
    bool is_complete() const { return complete; }
    bool is_iosurface() const { return surface; }
    unsigned iosurface_id() const { return 2; }
    uint64_t host_alias_va() const { return 0x1234000; }
    bool is_memoryless() const { return false; }
    bool is_buffer_alias() const { return false; }
    bool is_ycbcr_shadow() const { return false; }
    bool parent_texture() const { return view; }
    bool is_aliasable() const { return false; }
    bool has_swizzle() const { return swizzle; }
    unsigned format() const { return NM_MALI_CSF_FMT_RGBA16_FLOAT; }
    unsigned base_format() const { return format(); }
    unsigned tiling() const { return NM_MALI_CSF_TILING_LINEAR; }
    unsigned rotation() const { return rotation_; }
    unsigned width() const { return w; }
    unsigned height() const { return 2712; }
    unsigned depth() const { return 1; }
    unsigned array_length() const { return 1; }
    unsigned mipmap_level_count() const { return 1; }
    unsigned sample_count() const { return 1; }
    uint64_t gpu_va() const { return 0x300000000ULL; }
    uint64_t allocated_bytes() const { return bytes; }
    uint64_t primary_byte_offset() const { return off; }
    uint64_t primary_gpu_va() const { return gpu_va() + off; }
    unsigned row_stride_bytes() const { return bpr; }
    uint64_t bo_handle() const { return 45; }
};
}

int main()
{
    using namespace RothkoRgha;
    Texture src;
    NmGpuAllocation dst{46, 0x310000000ULL, nullptr, 4992 * height};
    NmGpuAllocation params{47, 0x320000000ULL, nullptr, entries * 4 + sizeof(Pitches)};
    SurfaceBindings out{};
    auto check = [&](bool ok) {
        assert(bindSurface(src, dst, params, 4992, out) == ok);
        if (!ok) {
            for (auto r : out.ranges) assert(!r.address && !r.bytes);
            assert(!out.pitches.destPixels && !out.pitches.sourcePixels);
        }
    };
    check(true);
    assert(out.ranges[0].address == src.gpu_va() + 4096 &&
           out.ranges[0].bytes == 9792 * height && out.pitches.sourcePixels == 1224 &&
           out.ranges[1].address == dst.gpu_va && out.pitches.destPixels == 1248 &&
           out.ranges[3].address == params.gpu_va + 262144);
    src.complete = false; check(false); src.complete = true;
    src.surface = false; check(false); src.surface = true;
    src.view = true; check(false); src.view = false;
    src.swizzle = true; check(false); src.swizzle = false;
    src.rotation_ = 1; check(false); src.rotation_ = 0;
    --src.w; check(false); ++src.w;
    --src.bytes; check(false); ++src.bytes;
    src.bpr -= 1; check(false); src.bpr += 1;
    src.off = UINT64_MAX; check(false); src.off = 4096;
    --params.size_bytes; check(false); ++params.size_bytes;
    --dst.size_bytes; check(false); ++dst.size_bytes;
    const auto good = dst;
    dst.handle = src.bo_handle(); check(false); dst = good;
    dst.handle = params.handle; check(false); dst = good;
    dst.gpu_va = src.gpu_va(); check(false); dst = good;
    dst.gpu_va = params.gpu_va; check(false); dst = good;
    dst.gpu_va = UINT64_MAX - 7; check(false); dst = good;
    dst.host_imported = true; check(false); dst = good;
    dst.external = true; check(false); dst = good;
    dst.executable = true; check(false); dst = good;
    src.bpr = 9984;
    src.bytes = src.off + src.bpr * height;
    dst.size_bytes = width * 4 * height;
    check(false);
    assert(bindSurface(src, dst, params, 4880, out));
    assert(out.pitches.sourcePixels == 1248 && out.pitches.destPixels == width);
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
// A live linear IOSurface texture and two private BOs from the same backend.
// Call after the producer fence. Retain all three objects through completion.
#pragma once
#include "nm_mali_runtime.hpp"
#include "RothkoRghaDispatch.hpp"

namespace RothkoRgha {
using nm::mali::rt::NmGpuAllocation;
using nm::mali::rt::NmMaliTexture;

struct SurfaceBindings {
    Range ranges[4];
    Pitches pitches;
};

// Keep the live surface read-only. There is no packed VA from the probe in
// this path. Validate the entire allocation before narrowing to a plane.
namespace detail {
template<class Texture>
inline bool bindFencedSurface(const Texture &src, const NmGpuAllocation &dst,
                        const NmGpuAllocation &constants, uint64_t dstPitch, SurfaceBindings &out)
{
    out = {};
    if (!src.is_iosurface() || !src.iosurface_id() || !src.host_alias_va() ||
        src.is_memoryless() || src.is_buffer_alias() || src.is_ycbcr_shadow() ||
        src.parent_texture() || src.is_aliasable() || src.has_swizzle() ||
        src.format() != NM_MALI_CSF_FMT_RGBA16_FLOAT || src.base_format() != src.format() ||
        src.tiling() != NM_MALI_CSF_TILING_LINEAR || src.rotation() ||
        src.width() != width || src.height() != height || src.depth() != 1 ||
        src.array_length() != 1 || src.mipmap_level_count() != 1 || src.sample_count() != 1)
        return false;
    const uint64_t base = src.gpu_va(), bytes = src.allocated_bytes(), off = src.primary_byte_offset();
    const uint64_t sourceHandle = src.bo_handle();
    if (!sourceHandle || !base || bytes > UINT64_MAX - base || off >= bytes ||
        src.primary_gpu_va() != base + off || dst.handle == constants.handle) return false;
    auto owned = [&](const NmGpuAllocation &bo) {
        return bo.handle && bo.handle != sourceHandle && !bo.executable && !bo.external && !bo.host_imported &&
               bo.gpu_va && bo.size_bytes && bo.size_bytes <= UINT64_MAX - bo.gpu_va &&
               (bo.gpu_va + bo.size_bytes <= base || base + bytes <= bo.gpu_va);
    };
    constexpr uint64_t tableBytes = entries * sizeof(uint32_t);
    if (!owned(dst) || !owned(constants) || constants.size_bytes < tableBytes + sizeof(Pitches))
        return false;
    SurfaceBindings binding{{{base + off, bytes - off}, {dst.gpu_va, dst.size_bytes},
                             {constants.gpu_va, tableBytes},
                             {constants.gpu_va + tableBytes, constants.size_bytes - tableBytes}}, {}};
    if (!prepare(binding.ranges, src.row_stride_bytes(), dstPitch, binding.pitches)) return false;
    out = binding;
    return true;
}

} // namespace detail

template<class Texture>
inline bool bindSurface(const Texture &src, const NmGpuAllocation &dst,
                        const NmGpuAllocation &constants, uint64_t dstPitch, SurfaceBindings &out)
{
    out = {};
    return src.is_complete() && detail::bindFencedSurface(src, dst, constants, dstPitch, out);
}

// The caller owns the executable, command arena, LUT and checked pitch upload.
// No scheduled callbacks or physical scanout state change during encoding.
inline bool emitSurface(NmMaliGpuArena &arena, const NmMaliCsfHwProps &hw,
                        const NmMaliCsfShaderDesc &shader, const NmMaliTexture &src,
                        const NmGpuAllocation &dst, const NmGpuAllocation &constants,
                        uint64_t dstPitch, Pitches &upload, NmMaliCsfStreamOut &stream)
{
    stream = {};
    SurfaceBindings binding{};
    if (!bindSurface(src, dst, constants, dstPitch, binding)) return false;
    return emit(arena, hw, shader, binding.ranges, src.row_stride_bytes(), dstPitch, upload, stream);
}
}

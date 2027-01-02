// SPDX-License-Identifier: BSD-2-Clause-Patent
// NativeMaliMetal G720 compute dispatch for the fixed N12 conversion shader.
#pragma once
#include "RothkoRgha.hpp"
#include "nm_mali_csf_bridge.hpp"

namespace RothkoRgha {
// The caller uploads both the immutable table and the checked pixel pitches,
// retains every allocation and waits for the compute fence before consuming BGRA.
inline bool emit(NmMaliGpuArena &arena, const NmMaliCsfHwProps &hw,
                 const NmMaliCsfShaderDesc &shader, const Range (&planes)[4],
                 uint64_t srcPitch, uint64_t dstPitch, Pitches &pitches, NmMaliCsfStreamOut &out)
{
    out = {};
    Pitches checked{};
    if (hw.gpu_id != NM_MALI_CSF_GPU_ID_ROTHKO_G720 ||
        hw.gpu_variant != NM_MALI_CSF_VARIANT_ROTHKO_G720 ||
        hw.core_count != 12 || hw.core_id_range != 23 ||
        shader.stage != NM_MALI_CSF_STAGE_COMPUTE ||
        shader.local_size[0] != 8 || shader.local_size[1] != 4 || shader.local_size[2] != 1 ||
        shader.tls_size_bytes || shader.wls_size_bytes || !shader.code_bytes || !shader.code_gpu_va ||
        !arena.cpu_base || !arena.gpu_va_base || arena.used > arena.capacity ||
        !prepare(planes, srcPitch, dstPitch, checked)) return false;

    const auto separate = [](Range a, Range b) {
        return a.bytes <= UINT64_MAX - a.address && b.bytes <= UINT64_MAX - b.address &&
               (a.address + a.bytes <= b.address || b.address + b.bytes <= a.address);
    };
    const Range code{shader.code_gpu_va, shader.code_bytes};
    const Range commands{arena.gpu_va_base, arena.capacity};
    if (!separate(code, commands)) return false;
    NmMaliCsfBufferBinding bindings[4]{};
    const uint64_t lengths[] = {srcPitch * height, dstPitch * height, entries * 4, sizeof(Pitches)};
    for (unsigned i = 0; i < 4; ++i) {
        if (!separate(planes[i], code) || !separate(planes[i], commands)) return false;
        bindings[i] = {i, planes[i].address, lengths[i]};
    }
    NmMaliCsfComputeDispatch dispatch{};
    dispatch.shader = &shader;
    dispatch.bindings.buffers = bindings;
    dispatch.bindings.buffer_count = 4;
    dispatch.grid_x = groupsX;
    dispatch.grid_y = groupsY;
    dispatch.grid_z = dispatch.repeat_count = 1;
    dispatch.emit_scoreboard_init = true;
    NmMaliCsfStreamOut stream{};
    if (nm_mali_csf_emit_compute_cs(&arena, &hw, &dispatch, &stream) != NM_MALI_CSF_OK ||
        !stream.cs_bytes || stream.cs_bytes > 65536 || ((stream.cs_gpu_va | stream.cs_bytes) & 7) ||
        stream.cs_gpu_va < arena.gpu_va_base || arena.used > arena.capacity ||
        stream.cs_bytes > arena.used ||
        stream.cs_gpu_va - arena.gpu_va_base > arena.used - stream.cs_bytes) return false;
    pitches = checked;
    out = stream;
    return true;
}
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
// Host-only adapter for the reviewed AIR blend. This emits the seven-word
// dispatch body inside an existing v12 marker/wait envelope. It cannot
// submit commands or map memory.
#include "nm_mali_csf.h"
#include "../CsfCompute.h"
#include <string.h>

namespace RothkoCsf {
struct BlendDispatch {
    static constexpr uint64_t preload = (1ULL<<55) | (1ULL<<57) | (1ULL<<58);
    enum class Error { ok, device, program, resources, geometry };
    uint64_t words[7]{};

    Error lower(const NmMaliCsfHwProps &hw, const NmMaliCsfComputeDispatch &d,
                const void *binary, size_t length) {
        using C = Compute;
        static_assert((C::programBytes == 512 || C::programBytes == 896) && C::imageBytes == 224);
        memset(words,0,sizeof(words));
        if (hw.gpu_id != 0xc8700008 || hw.gpu_variant != 4) return Error::device;
        const auto *s = d.shader;
        if (!s || s->stage != NM_MALI_CSF_STAGE_COMPUTE ||
            s->code_gpu_va != C::shader+0x200 || s->code_bytes != sizeof(airTile) ||
            !binary || length != sizeof(airTile) || memcmp(binary,airTile,length) ||
            s->work_reg_count != 32 || s->preload_mask != preload || !s->writes_global ||
            s->contains_barrier || s->cs_allow_merging_workgroups ||
            s->local_size[0]!=8 || s->local_size[1]!=4 || s->local_size[2]!=1)
            return Error::program;

        const auto &b = d.bindings;
        if (s->tls_size_bytes || s->wls_size_bytes || s->fau_word_count || s->driver_fau_words ||
            s->fau_imm_count || s->inline_sampler_count || s->uses_dummy_sampler ||
            s->srt_max_slot0 || s->srt_max_slot1 || d.wls_gpu_va || d.wls_size_bytes ||
            d.dynamic_wls_bytes || d.tls_gpu_va || b.texture_count || b.sampler_count ||
            b.bindless_tex_table_gpu_va || b.bindless_tex_table_size_bytes ||
            b.bindless_sampler_table_gpu_va || b.bindless_sampler_table_size_bytes ||
            b.buffer_count != 1 || !b.buffers || b.buffers[0].slot ||
            b.buffers[0].gpu_va != C::result+C::image-8 ||
            b.buffers[0].size_bytes != C::stride*C::height)
            return Error::resources;
        constexpr unsigned groups = (C::pairs+7)/8;
        if (d.base_wg_x || d.base_wg_y || d.base_wg_z || d.base_global_x || d.base_global_y ||
            d.base_global_z || d.repeat_count>1 || d.barrier_between_repeats || d.emit_scoreboard_init ||
            (d.total_grid_x && d.total_grid_x!=groups) || (d.total_grid_y && d.total_grid_y!=C::dispatchHeight/4) ||
            (d.total_grid_z && d.total_grid_z!=1) ||
            (d.threads_per_grid_x && d.threads_per_grid_x!=groups*8) ||
            (d.threads_per_grid_y && d.threads_per_grid_y!=C::dispatchHeight) ||
            (d.threads_per_grid_z && d.threads_per_grid_z!=1))
            return Error::geometry;
        unsigned n = 0;
        auto emit = [&](unsigned op,unsigned reg,uint64_t value) {
            words[n++] = (uint64_t(op)<<56) | (uint64_t(reg)<<48) | value;
        };
        if (!C::emitAir(emit,d.grid_x,d.grid_y,d.grid_z,
                        d.local_size_x ? d.local_size_x : s->local_size[0],
                        d.local_size_y ? d.local_size_y : s->local_size[1],
                        d.local_size_z ? d.local_size_z : s->local_size[2]))
            return Error::geometry;
        return Error::ok;
    }
};
} // namespace RothkoCsf

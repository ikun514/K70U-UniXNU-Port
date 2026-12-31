// SPDX-License-Identifier: BSD-2-Clause-Patent
#define ROTHKO_LAB_GPU_TILE 1
#define ROTHKO_LAB_GPU_AIR 1
#define ROTHKO_LAB_GPU_PAIR 1
#define ROTHKO_LAB_GPU_BLEND 1
#include "BlendDispatch.h"
#include <cassert>
#include <cstdio>
using namespace RothkoCsf;

int main() {
    using E = BlendDispatch::Error;
    NmMaliCsfHwProps hw{};
    hw.gpu_id = 0xc8700008;
    hw.gpu_variant = 4;
    NmMaliCsfShaderDesc s{};
    s.stage = NM_MALI_CSF_STAGE_COMPUTE;
    s.code_gpu_va = 0x08021200;
    s.code_bytes = 512;
    s.work_reg_count = 32;
    s.preload_mask = 0x0680000000000000ULL;
    s.local_size[0]=8; s.local_size[1]=4; s.local_size[2]=1;
    s.writes_global = true;
    NmMaliCsfBufferBinding buffer{};
    buffer.gpu_va = 0x08020200;
    buffer.size_bytes = 3456;
    NmMaliCsfComputeDispatch d{};
    d.shader=&s;
    d.bindings.buffers=&buffer;
    d.bindings.buffer_count=1;
    d.grid_x=2; d.grid_y=6; d.grid_z=1;

    const uint64_t reference[] = {
        0x0110000008021120, 0x0108000000000000, 0x0221000000000c07,
        0x0225000000000002, 0x0226000000000006, 0x0400000000040001,
        0x0300000000080000
    };
    BlendDispatch out{};
    auto check = [&](E expected) {
        assert(out.lower(hw,d,airTile,sizeof(airTile))==expected);
        if (expected == E::ok) assert(!memcmp(out.words,reference,sizeof(reference)));
        else for (auto w: out.words) assert(!w);
    };
    check(E::ok);
    d.local_size_x=8; d.local_size_y=4; d.local_size_z=1;
    d.total_grid_x=2; d.threads_per_grid_y=24;
    check(E::ok);
    hw.gpu_id=NM_MALI_CSF_GPU_ID_VIOLIN_G925; check(E::device); hw.gpu_id=0xc8700008;
    d.base_global_x=1; check(E::geometry); d.base_global_x=0;
    d.local_size_z=2; check(E::geometry); d.local_size_z=1;
    d.grid_x=3; check(E::geometry); d.grid_x=2;
    d.threads_per_grid_y=23; check(E::geometry); d.threads_per_grid_y=24;
    d.repeat_count=2; check(E::geometry); d.repeat_count=1;
    s.preload_mask^=1; check(E::program); s.preload_mask^=1;
    s.code_gpu_va+=8; check(E::program); s.code_gpu_va-=8;
    s.tls_size_bytes=1; check(E::resources); s.tls_size_bytes=0;
    d.bindings.texture_count=1; check(E::resources); d.bindings.texture_count=0;
    --buffer.size_bytes; check(E::resources); ++buffer.size_bytes;
    ++buffer.gpu_va; check(E::resources); --buffer.gpu_va;
    check(E::ok);
    // A minimal synthetic layout exercises the same allocation and command
    // builder used on the phone, without firmware or any hardware access.
    const uint32_t header[] = {
        0xc3f13a6e, 3, 0, 0, 92,
        24 << 8, 5, 0x800000, 0x820000, 92, 96,
        24 << 8, 3 | sharedFlag, 0x4000000, 0x400c000, 0, 0,
        24 << 8, 3 | protectedFlag, 0x5000000, 0x5001000, 0, 0, 0xaabbccdd
    };
    alignas(4096) static uint8_t cpu[512*1024];
    Arena arena{};
    assert(arena.plan(reinterpret_cast<const uint8_t *>(header),sizeof(header),true));
    assert(arena.bytes() <= sizeof(cpu));
    Compute job{};
    assert(job.prepare(arena,cpu,true) && job.insert == 480);
    assert(!memcmp(job.tail+17,out.words,sizeof(out.words)));
    assert(!memcmp(cpu+job.shaderOff+0x200,airTile,sizeof(airTile)));
    uint64_t altered[64];
    memcpy(altered,airTile,sizeof(altered));
    altered[63]^=1;
    assert(out.lower(hw,d,altered,sizeof(altered))==E::program);
    for (auto w: out.words) assert(!w);
    puts("NativeMaliMetal grid and binding match all seven reviewed G720 CS words");
}

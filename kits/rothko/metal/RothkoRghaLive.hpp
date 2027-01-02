// SPDX-License-Identifier: BSD-2-Clause-Patent
// Opt-in backboardd pilot for a real N12 IOSurface. This translation unit
// participates only in the synchronous v12 command-buffer retirement path.
#pragma once
#include "RothkoRghaSurface.hpp"
#include "air_to_nir/bitcode_reader.hpp"
#include <atomic>
#include <cstring>

namespace RothkoRgha {
using nm::mali::rt::INmMaliBackend;

// The compiler, template and AIR are identical to test_rgha_csf. Only BO
// addresses and the actual source row stride are selected at retirement.
inline const nm::mali::NmMaliCompileResult *liveShader()
{
    static const auto kernel = [] {
        using namespace nm::mali;
        using namespace nm::air;
        static constexpr uint8_t air[] = {
#include "RothkoRghaAir.inc"
        };
        AirModule module;
        std::string error;
        if (!parse_air_bitcode(air, sizeof(air), module, error) || !parse_air_metadata(module, error) ||
            module.entries.size() != 1 || module.entries[0].func_name != "rothko_rgha" ||
            module.entries[0].stage != AirStage::Compute) return NmMaliCompileResult{};
        NmMaliCompileOptions opts{};
        opts.capture_disasm = opts.capture_stats = false;
        return nm_mali_compile_air_module(module, module.entries[0], opts);
    }();
    const auto &r = kernel.reflection;
    return kernel.status == nm::mali::NM_MALI_OK && r.arch == 12 &&
           r.gpu_id == NM_MALI_CSF_GPU_ID_ROTHKO_G720 && r.binary_bytes == 384 &&
           r.binary_bytes == kernel.valhall_bytes.size() && r.srt_max_slot[0] == 4 &&
           (r.readonly_buf_mask & 15u) == 13u ? &kernel : nullptr;
}

struct LiveFrame {
    INmMaliBackend &be;
    NmGpuAllocation code{}, arena{}, dst{}, constants{};
    ~LiveFrame() {
        for (const auto *bo : {&constants, &dst, &arena, &code}) if (bo->handle) be.free_bo(*bo);
    }
    unsigned run(const NmMaliTexture &src) {
        constexpr uint32_t packed = width * 4;
        constexpr uint32_t lut = entries * 4;
        const auto *shader = liveShader();
        if (!shader) return 2;
        if (!be.alloc_bo(65536, 4096, true, code) || !be.alloc_bo(65536, 4096, false, arena) ||
            !be.alloc_bo(packed * height, 4096, false, dst) ||
            !be.alloc_bo(lut + sizeof(Pitches), 4096, false, constants) ||
            !code.cpu_ptr || !arena.cpu_ptr || !constants.cpu_ptr || !dst.cpu_ptr) return 3;

        SurfaceBindings binding{};
        if (!detail::bindFencedSurface(src, dst, constants, packed, binding)) return 4;
        NmMaliGpuArena program{}, commands{};
        nm::mali::UploadedShader compiled;
        if (nm_mali_arena_init(&program, code.cpu_ptr, code.gpu_va, code.size_bytes) ||
            nm_mali_arena_init(&commands, arena.cpu_ptr, arena.gpu_va, arena.size_bytes) ||
            nm::mali::upload_compiled_shader(&program, *shader, compiled)) return 5;
        NmMaliCsfStreamOut cs{};
        Pitches p{};
        if (!emit(commands, be.hw_props(), compiled.desc, binding.ranges,
                  src.row_stride_bytes(), packed, p, cs) ||
            commands.used != 920 || cs.cs_bytes != 176 || cs.cs_gpu_va != arena.gpu_va) return 6;
        for (unsigned i = 0; i < 4; ++i) {
            uint64_t record[2];
            std::memcpy(record, arena.cpu_ptr + 640 + 32*i, sizeof(record));
            const uint64_t sizes[] = {uint64_t(src.row_stride_bytes()) * height,
                                      packed * height, lut, sizeof(Pitches)};
            if (record[0] != ((sizes[i] << 32) | 0x19) ||
                record[1] != binding.ranges[i].address) return 7;
        }
        makeTable(*reinterpret_cast<uint32_t (*)[entries]>(constants.cpu_ptr));
        std::memcpy(constants.cpu_ptr + lut, &p, sizeof(p));
        if (!be.sync_cpu_to_gpu(code, 0, program.used) ||
            !be.sync_cpu_to_gpu(arena, 0, commands.used) ||
            !be.sync_cpu_to_gpu(constants, 0, lut + sizeof(p))) return 8;
        std::string error;
        if (!be.submit_compute(commands, cs, error)) return 9;
        if (!be.sync_gpu_to_cpu(dst, 0, packed * height)) return 10;
        return 1;
    }
};

// The caller has retired this command's own synchronous submissions. Other
// in-flight references are checked separately, before this callback.
inline void offerFenced(INmMaliBackend &be, const NmMaliTexture &src, bool isolated)
{
    static std::atomic<unsigned> attempts{0};
    if (attempts.load(std::memory_order_relaxed) >= 8 ||
        attempts.fetch_add(1, std::memory_order_relaxed) >= 8) return;
    LiveFrame frame{be};
    const unsigned stage = isolated ? frame.run(src) : 11;
    be.rothko_offer(stage == 1 ? frame.dst.handle : 0, stage, src.row_stride_bytes());
}
}

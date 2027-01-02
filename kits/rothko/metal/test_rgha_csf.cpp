// SPDX-License-Identifier: BSD-2-Clause-Patent
// Compile the fixed AIR input with NativeMaliMetal and check real CSF emission.
#include "RothkoRghaDispatch.hpp"
#include "air_to_nir/bitcode_reader.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include "RothkoRghaLayout.hpp"
#ifdef NDEBUG
#error Host checks are required before exporting a device stream
#endif
#include <fstream>
#include <iterator>
#include <vector>

using namespace nm::mali;
using namespace nm::air;
using namespace RothkoRgha;
using namespace RothkoRgha::probe;

static void sparse(FILE *out, const char *name, const NmMaliGpuArena &a)
{
    assert(a.used && a.used <= a.capacity && !(a.used & 7));
    std::fprintf(out, "constexpr Word %s[] = {\n", name);
    for (uint64_t i = 0; i < a.used; i += 8) {
        uint64_t value;
        std::memcpy(&value, a.cpu_base + i, sizeof(value));
        if (value) std::fprintf(out, "{%u, 0x%016llxULL},\n", unsigned(i), (unsigned long long)value);
    }
    std::fprintf(out, "};\n");
}

int main(int argc, char **argv)
{
    static_assert(NM_MALI_TARGET_ARCH == 12 && NM_MALI_TARGET_CORES == 12);
    if (argc != 2 && argc != 3) return 64;
    std::ifstream input(argv[1], std::ios::binary);
    std::vector<uint8_t> bytes(std::istreambuf_iterator<char>(input), {});
    AirModule module;
    std::string error;
    if (!input || !parse_air_bitcode(bytes.data(), bytes.size(), module, error) ||
        !parse_air_metadata(module, error)) {
        std::fprintf(stderr, "AIR parse failed %s\n", error.c_str());
        return 1;
    }
    assert(module.entries.size() == 1 && module.target_triple == "air64-apple-ios27.2.0");
    const auto &ep = module.entries.front();
    assert(ep.func_name == "rothko_rgha" && ep.stage == AirStage::Compute);
    assert(ep.inputs.size() == 5 && ep.outputs.empty());
    for (unsigned i = 0; i < 4; ++i) {
        const auto &a = ep.inputs[i];
        const unsigned size = i == 0 || i == 3 ? 8 : 4;
        assert(a.kind == AirArgKind::Buffer && a.arg_index == i && a.has_location_index &&
               a.location_index == i && a.address_space == 1 && a.access == (i == 1 ? 2u : 1u) &&
               a.type_size == size && a.type_align == size);
    }
    assert(ep.inputs[4].kind == AirArgKind::ThreadPosInGrid && ep.inputs[4].type_name == "uint2");
    NmMaliCompileOptions opts{};
    opts.capture_disasm = opts.capture_stats = false;
    auto result = nm_mali_compile_air_module(module, ep, opts);
    if (result.status != NM_MALI_OK) {
        std::fprintf(stderr, "G720 compile failed %s\n", result.error_detail.c_str());
        return 2;
    }
    auto &r = result.reflection;
    std::printf("arch=%u code=%u registers=%u tls=%u wls=%u slots=%u readonly=%llx grid=%ux%u\n",
                r.arch, r.binary_bytes, r.work_reg_count, r.tls_size_bytes, r.wls_size_bytes,
                r.srt_max_slot[0], (unsigned long long)r.readonly_buf_mask, groupsX, groupsY);
    std::fflush(stdout);
    assert(r.arch == 12 && r.gpu_id == NM_MALI_CSF_GPU_ID_ROTHKO_G720 &&
           r.binary_bytes && r.binary_bytes == result.valhall_bytes.size() && r.work_reg_count &&
           r.srt_max_slot[0] == 4 && (r.readonly_buf_mask & 15u) == 13u);
    const NmMaliCsfHwProps hw{NM_MALI_CSF_GPU_ID_ROTHKO_G720, NM_MALI_CSF_VARIANT_ROTHKO_G720,
                             12, 1024, 2048, 16, 8, 2097152, 128, 4, 23};
    std::vector<uint8_t> program(codeBytes), stream(arenaBytes);
    NmMaliGpuArena code{}, arena{};
    assert(!nm_mali_arena_init(&code, program.data(), codeVA, program.size()));
    UploadedShader uploaded;
    assert(!upload_compiled_shader(&code, result, uploaded));
    for (auto step : {0u, 2u, 1u}) {
        assert(!nm_mali_arena_init(&arena, stream.data(), dataVA, stream.size()));
        const uint64_t src = step == 0 ? 9760 : step == 1 ? srcPitch : 9984;
        const uint64_t dst = step == 1 ? dstPitch : 4880;
        Range planes[] = {{dataVA + srcOffset, src * height}, {dataVA + dstOffset, dst * height},
                          {dataVA + tableOffset, 4 * entries}, {dataVA + pitchesOffset, sizeof(Pitches)}};
        for (const auto &p : planes)
            assert(p.address >= dataVA + arenaBytes && p.address < dataVA + dataBytes &&
                   p.bytes <= dataVA + dataBytes - p.address);
        Pitches checked{};
        NmMaliCsfStreamOut out{};
        auto attempt = [&] { return emit(arena, hw, uploaded.desc, planes, src, dst, checked, out); };
        assert(attempt() && checked.sourcePixels == src / 8 && checked.destPixels == dst / 4);
        assert(out.srt_tagged_gpu_va && out.spd_gpu_va && out.cs_bytes && code.used >= r.binary_bytes);
        std::printf("N12 input=%u output=%u cs=%u arena=%llu\n", unsigned(src), unsigned(dst),
                    out.cs_bytes, (unsigned long long)arena.used);
        // Check the actual packed v12 SRT, including the four lengths.
        // Pin this layout to the emitted shader; reject stale or moved roots.
        assert(arena.used == 920 && out.cs_gpu_va == dataVA && out.cs_bytes == 176);
        for (unsigned i = 0; i < 4; ++i) {
            uint64_t descriptor[2];
            std::memcpy(descriptor, stream.data() + 640 + 32*i, sizeof(descriptor));
            assert(descriptor[0] == (planes[i].bytes << 32 | 0x19) &&
                   descriptor[1] == planes[i].address);
        }
        const auto cs = out;
        const auto used = arena.used;
        planes[1].address = code.gpu_va_base;
        assert(!attempt() && !out.cs_bytes && arena.used == used);
        planes[1].address = arena.gpu_va_base;
        assert(!attempt() && !out.cs_bytes && arena.used == used);
        planes[1].address = dataVA + dstOffset;
        --planes[2].bytes;
        assert(!attempt() && !out.cs_bytes && arena.used == used);
        if (step == 1 && argc == 3) {
            FILE *file = std::fopen(argv[2], "wx");
            if (!file) return 3;
            sparse(file, "program", code);
            sparse(file, "descriptors", arena);
            std::fprintf(file, "constexpr unsigned csOffset = %u, csBytes = %u, used = %u;\n",
                         unsigned(cs.cs_gpu_va - dataVA), cs.cs_bytes, unsigned(used));
            const int failed = std::ferror(file);
            if (std::fclose(file) || failed) return 4;
        }
    }
}

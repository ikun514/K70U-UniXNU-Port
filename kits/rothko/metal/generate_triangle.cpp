// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host program, linked to the patched v12 NativeMaliMetal compiler and CSF emitter.
// Keep generated shader code, descriptors and CS roots out of the source tree.
#include "nm_mali_csf_bridge.hpp"
#include "nm_mali_test_shaders.hpp"
#include "RothkoMaliCsfABI.h"
#include <cstdio>
#include <cstring>
#include <vector>
using namespace nm::mali;
using namespace nm::mali::test_shaders;

static void sparse(FILE *out, const char *name, const NmMaliGpuArena &a) {
    std::fprintf(out, "constexpr Word %s[] = {\n", name);
    for (uint64_t i = 0; i < a.used; i += 8) {
        uint64_t word;
        std::memcpy(&word, a.cpu_base + i, 8);
        if (word) std::fprintf(out, "{%u, 0x%016llxULL},\n", unsigned(i), (unsigned long long)word);
    }
    std::fprintf(out, "};\n");
}

int main(int argc, char **argv) {
    if (argc != 2) return 64;
    std::vector<uint8_t> text(65536), data(4 << 20);
    NmMaliGpuArena code{}, arena{};
    // First client. Reserve the same command ring as RothkoComputeBackend.
    if (nm_mali_arena_init(&code, text.data(), 0x100000000ULL, text.size()) ||
        nm_mali_arena_init(&arena, data.data(), 0x200000000ULL + ROTHKO_MALI_DEFAULT_RING, data.size())) return 1;
    auto v = build_vs_color_triangle();
    auto f = build_fs_color_passthrough();
    NmMaliCompileOptions opts{};
    opts.capture_disasm = opts.capture_stats = false;
    auto vs = nm_mali_compile_air_module(v.mod, v.ep, opts);
    auto fs = nm_mali_compile_air_module(f.mod, f.ep, opts);
    UploadedShader vertex, fragment;
    if (vs.status != NM_MALI_OK || fs.status != NM_MALI_OK ||
        upload_compiled_shader(&code, vs, vertex) || upload_compiled_shader(&code, fs, fragment)) return 2;

    const float positions[][4] = {{-.75f,-.75f,0,1},{.75f,-.75f,0,1},{0,.75f,0,1}};
    const float colors[][4] = {{1,0,0,1},{0,1,0,1},{0,0,1,1}};
    uint64_t pos, col, target;
    void *p, *c, *rt;
    if (nm_mali_arena_alloc(&arena, 64, 64, &p, &pos) ||
        nm_mali_arena_alloc(&arena, 64, 64, &c, &col) ||
        nm_mali_arena_alloc(&arena, 128 * 128 * 4, 4096, &rt, &target)) return 3;
    std::memcpy(p, positions, sizeof(positions));
    std::memcpy(c, colors, sizeof(colors));
    NmMaliCsfHwProps hw{NM_MALI_CSF_GPU_ID_ROTHKO_G720, NM_MALI_CSF_VARIANT_ROTHKO_G720,
                        12, 1024, 2048, 16, 8, 2097152, 128, 4, 23};
    NmMaliCsfBufferBinding vb[] = {{0, pos, 64}, {1, col, 64}};
    NmMaliCsfRenderPass pass{};
    pass.vs = &vertex.desc;
    pass.fs = &fragment.desc;
    pass.vs_bindings.buffers = vb;
    pass.vs_bindings.buffer_count = 2;
    pass.tiler_heap_ctx_gpu_va = ROTHKO_MALI_KERN_TILER_VA_BASE;
    pass.first_heap_chunk_gpu_va = pass.tiler_heap_ctx_gpu_va + 65536;
    pass.tiler_chunk_size = hw.tiler_chunk_size;
    pass.color_gpu_va = target;
    pass.width = pass.height = 128;
    pass.color_row_stride_bytes = 512;
    pass.color_format = NM_MALI_CSF_FMT_BGRA8_UNORM;
    pass.clear_color_enable = true;
    pass.clear_rgba[3] = 1;
    pass.primitive = NM_MALI_CSF_PRIM_TRIANGLES;
    pass.vertex_count = 3;
    pass.instance_count = pass.draw_repeat_count = 1;
    pass.emit_scoreboard_init = pass.flip_viewport_y = true;
    NmMaliCsfRenderPassOut r{};
    int rc = nm_mali_csf_emit_render_pass_cs(&arena, &hw, &pass, &r);
    std::fprintf(stderr, "v12 draw rc=%d VS=%u FS=%u VT=%u FRAG=%u draws=%u arena=%llu\n",
                 rc, vs.reflection.binary_bytes, fs.reflection.binary_bytes, r.vt_cs_bytes,
                 r.frag_cs_bytes, r.emitted_draw_count, (unsigned long long)arena.used);
    if (rc || r.emitted_draw_count != 1 || !r.vt_cs_bytes || !r.frag_cs_bytes ||
        r.vt_cs_bytes + r.frag_cs_bytes > 4096 || !r.tiler_ctx_gpu_va || !r.fbd_tagged_gpu_va ||
        r.hsr_prepass_active || r.rt_count != 1 || !code.used) return 4;
    FILE *out = std::fopen(argv[1], "wx");
    if (!out) return 5;
    auto field = [&](const char *key, uint64_t n) {
        std::fprintf(out, "constexpr uint64_t %s = 0x%llxULL;\n", key, (unsigned long long)n);
    };
    field("codeVA", code.gpu_va_base);
    field("dataVA", arena.gpu_va_base);
    field("heapVA", pass.tiler_heap_ctx_gpu_va);
    field("chunkVA", pass.first_heap_chunk_gpu_va);
    field("chunkBytes", pass.tiler_chunk_size);
    field("codeSize", code.capacity);
    field("dataSize", arena.capacity);
    field("targetOffset", target - arena.gpu_va_base);
    field("vtVA", r.vt_cs_gpu_va);
    field("vtBytes", r.vt_cs_bytes);
    field("fragVA", r.frag_cs_gpu_va);
    field("fragBytes", r.frag_cs_bytes);
    field("tilerVA", r.tiler_ctx_gpu_va);
    field("fbdVA", r.fbd_tagged_gpu_va);
    sparse(out, "program", code);
    sparse(out, "descriptors", arena);
    return std::fclose(out) ? 6 : 0;
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "compiler/nir/nir.h"
#include "compiler/nir/nir_builder.h"
#include "panfrost/compiler/pan_compiler.h"
#include "panfrost/model/pan_model.h"
#include "util/ralloc.h"
#include <stdio.h>
#include <stdint.h>

#define G720_ID 0xc8700008u

static nir_def *blend_pixel_pair(nir_builder *b, nir_def *bg, nir_def *fg) {
    nir_def *alpha = nir_ushr_imm(b, fg, 24);
    nir_def *inv = nir_isub(b, nir_imm_int(b, 255), alpha);
    nir_def *mask = nir_imm_int(b, 0x00ff00ffu);
    nir_def *br = nir_iand(b, bg, mask);
    nir_def *ga = nir_iand(b, nir_ushr_imm(b, bg, 8), mask);
    nir_def *p0 = nir_imul(b, br, inv);
    nir_def *p1 = nir_imul(b, ga, inv);
    nir_def *half = nir_imm_int(b, 0x00800080u);
    nir_def *t0 = nir_iadd(b, p0, half);
    nir_def *t1 = nir_iadd(b, p1, half);
    nir_def *u0 = nir_iand(b, nir_ushr_imm(b, t0, 8), mask);
    nir_def *u1 = nir_iand(b, nir_ushr_imm(b, t1, 8), mask);
    nir_def *v0 = nir_iadd(b, t0, u0);
    nir_def *v1 = nir_iadd(b, t1, u1);
    nir_def *out0 = nir_iand(b, nir_ushr_imm(b, v0, 8), mask);
    nir_def *out1 = nir_iand(b, v1, nir_imm_int(b, 0xff00ff00u));
    nir_def *scaled = nir_ior(b, out0, out1);
    return nir_iadd(b, fg, scaled);
}

int main(int argc, char **argv) {
    const char *out_path = argc > 1 ? argv[1] : "over_linear.bin";
    const struct pan_model *model = pan_get_model(G720_ID, 4, 12, 0);
    if (!model) { fprintf(stderr, "pan_get_model failed\n"); return 1; }
    const nir_shader_compiler_options *opts =
        pan_get_nir_shader_compiler_options(12, MESA_SHADER_COMPUTE, false);
    nir_builder b = nir_builder_init_simple_shader(
        MESA_SHADER_COMPUTE, opts, "rothko_over_linear");
    b.shader->info.workgroup_size[0] = 8;
    b.shader->info.workgroup_size[1] = 4;
    b.shader->info.workgroup_size[2] = 1;
    b.shader->info.num_ubos = 0;

    /* FAU layout (32 bytes = 4 quadwords):
     *   u0:u1  (bytes  0..7)  = dst_va (BGRA8 IOSurface / linear buffer)
     *   u2:u3  (bytes  8..15) = fg_va  (premultiplied BGRA8 source plane)
     *   u4     (bytes 16..19) = width_pairs (pixel_width / 2, 8-byte aligned rows)
     *   u5     (bytes 20..23) = height
     *   u6     (bytes 24..27) = dst_stride_bytes
     *   u7     (bytes 28..31) = fg_stride_bytes */
    nir_def *dst_base = nir_load_push_constant(&b, 1, 64, nir_imm_int(&b, 0), .range = 0);
    nir_def *fg_base  = nir_load_push_constant(&b, 1, 64, nir_imm_int(&b, 8), .range = 0);
    nir_def *dims     = nir_load_push_constant(&b, 4, 32, nir_imm_int(&b, 16), .range = 0);
    nir_def *w_pairs  = nir_channel(&b, dims, 0);
    nir_def *height   = nir_channel(&b, dims, 1);
    nir_def *dst_bpr  = nir_channel(&b, dims, 2);
    nir_def *fg_bpr   = nir_channel(&b, dims, 3);

    nir_def *gid = nir_load_global_invocation_id(&b, 32);
    nir_def *x = nir_channel(&b, gid, 0);
    nir_def *y = nir_channel(&b, gid, 1);
    nir_def *inbounds = nir_iand(&b, nir_ult(&b, x, w_pairs), nir_ult(&b, y, height));

    nir_push_if(&b, inbounds);
    {
        nir_def *x_bytes = nir_ishl_imm(&b, x, 3);
        nir_def *dst_off = nir_u2u64(&b, nir_iadd(&b, nir_imul(&b, y, dst_bpr), x_bytes));
        nir_def *fg_off  = nir_u2u64(&b, nir_iadd(&b, nir_imul(&b, y, fg_bpr), x_bytes));
        nir_def *dst_addr = nir_iadd(&b, dst_base, dst_off);
        nir_def *fg_addr  = nir_iadd(&b, fg_base, fg_off);
        nir_def *bg = nir_load_global(&b, 2, 32, dst_addr, .align_mul = 8);
        nir_def *fg = nir_load_global(&b, 2, 32, fg_addr, .align_mul = 8);
        nir_def *res = blend_pixel_pair(&b, bg, fg);
        nir_store_global(&b, res, dst_addr, .write_mask = 0x3, .align_mul = 8);
    }
    nir_pop_if(&b, NULL);

    struct pan_compile_inputs inputs = {
        .arch = 12,
        .model = model,
        .fau = { .reserved = 32 },
    };
    struct pan_shader_info info = { 0 };
    struct util_dynarray bin = { 0 };
    nir_shader_gather_info(b.shader, nir_shader_get_entrypoint(b.shader));
    nir_lower_compute_system_values(b.shader, NULL);
    nir_validate_shader(b.shader, "initial");
    pan_preprocess_nir(b.shader, 12);
    pan_postprocess_nir(b.shader, &inputs, &info);
    nir_validate_shader(b.shader, "postprocess");
    pan_shader_compile(b.shader, &inputs, &bin, &info);
    if (!bin.size || (bin.size & 7) || info.tls_size || info.wls_size) {
        fprintf(stderr, "BAD compile size=%u tls=%u wls=%u\n",
                bin.size, info.tls_size, info.wls_size);
        return 2;
    }
    printf("OVER_LINEAR bytes=%u regs=%u preload=0x%llx\n",
           bin.size, info.work_reg_count, (unsigned long long)info.preload);
    FILE *fp = fopen(out_path, "wb");
    if (!fp) return 3;
    int ok = fwrite(bin.data, bin.size, 1, fp) == 1;
    util_dynarray_fini(&bin);
    ralloc_free(b.shader);
    return fclose(fp) == 0 && ok ? 0 : 4;
}

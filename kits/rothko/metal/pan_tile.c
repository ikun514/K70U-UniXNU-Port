// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-only fixed tile compiler. No automatic loading of generated binaries.
#include "compiler/nir/nir.h"
#include "compiler/nir/nir_builder.h"
#include "panfrost/compiler/pan_compiler.h"
#include "panfrost/model/pan_model.h"
#include <stdio.h>

#define G720_ID 0xc8700008u
#define TILE_BASE 0x08020200u
#define TILE_BYTES 3456u
#define BAND_BYTES 117504u

const nir_shader_compiler_options *rothko_options(void);
int rothko_compile(nir_shader *s, const char *output, unsigned bytes);

const nir_shader_compiler_options *rothko_options(void)
{
   return pan_get_nir_shader_compiler_options(pan_arch(G720_ID), false);
}

struct bindings {
   unsigned addr, size, bytes;
   bool invalid;
};

static bool bind_tile(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   struct bindings *bindings = data;
   nir_def *value;
   if (intr->intrinsic != nir_intrinsic_load_ssbo_address &&
       intr->intrinsic != nir_intrinsic_get_ssbo_size)
      return false;
   if (!nir_src_is_const(intr->src[0]) || nir_src_as_uint(intr->src[0]) != 0) {
      bindings->invalid = true;
      return false;
   }
   b->cursor = nir_before_instr(&intr->instr);
   if (intr->intrinsic == nir_intrinsic_load_ssbo_address) {
      if (!nir_src_is_const(intr->src[1]) || nir_src_as_uint(intr->src[1]) != 0) {
         bindings->invalid = true;
         return false;
      }
      value = nir_imm_int64(b, TILE_BASE);
      bindings->addr++;
   } else {
      value = nir_imm_int(b, bindings->bytes);
      bindings->size++;
   }
   nir_def_rewrite_uses(&intr->def, value);
   nir_instr_remove(&intr->instr);
   return true;
}

int rothko_compile(nir_shader *s, const char *output, unsigned bytes)
{
   if (bytes != TILE_BYTES && bytes != BAND_BYTES) return 12;
   struct pan_compile_inputs inputs = {.gpu_id = G720_ID, .gpu_variant = 4};
   struct pan_shader_info info = {0};
   struct bindings bindings = {.bytes = bytes};
   struct util_dynarray bin = {0};
   if (s->info.stage != MESA_SHADER_COMPUTE || s->info.workgroup_size[0] != 8 ||
       s->info.workgroup_size[1] != 4 || s->info.workgroup_size[2] != 1 ||
       !pan_get_model(inputs.gpu_id, inputs.gpu_variant)) return 6;
   nir_shader_gather_info(s, nir_shader_get_entrypoint(s));
   nir_validate_shader(s, "after AIR");
   nir_print_shader(s, stdout);
   nir_lower_compute_system_values(s, NULL);
   pan_preprocess_nir(s, inputs.gpu_id);
   const nir_lower_ssbo_options opts = {.bounds_check = true};
   if (!nir_lower_ssbo(s, &opts)) return 7;
   /* Bounds-checked loads introduce branches and a merge phi. Refresh
    * dominance after nir_lower_ssbo adds those blocks in the pinned Mesa. */
   nir_metadata_invalidate(s);
   nir_shader_intrinsics_pass(s, bind_tile, nir_metadata_control_flow, &bindings);
   if (bindings.invalid || !bindings.addr || !bindings.size) return 8;
   nir_validate_shader(s, "after tile binding");
   pan_postprocess_nir(s, &inputs, &info);
   nir_validate_shader(s, "after Panfrost");
   nir_print_shader(s, stdout);
   pan_shader_compile(s, &inputs, &bin, &info);
   if (!bin.size || (bin.size & 7) || info.tls_size || info.wls_size) return 9;
   printf("G720 bytes=%u regs=%u preload=%llx constants=%u\n",
          (unsigned)bin.size, info.work_reg_count, (unsigned long long)info.preload,
          info.fau_consts_count);
   pan_disassemble(stdout, bin.data, bin.size, inputs.gpu_id, true);
   FILE *fp = fopen(output, "wbx");
   if (!fp) return 10;
   int ok = fwrite(bin.data, bin.size, 1, fp) == 1;
   util_dynarray_fini(&bin);
   return fclose(fp) == 0 && ok ? 0 : 11;
}

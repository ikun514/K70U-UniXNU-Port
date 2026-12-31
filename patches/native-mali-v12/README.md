# NativeMaliMetal `PAN_ARCH=12` (MT6989 Immortalis-G720 / iOS 27.2.1 `24B156`) Patch

Reproducible minimal delta against:
- Upstream `NativeMaliMetal` (`https://github.com/liang1228/NativeMaliMetal`) commit `7445c697949f8f70f412f2cf872188f00cb7413c`
- Host Mesa `main` (`27.0.0-devel`) commit `44945d7` (built statically with `-Dgallium-drivers=panfrost -Dvulkan-drivers= -Dpanfrost-rust=false -Dgallium-rusticl=false -Dllvm=enabled -Dshared-llvm=enabled -Dmesa-clc=enabled -Dspirv-tools=enabled -Db_ndebug=false`, plus target `libpanfrost_valhall_disasm.a`; no LLVM/Vulkan linked into runtime/test binaries).

## Summary (`14` files, `+140 / -23`)
1. Target switch (`PAN_ARCH == 12`): `GPU_ID = 0xC8700008` (Immortalis-G720 MC12, `arch = 12`, `core_count = 12`, `4 KiB` host WC pages).
2. Mesa `27.0.0-devel` compatibility: removed deleted `nir_split_var_copies` calls (superseded by `nir_lower_var_copies`).
3. Valhall `v12` CSF/DCD differences:
   - `csf_v13_fb_load.c`: disable `v13`-only `hsr_active` prepass on `v12`, use `MALI_PRE_POST_FRAME_SHADER_MODE_EARLY_ZS_ALWAYS`.
   - `csf_v13_submit.c`: guard `v13` HSR fields in `DCD_FLAGS_2`, handle `LINE_WIDTH` vs `PRIMITIVE_SIZE`, and emit `point_size_array_format` on `PAN_ARCH < 13`.
4. `24B156` safety: disable the 3 blind hardcoded `24A446` `writeTaskMem()` calls and `patchFramebufferBranch24A446` under `NM_TARGET_IOS_24B156`; set `1220x2712` scanout constants and bounded `backboardd` pool caps.
5. Cache & device metadata: use `NM_MALI_TARGET_ARCH` / `NM_MALI_TARGET_CORES` / `NM_MALI_CSF_TARGET_ARCH` instead of hardcoded `13` / missing struct fields.
6. Test suites: match `G720 / arch=12` and `hsr=0` expectations under `PAN_ARCH=12`.

## Verified Results (Host x86_64, `-DPAN_ARCH=12 -DNM_TARGET_IOS_24B156`, `NDEBUG` disabled)
- All `30/30` translation units compile cleanly (`g++ -std=c++17` / `gcc -std=gnu11`).
- `ldd` reports zero Vulkan / PanVK / `metal2vulkan` / `libLLVM` dynamic dependencies on all test binaries.
- Test suites: `test_mali_air_to_valhall`, `test_nm_valhall_cache`, `test_csf_mali_v13` (39/39 via `libpandecode-arch-v12.a`), `test_nm_mali_runtime` (10/10 via `libpandecode-arch-v12.a`).
- Incremental patch `0002-rothko-v12-gpu-fences.patch` (`+` on top of `0001`): implements GPU-side `MTLFence` (`updateFence` / `waitForFence`) across compute, render, and blit encoders via persistent 64-byte-isolated 4 KiB sync slabs, dedicated `r80..r83` scratch registers, cache flush, and CSF `SYNC_SET64` + `SYNC_WAIT64(GREATER, target - 1)`. Verified `test_csf_mali_v13` `39/39` and `test_nm_mali_runtime` `37/37` (including `6b/10 m4_gpu_fences_v12` decoded clean with `libpandecode-arch-v12.a`, zero LLVM/Vulkan dynamic dependencies).
## M4b `arm64e-apple-ios27.2` Cross-Compile Audit (clang 24 + `zig` Darwin libc/libc++ headers)
Note: `/opt/unixnu-linux` provides XNU kernel headers and `MacOSX.sdk` stubs only (no `iPhoneOS.sdk`), so userspace headers (`any-macos-any` + `libcxx/include`) were staged from `ziglang/lib` to audit Darwin `arm64e` compilation against `~/mesa-61a4146/build-v12`:
- **22/31** TUs passed zero-edit with `--target=arm64e-apple-ios27.2 -nostdlibinc -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_NONE -D_LIBCPP_PSTL_CPU_BACKEND_SERIAL=1 -DHAVE_TIMESPEC_GET=1` (`air-to-nir` 11/11, `runtime` 6/6 including M4 GPU fences, `compiler/*.c` 3/3, `cache` 1/1, `nm_mali_stitch_spec.cpp` 1/1).
- **+4/31 = 26/31** passed after moving Mesa's `pan_compiler.h`, `pan_model.h`, and `u_dynarray.h` out of `extern "C" { ... }` in `compiler/src/mali_valhall_pipeline_internal.h` (fixes `util/bitscan.h:428` C++ template linkage error) and adding `compiler/nir/nir_builder.h` (`va_mlp_isa.cpp`, `va_mmul_helpers.cpp`, `va_mmul_opt.cpp`, `va_nir_fau_scratch.cpp`).
- **Remaining 5/31 exact blockers** (plus final linking against a real `iPhoneOS27.2.sdk` for `libc++`/`IOKit`/`IOSurface`):
  1. `csf_v13_{fb_load,formats_desc,submit}.c` (3 TUs): `pan_desc.h` pulls `mesa/src/panfrost/lib/kmod/pan_kmod.h:25` (`#include <xf86drm.h>`) via quoted include. The entire `csf-mali/src` directory makes zero DRM/`xf86drm` calls and uses only `struct pan_kmod_dev_props` (3 fields) at `csf_v13_formats_desc.c:1537` — decouple `pan_kmod.h` behind a non-DRM Darwin/IOKit shim.
  2. `va_nir_passes.cpp`, `va_pipeline.cpp` (2 TUs): `mesa/src/panfrost/compiler/pan_compiler.h:295` enables `PRAGMA_DIAGNOSTIC_ERROR(-Wpadded)` on `struct pan_varying_layout`, where `enum pan_varying_knowledge known` inserts 3 bytes of padding after `uint8_t count` under C++ `arm64e-apple-ios27.2`. Verify/align C and C++ enum width explicitly before shipping.

- Not yet completed: linking `NativeMaliMetalV2.bundle` against `iPhoneOS27.2.sdk` and `MTLEvent` GPU-side lowering.

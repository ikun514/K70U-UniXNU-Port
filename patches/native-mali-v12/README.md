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
- Not yet completed: `arm64e-apple-ios27.2` cross-build of `NativeMaliMetalV2.bundle` and `MTLEvent` GPU-side lowering.

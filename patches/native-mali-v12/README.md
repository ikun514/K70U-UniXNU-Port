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
## M4b/M4c `arm64e-apple-ios27.2` Cross-Compile Audit (clang 24 + `zig` Darwin libc/libc++ headers)
Note: `/opt/unixnu-linux` provides XNU kernel headers and `MacOSX.sdk` stubs only (no `iPhoneOS.sdk`), so userspace headers (`any-macos-any` + `libcxx/include`) were staged from `ziglang/lib` to audit Darwin `arm64e` compilation against `~/mesa-61a4146/build-v12`:
- **M4b**: 22/31 zero-edit → 26/31 after moving `pan_compiler.h`/`pan_model.h`/`u_dynarray.h` out of `extern "C"` and adding `nir_builder.h` in `compiler/src/mali_valhall_pipeline_internal.h`.
- **M4c (`30/30` Mali TUs PASS, `1/31` Adreno-only)**:
  - Added `-DHAVE_FUNC_ATTRIBUTE_PACKED=1` (prevents Mesa `src/util/macros.h:228` from silently clearing `ENUM_PACKED`/`PACKED`, verified via `LAYOUT_ASSERT_OK` C and C++ `_Static_assert` on `offsetof(struct pan_varying_layout, known) == 1` and `generic_size_B == 2`).
  - Added `-DHAVE_STRUCT_TIMESPEC=1 -DHAVE_PTHREAD=1 -I$MESA_BUILD/src/compiler -I$MESA_ROOT/src/panfrost -I$MESA_ROOT/src/panfrost/model -I$MESA_ROOT/src/panfrost/compiler/bifrost/valhall -I$MESA_BUILD/src/panfrost/compiler/bifrost/valhall`.
  - Added non-DRM Darwin header shim (`xf86drm.h`, `drm-uapi/drm.h`) and non-Freedreno `ir3_compiler` shim (`freedreno/ir3/ir3_compiler.h`); compiled with `-DNM_AIR_HAS_MESA=1`.
  - Result: **`30/30` Mali translation units PASS**; `llvm-nm -u` on `csf-mali/src/*.o` confirms **`ZERO_DRM_SYMBOLS`**. The single excluded file (`air-to-nir/src/air_to_nir_cabi.cpp`) is Adreno 740/750-only (`fd_dev_info_raw` + `ir3_compiler_create`).
- **Additional `v12` fix (`0003-rothko-v12-core-range.patch`)**: `csf-mali/src/csf_v13_formats_desc.c:36,1556,1572` initialized and fell back to `core_range = 27` (G925 `0x5770677`) instead of G720's `util_last_bit64(0x7700bb) = 23` for WLS and TLS sizing. `0003` guards all three sites to `23` under `PAN_ARCH == 12` (`patch -p1 --dry-run` verified clean on `~/nmm-v12`).
- **Transport adapter**: `drivers/RothkoMaliCsf/RothkoMaliCsfTransport.hpp` bridges the `NativeMaliMetal` transport contract (`open_service`, `make_hw_props` with `core_id_range = 23`, `alloc_bo`, chunked `alloc_bo_gpu_only`, `import_bo`, mandatory `bo_cpu_sync`, `create_group`, `submit`, `wait`) to `RothkoMaliCsfABI.h` v1 (`test_transport_loopback.cpp` verified under `-Wall -Wextra -Werror`).

- The later F46eo build used iPhoneOS 27.2 framework headers and 24B156 import stubs. See docs/rothko-lab.md for the linked bundle, remaining scanout work and device evidence.

## IOSurface cache errors

Apply 0001 through 0004 in numeric order against 7445c697. Use LF patch
input with Git. Patch 0004 handles the return values from sync_dirty_aliases
and sync_written_aliases. On the 24B156 v12 target a failed sync before
submission aborts the affected batch. A failed readback after the fence
reports an error through the command buffer, including asynchronous
retirement. Other targets keep their existing handling of false returns.
This covers the alias callbacks only. Direct BO calls and display ownership
still need separate checks.

The runtime test injects each failure on a non-scanout texture pair and
checks status and submission counts. The four patches applied in a temporary
Git index. The affected runtime objects compiled for x86_64 Linux and arm64
iOS with Zig 0.14.1 and Darwin headers. Isolated callback branches passed
success and failure replay under v12 and v13. The full Mesa simulator test,
arm64e bundle link and device execution of this patch remain unverified.

### Command arena and scoped buffer synchronization

Apply 0005 after 0004. NativeMaliMetal enables scoped import synchronization
by default. Eligible compute batches can set bit 10 even when the import
list is empty. Rothko accepts that flag alongside the GPU-private hint and
rejects chain continuation. No additional KMD flags or selectors are needed.

For the v12 24B156 build, stop before submitting a command arena whose
dirty range failed to flush. A scoped import upload failure also stops
submission. A failed scoped readback marks the command buffer in error
on synchronous completion or asynchronous retirement. This patch covers
the arena and the scoped buffer list. Staged, indirect and shadow resource
paths still need separate checks.

All five patches applied in order to 7445c697. The two affected C++20
runtime objects compiled with Zig 0.14.1 for aarch64-ios and x86_64-linux-gnu.
The backend loopback separately checks both flag combinations, rejection
of unknown flags and chains, and failure in each sync direction. It cannot
establish execution of the patched command buffer on the phone.

### CPU reads of indirect arguments

Apply 0006 after 0005 to NativeMaliMetal 7445c697. The v12 24B156 runtime
now rejects a failed GPU-to-CPU transfer before it decodes an indirect
command range (8 bytes), dispatch dimensions (12), or draw arguments
(16 or 20). The CPU-visible span must contain the complete argument block.
Other targets keep their best-effort sync contract. The GPU-only indirect
dispatch path still uses the GPU address without reading it on the CPU.

With NM pointing to that patched tree, run the mock against the same helper
used by the command buffer.

~~~sh
zig c++ -std=c++20 -Wall -Wextra -Werror -UNDEBUG -fsanitize=undefined \
  -fno-sanitize-recover=undefined -I"$NM/runtime/src" \
  kits/rothko/metal/test_compute_indirect.cpp -o test-indirect
./test-indirect
~~~

All four sizes passed, including a failed required sync with an unchanged
output, a successful sync publishing new data, an unmapped buffer, and
partial or invalid ranges. Zig 0.14.1 compiled the patched command buffer
as C++20 with PAN_ARCH=12 and NM_TARGET_IOS_24B156 for aarch64-ios and
x86_64-linux-gnu. These were object builds. Device linking, actual indirect
commands and the separate staged and shadow paths remain unverified.

## 0007 • Metal device on the Rothko accelerator

Apply 0001 through 0007 in order at the pinned upstream revision. Compile the
Objective-C++ target with PAN_ARCH=12, NM_TARGET_IOS_24B156=1 and include
directories kits/rothko/metal and drivers/RothkoMaliCsf from this device tree.
The borrowed accelerator port is checked with IOObjectConformsTo before opening
type 0x4147. Both the hardware bridge and the foreground privilege check are
shared with the CSF service. No Xring diagnostic connection is made on this path.

ROTHKO_LAB_MALI_LIVE builds expose the typed client. Keep ROTHKO_LAB_MALI_METAL
undefined until a signed /System/Library/Extensions/NativeMaliMetalV2.bundle
with principal class NativeMaliMetalV2Device is installed in the guest. That
second define publishes both discovery keys before registerService. A missing
render endpoint fails initialization. CPU scanout remains the display path.
Patch replay and the C++ transport tests do not establish that the Objective-C++
bundle links, loads or renders in backboardd.

## 0008 • IOSurface access and presentation failures

The 24B156 v12 linear import path now rejects failed read locks and unlocks.
It checks the fallback plane offset before forming a pointer and verifies that
the stride and dimensions fit the 32-bit planar API. The runtime still checks
the complete span and format. This change does not cover the separate YCbCr
conversion callbacks.

The runtime calls completion handlers for error states as well. Only a
completed command buffer may present its queued drawables on this target.
Application completion handlers still receive errors. The runtime retains
its surface-use cleanup on both outcomes.

Run `python3 -B kits/rothko/metal/test_surface_failures.py "$NM" clang++`
from the device repository. The test extracts the two patched branches,
substitutes a counter for the Objective-C loop and runs mocked surface
calls. It also runs two controls without the target flag combination.
The controls model isolated branches, not supported plugin builds.
This test cannot measure framework behavior, ownership of real surfaces
or CoreAnimation presentation.

## 0009 and 0010 • IOSurface shadows and partial replacement

The v12 24B156 build propagates shadow synchronization failures to the
command buffer and checks CPU and GPU spans before publishing a seed.
A partial replace_region_ex still writes the whole shadow back. Patch 0010
refreshes the remaining pixels from the host before that writeback, even
when a different writer left the seed unchanged. The full-level fast path
and GPU rotation path are unchanged.

## 0011 • Unaligned Metal buffer views

The buffer texture fallback reads backing_buf_ using its byte offset and
row stride. On v12 24B156, refresh the shadow before both a partial
replacement and a CPU getBytes read. Otherwise, CPU edits after view
creation can be lost when unrelated pixels are written back.

The host test also covers 58 and 60 pixel square buffer views, a three-byte
offset, 232, 240 and 256 byte row strides, caller and GPU padding and failed
refreshes. This tests actual runtime methods with a mock backend. The v4
device bundle ends at 0010 and remains pinned separately.

Run the host regression after staging the full patch series.

~~~sh
python3 -B kits/rothko/metal/test_shadow_sync.py "$NM" clang++
~~~

It extracts the actual runtime methods. A simulated producer updates a
56 by 56 IOSurface with a 224-byte pitch after the first 256-byte-pitch
shadow upload. A 5 by 3 rectangle then changes at (7, 11) with a 32-byte
source pitch. Check every host byte, GPU row padding and failed refresh
with and without changes to the seed. This regression uses a mock backend.
It cannot identify which code path produced a particular SpringBoard icon.

## 0012 • Backboardd display notification

K70U has no RCH9 scanout fence. On 24B156 and PAN_ARCH 12 only,
defer scheduled handlers for backboardd writes to a 1220 by 2712 or
2712 by 1220 RGBA16Float IOSurface. Check compute and render write sets,
shadow writes, color and resolve attachments. Skip command buffers with
event waits because their producer may depend on a scheduled handler.

The existing finish_with_status path runs scheduled handlers before the
completion callbacks on both success and error, including asynchronous
retirement. This can delay waitUntilScheduled for these writes. It does
not change the GPU submissions or make display reads mutually exclusive
with unrelated writers. Compare the single-packet MSCAN samples against
v5 before judging the effect on pixels.

~~~sh
python3 -B kits/rothko/metal/test_display_schedule.py "$NM" clang++
~~~

## 0013 • Fenced RGhA conversion for the timed display experiment

Generate the bitcode outside the repository with LLVM 14, then add
`--rgha-air /path/to/rgha.bc` to the bundle build. The compiler accepts
one pinned bytecode digest. Omit the option to keep the pre-0013 submission
path. The same flag must apply to all C++ units because it changes the
backend interface.

~~~sh
python3 -B kits/rothko/metal/test_rgha.py /path/to/rgha.bc clang++
python3 -B kits/rothko/metal/build_metal_bundle.py --check-sources --nm "$NM" --rgha-air /path/to/rgha.bc
python3 -B kits/rothko/metal/test_display_schedule.py "$NM" clang++
~~~

Only try a full portrait RGBA16Float target on the synchronous 0012 path,
before callbacks can recycle the producer. Inspect the command buffer's
direct writes and color attachments. Skip an outstanding fence, private
dirty cache, incompatible texture, or another command referencing the same
allocation. Keep the source alive through the conversion and its fence.
The display service accepts one finished private output and makes an
immutable copy. The next swap validates every visible channel against
its current IOSurface. This costs CPU time and does not correct geometry
or content that is already missing in the input.

The first column of each RGFRAME event is the step. The other fields are
a step-specific value and uptime in milliseconds.

| Step | Meaning | Value |
| --- | --- | --- |
| 1 | Accepted copy | Source pitch in bytes |
| 2–5 | Shader, allocation, source binding, or shader upload failed | 0 |
| 6–10 | Encoding, descriptor, flush, submission, or readback failed | 0 |
| 11 | Another command references the resource | 0 |
| 12–13 | Snapshot unavailable or destination rejected | Source pitch in bytes |
| 14 | A newer conversion replaced a pending, unclaimed snapshot | New source pitch in bytes |
| 20 | Matched all channels and display submission returned nonzero | Predicted frame |
| 21 | Matched but display submission failed | Predicted frame |
| 22 | Discarded candidate and used the normal path | Predicted frame |

A complete panel pulse requires matching MCOMMIT evidence with pulse 3.
Missing ACM events, CSF completion counts and previews alone cannot
establish which candidate was used. Check the actual frame number too,
since the display counts failed attempts separately from presented frames.

## 0014 and the v8 timed display lab

Build the same opt-in configuration as 0013. Pair the signed v8 bundle
with its lab image before sampling. Keep the active tree unchanged when
staging the next plugin. Check both bundle trees after a clean shutdown.

~~~sh
clang++ -std=c++20 -Idrivers/RothkoMaliCsf kits/rothko/metal/test_icon_stats.cpp -o "$TMPDIR/icon-stats"
"$TMPDIR/icon-stats"
python3 -B scripts/entry/check_icon_passes.py "$LOG"
~~~

Collect all twelve USB fields in order, from `icimport` to `icother`,
in each polling cycle. The final word is the number of completed
display command buffers observed by the instrumented path. A missing
producer, an incomplete capture and a regressing counter all invalidate
the summary. Groups may span different frames. Separate counts for
inputs, copies and fragment bindings cannot identify one object or
tell whether a shader read a particular texel.

For 204-square linear half-float inputs, the center probe checks five
positions for any nonzero RGB and any nonzero alpha. It counts
magnitudes including subnormals and excludes negative zero. It cannot
distinguish an icon from another layer of the same size. Pass counters
observe portrait IOSurface color attachment zero at encode time.
Use the independent CSF, MSCAN and MCOMMIT checks for GPU completion,
source stability and display pulses.

### Direct shared buffers on G720

Patch 0015 and `kits/rothko/metal/RothkoShared.hpp` use
`ROTHKO_SHARED_SYNC` across all translation units of the board bundle.
The mapping remains CPU write-back and GPU non-cacheable. Once the app
obtains a Metal buffer's contents pointer, keep it eligible for explicit
maintenance on subsequent submissions even if the app retains the pointer.
Each segment deduplicates buffers by object, including direct texture
aliases. Slab neighbors may share a BO handle and must remain distinct.
NoCopy staging and host imports keep their own paths. Direct ranges
use their logical size. Disable asynchronous retirement for these segments
and propagate either sync failure before reporting completion.

The host test `kits/rothko/metal/test_shared.cpp` covers repeated submissions,
duplicate aliases, excluded paths, and failures. This scope does not cover
indirect resources absent from both retained lists or a first CPU mapping
requested only after GPU execution. Measure actual frame time and verify
the image on hardware before treating the change as a rendering fix.

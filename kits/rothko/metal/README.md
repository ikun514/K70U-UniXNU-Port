# Fixed NativeMetal to G720 compute probe

The input is handwritten AIR-compatible LLVM IR for the tile kernel. This
experiment starts after MSL compilation. It uses NativeMetal's bitcode and
metadata readers and AIR lowering, then Mesa's Panfrost compiler. There is
no MSL compiler, metallib loader, runtime shader upload or Vulkan translation
in the device path. Only the fixed, reviewed shader is included.

Use fresh disposable checkouts named nm (NativeMetal at
100be55dc19f8387753a0dee00e3eee9fc9fedf5) and mesa (Mesa at
85fda3b36405bcaea8bffc64aa4f2651dc90770d). The adapter adds a Meson
target, enables full NIR for the driverless build, and replaces the IR3
options dependency in a staged copy of the frontend. Use a Linux C++20
toolchain with libdrm development files, Meson, Ninja, Mako, packaging,
PyYAML and llvmlite 0.43.0 (typed pointers, LLVM 14). From a new scratch
directory set kit to the absolute path of this directory.

```sh
python "$kit/fixture.py" tile.bc tile.bgra
python "$kit/stage.py" nm mesa
meson setup build mesa -Dbuildtype=release -Dplatforms= -Dgallium-drivers= \
  -Dvulkan-drivers= -Dtools=panfrost -Dllvm=disabled -Dglx=disabled \
  -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled \
  -Dgles2=disabled -Dshared-glapi=disabled -Dvideo-codecs= \
  -Dvalgrind=disabled -Dlibunwind=disabled -Dcpp_std=c++20 -Db_ndebug=true
ninja -C build src/panfrost/rothko/rothko-air
build/src/panfrost/rothko/rothko-air tile.bc tile.bin
python "$kit/emit.py" tile.bin CsfAir.h
diff -u --strip-trailing-cr "$kit/../CsfAir.h" CsfAir.h
```

The host fixture runs the IR body on a 24 by 28 grid to exercise both
bounds checks. Compare tile.bgra to hardware via check_offscreen.py with
`--compare-bgra tile.bgra --scanout --power held`. Add `--air` for the
compiled dispatch. The old queue and the new one have different lengths.

The host compiler binds SSBO 0 to the 3456-byte subrange at GPU VA
0x08020200 and lowers workgroup size before Valhall code generation.
Two by six workgroups of 8 by 4 invocations each produce 384 aligned
64-bit stores. The shader has no TLS, WLS or FAU data. The descriptor
preloads R55, R57 and R58. The endpoint wait precedes the independent
sync increment. CSF termination, cache clean, marker, sync, every row
guard, all pixels and both scanout copies are checked separately. A
different binary requires a fresh inspection of addresses, register
preloads, resources and descriptor layout.

## In-place opaque blend

Use the same pinned build above. The blend needs a rebuild of the frontend
and tile adapter. Bounds-checked SSBO loads add a merge phi in this Mesa
revision. The adapter invalidates cached control-flow metadata after that
pass so the optimizer recomputes dominance before removing phis.

~~~sh
python "$kit/fixture.py" --blend blend.bc blend.bgra
build/src/panfrost/rothko/rothko-air blend.bc blend.bin
python "$kit/emit.py" blend.bin CsfBlend.h --blend
diff -u --strip-trailing-cr "$kit/../CsfBlend.h" CsfBlend.h
~~~

The reviewed program is 512 bytes with 32 registers, the original preload
mask and no FAU constants. Each thread loads and stores a pair of pixels.
The CPU seeds alternating 4 by 4 squares in BGRA order with 31/65/217/255
and 206/154/24/255 before publishing the arena. The shader averages each
channel with the gradient, rounding down. The host reference computes these
averages separately and exercises extra invocations outside the tile.

Add --lab-gpu-blend to the paired AIR release profile. Check with
--blend --pair --append --air --scanout --power released --compare-bgra blend.bgra.
The input is synthetic and opaque. This test does not sample a desktop
surface or implement general Metal blending.

## NativeMaliMetal compute dispatch on the host

Use NativeMaliMetal revision `a353fdb9656be66bffd669381cb12099e7bcc1c0` next
to the device repository. From the device repository run

~~~sh
zig c++ -std=c++20 -Wall -Wextra -Werror -UNDEBUG \
  -I../NativeMaliMetal/csf-mali/include kits/rothko/metal/test_dispatch.cpp \
  -o /tmp/rothko-dispatch
/tmp/rothko-dispatch
~~~

`BlendDispatch.h` reads the upstream hardware, shader, dispatch and binding
structures. The caller must provide the actual reviewed 512-byte G720 program
and a slot-zero binding at the already compiled address. The adapter checks
both the default and explicit 8 by 4 local sizes, with two by six groups.
It rejects other binaries, G925, partial grids, offsets, dynamic resources
and repeated dispatches. It clears the output on failure.

The seven words start at word 17 of the existing 224-byte command sequence.
The earlier marker initializes the endpoint and the unit Z dimension. The
independent completion increment follows the dispatch. The host test checks
the words against constants and a fresh synthetic arena. These words cannot
run as a standalone stream. There is no IOKit upload or application Metal
backend in this adapter.

## Premultiplied source over

Run `python "$kit/fixture.py" --over over.bc over.bgra` with the same typed
pointer toolchain. The first twelve 144-byte rows hold the destination,
the next twelve the source. Both inputs must be premultiplied BGRA8. Each
row has an eight-byte guard at each end. Each thread writes one pixel pair
in the destination, using source + round(destination * (255 - source alpha) / 255)
for all four channels. Dispatch two by three groups of 8 by 4 threads.

The host executes extra threads and checks the full buffer including the
unchanged foreground. It also checks each possible byte and alpha pair
against scalar division. The bitcode is input for the host compiler only.
F46ct uses the two-plane program for three kernel-selected lock screen crops.

For the host dispatch test, rebuild the staged frontend with the updated
check_air.cpp. The 896-byte program uses 32 registers, the same three
preloads and no constants. The two inputs share the reviewed binding.
The host test reads the independent LLVM reference including the second,
unchanged plane. Run from the device repository with the paths set above.

~~~sh
build/src/panfrost/rothko/rothko-air over.bc over.bin
python "$kit/emit.py" over.bin CsfOver.h --over
diff -u --strip-trailing-cr "$kit/../CsfOver.h" CsfOver.h
zig c++ -std=c++20 -Wall -Wextra -Werror -UNDEBUG -DROTHKO_LAB_GPU_OVER=1 \
  -I../NativeMaliMetal/csf-mali/include kits/rothko/metal/test_dispatch.cpp \
  -o /tmp/rothko-over
/tmp/rothko-over over.bgra
~~~

## Standalone offscreen command

The over variant of test_dispatch also runs OverCommand.h against the same
LLVM reference. Each command owns a Compute and Submit pair. Enqueue takes
an inline copy of two premultiplied 32 by 12 BGRA8 planes. Only a worker can
claim a job. It must hold a reference until execution stops and the GPU
allocation can be retired safely. Close revokes undelivered results without
allowing arena reuse. A successful read consumes the result once. The
1552-byte response contains a header and the destination plane only.

The test runs the real arena and command builder, models the device writes
with the LLVM reference, then runs Submit::verify and checks the output.
It covers malformed inputs, duplicate consumers, cancellation, inconsistent
completion counters, termination, guard, source and destination faults,
and missing quiescence. This is host-side coverage. F46cu predates this
interface. No user-provided shader, address, mapping or queue is accepted.

Build the arm64 iOS client with the same minimal development SDK and tools
as the icon diagnostic.

~~~sh
python kits/rothko/metal/build_icon.py --program over --zig "$zig" --lld "$lld" --sdk "$sdk" --output /tmp/rothko-over
~~~

The client uses the [IOKitLib structured method interface](https://github.com/apple-oss-distributions/IOKitUser/blob/main/IOKitLib.h)
and only matches RothkoOverService. Submit has one 3088-byte input, status
returns one 32-bit word, and take returns the 1552-byte result. There are
no scalar arguments. The service must reject descriptors and asynchronous
calls before handing an inline buffer to OverCommand. A client timeout
closes the connection. The polling limit is 1200 iterations with a 10 ms
sleep while pending. Exit 3 indicates no matching service. This build does
not install a service, grant privileges or include a client in a boot image.

An application can use `OverSession.h` with a connection it opened
itself. Initialize a fresh zeroed session with the connection and
IOConnectCallStructMethod, then call `rothkoOverSubmit` once. Schedule
one `rothkoOverPoll` at a time on the same worker. After Ready, call
`rothkoOverTake` once. The original output stays untouched on short
reads, a mismatched tag or incorrect geometry. Each call makes at most
one synchronous method request. Keep it off the UI thread. The owner
closes the connection on completion, failure or timeout. The sleep
loop in the standalone diagnostic is specific to that CLI.

OverQueue retains the connection across submission and retirement. It
accepts a single command for a non-wrapping power cycle. The worker stops
admission on exit. A timeout immediately fails the result but retains the
connection until the worker confirms quiescence. Run the host race test
with assertions enabled.

~~~sh
zig c++ -std=c++20 -Wall -Wextra -Werror -UNDEBUG kits/rothko/metal/test_over_race.cpp -o /tmp/over-race
/tmp/over-race
~~~

## Opt-in kernel service

Add `--lab-gpu-client` to a timed `--lab-gpu-blend` build. Omit the
surface, stream and over switches. This selects the two-plane shader
internally and creates a sibling of the CPU display service. Only the
opening task can call the connection, subject to the XNU foreground GPU
check. This switch alone leaves the program out of the image.
An owner can also pass `--over-client /tmp/rothko-over` to
`kits/rothko/ssh/package.py` for the pinned diagnostic. Only the reviewed
binary digest and its validated code pages are accepted. Provide that
same package to the kernel and payload builds. This adds a seventh file
outside the SSH union mounts. The original six files, service job,
login identities and launch checks stay unchanged. The file persists
on Data across boots. Verify the target is free before first use.

With the lab phone and host already paired, invoke
`/private/var/ngpu/rothko-over` once as mobile inside the worker window.
Save its stdout separately from the shell exit status and stderr.
Record launch failures and do not relax launch or GPU access checks.
APPEXEC tracks image activation separately from successful execution.
Run the lifetime model with
`python drivers/RothkoRamMedia/Test/test_over_service.py clang++`.

The worker may claim one request from 60 s through just before 140 s
on its own clock, after the GPUEB handshake. The normal delayed runtime
idle decision remains separate. Check the five bounded GCLIENT records
in PMSG. They do not extend the GPU1 capture format.

| Step | Value | Detail |
| --- | --- | --- |
| 1 | service registration attempted after successful start (1) or failed (0) | reserved |
| 2 | arena staging result (5 required) | reserved |
| 3 | verified row mask | guard mask |
| 4 | checked result available to owner (1) or withheld (0) | reserved |
| 5 | staging result at cutoff or exit (0 if idle) | clean retirement flag |

With no request expect only steps 1 and 5, no GPU reference acquisition
and no scanout of client content. Step 4 alone cannot establish that a
process retrieved the pixels. Require the standalone client's comparison
and a matching shutdown trace before claiming an end-to-end result.

Check the two cases separately using one sealed boot per invocation.
Capture the unmodified stdout of one standalone invocation in the same
boot for the active case. Require a successful APPEXEC before staging.
The optional USB check compares every ticket and payload field through
power release. The files have no common run identifier,
so keep them together at collection time. The idle check requires the
registration and cutoff records without any GPU power or queue records.
It cannot establish userspace matching or client access.

~~~sh
python drivers/RothkoRamMedia/Test/test_gpu_client.py
python scripts/entry/check_gpu_client.py idle.pmsg --idle
python scripts/entry/check_gpu_client.py submitted.pmsg --client over.stdout --match-usb capture.gpu
~~~

## Full-width source over

Rebuild the pinned compiler with the current check_air.cpp and pan_tile.c.
The band variant changes only the geometry of over.ll. The host
adapter checks the larger binding independently of the 32-pixel user
command. The latter keeps its existing payload and limits.

~~~sh
python "$kit/fixture.py" --band band.bc band.bgra
build/src/panfrost/rothko/rothko-air band.bc band.bin
python "$kit/emit.py" band.bin CsfBand.h --band
diff -u --strip-trailing-cr "$kit/../CsfBand.h" CsfBand.h
zig c++ -std=c++20 -Wall -Wextra -Werror -UNDEBUG -DROTHKO_LAB_GPU_BAND=1 \
  -I../NativeMaliMetal/csf-mali/include kits/rothko/metal/test_dispatch.cpp \
  -o /tmp/rothko-band
/tmp/rothko-band band.bgra
~~~

The 77 by 3 workgroups issue 616 pairs per row. Only the first 610 pairs
may access the two 1220 by 12 planes. Each row includes two 8-byte guards.
The binding starts at 0x08020200 and spans 117504 bytes. LLVM tests one
extra group on each axis, unchanged foreground and all 65536 combinations
of alpha and destination byte. Compare generated headers before use.

### Compute core limit

Use --lab-gpu-band with --lab-gpu-over, --lab-gpu-stream and their existing
prerequisites. Add --lab-gpu-all-cores only for the 12-core request. CSF
3.6 uses the [32-bit endpoint request](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/panthor/panthor_fw.c#L311-L332).
The [low byte](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/panthor/panthor_fw.h#L146-L164)
sets the compute limit independently of the [permitted mask](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/panthor/panthor_sched.c#L1281-L1288).
Keep the original 0x7700bb check and the same power sequence.

~~~sh
python scripts/entry/check_surface.py PMSG --stream --over --band --work --core-limit 12 --match-usb GPU1
~~~

GCORES records the requested limit, the union of SHADER_READY reads and
the single sample with the most ready bits during queue polling. This
includes the marker dispatch. Neither mask measures active instructions.
Without --core-limit the checker also accepts earlier band captures.

### Reusing the display buffers

Add --lab-gpu-recycle to the band profile for 24 consecutive swaps.
Keep the admission image in slot zero and alternate slots one and two
for the remaining 23. Each dispatch needs a new offered signal, a checked
readback and a display retirement. The command offsets never wrap.
The first three alpha values are 96, 160 and 224. Increase by one on
each subsequent swap through 245. The device checks the entire preserved
foreground, so an old foreground is distinguishable even on black input.
This does not prove a visible change or a shader write on identical RGB.
The entire run has a four-second limit. Omit `--ramp` only for F46cz,
which held alpha at 224 after the third swap.

~~~sh
python scripts/entry/check_surface.py PMSG --stream --over --band --recycle --ramp --core-limit 12 --work --history --match-usb GPU1
~~~

This checks 24 distinct retirements and all 48 startup commits. The last
queue offset must be 6368. Capture size and the 32 ms per-swap display
wait limit are unchanged.

## Isolate bitmap creation for Preferences

F46cq reached the resize branch in _IconServices_SwiftUI, then trapped
when the resized CGImage was missing. The standalone development tool
compares CoreGraphics and IFGraphicsContext with synthetic input. It
requires the private 24B156 framework on the target. Build using the
same tools and SDK as the mobile shell, specifying a new output path.

~~~sh
python kits/rothko/metal/build_icon.py --zig "$zig" --lld "$lld" --sdk "$sdk" --output /tmp/rothko-icon
~~~

Run the executable as a separate mobile process. It checks method argument
and return types before calling the framework (exit 3 for unsupported types).
The 70 cases cover DeviceRGB, sRGB and Display P3 BGRA8, extended linear
sRGB and Display P3 RGBA16F, grayscale and alpha. Each halfpoints value is
twice the requested point size. At 29.5 points and 3x, compare both 88 and
89 pixels. The wrapper must produce a square of either size. Compare the
actual input and output bitmap flags and bit depths. Exit 4 includes missing
source formats, failed direct calls and unexpected wrapper dimensions.
A missing source alone cannot establish a wrapper failure.
Capture the arm64e probe's `--icon` output followed by `echo ICON_RC=$?`
and run `python scripts/entry/check_icon_context.py CLIENT_LOG`. The replay
checks all 70 pairs and reports any output depth or flag conversions.
For the signed F46dv result only, `--reproduce-gray8` requires the exact
60/70 outcome including all ten nil wrappers and exit 4. A clean matrix
fails that replay. Default verification still requires all 70 successes.

The F46dw client logs the [CGImage](https://developer.apple.com/documentation/coregraphics/cgimage)
color space model, mask flag and alpha info. It also draws black and white
DeviceGray stripes into a DeviceRGB BGRA bitmap with
[CGContextDrawImage](https://developer.apple.com/documentation/coregraphics/cgcontext/draw(_:in:bytiling:)).
It samples the converted pixels and requests a 29.5 pt, 3x wrapper from that
image. This control cannot turn a failed matrix into a success. Exit 5
identifies a failed control after a clean matrix. The signed 57f79a5 client
predates these extra records. For F46dw, use `--gray-control` to require
all seven observed descriptors, ten gray8 failures, exit 4, verified stripe
colors and a successful 89×89 context after BGRA conversion.
No application images are used or modified.
A passing matrix leaves the actual Preferences descriptor and process
environment untested.

## 24B156 linker inputs

Keep the cache, local stubs and test outputs outside the device repository.
Use the arm64e main cache and all 81 numbered parts from the original
SystemOS volume. The cache UUID must match 78b55cff20f43a3981afb6530b7e9789.
The generator checks the referenced subcache UUIDs and mapping extents.
It reads the [Apple dyld cache header](https://github.com/apple-oss-distributions/dyld/blob/main/include/mach-o/dyld_cache_format.h)
and Mach-O export tries. The .symbols companion is unnecessary.

7-Zip can read the regular parts from the APFS volume at
`System/Library/Caches/com.apple.dyld`. If .81.dyldlinkedit uses ZBM-rsrc,
extract the other parts into CACHE and leave .81 absent. Use a trusted local
shared build of [libzbitmap](https://github.com/eafer/libzbitmap/tree/2fcb0809f5879697c6f97df8058e9f7b1df96e0d)
exporting zbm_decompress or the same C signature under unpack. The recovery
tool reads the decmpfs header and resource fork directly and requires 698630144
bytes and a matching subcache UUID. The output directory must support hard links.

```sh
python kits/rothko/metal/cache_linkedit.py SYSTEMOS CACHE ZBM_LIBRARY --seven 7z
python kits/rothko/metal/cache_stubs.py CACHE NEW_STUB_ROOT
python kits/rothko/metal/probe_cache_stubs.py NEW_STUB_ROOT ZIG LLD
python -m unittest discover -s kits/rothko/metal -p test_cache_stubs.py
```

Skip the first command for a complete cache. The generator emits nine private
TAPI v4 files for Foundation, CoreFoundation, Metal, IOSurface, IOKit, System,
objc, c++ and z. It folds re-exported names into each umbrella, skips absolute
constants and preserves weak definitions. These are link probes. They do not
supply OS headers, availability metadata or binaries. The test uses one
symbol per library with undefined symbols treated as errors. It also verifies
the exact install names, including IOKit's Versions/A path.

For an ld64 with TAPI support, pass `--classic` to the link probe. Local Zig 0.14.1 emitted a subtype 2
object. Rust LLD 23.1.8 passed `--imports-only` but emitted subtype 0 in the
bundle. The default check caught this mismatch. A successful arm64e link
still requires runtime validation on 24B156.

For a classic linker without TAPI support, generate one additional private
stub for the libSystem dependency. Pass the actual Apple-targeting clang and
ld64 paths. This path requires a versioned arm64e object and bundle.

```sh
python kits/rothko/metal/cache_stubs.py CACHE NEW_CLASSIC_ROOT --classic
python kits/rothko/metal/probe_classic.py NEW_CLASSIC_ROOT CLANG LD64
```

The temporary libraries contain a single data byte with exported names.
Never install them. The probe checks imports and architecture only. On Linux
ld64-956.6 a first pass with flattened weak definitions produced a 33344-byte
bundle with subtype 0x80000002 and all nine expected install names.
The script preserves weak names and rejects TLS. It linked a 33320-byte
arm64e bundle on Linux with all nine install names verified.
No Objective-C++ driver code was loaded.

### Offscreen NativeMaliMetal compute

Use the external NativeMaliMetal checkout and patches in
[the v12 notes](../../../patches/native-mali-v12/README.md). Set NM to its root.
Build the Lpae, Kmd and Dispatch C objects as in
[the transport tests](../../../drivers/RothkoMaliCsf/README.md).

```sh
c++ -std=c++20 -DPAN_ARCH=12 -DNM_TARGET_IOS_24B156 -Idrivers/RothkoMaliCsf \
  -I"$NM/air-to-nir/include" -I"$NM/compiler/include" -I"$NM/cache/include" \
  -I"$NM/csf-mali/include" -I"$NM/runtime/include" \
  kits/rothko/metal/test_compute_backend.cpp /tmp/lpae.o /tmp/kmd.o /tmp/disp.o \
  -o /tmp/rothko-backend && /tmp/rothko-backend
```

RothkoComputeBackend implements INmMaliBackend for synchronous, independent
compute and render. It stages up to 65536 bytes from the 64-byte aligned arena
into one page-aligned command buffer. Keep the open connection and mapper alive
until the backend has been destroyed. Synchronize descriptor and data BOs
before submission. A failed submit or completion requires a new session.
The host worker emulates retirement without executing the stream.

The standalone Darwin entry point is compute_backend_smoke.cpp. Use the same
include paths and definitions with an iOS toolchain and libc++. It opens
RothkoMaliCsfService and checks a marker and a sync word. The probe uses a
hand-encoded v12 shader and preserves FAU address bits above 4 GiB. The
original signed C client remains pinned. Testing this entry point does not
exercise AIR translation or the Objective-C Metal bundle. Page-aligned host
buffers are supported with an initial clean and explicit range synchronization.
The caller keeps the allocation alive until free_bo. Chained batches and direct scanout are unavailable in this backend.

To reproduce the unsigned 24B156 link with the staged Zig Darwin and libc++
headers, use LLVM clang++ for C++ and the Apple-targeting tools for assembly
and linking. The ABI namespace for the cache's libc++ is __1. An unconfigured
libc++ header tree produced unresolved _LIBCPP_ABI_NAMESPACE symbols.

```sh
python kits/rothko/metal/build_compute_probe.py \
  --nm "$NM" --stubs NEW_CLASSIC_ROOT --libcxx "$HDRS/libcxx/include" \
  --darwin "$HDRS/libc/any-macos-any" --clang "$TOOLS/clang" \
  --cxx "$LLVM/clang++" --ld "$TOOLS/ld" --output /tmp/rothko-backend.arm64e
```

The initial Linux link produced an 81360-byte PIE before host import support.
The marker-only mode accepts `--import` to put both the result and the input
stream on an aligned process-owned page. It fails if import is unavailable.
With no arguments it uses a driver allocation. The inspector checks
the arm64e subtype, entry point, iOS 27.2 version and four load paths.
Unsigned output is ineligible for the owner package.

With `--submit` the C++ client runs both markers and a 1220×2712 batch.
The destination is a new local IOSurface if creation succeeds. Only a null
creation allows anonymous memory. Lock, layout, import and readback errors
fail the test. The probe checks every output pixel, row padding and the
completion word. This is an offscreen test, with no display handoff.
Run `--icon` in a separate process to compare synthetic CoreGraphics and
IconFoundation bitmaps. This mode returns before opening the GPU service.
It uses the same C probe as build_icon.py and checks the Objective-C method
signatures before use. Keep its exit code separate from the GPU result.
Both clients share ComputeLinear.h. The C++ shader VA starts at 4 GiB,
so the upper FAU address bits must be preserved. The C++ executable now
imports CoreFoundation and IOSurface directly as well as libSystem and libc++.

The lab's seventh file can be either the pinned arm64 C client or the
pinned arm64e C++ probe. The latter was built from 2dff935 and signed using
[rcodesign 0.29.0](https://github.com/indygreg/apple-platform-rs/releases/tag/apple-codesign%2F0.29.0).

```sh
rcodesign sign --timestamp-url none --digest sha256 \
  --binary-identifier org.unixnu.rothko.mali-smoke INPUT OUTPUT
```

The verify subcommand reported a CMS parse error for the ad-hoc signature.
The binary carries an empty eight-byte CMS wrapper. package.py checks the
exact executable digest, architecture, ad-hoc CodeDirectory, page hashes,
special slots and absence of entitlement slots for this build. It rejects
a different build. This does not establish an Apple certificate chain.

### Imported page synchronization

The v12 runtime passes the page base used for import as host_alias_va.
The backend validates the full list against live imports before cache
maintenance. Within a call each page base gets one sync of the largest
eligible span. Only writable views are eligible for GPU-to-CPU sync.
Freeing a handle removes its span. A failed cache operation stops further
submissions on this backend.

The host loopback exercises these callbacks. The signed F46ds and F46dt
client predates them and uses explicit handles. Apply [patch 0004](../../../patches/native-mali-v12/0004-rothko-alias-errors.patch)
to propagate alias callback errors to the v12 command buffer. Scanout
ownership is unsupported.

Apply [patch 0005](../../../patches/native-mali-v12/0005-rothko-scoped-sync.patch)
before using scoped imports. The runtime performs cache maintenance for
the selected imported buffers. The backend accepts the scoped flag on
independent compute batches. It still waits for completion and does not
forward the flag to the kernel.

### Reproduce the G720 blend shaders

The two embedded streams use 32 registers and preload mask 0x3000000000000000.
The checked Linux build uses Mesa 44945d704522ab12da29e6ab039c437337e2ee10
with Panfrost and the static libraries listed in shaders/verify.sh.
The lab directory name mesa-61a4146 does not identify its checkout.
The Git revision and generated src/git_sha1.h both identify 44945d7.
This records reproducibility, without assuming the original compiler revision.

~~~sh
bash kits/rothko/metal/shaders/verify.sh "$MESA" "$MESA/build-v12"
~~~

The script builds both NIR programs with PAN_ARCH=12, serializes each
embedded 64-word array in little-endian order, then compares all 512 bytes.
The binaries and compiler executables live in a temporary directory.

| Program | SHA-256 |
| --- | --- |
| over_linear | 011ba7e86f9c49d9bd721a1198d6dd6373d36c2f6ef5807603d73a50228f9074 |
| over_bo | 827c7331059d39c312cf87ddfbef5e8f005435570ce3cdd21ec3b641d4ce86d6 |

### Runtime device lifetime

Include RothkoComputeDevice.hpp after applying the five v12 patches.
A standalone client can call open_rothko_backend(error). When linking
the v12 runtime, open_rothko_compute_device(cache_dir, error) constructs
NmMaliDevice with an owned connection to RothkoMaliCsfService. An empty
result signals failure. The last backend reference tears down mappings
and queues before closing the IOKit connection. Imported CPU pages still
belong to the caller.

This factory opts out of hot chaining, render pipelining and idle
IOSurface retention. It does not register a Metal display device.
The new probe source uses the same connection factory and requests output
readback by host page address. The signed diagnostic used through F46du
was built from 55f704e and retains the original handle-based readback.
The F46dv client incorporates the factory and alias callback.

### Persistent offscreen regions

Run `--regions` instead of `--submit` for two markers, four full blends and
two partial blends. Full passes reset the background before each run.
The X task increment order is 1,4,4,1. Four groups of 8×4 threads follow
the v12 runtime calculation for 2048 threads per core and 16 tasks.
Both partial passes retain the last result and sample the matching
foreground rectangle. They issue no further CPU plane uploads. Readback
still checks the entire frame and every padding byte after each wait.
Coordinates and widths must cover whole BGRA pairs in X. This mode
uses the standalone compute transport and has no display ownership.

~~~sh
cc -std=c11 -UNDEBUG kits/rothko/metal/test_compute_region.c -o /tmp/region-test
/tmp/region-test
~~~

### Owned data cache comparison

The signed arm64e probe with digest starting `d404b159` adds `--cache`.
Use `python scripts/entry/check_compute_regions.py PMSG CLIENT_LOG --backing cache`.
The first two markers stay on queue 0. Queue 1 uses two distinct pairs of
driver allocations, one pair per policy. Fences 3–6 compare NC, WB, WB, NC
with X increment 4. Fences 7 and 8 update rectangles on the result from
fence 5 with no subsequent CPU upload to that pair. Both policies keep
the same 4928-byte stride, explicit CPU cache maintenance, sync word,
pixel checks and row guards. This path never requests an IOSurface.
Compare the hardware execution interval separately from the client wait.
The signed client used in F46ea and F46eb predates this mode.

### Render submission on v12

Render passes require RENDER_EP, a live tiler heap and synchronous completion.
The combined emitter supplies one stream. For the split emitter the backend
copies the VT root (including its scoreboard waits and release) followed by
the fragment root into one 64 KiB ring. A group termination between these
two stages would lose state. Reject oversized or overlapping roots before
touching the ring. A failed completion closes admission to subsequent work.
The device maps a power-of-two span of 4 to 64 KiB for a live stream.
F46ey doubles the selected 8, 16 or 32 KiB span if less than 64 bytes
remain at the end. The advertised insert length still equals the actual
stream length. The client must keep the entire span in one readable mapping. The
legacy standalone probes keep the layout of their own compiled backend.

For a live ECM capture include status, ioerrors, faults, csfstage, csflive
and csfpower. F46ex also exposes csffail and csftime. For F46ey include csfedge and
csfexcept to check the number of affected streams and their outcomes. Run
`python scripts/entry/check_metal_live.py capture.log` for the worker.
Use `check_resident.py` independently for a continuous UI sample.
The host transport replay checks split VT/FRAG sizes 4104, 8168, 16328, 43808
and 65536 bytes and rejects 65544 bytes before dispatch. It cannot check
GPU output. Compare actual frame content separately from frame counters.

The firmware heap context starts zeroed, separate from the render descriptor
created by nm_mali_csf_emit_tiler_heap_desc. The first chunk and linked chunks
are GPU mappings owned by the KMD. The live worker requests one tiler and
applies the same sparse core mask to vertex compute and fragment only for
an explicit render submission. See the [Panthor scheduler](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/panthor/panthor_sched.c)
and [heap setup](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/panthor/panthor_heap.c).
The loopback validates transport, including order and flags, using synthetic
bytes. It cannot prove rasterization, tiler allocation by firmware or display
handoff. F46ef predates this path.

### Independent foreground layers

RothkoBlend.hpp submits a premultiplied BGRA8 rectangle on queue 1.
Publish both planes before calling rothko_blend_layer. Keep the allocations
distinct, with no shared backing pages. Both X origins and the width must
be even. Reject out-of-bounds rectangles before issuing commands.
A successful call waits for completion, checks the sync word and invalidates
the destination range selected by the caller. The updated_pages mode covers
a contiguous set of 4 KiB pages, including the gaps between rows. Use
full_plane when auditing the entire buffer, as in --regions and --cache.

The new --layer client mode uses a 96×96 source with a 384-byte pitch.
It takes 90×89 pixels starting at (2,2) and places them at (1050,189)
on a 1220×2712 destination with a 4928-byte pitch. First it checks the
8010 pixels after reading back 438272 bytes at offset 933888. Then it
synchronizes all 13365248 bytes and checks every pixel, row guard and
trailing byte. The reported wait covers submission and completion only.
This test needs a newly signed client. It has no display ownership.
The client packaged with F46ed and F46ee predates this mode.

~~~sh
c++ -std=c++20 -DPAN_ARCH=12 -DNM_TARGET_IOS_24B156 -Idrivers/RothkoMaliCsf \
  -I"$NM/air-to-nir/include" -I"$NM/compiler/include" -I"$NM/cache/include" \
  -I"$NM/csf-mali/include" -I"$NM/runtime/include" -UNDEBUG \
  -fsanitize=undefined -fno-sanitize-recover=undefined \
  kits/rothko/metal/test_blend_layer.cpp -o /tmp/blend-layer && /tmp/blend-layer
~~~

### One v12 render pass

Compile generate_triangle.cpp against the patched NativeMaliMetal host objects
and Mesa 44945d7. The following invocation uses the Linux host build layout.
NM contains the patched source, NO contains its individual object files and
MB is the Mesa build directory. Use an empty temporary output directory OUT.

```bash
mapfile -t objects < <(find "$NO" -maxdepth 1 -name '*.o' ! -name 'test_*' \
    ! -name 'nm_mali_*' ! -name 'nm_valhall_cache*')
mapfile -t libs < <(find "$MB/src" -name '*.a' | grep -E '/lib(pan|nir|compiler|mesa_util|blake3|vtn|glsl)')
g++ -std=c++20 -DPAN_ARCH=12 -DNM_TARGET_IOS_24B156=1 -DNM_AIR_HAS_MESA=1 \
    -I"$NM"/{csf-mali,compiler,cache,air-to-nir,runtime}/include \
    -Idrivers/RothkoMaliCsf kits/rothko/metal/generate_triangle.cpp \
    "${objects[@]}" -Wl,--start-group "${libs[@]}" -Wl,--end-group \
    -lz -ldl -lpthread -lm -o "$OUT/gen"
"$OUT/gen" "$OUT/RothkoTriangle.inc"
```

Pass --triangle "$OUT/RothkoTriangle.inc" to build_compute_probe.py in addition
to the usual arguments. The signed probe runs in a fresh process. It refuses a
different BO layout, tiler heap or missing render capability. The target starts
poisoned. A pass requires exactly 4608 covered pixels, an opaque black exterior
and the expected linear BGRA8 barycentric interpolation in the triangle interior.
Run test_triangle.cpp with assertions to exercise the reference check on a host.

Use --metal-triangle for the typed IOAcceleratorES port. If acquisition fails,
--triangle independently exercises the CSF provider. Neither command falls back
to a different provider, compute, IOSurface or software rasterization. Both
commands test a render target in a GPU buffer. Only an actual plugin load and
a composed frame can establish system acceleration.

### NativeMaliMetalV2 for 24B156

Use build_metal_bundle.py with an existing NativeMaliMetal Git repository.
It reads 7445c697 into a temporary tree and applies patches 0001 through 0011
without changing the source checkout. The upstream build_bundle_ios27.py in
that revision expects old monolithic source files and v13 libraries.

~~~sh
python3 -B kits/rothko/metal/build_metal_bundle.py --nm "$NM" --check-sources
python3 -B kits/rothko/metal/build_metal_bundle.py --nm "$NM" \
    --sdk "$IPHONEOS_SDK" --mesa "$MESA" --mesa-ios "$MESA_IOS" \
    --shims "$DARWIN_SHIMS" --output "$OUT/NativeMaliMetalV2.bundle" \
    --cc "$CLANG" --cxx "$CLANGXX" --nm-tool "$LLVM_NM"
~~~

Run the linear texture regression with a host C++ compiler.

~~~sh
python3 -B kits/rothko/metal/test_shadow_sync.py "$NM" g++ -fsanitize=undefined -fno-sanitize-recover=all
~~~

It exercises the staged shadow upload and readback methods with guarded
source and destination rows and a simulated backend. It checks the effect of
failed cache maintenance on the dirty seed, output bytes and retry behavior.
A separate 56x56 test invokes replace_region_ex after another producer
updates the backing store. It compares every byte after a padded 5x3 upload
and a failed refresh with each seed and skip setting. The PAN_ARCH=12
24B156 build enables this partial update fix. Device tests still need a
signed bundle and live IOSurface measurements.

The source check verifies source selection, principal class, CPU target flags
and v12 macros. It does not run the compiler. The second requires a complete
iPhoneOS SDK with framework headers, a Darwin-capable toolchain, the non-DRM
and non-Freedreno header shims described in patches/native-mali-v12/README.md
and arm64e iOS Mesa archives for 44945d7. MESA_IOS is the cross build directory
with generated headers and libraries under src. Linux host archives cannot
be linked into this bundle. The resulting MH_BUNDLE and its device export are
checked before copying the result. Signing and installation are separate.
Keep discovery disabled until a loadable matching bundle is installed.

With classic ld64 built without a TAPI reader, add these options to the
second command. The real SDK still supplies all compile-time framework
headers and libc++. The private import stubs supply only install names and
symbols from 24B156. The linker input libraries are temporary and must
never be copied to the phone. The generated Mesa headers must match the
pinned source used for the archives.

~~~sh
--classic-ld "$LD64" --stubs "$STUBS" --generated "$MESA_BUILD" --jobs 16
~~~

The classic path verifies each archive member, all 34 objects, the nine
framework and library install names, and the principal class export.
Keep the SDK, stubs, objects and bundle outside the repository.

### Fixed LaunchServices query

The 24B156 probe also supports `--app-state`. Run this mode in a separate
process. It never opens a GPU service. build_compute_probe.py generates a
sorted list from FULL_SYSTEM_APPS in scripts/entry/check_varstore.py. Only
these 52 identifiers are queried through LSApplicationProxy. The client
checks the method signatures, compares the identifier and OS path locally,
and reports indices and flags only. No bundle is registered or launched.
An unavailable selector or non-Boolean MobileGestalt result is -1.

Save stdout followed by `LS_RC=$?` on its own line from the same shell.
Run `python3 -B kits/rothko/metal/check_app_state.py LOG`. The verifier
requires an ordered result per target and checks the reported count and
exit status. Exit 84 from the client means at least one exact identifier,
path, installed flag or non-placeholder check was unconfirmed. Even a
complete match does not measure launch success or SpringBoard visibility.

### Verify the arm64e native link before compiling the Metal plugin

Run this on the same pinned Mesa source and v12 generated headers used for the
cross-built archives. The archive directory can be separate from those headers.
The Darwin and libc++ directories have the same meaning as in build_compute_probe.py.
Use the private, locally produced 24B156 classic import stubs.

~~~sh
python3 -B kits/rothko/metal/check_native_link.py --mesa-ios "$MESA_IOS" \
    --nm "$NM" --mesa "$MESA" --generated "$MB" --shims "$DARWIN_SHIMS" \
    --darwin "$DARWIN" --libcxx "$LIBCXX" --stubs "$STUBS" \
    --cc "$CLANG" --cxx "$CLANGXX" --ld "$LD64" --jobs 12
~~~

The script rejects missing or foreign Mach-O members and selects the 30 native
sources from the same patch series as build_metal_bundle.py. It compiles the
C++ units with the Darwin libc++ ABI namespace and links all objects with
undefined symbols treated as errors. Its temporary bundle has no Metal device
class. Never install it. To inspect just the archives, supply only
`--mesa-ios "$MESA_IOS" --archives-only`.

## Full-frame RGhA conversion for the N12 display

The separate `rgha.ll` fixture converts 1220 by 2712 RGBA16Float input to
BGRA8. It preserves the panel's sRGB lookup and linear alpha mapping,
including the exact treatment of signed zeros, infinities and NaNs.
Use llvmlite 0.43 with LLVM 14, a C++20 compiler and a new output path.

~~~sh
python3 -B kits/rothko/metal/test_rgha.py "$OUT/rgha.bc" clang++
~~~

The test assembles the AIR input, compiles its body for the host and compares
three entire frames to `RothkoPanel::convertRghaRow`. It also checks guard
bytes, overdispatch and invalid bindings. Source and destination pitches
are independent. Each channel covers all 65536 binary16 encodings.

| Buffer | Access | Contents |
| --- | --- | --- |
| 0 | Read | One uint2 per RGhA pixel |
| 1 | Write | One uint per BGRA8 pixel |
| 2 | Read | 65536 uints populated by RothkoRgha::makeTable |
| 3 | Read | One uint2 from RothkoRgha::prepare, in pixels |

Dispatch 153 by 678 groups of 8 by 4 threads. The last group in X masks
four invocations per row. Validate all byte ranges before submission.
The caller must retain four separate mappings, order producer writes and
wait for conversion to finish before giving the result to the display.
The host test leaves Panfrost lowering, CSF execution and that display
handoff unverified. F46fl continues using the existing panel conversion.

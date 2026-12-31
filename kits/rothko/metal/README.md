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

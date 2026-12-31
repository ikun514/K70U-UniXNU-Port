"""Host the 24B156 packed request checks with the same pinned inputs as the kernel."""
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
import tomllib

ROOT = Path(__file__).resolve().parents[3]
build = runpy.run_path(str(ROOT / "scripts/build-iphone-linux.py"))
pin = tomllib.loads((ROOT / "iphone-reference.toml").read_text())["iphone_reference"]["revision"]
source = r"""
#include <assert.h>
#include "RothkoSwap.h"
using namespace RothkoSwap;
int main() {
    Validated q = {};
    unsigned a[10] = {};
    assert(!q.record(nullptr,a) && !q.matches(a,a));
    for (int i=0;i<8;i++) assert(q.record(a+i,a+i+1));
    assert(!q.record(a+8,a));
    assert(q.matches(a,a+1) && !q.matches(a,a+2));
    assert(q.record(a,a+3) && !q.matches(a,a+1) && q.matches(a,a+3));
    assert(!q.record(a,nullptr) && !q.matches(a,a+3));
    assert(q.record(a+8,a) && q.matches(a+7,a+8));
    unsigned char data[kRequestSurfaces] = {};
    auto set = [&](unsigned off, uint32_t val) { __builtin_memcpy(data+off, &val, 4); };
    const unsigned rect[] = {kRequestRect0, kRequestRect1};
    for (unsigned r : rect) {
        set(r+8,1220); set(r+12,2712);
    }
    set(kRequestDims,1220); set(kRequestDims+4,2712);
    set(kRequestMasks,1);
    assert(fullFrame(data,1220,2712));
    assert(!fullFrame(nullptr,1220,2712));
    for (unsigned r : rect) {
        for (unsigned i=0;i<16;i+=4) {
            data[r+i]^=1;
            assert(!fullFrame(data,1220,2712));
            data[r+i]^=1;
        }
    }
    for (unsigned i=0;i<12;i+=4) {
        set(kRequestOptions+i,1); assert(!fullFrame(data,1220,2712)); set(kRequestOptions+i,0);
    }
    set(kRequestMasks,3); assert(!fullFrame(data,1220,2712));
    set(kRequestMasks,1); set(kRequestMasks+4,1); assert(!fullFrame(data,1220,2712));
    set(kRequestMasks+4,0); assert(!fullFrame(data,1220,2711));
    assert(!format(0x26424741,0) && !format(0x26424741,1));
    assert(format(0x42475241,0) && !format(0x42475241,1) && !format(0,0));
    assert(!native_legacy_surface_bounds(1220,2712,4879,20000000,20000000));
    assert(!native_legacy_surface_bounds(1220,2712,4992,100,100));
    assert(native_legacy_surface_bounds(1220,2712,4992,13538304,13538304));
}
"""
with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    build["stage_mobile"](root, Path(sys.argv[1]), pin)
    assert not (root / "RothkoCPUDisplay.cpp").exists()
    assert "ROTHKO_CPU_COMPOSITOR" not in (root / "UfsConfig.h").read_text()
    cpu = root / "cpu"
    cpu.mkdir()
    build["stage_mobile"](cpu, Path(sys.argv[1]), pin, cpu_compositor=True)
    assert (cpu / "RothkoCPUDisplay.cpp").is_file()
    assert (cpu / "diting-iogpu-24B156.json").is_file()
    assert "#define ROTHKO_CPU_COMPOSITOR 1" in (cpu / "UfsConfig.h").read_text()
    try:
        build["build"](None, None, 1, False, False, cpu_compositor=True)
    except SystemExit as e:
        assert "requires --mobile-display" in str(e)
    else:
        raise AssertionError("CPU path without a mobile display")
    tools = runpy.run_path(str(root / "build-diting-ios27-drivers.py"))
    abi = tools["emit_legacy_display_header"](root / "legacy-display-24B156.json",
                                               root / "OriginalLegacyFramebufferABI.h")
    assert len(abi["slots"]) == 379 and abi["instance_size"] == "0x1de0"
    assert abi["methods"]["completeCurrentSwap"] == 312
    assert abi["display"]["vsync_clients"] == 6840
    assert "_native_legacy_vsync_notify" in abi["bindings"]
    assert abi["request"]["surfaces"] == 2944
    constants = next(line for line in (root / "OriginalLegacyFramebufferABI.h").read_text().splitlines()
                     if line.startswith("static constexpr unsigned kRequestRect0="))
    test = root / "test.cpp"
    test.write_text(constants + "\n" + source)
    exe = root / "test.exe"
    subprocess.run([*(sys.argv[2:] or ["c++"]), "-std=c++17", "-Wall", "-Werror",
                    str(test), "-o", str(exe)], check=True)
    subprocess.run([exe], check=True)
    print("24B156 display ABI, packed rectangles, layer masks, format and row bounds passed")

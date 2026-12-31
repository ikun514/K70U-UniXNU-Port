#!/usr/bin/env python3
"""Build libRothkoRamMedia.a with read-only UFS (OS + SystemOS) + AppOS RAM transport."""
import argparse
import json
from pathlib import Path
import re
import runpy
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
BRIDGE = """
extern "C" const OSMetaClass *rothkoStorageParent(void);
OSDefineMetaClassWithInit(IOBlockStorageDevice, IOService, )
IOBlockStorageDevice::MetaClass::MetaClass()
    : OSMetaClass("RothkoBlockBase", rothkoStorageParent(), sizeof(IOBlockStorageDevice)) {}
OSDefineAbstractStructors(IOBlockStorageDevice, IOService)
OSDefineOperatorMethods(IOBlockStorageDevice)
"""


def hid_headers(tree, root):
    # Header layout follows the pinned UniXNU-diting iOS 27 driver builder.
    hid = tree / "refer/IOHIDFamily"
    for source, name in (("IOHIDFamily", "hid"), ("IOHIDSystem/IOKit/hidsystem", "hidsystem")):
        dest = root / "IOKit" / name
        dest.mkdir()
        for header in (hid / source).glob("*.h"):
            (dest / header.name).symlink_to(header)
    gfx = root / "IOKit/graphics"
    gfx.mkdir()
    (gfx / "IOGraphicsTypes.h").write_text(
        "#pragma once\n#include <IOKit/IOTypes.h>\n"
        "typedef struct IOGPoint { SInt16 x, y; } IOGPoint;\n"
        "typedef struct IOGSize { SInt16 width, height; } IOGSize;\n"
        "typedef struct IOGBounds { SInt16 minx, maxx, miny, maxy; } IOGBounds;\n")
    dk = root / "HIDDriverKit"
    dk.mkdir()
    (dk / "IOHIDDevice.h").write_text("#pragma once\n" + "".join(
        f"#define IOHIDDevice_{suffix}Methods\n" for suffix in ("", "Kernel", "Virtual")))


def build(tree: Path, storage: Path, output: Path):
    obj = tree / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT"
    record = json.loads((obj / "IOPlatformExpert.cpo.json").read_text().strip().rstrip(","))
    compiler = runpy.run_path(str(tree / "scripts/build-sheng-source-drivers.py"))["compile_command"]
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as folder:
        root = Path(folder)
        (root / "IOKit").mkdir()
        (root / "IOKit/storage").symlink_to(storage, target_is_directory=True)
        (root / "TargetConditionals.h").symlink_to(tree / "scripts/linux/TargetConditionals.h")
        base = root / "IOBlockStorageDevice.cpp"
        source = (storage / base.name).read_text()
        macro = "OSDefineMetaClassAndAbstractStructors(IOBlockStorageDevice,IOService)"
        if source.count(macro) != 1:
            raise ValueError("unexpected IOStorageFamily source")
        base.write_text(source.replace(macro, BRIDGE))
        objects = []
        sources = (base, HERE / "RothkoUfsMedia.cpp", HERE / "RothkoUfsEngine.cpp",
                   HERE / "Runtime.cpp", HERE / "LabLog.cpp")
        if (HERE / "BootFrame.cpp").is_file():
            sources += (HERE / "BootFrame.cpp",)
        display = HERE / "NativeLegacyDisplay.cpp"
        aks = HERE / "NativeKeyStoreEvents.cpp"
        cpu = HERE / "RothkoCPUDisplay.cpp"
        touch = HERE / "RothkoTouch.cpp"
        if display.is_file():
            abi_tools = runpy.run_path(str(HERE / "build-diting-ios27-drivers.py"))
            abi = abi_tools["emit_legacy_display_header"](
                HERE / "legacy-display-24B156.json", root / "OriginalLegacyFramebufferABI.h")
            if (abi["instance_size"] != "0x1de0" or len(abi["slots"]) != 379 or
                    abi["methods"]["validateSwap"] != 313 or abi["methods"]["kickSwapQueue"] != 307):
                raise ValueError("Unexpected 24B156 display family")
            sources += (display, aks)
            if cpu.is_file():
                sources += (cpu,)
            if touch.is_file():
                hid_abi = HERE / "hid-device-24B156.json"
                spec = json.loads(hid_abi.read_text())
                if (spec["instance_size"] != "0xd0" or len(spec["slots"]) != 207 or
                        spec["kernelcache_sha256"] != abi["kernelcache_sha256"]):
                    raise ValueError("Unexpected 24B156 HID family")
                hid_headers(tree, root)
                sources += (touch,)
        cpp_record = record
        ufs_cfg = (HERE / "UfsConfig.h").read_text() if (HERE / "UfsConfig.h").is_file() else ""
        mali_csf = "ROTHKO_LAB_MALI_CSF" in ufs_cfg
        if (HERE / "UfsAnchor.h").is_file() or mali_csf:
            c_record = json.loads((obj.parents[1] / "osfmk/DEVELOPMENT/startup.o.json").read_text().strip().rstrip(","))
        if (HERE / "UfsAnchor.h").is_file():
            sources += (HERE / "verified_root.c", HERE / "xnu_crypto.c")
        if mali_csf:
            sources += (HERE / "RothkoMaliCsfLpae.c", HERE / "RothkoMaliCsfKmd.c", HERE / "RothkoMaliCsfDispatch.c")
        network = HERE / "UsbNetwork.c"
        if network.is_file() and "ROTHKO_LAB_IP" in ufs_cfg:
            sources += (network,)
        for path in sources:
            record = c_record if path.suffix == ".c" else cpp_record
            dest = root / (path.stem + ".o")
            flags = ["-fno-lto", "-Wno-error=missing-designated-field-initializers"]
            if path in (display, aks, cpu, touch):
                flags += ["-Wno-error=deprecated-declarations", "-Wno-error=overloaded-virtual"]
            if path.name == "BootFrame.cpp" or path in (display, touch):
                for inc in ("pexpert", "osfmk"):
                    flags += ["-I", str(tree / ".cache/xnu-work" / inc)]
            if path == network:
                # Use the BSD networking ABI rather than the standalone osfmk typedefs.
                kpi = obj.parents[1] / "bsd/DEVELOPMENT/kpi_interface.o.json"
                record = json.loads(kpi.read_text().strip().rstrip(","))
                flags += ["-Wno-deprecated-declarations", "-Wno-unknown-warning-option"]
            if path == base:
                flags.append("-Wno-error=deprecated-declarations")
            if path.name.startswith("RothkoMaliCsf") and path.suffix == ".c":
                flags += ["-Wno-error=unused-parameter", "-Wno-error=missing-prototypes"]
            cmd = compiler(record, path, dest, ["-I", str(root), "-I", str(HERE)], flags)
            if path in (base, HERE / "RothkoUfsMedia.cpp", display, aks, cpu, touch):
                symbol = "__GLOBAL__sub_I_" + path.name
                assembly = dest.with_suffix(".s")
                cmd[cmd.index("-c")] = "-S"
                cmd[cmd.index(str(dest))] = str(assembly)
                subprocess.run(cmd, cwd=record["directory"], check=True)
                text = assembly.read_text()
                init = (r"(?m)^\s*\.section\s+__DATA,__mod_init_func,mod_init_funcs\n"
                        r"(?:[ \t]*\.p2align[ \t]+3[^\n]*\n)?"
                        r"[ \t]*\.quad[ \t]+" + re.escape(symbol) + r"[ \t]*$")
                if text.count(symbol + ":") != 1 or len(re.findall(init, text)) != 1:
                    raise ValueError(f"unexpected initializer for {path.name}")
                assembly.write_text(re.sub(init, "\n.globl " + symbol + "\n", text))
                triple, = {arg.removesuffix(".0") for arg in cmd if arg.startswith("--target=")}
                if triple != "--target=arm64e-apple-ios27.2":
                    raise ValueError("unexpected media target")
                subprocess.run([cmd[0], triple, "-c", assembly, "-o", dest],
                               cwd=record["directory"], check=True)
                names = subprocess.check_output(["llvm-nm", "-gjU", dest], text=True)
                if symbol not in names.splitlines():
                    raise ValueError(f"missing deferred initializer for {path.name}")
            else:
                subprocess.run(cmd, cwd=record["directory"], check=True)
            sections = subprocess.check_output(["llvm-objdump", "--section-headers", dest], text=True)
            if "__mod_init_func" in sections:
                raise ValueError(f"unexpected eager constructor in {path.name}")
            if path == display:
                # The pinned generator verifies the complete compiled vtable before binding.
                objects.extend(abi_tools["build_legacy_display_bindings"](abi, dest, root, triple[9:]))
            if path == cpu:
                objects.extend(abi_tools["build_iogpu_accelerator_bindings"](
                    HERE / "diting-iogpu-24B156.json", root, triple[9:]))
            if path == touch:
                objects.extend(abi_tools["build_hid_device_bindings"](hid_abi, dest, root, triple[9:]))
            objects.append(dest)
        archive = root / "libRothkoRamMedia.a"
        subprocess.run(["llvm-ar", "rcs", archive, *objects], check=True)
        archive.replace(output)
    print(f"Built {output} (read-only UFS OS + SystemOS + AppOS RAM)")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for n in ("tree", "storage", "archive"):
        p.add_argument(n, type=Path)
    a = p.parse_args()
    build(a.tree.resolve(), a.storage.resolve(), a.archive.resolve())

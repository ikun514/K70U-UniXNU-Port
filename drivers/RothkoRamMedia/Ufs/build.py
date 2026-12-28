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
        cpp_record = record
        if (HERE / "UfsAnchor.h").is_file():
            sources += (HERE / "verified_root.c", HERE / "xnu_crypto.c")
            c_record = json.loads((obj.parents[1] / "osfmk/DEVELOPMENT/startup.o.json").read_text().strip().rstrip(","))
        for path in sources:
            record = c_record if path.suffix == ".c" else cpp_record
            dest = root / (path.stem + ".o")
            flags = ["-fno-lto", "-Wno-error=missing-designated-field-initializers"]
            if path.name == "BootFrame.cpp":
                for inc in ("pexpert", "osfmk"):
                    flags += ["-I", str(tree / ".cache/xnu-work" / inc)]
            if path == base:
                flags.append("-Wno-error=deprecated-declarations")
            cmd = compiler(record, path, dest, ["-I", str(root), "-I", str(HERE)], flags)
            if path in (base, HERE / "RothkoUfsMedia.cpp"):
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

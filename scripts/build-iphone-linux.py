#!/usr/bin/env python3
"""Isolated arm64e source build for the K70U. No IPSW, image packaging or phone I/O."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tomllib

ROOT = Path(__file__).resolve().parents[1]
PROFILE = "ios-27.2.1-24B156"
CORE = "988d8affbe863b62a4101cef5164b8acfd1e555e"


def git(repo, *args):
    return subprocess.check_output(["git", "-C", repo, *args])


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def verify_native(output):
    kernel = output / "kernel/kernel.macho"
    receipt = json.loads(kernel.with_suffix(".json").read_text())
    image = kernel.read_bytes()
    require(len(image) >= 32, "Truncated Mach-O header")
    magic, cpu, subtype, kind = struct.unpack_from("<4I", image)
    require((magic, cpu, subtype & 255, kind) == (0xfeedfacf, 0x100000c, 2, 2),
            "Expected arm64e MH_EXECUTE")
    digest = hashlib.sha256(image).hexdigest()
    expected = {"mode": "native-only", "format": "MH_EXECUTE",
                "candidate_bytes": len(image), "native_sha256": digest,
                "candidate_sha256": digest, "prelink_skipped": True,
                "kernelcache_kexts_added": False, "boot_verified": False}
    require(all(receipt.get(k) == v for k, v in expected.items()), "Kernel receipt mismatch")
    obj = output / "tree/build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837"
    require((obj / ".page-size-mode").read_text().strip() == "0", "Expected 4 KiB build")
    print(f"Native arm64e kernel only: {kernel} ({len(image)} bytes, sha256 {digest})")


def build(deps, work, jobs, prepare):
    pins = tomllib.loads((ROOT / "iphone-reference.toml").read_text(encoding="utf8"))
    revision = pins["iphone_reference"]["revision"]
    soc_revision = pins["source"]["mt6989"]["commit"]
    work.mkdir(parents=True, exist_ok=False)
    for name, rev in (("core", CORE), ("soc", soc_revision)):
        # Clone only tracked inputs. Never patch the developer's UniXNU checkout.
        checkout = work / name
        git(work, "init", "-q", checkout)
        git(checkout, "fetch", "-q", "--depth=1", (deps / name).as_uri(), rev)
        git(checkout, "checkout", "--quiet", "--detach", rev)
    core, device = work / "core", work / "phone"
    device.mkdir()
    for item in ("board.toml", "feeds.toml", "unixnu.lock"):
        shutil.copyfile(ROOT / item, device / item)
    for item in ("configs", "dts"):
        shutil.copytree(ROOT / item, device / item)
    # K70U supplies its own GIC/IPI implementation. Match the isolated catalog
    # to its startup header without importing other devices' display/sleep hooks.
    shutil.copytree(ROOT / "drivers/ArmCpu", device / "drivers/ArmCpu")
    catalog = core / "components.toml"
    original = catalog.read_text(encoding="utf8")
    shared = 'source_files = ["ArmCpu.cpp", "ArmCpuSleep.h"]'
    local = 'source_files = ["ArmCpu.cpp", "ArmCpuStartupPolicy.h"]'
    require(original.count(shared) == 1, "Unexpected ArmCpu component declaration")
    catalog.write_text(original.replace(shared, local), encoding="utf8")
    for item in ("profile.toml", "configs/ios.config", "patches/xnu/series"):
        name = f"os-profiles/{PROFILE}/{item}"
        target = device / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(git(deps / "diting", "show", f"{revision}:{name}"))
    subprocess.run([sys.executable, ROOT / "scripts/verify-rothko.py", "--profile",
                    device / pins["iphone_reference"]["path"]], check=True)
    # The reference project also carries SoC-specific changes. Take only its
    # compiler-target fixes for the shared Linux cross-compiler and SDK shims.
    for name in ("linux-profile-target", "linux-arm64e-fp-type-discrimination"):
        patch = git(deps / "diting", "show", f"{revision}:patches/tooling/{name}.patch")
        subprocess.run(["git", "apply", "--include=scripts/unixnu/kernel.py",
                        "--include=scripts/linux/prepare-xnu.py"], cwd=core, input=patch, check=True)
    args = ["-D", device, "--local-module", f"soc:mt6989={work / 'soc'}", "--out", work / "out"]
    cli = [sys.executable, core / "unixnu"]
    subprocess.run([*cli, "defconfig", "rothko_defconfig", *args], cwd=core, check=True)
    status = json.loads(subprocess.check_output([*cli, "status", "--json", *args], cwd=core))
    board = status["board"]
    require("root_match_volume_uuid" not in board["payload"]["adt"],
            "CPU-only ADT inherited a root volume selector")
    cpu = [m for m in status["modules"] if m["name"] == "ArmCpu" and m["kind"] == "driver"]
    require(len(cpu) == 1 and Path(cpu[0]["path"]) == device / "drivers/ArmCpu",
            "Expected the K70U CPU driver")
    xnu = [m["pin"] for m in status["modules"] if m["kind"] == "refer" and m["name"] == "xnu"]
    require(status["configured"] and board["os"]["name"] == PROFILE
            and board["arch"]["name"] == "arm64e" and board["ipsw"]["product"] == "iPhone18,2"
            and xnu == [pins["iphone_reference"]["xnu_revision"]]
            and len(status["patch_order"]) == 103, "Unexpected target or patch selection")
    (work / "status.json").write_text(json.dumps(status, indent=2), encoding="utf8")
    if prepare:
        print("Configured only. No kernel compiled.")
        return
    toolchain = Path(os.environ.get("UNIXNU_TOOLCHAIN", "/opt/unixnu-linux")).resolve()
    os.environ["UNIXNU_TOOLCHAIN"] = str(toolchain)
    os.environ["UNIXNU_SDK_BUILD"] = board["ipsw"]["build"]
    for name in ("scripts/check-diting-ptrauth-compiler.py", "tests/diting_ptrauth_null.c"):
        path = work / "probe" / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(git(deps / "diting", "show", f"{revision}:{name}"))
    probe = work / "probe/scripts/check-diting-ptrauth-compiler.py"
    subprocess.run([sys.executable, probe, "--clang", toolchain / "llvm/bin/clang",
                    "--out", work / "checks"], check=True)
    subprocess.run([*cli, "kernel", *args, "-j", str(jobs), "--skip-prelink"], cwd=core, check=True)
    (work / "submodules.txt").write_bytes(git(core, "submodule", "status"))
    verify_native(Path(status["output"]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("deps", type=Path, help="Directory containing core, soc and diting Git checkouts")
    parser.add_argument("work", type=Path, help="New output directory outside the device repository")
    parser.add_argument("-j", type=int, default=min(os.cpu_count() or 4, 16))
    parser.add_argument("--prepare-only", action="store_true")
    args = parser.parse_args()
    require(sys.platform == "linux", "Run on Linux with the UniXNU toolchain")
    require(args.j > 0, "Job count must be positive")
    require(not args.work.resolve().is_relative_to(ROOT), "Use a separate work directory")
    build(args.deps.resolve(), args.work.resolve(), args.j, args.prepare_only)

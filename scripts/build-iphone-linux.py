#!/usr/bin/env python3
"""Isolated arm64e source build for the K70U. No IPSW, image packaging or phone I/O."""
import argparse
import json
import os
import runpy
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import tomllib

ROOT = Path(__file__).resolve().parents[1]
MEDIA = runpy.run_path(str(ROOT / "scripts/entry/stage_verified.py"))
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
    expected = {"mode": "native-only", "format": "MH_EXECUTE",
                "candidate_bytes": len(image), "prelink_skipped": True,
                "kernelcache_kexts_added": False, "boot_verified": False}
    require(all(receipt.get(k) == v for k, v in expected.items()), "Kernel receipt mismatch")
    obj = output / "tree/build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837"
    require((obj / ".page-size-mode").read_text().strip() == "1", "Expected 16 KiB build")
    # Inspect actual C and assembly commands. The mode stamps precede compilation.
    for name in ("osfmk/DEVELOPMENT/start.o.json", "osfmk/DEVELOPMENT/startup.o.json",
                 "bsd/DEVELOPMENT/ubc_subr.o.json"):
        args = json.loads((obj / name).read_text().strip().rstrip(","))["arguments"]
        defines = {a[2:] for a in args if a.startswith("-D") and len(a) > 2}
        defines.update(v for k, v in zip(args, args[1:]) if k == "-D")
        require("XNU_ARM64_16K_PAGES=1" in defines and "ROTHKO_USER_VA43=1" not in defines,
                f"wrong page geometry for {name}")
        if name.endswith("ubc_subr.o.json"):
            require("XNU_NATIVE_CS_HASH_CACHE=0" in defines, "Expected native signature pages")
    print(f"Native arm64e kernel only: {kernel} ({len(image)} bytes)")


def patch_tools(core, diting, revision):
    # Diting targets core 519d802. Our 988d8af already imports sys and
    # conditionally adds the 16 KiB flag before constructing the make command.
    for name in ("linux-profile-target", "linux-arm64e-fp-type-discrimination",
                 "fileset-reference-role", "linux-kernel-linker", "kernel-extra-archive-dependencies"):
        patch = git(diting, "show", f"{revision}:patches/tooling/{name}.patch")
        if name == "linux-profile-target":
            patch = patch.replace(b" import fnmatch\n", b" import fnmatch\n import sys\n", 1)
            patch = patch.replace(b"+import sys\n+import shlex", b"+import shlex", 1)
        if name in ("linux-profile-target", "fileset-reference-role"):
            anchor = b"     args = ['make','-C',str(source),'build','SDKROOT=iphoneos',"
            require(patch.count(anchor) == 1, "unexpected RELEASE make invocation")
            patch = patch.replace(anchor, b"     if os.environ.get('XNU_ARM64_16K_PAGES') == '1':\n"
                                  b"         flags += ' -DXNU_ARM64_16K_PAGES=1'\n" + anchor)
        subprocess.run(["git", "apply", "--recount", "--include=scripts/unixnu/kernel.py",
                        "--include=scripts/linux/prepare-xnu.py", "--include=scripts/build-xnu-4k-baseline.sh",
                        "--include=scripts/build-fileset-release-reference.py"], cwd=core, input=patch, check=True)
    ref = (core / "scripts/build-fileset-release-reference.py").read_text()
    require(all(ref.count(flag) == 1 for flag in ("-DXNU_FILESET_REFERENCE=1", "-DXNU_ARM64_16K_PAGES=1",
                                                  "os.environ.get('UNIXNU_LTO_LD')")), "RELEASE flag drift")


def release_reference(core, args, jobs):
    # Use the same resolved profile and module pins, without calling build twice.
    sys.path.insert(0, str(core / "scripts"))
    from unixnu import cli, kernel, toolchain
    opts = cli.parser().parse_args(["build", "prelink", *map(str, args), "-j", str(jobs)])
    ctx = cli.Context(opts)
    modules = cli.feeds.resolve(ctx)
    with toolchain.environment(ctx):
        env = dict(os.environ, JOBS=str(jobs), ZERO_AR_DATE="1")
        env.update(kernel.linux_env(ctx))
        env.update(kernel.xnu_env(ctx))
        env.update(kernel.version_env(modules, ctx))
        require(env["DARWIN_TRIPLE"] == "arm64e-apple-ios27.2" and
                env.get("XNU_ARM64_16K_PAGES") == "1" and
                env.get("XNU_NATIVE_CS_HASH_CACHE") == "0", "reference target mismatch")
        subprocess.run([sys.executable, ctx.tree / "scripts/build-fileset-release-reference.py",
                        "--tree", ctx.tree, "--lto"], cwd=ctx.tree, env=env, check=True)
    ref = ctx.tree / "build/xnu/fileset-reference/mach.release.bcm2837.unstripped.noctf"
    with ref.open("rb") as f:
        magic, cpu, subtype, kind = struct.unpack("<4I", f.read(16))
    require((magic, cpu, subtype & 255, kind) == (0xfeedfacf, 0x100000c, 2, 2),
            "invalid RELEASE reference")
    print(f"RELEASE comparison kernel for offline prelink: {ref}")


def enable_appos_media(core, trace=False, wake=False, audit=False, trust=False, boot_frame=False, lab_ssh=False, low_log=False):
    """Compile the optional provider after the bootstrap pass has produced IOKit flags."""
    script = core / "scripts/build-xnu-4k-baseline.sh"
    source = script.read_text()
    flags = 'EXTRA_CFLAGS="$EXTRA_CFLAGS -DXNU_NATIVE_PAN=$NATIVE_PAN"'
    link = '  KERNEL_EXTRA_ARCHIVES="$KERNEL_EXTRA_ARCHIVES ${XNU_EXTRA_LD_ARCHIVES:-}"'
    require(source.count(flags) == source.count(link) == 1, "Unexpected XNU build hooks")
    source = source.replace(flags, flags + '\nEXTRA_CFLAGS="$EXTRA_CFLAGS -DROTHKO_APPOS_MEDIA=1"')
    if trace:
        source = source.replace(flags, flags + '\nEXTRA_CFLAGS="$EXTRA_CFLAGS -DROTHKO_BOOT_TRACE=1"')
    if audit or trust:
        source = source.replace(flags, flags + '\nEXTRA_CFLAGS="$EXTRA_CFLAGS -DROTHKO_AUDIT_ONLY=1"')
    if trust:
        source = source.replace(flags, flags + '\nEXTRA_CFLAGS="$EXTRA_CFLAGS -DROTHKO_OWNER_TRUST=1 -DROTHKO_24B156=1"')
        if not low_log:
            source = source.replace(flags, flags + '\nEXTRA_CFLAGS="$EXTRA_CFLAGS -DROTHKO_CACHE_TRACE=1"')
        if boot_frame:
            source = source.replace(flags, flags + '\nEXTRA_CFLAGS="$EXTRA_CFLAGS -DROTHKO_N12=1"')
    if lab_ssh:
        source = source.replace(flags, flags + '\nEXTRA_CFLAGS="$EXTRA_CFLAGS -DROTHKO_SSH_ADDON=1"')
    if boot_frame:
        arch = 'start.o_SFLAGS_ADD=-DXNU_NATIVE_ARCH_TIMER=$NATIVE_ARCH_TIMER'
        require(trust and source.count(arch) == 1, "unexpected arm64 start flags")
        source = source.replace(arch, arch + ' -DROTHKO_DSI_HANDOFF=1')
    if wake:
        source = source.replace(flags, flags + '\nEXTRA_CFLAGS="$EXTRA_CFLAGS -DROTHKO_WAKE_TRACE=1"')
    script.write_text(source.replace(link, '''  MEDIA="$ROOT/build/rothko-media/libRothkoRamMedia.a"
  python3 "$ROTHKO_MEDIA_BUILDER" "$ROOT" "$ROOT/refer/IOStorageFamily" "$MEDIA"
  KERNEL_EXTRA_ARCHIVES="$KERNEL_EXTRA_ARCHIVES -Wl,-force_load,$MEDIA"
  KERNEL_ARCHIVE_DEPENDENCIES="$KERNEL_ARCHIVE_DEPENDENCIES $MEDIA"
''' + link))


def stage_mobile(target, donor, revision, cpu_compositor=False):
    """Use only the pinned 24B156 interface generator, never the donor SoC backend."""
    for name in ("scripts/build-diting-ios27-drivers.py", "configs/legacy-display-24B156.json"):
        (target / Path(name).name).write_bytes(git(donor, "show", f"{revision}:{name}"))
    for source in ("RothkoRamMedia/NativeLegacyDisplay.cpp", "RothkoRamMedia/RothkoSwap.h",
                   "NativeMobileDisplay/NativeLegacyRequest.h", "NativeKeyStoreEvents/NativeKeyStoreEvents.cpp"):
        shutil.copyfile(ROOT / "drivers" / source, target / Path(source).name)
    if cpu_compositor:
        manifest = git(donor, "show", f"{revision}:configs/diting-iogpu-24B156.json")
        spec = json.loads(manifest)
        require(spec["guest"] == "24B156" and spec["instance_bytes"] == 136 and
                spec["virtual_entries"] == 168 and spec["operational_overrides"] == [],
                "Unexpected IOAcceleratorES layout")
        (target / "diting-iogpu-24B156.json").write_bytes(manifest)
        shutil.copyfile(ROOT / "drivers/RothkoRamMedia/RothkoCPUDisplay.cpp", target / "RothkoCPUDisplay.cpp")
    with (target / "UfsConfig.h").open("a", encoding="ascii") as flags:
        if cpu_compositor:
            flags.write("#define ROTHKO_CPU_COMPOSITOR 1\n")
        flags.write("#define ROTHKO_MOBILE_DISPLAY 1\n")


def trace_builder(work, anchor=None, g1=False, probe_io=False, matching=None):
    return MEDIA["stage"](work / "trace-media", anchor, g1, probe_io, matching)


def refresh_inputs(staged, work):
    # Only the wrapper-owned inputs are refreshed. Keep the CLI's entire out/
    # tree, including XNU timestamps, object files and locally fetched feeds.
    previous = json.loads((work / "status.json").read_text(encoding="utf8"))
    require(previous["name"] == "rothko" and previous["board"]["os"]["name"] == PROFILE
            and Path(previous["output"]).resolve() == work / "out/rothko" / PROFILE / "rothko",
            "Not a matching K70U iPhone workspace")
    for name in ("core", "soc", "phone", "trace-media", "out"):
        target = work / name
        require(target.is_dir() and not target.is_symlink(), f"Bad build directory: {target}")
    # The XNU makefiles can reuse objects across CFLAG changes. Refuse a
    # mixed build when switching diagnostic profiles in an existing tree.
    hook = Path("core/scripts/build-xnu-4k-baseline.sh")
    for flag in ("ROTHKO_24B156", "ROTHKO_N12", "ROTHKO_CACHE_TRACE", "ROTHKO_USER_VA43"):
        token = "-D" + flag + "=1"
        require((token in (staged / hook).read_text()) == (token in (work / hook).read_text()),
                f"{flag} changed, use a separate work directory")
    for name in ("core", "soc"):
        require(git(staged / name, "rev-parse", "HEAD") == git(work / name, "rev-parse", "HEAD"),
                "Source pin changed, use a new work directory")
    # Do not delete files from an existing checkout. Reject stale device
    # inputs rather than allowing removed sources to enter the next build.
    for name in ("phone", "trace-media"):
        for path in (work / name).rglob("*"):
            if path.is_file() and "__pycache__" not in path.parts:
                require((staged / path.relative_to(work)).is_file(), f"Stale staged input: {path}")
    for name in ("core", "phone", "trace-media"):
        subprocess.run(["rsync", "-rlpc", "--exclude=/.git", "--exclude=__pycache__",
                        str(staged / name) + "/", str(work / name) + "/"], check=True)
    os.environ["ROTHKO_MEDIA_BUILDER"] = str(work / "trace-media" / "build.py")


def build(deps, work, jobs, prepare, reference, appos_media=False, trace=False, anchor=None, g1=False, probe_io=False, matching=None, crypto="source", ram_var=None, fast_reset=False, graphics_seconds=None, boot_frame=False, mobile_display=False, cpu_compositor=False, incremental=False, focal_probe=False, focal_start=False, focal_hid=False, lab_transport_probe=False, lab_acm=False, live_acm=False, lab_g3=False, small_reads=False, ram_var_mib=128, lab_g4_x2=False, lab_ecm=False, lab_ip=False, lab_varstore=False, lab_meters=False, lab_gpueb=False, lab_gpu_id=False, lab_csf=None, lab_as0=False, lab_mcu=False, lab_compute=False, lab_gpu_hold=False, lab_display_ab=False, lab_ssh=None, lab_keys=False, lab_backlight=False, lab_low_log=False, lab_core_sample=False, lab_offscreen=False, lab_cpu_step=False, lab_ram_sweep=False, lab_gpu_tile=False, lab_gpu_air=False, lab_cpu_all=False, lab_gpu_release=False, lab_cpu_mid_900=False, lab_gpu_pair=False, lab_gpu_blend=False, lab_gpu_surface=False, lab_gpu_stream=False, lab_damage=False, lab_gpu_over=False, lab_gpu_client=False, lab_gpu_band=False, lab_gpu_all_cores=False, lab_gpu_recycle=False, lab_mali_csf=False, lab_mali_live=False, lab_mali_metal=False, resident=False, lab_timed_return=False, lab_swipe=False):
    # Rehearse the full first boot in sparse RAM with no UFS write backend.
    ram_full = (ram_var_mib == 4096 and not lab_varstore and ram_var and live_acm and
                lab_g4_x2 and lab_ssh and lab_low_log and lab_ip and fast_reset and
                graphics_seconds == 180 and not resident)
    if lab_swipe:
        require(lab_timed_return and lab_mali_metal and focal_hid and live_acm,
                "--lab-swipe needs timed return, Metal, focal HID and live ACM")
    if lab_timed_return:
        require(resident and ram_var_mib == 262144 and lab_ssh and lab_ecm and fast_reset,
                "--lab-timed-return needs --resident, dedicated Data, USB SSH/ECM and --fast-reset")
    if lab_mali_metal:
        require(lab_mali_live, "--lab-mali-metal requires --lab-mali-live")
    if resident:
        require(lab_varstore and lab_low_log and lab_keys and lab_backlight and graphics_seconds == 180,
                "--resident needs persistent Data, low logging, keys, backlight and a 180 s startup check")
        require(not any((lab_compute, lab_offscreen, lab_ram_sweep, lab_cpu_step, lab_display_ab,
                         lab_gpu_hold, lab_gpu_release)) and (not lab_gpu_id or lab_mali_live),
                "--resident excludes stress tests and unmanaged GPU power trials")
    if lab_mali_live:
        require(lab_mali_csf and lab_mcu and lab_ssh and lab_low_log and lab_ecm and lab_ip and (lab_varstore or ram_full),
                "--lab-mali-live requires --lab-mali-csf, --lab-mcu, --lab-ssh, --lab-low-log, --lab-ecm, --lab-ip and persistent or 4 GiB rehearsal Data")
        require(not any((lab_compute, lab_offscreen, lab_gpu_tile, lab_gpu_release, lab_gpu_client, lab_gpu_hold)),
                "--lab-mali-live requires exclusive GPU ownership (no lab_compute/tile/release/client/hold)")
    if lab_mali_csf:
        require(cpu_compositor, "--lab-mali-csf requires --cpu-compositor")
    if lab_gpu_recycle:
        require(lab_gpu_band, "--lab-gpu-recycle requires --lab-gpu-band")
    if lab_gpu_all_cores:
        require(lab_gpu_band, "--lab-gpu-all-cores requires --lab-gpu-band")
    if lab_gpu_band:
        require(lab_gpu_over, "--lab-gpu-band requires --lab-gpu-over")
    if lab_gpu_client:
        require(lab_gpu_blend and not lab_gpu_surface and not lab_gpu_over and not lab_gpu_stream,
                "--lab-gpu-client needs the paired blend without any surface or stream mode")
    if lab_gpu_over:
        require(lab_gpu_stream, "--lab-gpu-over requires --lab-gpu-stream")
    if lab_gpu_stream:
        require(lab_gpu_surface, "--lab-gpu-stream requires --lab-gpu-surface")
    if lab_gpu_surface:
        require(lab_gpu_blend, "--lab-gpu-surface requires --lab-gpu-blend")
    if lab_gpu_blend:
        require(lab_gpu_pair, "--lab-gpu-blend requires --lab-gpu-pair")
    if lab_gpu_pair:
        require(lab_gpu_release, "--lab-gpu-pair requires --lab-gpu-release")
    if lab_gpu_release:
        require(lab_gpu_air and not lab_gpu_hold and lab_low_log and lab_ecm
                and fast_reset and graphics_seconds == 120,
                "--lab-gpu-release needs the 120 s low-log AIR tile with ECM and no hold")
    if lab_cpu_mid_900:
        require(lab_cpu_all, "--lab-cpu-mid-900 needs --lab-cpu-all")
    if lab_cpu_all:
        require(lab_cpu_step and lab_low_log and lab_ecm,
                "--lab-cpu-all needs --lab-cpu-step, --lab-low-log and --lab-ecm")
    if lab_gpu_air:
        require(lab_gpu_tile, "--lab-gpu-air requires --lab-gpu-tile")
    if lab_gpu_tile:
        require(lab_offscreen and (lab_gpu_hold or lab_gpu_release) and not lab_display_ab and cpu_compositor,
                "--lab-gpu-tile needs held or guarded-release offscreen compute and the direct CPU compositor")
    if lab_ram_sweep:
        require(lab_ecm and lab_core_sample and lab_low_log and graphics_seconds == 120,
                "--lab-ram-sweep needs the 120 s low-log ECM core sample")
    if lab_cpu_step:
        require(lab_core_sample and graphics_seconds == 120,
                "--lab-cpu-step needs a 120 s core sample")
    if lab_core_sample:
        require(lab_meters and fast_reset and graphics_seconds,
                "--lab-core-sample needs timed lab meters")
    if lab_low_log:
        require(matching == "trust" and fast_reset and graphics_seconds and cpu_compositor,
                "--lab-low-log needs the timed 24B156 owner CPU display")
    if lab_backlight:
        require(cpu_compositor and lab_ecm and fast_reset, "--lab-backlight requires timed N12 display and USB ECM")
    if lab_keys:
        require(focal_hid and fast_reset, "--lab-keys requires the timed FT3683 HID profile")
    if lab_ssh:
        require(lab_ip and (lab_varstore or ram_full) and fast_reset,
                "--lab-ssh needs USB IP and persistent or 4 GiB rehearsal Data")
        owner_blob = lab_ssh.read_bytes()
        owner_count = int.from_bytes(owner_blob[8:12], "little")
        with_metal = lab_mali_metal and owner_count == 8
        with_over = lab_gpu_client and owner_count == 7
        with_mali = lab_mali_live and owner_count in (7, 8)
        require(not lab_mali_metal or with_metal, "--lab-mali-metal requires an 8-file owner package")
        owner = runpy.run_path(str(ROOT / "kits/rothko/ssh/package.py"))
        owner_hashes = owner["validate"](
            owner_blob, with_over=with_over, with_mali=with_mali, with_metal=with_metal)
        want_hashes = 3 + int(with_over or with_mali) + (2 if with_metal else 0)
        require(len(owner_hashes) == want_hashes and all(len(bytes.fromhex(h)) == 20 for h in owner_hashes),
                "unexpected owner module identities")
    if lab_damage:
        require(fast_reset and cpu_compositor and not lab_display_ab,
                "--lab-damage requires timed CPU scanout without --lab-display-ab")
    if lab_display_ab:
        require(fast_reset and cpu_compositor, "--lab-display-ab needs the timed CPU compositor")
    if lab_offscreen:
        require(lab_compute, "--lab-offscreen requires --lab-compute")
    if lab_gpu_hold:
        require(lab_compute and fast_reset and graphics_seconds,
                "--lab-gpu-hold requires --lab-compute and a timed fast reset")
    if lab_compute:
        require(lab_mcu, "--lab-compute requires --lab-mcu")
    if lab_mcu:
        require(lab_as0, "--lab-mcu requires --lab-as0")
    if lab_as0:
        require(lab_csf, "--lab-as0 requires --lab-csf")
    if lab_csf:
        require(lab_gpu_id, "--lab-csf requires --lab-gpu-id")
        csf = lab_csf.read_bytes()
        inspect = runpy.run_path(str(ROOT / "scripts/entry/csf_inventory.py"))["inspect"]
        major, minor, _, sections = inspect(csf)
        require((major, minor, len(csf), len(sections)) == (0, 3, 303104, 9),
                "expected K70U CSF 0.3")
    if lab_gpu_id:
        require(lab_gpueb, "--lab-gpu-id requires --lab-gpueb")
    if lab_gpueb:
        require(lab_meters, "--lab-gpueb requires --lab-meters")
    if lab_meters:
        require(lab_ecm, "--lab-meters requires --lab-ecm")
    if lab_ip:
        require(lab_ecm, "--lab-ip requires --lab-ecm")
    require(ram_var_mib != 4096 or lab_varstore or ram_full,
            "4096 MiB needs --lab-varstore or the 180 s sparse RAM owner profile")
    dedicated = ram_var_mib == 262144
    require(not dedicated or (lab_varstore and fast_reset),
            "--lab-dedicated-data requires --lab-varstore and --fast-reset")
    if lab_varstore:
        require(ram_var and live_acm and lab_g4_x2 and ram_var_mib in (2048, 4096, 262144),
                "--lab-varstore requires G4 lab, live ACM and a supported Data layout")
    if lab_ecm:
        require(live_acm and cpu_compositor and boot_frame,
                "--lab-ecm requires live ACM and the CPU display path")
    lab_g3 = lab_g3 or lab_g4_x2
    if small_reads:
        require(cpu_compositor and lab_g3 and live_acm,
                "--small-reads requires the timed G3 live ACM compositor profile")
    if live_acm:
        require(lab_acm and graphics_seconds and graphics_seconds <= 300,
                "--live-acm requires --lab-acm and a timed window up to 300 seconds")
    if lab_g3:
        require(lab_transport_probe and graphics_seconds and graphics_seconds <= 300,
                "--lab-g3 requires --lab-transport-probe and a timed window up to 300 seconds")
    if lab_acm:
        require(lab_transport_probe, "--lab-acm requires --lab-transport-probe")
    if lab_transport_probe:
        require(fast_reset and g1 and matching == "trust",
                "--lab-transport-probe requires F44 G1 and guarded reset")
    if cpu_compositor:
        require(mobile_display, "--cpu-compositor requires --mobile-display")
    if mobile_display:
        require(boot_frame and fast_reset and ram_var and matching == "trust",
                "--mobile-display requires the timed F44 RAM Data boot frame")
    if boot_frame:
        require(graphics_seconds is not None, "--boot-frame requires timed graphics sampling")
    if focal_hid:
        require(focal_start, "--focal-hid requires --focal-start")
    if focal_start:
        require(focal_probe, "--focal-start requires --focal-probe")
    if focal_probe:
        require(cpu_compositor and graphics_seconds and graphics_seconds >= 55,
                "--focal-probe requires a timed CPU compositor build")
    if graphics_seconds is not None:
        require(fast_reset and 5 <= graphics_seconds <= (420 if cpu_compositor else 55 if mobile_display else 30),
                "--graphics-seconds requires --fast-reset and 5..30 seconds (55 with --mobile-display, 420 with --cpu-compositor)")
    if fast_reset:
        require(ram_var and matching == "trust" and crypto == "source",
                "fast reset requires --trust-media with --ram-var and source crypto")
    if ram_var:
        require(matching == "trust" and crypto == "source", "RAM Data requires source --trust-media")
    trace = trace or anchor is not None
    pins = tomllib.loads((ROOT / "iphone-reference.toml").read_text(encoding="utf8"))
    revision = pins["iphone_reference"]["revision"]
    soc_revision = pins["source"]["mt6989"]["commit"]
    if incremental:
        require(matching == "trust" and ram_var and fast_reset and cpu_compositor and crypto == "source",
                "--incremental requires the existing F45s/F46 owner-trust build profile")
        cached = work
        staging = tempfile.TemporaryDirectory(prefix=".k70u-inputs-", dir=work)
        work = Path(staging.name) / "inputs"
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
    shutil.copytree(ROOT / "patches/xnu/ios27", device / "patches/xnu/ios27")
    shutil.copyfile(ROOT / "patches/xnu/series", device / "patches/xnu/series")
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
    patch_tools(core, deps / "diting", revision)
    if appos_media or trace:
        builder = trace_builder(work, anchor, g1, probe_io, matching) if trace else ROOT / "drivers/RothkoRamMedia/build.py"
        if ram_var and not dedicated:
            MEDIA["ram_var"](builder.parent, ram_var_mib)
        if fast_reset:
            with (builder.parent / "UfsConfig.h").open("a", encoding="ascii") as flags:
                flags.write("#define ROTHKO_FAST_RESET 1\n")
                if resident:
                    flags.write("#define ROTHKO_RESIDENT 1\n")
                if lab_timed_return:
                    flags.write("#define ROTHKO_LAB_TIMED_RETURN 1\n")
                if lab_low_log:
                    flags.write("#define ROTHKO_LOW_LOG 1\n")
                if lab_backlight:
                    flags.write("#define ROTHKO_LAB_BACKLIGHT 1\n")
                if lab_damage:
                    flags.write("#define ROTHKO_LAB_DAMAGE 1\n")
                if lab_display_ab:
                    flags.write("#define ROTHKO_DISPLAY_AB 1\n")
                if lab_transport_probe:
                    flags.write("#define ROTHKO_TRANSPORT_PROBE 1\n")
                    shutil.copyfile(ROOT / "drivers/RothkoRamMedia/Ufs/Mtu3Probe.h", builder.parent / "Mtu3Probe.h")
                if small_reads:
                    flags.write("#define ROTHKO_SMALL_READS 1\n")
                # Keep the staged file set stable when disabling the G3 cache.
                if lab_g3:
                    shutil.copyfile(ROOT / "drivers/RothkoRamMedia/Ufs/SmallReadCache.h",
                                    builder.parent / "SmallReadCache.h")
                    flags.write("#define ROTHKO_LAB_G3 1\n")
                if lab_g4_x2:
                    flags.write("#define ROTHKO_LAB_G4_X2 1\n")
                if live_acm:
                    flags.write("#define ROTHKO_LIVE_ACM 1\n")
                if lab_varstore:
                    flags.write("#define ROTHKO_VARSTORE 1\n")
                    if dedicated:
                        flags.write("#define ROTHKO_DEDICATED_DATA 1\n#define ROTHKO_VAR_BYTES 274877906944ULL\n")
                    shutil.copyfile(ROOT / "drivers/RothkoRamMedia/Ufs/VarStore.h", builder.parent / "VarStore.h")
                if lab_meters:
                    flags.write("#define ROTHKO_LAB_METERS 1\n")
                    if lab_core_sample:
                        flags.write("#define ROTHKO_LAB_CORE_SAMPLE 1\n")
                    if lab_ram_sweep:
                        flags.write("#define ROTHKO_LAB_RAM_SWEEP 1\n")
                    if lab_cpu_step:
                        flags.write("#define ROTHKO_LAB_CPU_STEP 1\n")
                        if lab_cpu_all:
                            flags.write("#define ROTHKO_LAB_CPU_ALL 1\n")
                            if lab_cpu_mid_900:
                                flags.write("#define ROTHKO_LAB_CPU_MID_900 1\n")
                        shutil.copyfile(ROOT / "kits/rothko/CpuStep.h", builder.parent / "CpuStep.h")
                    if lab_gpu_id:
                        flags.write("#define ROTHKO_LAB_GPU_ID 1\n")
                    if lab_csf:
                        flags.write("#define ROTHKO_LAB_CSF 1\n")
                        if lab_as0:
                            flags.write("#define ROTHKO_LAB_AS0 1\n")
                            shutil.copyfile(ROOT / "kits/rothko/CsfAs0.h", builder.parent / "CsfAs0.h")
                            if lab_mcu:
                                flags.write("#define ROTHKO_LAB_MCU 1\n")
                                for name in ("CsfInterface.h", "CsfShutdown.h"):
                                    shutil.copyfile(ROOT / "kits/rothko" / name, builder.parent / name)
                                if lab_compute:
                                    flags.write("#define ROTHKO_LAB_COMPUTE 1\n")
                                    if lab_offscreen:
                                        flags.write("#define ROTHKO_LAB_OFFSCREEN 1\n")
                                    if lab_gpu_tile:
                                        flags.write("#define ROTHKO_LAB_GPU_TILE 1\n")
                                        shutil.copyfile(ROOT / "kits/rothko/ScanoutTile.h", builder.parent / "ScanoutTile.h")
                                        if lab_gpu_air:
                                            flags.write("#define ROTHKO_LAB_GPU_AIR 1\n")
                                            shutil.copyfile(ROOT / "kits/rothko/CsfAir.h", builder.parent / "CsfAir.h")
                                    if lab_gpu_pair:
                                        flags.write("#define ROTHKO_LAB_GPU_PAIR 1\n")
                                        if lab_gpu_blend:
                                            flags.write("#define ROTHKO_LAB_GPU_BLEND 1\n")
                                            shutil.copyfile(ROOT / "kits/rothko/CsfBlend.h", builder.parent / "CsfBlend.h")
                                            if lab_gpu_surface:
                                                flags.write("#define ROTHKO_LAB_GPU_SURFACE 1\n")
                                                shutil.copyfile(ROOT / "kits/rothko/SurfaceTile.h", builder.parent / "SurfaceTile.h")
                                                if lab_gpu_stream:
                                                    flags.write("#define ROTHKO_LAB_GPU_STREAM 1\n")
                                                    if lab_gpu_over:
                                                        flags.write("#define ROTHKO_LAB_GPU_OVER 1\n")
                                                        if lab_gpu_band:
                                                            flags.write("#define ROTHKO_LAB_GPU_BAND 1\n")
                                                            if lab_gpu_recycle:
                                                                flags.write("#define ROTHKO_LAB_GPU_RECYCLE 1\n")
                                                            if lab_gpu_all_cores:
                                                                flags.write("#define ROTHKO_LAB_GPU_ALL_CORES 1\n")
                                                        for name in ("CsfBand.h" if lab_gpu_band else "CsfOver.h", "OverTile.h"):
                                                            shutil.copyfile(ROOT / "kits/rothko" / name, builder.parent / name)
                                                    shutil.copyfile(ROOT / "kits/rothko/CsfStream.h", builder.parent / "CsfStream.h")
                                    if lab_gpu_client:
                                        flags.write("#define ROTHKO_LAB_GPU_CLIENT 1\n#define ROTHKO_LAB_GPU_OVER 1\n")
                                        for name in ("CsfOver.h", "OverTile.h"):
                                            shutil.copyfile(ROOT / "kits/rothko" / name, builder.parent / name)
                                        metal = builder.parent / "metal"
                                        metal.mkdir(exist_ok=True)
                                        for name in ("OverQueue.h", "OverExternal.h", "OverCommand.h", "OverWire.h"):
                                            shutil.copyfile(ROOT / "kits/rothko/metal" / name, metal / name)
                                        shutil.copyfile(ROOT / "drivers/RothkoRamMedia/RothkoOverService.h",
                                                        builder.parent / "RothkoOverService.h")
                                    if lab_gpu_release:
                                        flags.write("#define ROTHKO_LAB_GPU_RELEASE 1\n")
                                        shutil.copyfile(ROOT / "kits/rothko/GpuCapture.h", builder.parent / "GpuCapture.h")
                                    if lab_gpu_hold:
                                        flags.write("#define ROTHKO_LAB_GPU_HOLD 1\n")
                                    for name in ("CsfCompute.h", "CsfSubmit.h"):
                                        shutil.copyfile(ROOT / "kits/rothko" / name, builder.parent / name)
                        for name in ("CsfLayout.h", "CsfTables.h", "CsfArena.h"):
                            shutil.copyfile(ROOT / "kits/rothko" / name, builder.parent / name)
                        # Only the private staging directory receives firmware bytes.
                        with (builder.parent / "CsfBytes.inc").open("xb") as out:
                            for pos in range(0, len(csf), 32):
                                out.write(("".join(f"{v}," for v in csf[pos:pos+32]) + "\n").encode())
                    if lab_gpueb:
                        flags.write("#define ROTHKO_LAB_GPUEB 1\n")
                    for header in ("BoardMeters.h", "Gpueb.h"):
                        shutil.copyfile(ROOT / "kits/rothko" / header, builder.parent / header)
                if lab_ssh:
                    flags.write("#define ROTHKO_USB_SERVER 1\n")
                    owner_files = 8 if with_metal else (7 if (with_over or with_mali) else 6)
                    flags.write(f"#define ROTHKO_OWNER_FILES {owner_files}\n")
                    if with_metal:
                        flags.write('#define ROTHKO_METAL_SOURCE "' + owner["metal_source"]() + '"\n')
                    with (builder.parent / "UsbOwner.inc").open("xb") as out:
                        for pos in range(0, len(owner_blob), 32):
                            out.write(("".join(f"{v}," for v in owner_blob[pos:pos+32]) + "\n").encode())
                    with (builder.parent / "UsbSshAllow.inc").open("x", encoding="ascii") as out:
                        allow_list = owner_hashes[:2] + ([owner_hashes[3]] if with_mali else []) + ([owner_hashes[4]] if with_metal else [])
                        for h in allow_list:
                            raw = bytes.fromhex(h)
                            out.write("{" + ",".join(str(b) for b in raw) + "},\n")
                if lab_ip:
                    flags.write("#define ROTHKO_LAB_IP 1\n")
                    shutil.copyfile(ROOT / "drivers/RothkoRamMedia/Ufs/UsbNetwork.c", builder.parent / "UsbNetwork.c")
                if lab_ecm:
                    flags.write("#define ROTHKO_LAB_ECM 1\n")
                    shutil.copyfile(ROOT / "drivers/RothkoRamMedia/Ufs/Mtu3Ecm.h",
                                    builder.parent / "Mtu3Ecm.h")
                if lab_acm:
                    flags.write("#define ROTHKO_LAB_ACM 1\n")
                    for name in ("Mtu3Log.h", "Mtu3Acm.h"):
                        shutil.copyfile(ROOT / "drivers/RothkoRamMedia/Ufs" / name, builder.parent / name)
                if graphics_seconds is not None:
                    flags.write(f"#define ROTHKO_GRAPHICS_SECONDS {graphics_seconds}\n")
                if boot_frame:
                    flags.write("#define ROTHKO_BOOT_FRAME 1\n")
                    for name in ("BootFrame.cpp", "RothkoPanel.h", "RothkoFp16Srgb.h"):
                        shutil.copyfile(ROOT / "drivers/RothkoRamMedia" / name, builder.parent / name)
        if focal_probe:
            shutil.copyfile(ROOT / "kits/rothko/FocalTechSPI.h", builder.parent / "FocalTechSPI.h")
            with (builder.parent / "UfsConfig.h").open("a", encoding="ascii") as flags:
                flags.write("#define ROTHKO_FOCAL_PROBE 1\n")
                if focal_start:
                    flags.write("#define ROTHKO_FOCAL_START 1\n")
        if focal_hid:
            # Keep the staged header set stable when switching to a
            # maintenance image. Only the explicit lab define enables it.
            shutil.copyfile(ROOT / "kits/rothko/LabSwipe.h", builder.parent / "LabSwipe.h")
            if lab_swipe:
                with (builder.parent / "UfsConfig.h").open("a", encoding="ascii") as flags:
                    flags.write("#define ROTHKO_LAB_SWIPE 1\n")
            for name in ("FocalTechStream.h", "FocalTechReport.h"):
                shutil.copyfile(ROOT / "kits/rothko" / name, builder.parent / name)
            shutil.copyfile(ROOT / "drivers/RothkoRamMedia/RothkoTouch.cpp", builder.parent / "RothkoTouch.cpp")
            abi = "hid-device-24B156.json"
            (builder.parent / abi).write_bytes(git(deps / "diting", "show", f"{revision}:configs/{abi}"))
            with (builder.parent / "UfsConfig.h").open("a", encoding="ascii") as flags:
                flags.write("#define ROTHKO_FOCAL_HID 1\n")
                if lab_keys:
                    flags.write("#define ROTHKO_LAB_KEYS 1\n")
                    shutil.copyfile(ROOT / "kits/rothko/BoardKeys.h", builder.parent / "BoardKeys.h")
        if mobile_display:
            stage_mobile(builder.parent, deps / "diting", revision, cpu_compositor)
        if lab_mali_csf:
            for name in ("RothkoMaliCsfABI.h", "RothkoMaliCsfLpae.h", "RothkoMaliCsfLpae.c",
                         "RothkoMaliCsfKmd.h", "RothkoMaliCsfKmd.c",
                         "RothkoMaliCsfDispatch.h", "RothkoMaliCsfDispatch.c",
                         "RothkoMaliCsfSlot.h", "RothkoMaliCsfSync.h",
                         "RothkoMaliCsfFence.h", "RothkoMaliCsfService.h"):
                shutil.copyfile(ROOT / "drivers/RothkoMaliCsf" / name, builder.parent / name)
            with (builder.parent / "UfsConfig.h").open("a", encoding="ascii") as flags:
                flags.write("#define ROTHKO_LAB_MALI_CSF 1\n")
                if lab_mali_live:
                    flags.write("#define ROTHKO_LAB_MALI_LIVE 1\n")
                if lab_mali_metal:
                    flags.write("#define ROTHKO_LAB_MALI_METAL 1\n")
        os.environ["ROTHKO_MEDIA_BUILDER"] = str(builder)
        enable_appos_media(core, trace, matching in ("wake", "trust"), matching == "audit", matching == "trust", boot_frame, bool(lab_ssh), lab_low_log)
    if matching in ("audit", "trust"):
        require(crypto in ("source", "prelinked") and anchor and g1 and probe_io, "invalid audit input")
        trust_val = "y" if matching == "trust" else "n"
        # Use the actual source driver and its XNU crypto adapter. No fixture archive.
        with (device / "configs/rothko_defconfig").open("a") as config:
            config.write(f'\nCONFIG_XNU_CRYPTO_BOOTSTRAP="{crypto}"\n'
                         "CONFIG_XNU_SOURCE_STORAGE=y\nCONFIG_XNU_OWNER_ROOT_AUDIT=y\n"
                         f"CONFIG_XNU_OWNER_ROOT_TRUST={trust_val}\nCONFIG_XNU_VERIFIED_ROOT_PROBE=n\n")
    if incremental:
        refresh_inputs(work, cached)
        staging.cleanup()
        work = cached
        core, device = work / "core", work / "phone"
    args = ["-D", device, "--local-module", f"soc:mt6989={work / 'soc'}", "--out", work / "out"]
    cli = [sys.executable, core / "unixnu"]
    subprocess.run([*cli, "defconfig", "rothko_defconfig", *args], cwd=core, check=True)
    status = json.loads(subprocess.check_output([*cli, "status", "--json", *args], cwd=core))
    if matching in ("audit", "trust"):
        sys.path.insert(0, str(core / "scripts"))
        from unixnu import cli as api, kernel
        ctx = api.Context(api.parser().parse_args(["build", "prelink", *map(str, args)]))
        env = kernel.xnu_env(ctx)
        trust_env = "1" if matching == "trust" else "0"
        expected = {"ARM64_16K_PAGES":"1", "NATIVE_CS_HASH_CACHE":"0",
                    "SOURCE_STORAGE":"1", "SOURCE_CORECRYPTO14":"1", "CRYPTO_BOOTSTRAP":crypto,
                    "VERIFIED_ROOT_PROBE":"0", "OWNER_ROOT_AUDIT":"1", "OWNER_ROOT_TRUST":trust_env}
        require(all(env.get("XNU_"+k) == v for k,v in expected.items()), "invalid resolved audit flags")
        print(f"{'F44 owner-trust' if matching == 'trust' else 'F42 audit-only'} flags:", expected, flush=True)
    board = status["board"]
    require("root_match_volume_uuid" not in board["payload"]["adt"],
            "CPU-only ADT inherited a root volume selector")
    cpu = [m for m in status["modules"] if m["name"] == "ArmCpu" and m["kind"] == "driver"]
    require(len(cpu) == 1 and Path(cpu[0]["path"]) == device / "drivers/ArmCpu",
            "Expected the K70U CPU driver")
    xnu = [m["pin"] for m in status["modules"] if m["kind"] == "refer" and m["name"] == "xnu"]
    require(status["configured"] and board["os"]["name"] == PROFILE
            and board["arch"]["name"] == "arm64e" and board["ipsw"]["product"] == "iPhone18,2"
            and xnu == [pins["iphone_reference"]["xnu_revision"]], "Unexpected target")
    resolver = runpy.run_path(str(ROOT / "scripts/resolve-iphone.py"))
    resolver["validate_patches"](status["patch_order"], core, device)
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
    if appos_media or trace:
        image = Path(status["output"]) / "kernel/kernel.macho"
        names = subprocess.check_output(["llvm-nm", "-j", image], text=True).splitlines()
        require(any("rothkoStartRamMedia" in name for name in names) and
                any("RothkoRamMedia16doAsyncReadWrite" in name for name in names),
                "Missing read-only memory transport in linked kernel")
        if lab_low_log:
            needed = {"_rothkoSecondaryHandoff", "_rothkoReadFailure", "_rothkoServiceSnapshot",
                      "_rothkoCacheRead", "_rothkoEventReturn"}
            require(needed.issubset(names) and "_rothko_display_wait" not in names
                    and "_rothko_thread_sample" not in names, "mixed low-log objects")
        if trace:
            require("_rothkoTrace35" in names and b"ROOTAUTH_RO_ALLOW" not in image.read_bytes(),
                    "Unexpected diagnostic kernel")
            if anchor:
                label = MEDIA["profile"](anchor, g1, probe_io, matching)
                require({"_vr_open", "_vr_verify_block", "_vr_xnu_crypto"}.issubset(names)
                        and f"K70U-{label}:VROK!!".encode() in image.read_bytes(),
                        "missing signed UFS filter")
    if matching in ("audit", "trust"):
        req = {"_native_verified_block_root_authorized", "_rothkoMountedReadOnly",
               "_native_owner_root_checkpoint", "_rothkoSystemOsEvidence"}
        if matching == "trust":
            req.add("_native_owner_root_accepted_checkpoint")
        require(req.issubset(names), "missing mounted-device audit/trust symbols")
    if reference:
        release_reference(core, args, jobs)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("deps", type=Path, help="Directory containing core, soc and diting Git checkouts")
    parser.add_argument("work", type=Path, help="New output directory outside the device repository")
    parser.add_argument("-j", type=int, default=min(os.cpu_count() or 4, 16))
    media = parser.add_mutually_exclusive_group()
    media.add_argument("--trust-media", type=Path, metavar="PUBLIC_ANCHOR",
                       help="F44: HS-G1, signed source storage, owner-verified root trust and SystemOS union")
    media.add_argument("--audit-media", type=Path, metavar="PUBLIC_ANCHOR",
                       help="F42: HS-G1, signed source storage and read-only mounted-device audit")
    parser.add_argument("--cpu-compositor", action="store_true",
                        help="publish the shared 24B156 IOAcceleratorES display service, required by the G720 path too")
    parser.add_argument("--mobile-display", action="store_true",
                        help="24B156 mobile framebuffer and ephemeral KeyStore state on the lab phone")
    parser.add_argument("--boot-frame", action="store_true",
                        help="submit one XNU boot picture on the verified N12 36 panel")
    parser.add_argument("--focal-hid", action="store_true",
                        help="FT3683 physical single-finger input via the pinned 24B156 IOHIDDevice ABI")
    parser.add_argument("--focal-start", action="store_true",
                        help="N12 36 only, power FT3683 from a verified cold handoff for SPI6 reads")
    parser.add_argument("--focal-probe", action="store_true",
                        help="N12 36 lab only, check touch rails and read FT3683 identity via SPI6")
    parser.add_argument("--graphics-seconds", type=int,
                        help="sample from PID 1 call 4096 for 5-30 seconds (55 max with --mobile-display, 420 with --cpu-compositor), then reset")
    parser.add_argument("--small-reads", action="store_true",
                        help="F44 G3 live lab, 64 MiB untrusted SystemOS small-read transport cache")
    parser.add_argument("--lab-backlight", action="store_true", help="N12 DCS brightness presets via USB")
    parser.add_argument("--lab-swipe", action="store_true",
                        help="timed Metal lab only: upward swipe with one unchanged-lock retry and two scene-checked page swipes")
    parser.add_argument("--lab-timed-return", action="store_true",
                        help="debug only: request normal shutdown at UI census 360, let the bootloader fall back to A")
    parser.add_argument("--resident", action="store_true",
                        help="keep a healthy first B boot running after the 180 s display check")
    parser.add_argument("--lab-low-log", action="store_true",
                        help="omit detailed cache and process probes, keep Data, progress, SMP and timed reset")
    parser.add_argument("--lab-keys", action="store_true", help="MT6363 and GPIO196/KPCOL0 buttons on report 2")
    parser.add_argument("--lab-ssh", type=Path, help="private 24B156 USB owner addon from kits/rothko/ssh/package.py")
    parser.add_argument("--lab-damage", action="store_true", help="skip identical 64-byte bursts on acknowledged scanout")
    parser.add_argument("--lab-display-ab", action="store_true", help="alternate mirror and direct copies, time stages and verify both buffers")
    parser.add_argument("--lab-gpu-release", action="store_true",
                        help="request late runtime idle only after a retired fixed AIR tile")
    parser.add_argument("--lab-gpu-hold", action="store_true", help="retain GPUEB active reference until the timed lab reset after compute")
    parser.add_argument("--lab-gpu-client", action="store_true",
                        help="serve one bounded offscreen source-over request instead of sampling display swaps")
    parser.add_argument("--lab-mali-csf", action="store_true",
                        help="publish Phase-1 sibling RothkoMaliCsf IOService (4 KiB LPAE, 15 selectors)")
    parser.add_argument("--lab-mali-live", action="store_true",
                        help="wire RothkoMaliCsf exclusively to real MT6989 GPUEB/AS0/MCU/DB0 for M3 userspace submit")
    parser.add_argument("--lab-mali-metal", action="store_true",
                        help="publish NativeMaliMetalV2 to backboardd and lab probes on the live G720 bridge")
    parser.add_argument("--lab-gpu-recycle", action="store_true",
                        help="reuse three CPU image slots over 24 full-width swaps")
    parser.add_argument("--lab-gpu-all-cores", action="store_true",
                        help="request up to 12 compute cores for the G720 band stream")
    parser.add_argument("--lab-gpu-band", action="store_true",
                        help="compose 1220x12 source-over bands across three swaps")
    parser.add_argument("--lab-gpu-over", action="store_true",
                        help="crossfade a 32x12 live crop over its prior frame on three verified swaps")
    parser.add_argument("--lab-gpu-stream", action="store_true",
                        help="blend three consecutive IOSurface crops in one CSF group")
    parser.add_argument("--lab-gpu-surface", action="store_true",
                        help="feed the one-shot blend a held IOSurface crop instead of a synthetic pattern")
    parser.add_argument("--lab-gpu-blend", action="store_true",
                        help="blend a fixed prefilled BGRA tile in place using paired AIR")
    parser.add_argument("--lab-gpu-pair", action="store_true",
                        help="advance CS0 twice for a marker and AIR tile in one group")
    parser.add_argument("--lab-gpu-air", action="store_true",
                        help="use the pinned NativeMetal/Mesa tile program on G720")
    parser.add_argument("--lab-gpu-tile", action="store_true",
                        help="place a verified G720 32x24 tile on one nonblack IOSurface scanout")
    parser.add_argument("--lab-offscreen", action="store_true", help="append a fixed G720 gradient to the compute probe")
    parser.add_argument("--lab-compute", action="store_true", help="submit one fixed CSF compute store after PING")
    parser.add_argument("--lab-mcu", action="store_true", help="start, ping and halt the local K70U CSF MCU once")
    parser.add_argument("--lab-as0", action="store_true", help="round-trip idle GPU AS0 with the MCU disabled")
    parser.add_argument("--lab-csf", type=Path, help="stage private K70U CSF 0.3 in RAM without starting the MCU")
    parser.add_argument("--lab-gpu-id", action="store_true", help="pair GPUEB power requests around one GPU identity sample")
    parser.add_argument("--lab-gpueb", action="store_true", help="MT6989 one-shot GPUEB status init, no power commands")
    parser.add_argument("--lab-ram-sweep", action="store_true",
                        help="timed 7680 MiB lab only, write and check 5 GiB of allocated XNU pages")
    parser.add_argument("--lab-cpu-mid-900", action="store_true",
                        help="use the 900 MHz CPU4-6 table entry in the all-core trial")
    parser.add_argument("--lab-cpu-all", action="store_true",
                        help="extend the guarded FDVFS trial to all three clusters")
    parser.add_argument("--lab-cpu-step", action="store_true",
                        help="timed 12 GiB lab board only: try a guarded CPU4-6 FDVFS vote")
    parser.add_argument("--lab-core-sample", action="store_true",
                        help="sample PAC round trip and already-running PMU once per core")
    parser.add_argument("--lab-meters", action="store_true", help="read-only MT6989 lab telemetry on ECM")
    parser.add_argument("--lab-ip", action="store_true", help="lab ECM Ethernet via XNU ifnet")
    parser.add_argument("--lab-varstore", action="store_true",
                        help="opt in to persistent Data in the K70U lab sdc93 reserved extent")
    parser.add_argument("--lab-ecm", action="store_true",
                        help="private lab only, add CDC ECM with WinUSB status and display capture")
    parser.add_argument("--lab-g4-x2", action="store_true",
                        help="F44 lab, try G4 Rate A x2 after G3 if both lanes are connected")
    parser.add_argument("--lab-g3", action="store_true",
                        help="F44 lab, try G3 Rate A x1 after G1 and check both ends")
    parser.add_argument("--live-acm", action="store_true",
                        help="continue into the timed boot and stream allowlisted counters after --lab-acm")
    parser.add_argument("--lab-acm", action="store_true",
                        help="in-house only, 12s USB0 ACM test with shared test ID 1209:0001. Never redistribute")
    parser.add_argument("--lab-transport-probe", action="store_true",
                        help="F44 only, snapshot MT6989 USB0 and UFS capabilities then request early CRC reset")
    parser.add_argument("--fast-reset", action="store_true",
                        help="F44 lab only, guarded MT6989 reset on panic, PID 1 exit or 8192 calls")
    data_layout = parser.add_mutually_exclusive_group()
    data_layout.add_argument("--lab-dedicated-data", action="store_const", dest="ram_var_mib",
                             const=262144, default=128,
                             help="reopen a preprovisioned 256 GiB unixnu_data only, never create or seed it")
    data_layout.add_argument("--ram-var-mib", type=int, choices=MEDIA["RAM_VAR_MIB"], default=128,
                        help="Data seed in MiB (4096 requires --lab-varstore and overlaps the legacy 2048 layout)")
    parser.add_argument("--ram-var", action="store_true", help="build an empty volatile APFS volume with mkapfs and apfsck")
    parser.add_argument("--audit-crypto", choices=("source", "prelinked"), default="source")
    media.add_argument("--trace-wake", type=Path, metavar="PUBLIC_ANCHOR",
                       help="F41: isolate wakeups around link change and policy allocation")
    media.add_argument("--sample-os", type=Path, metavar="PUBLIC_ANCHOR",
                       help="F40: cooperative policy reads and bounded asynchronous OS matching samples")
    media.add_argument("--sync-os", type=Path, metavar="PUBLIC_ANCHOR",
                       help="F39: synchronously match the verified OS provider")
    media.add_argument("--probe-media", type=Path, metavar="PUBLIC_ANCHOR",
                       help="F38: signed pre-publication reads and IOStorage callback markers")
    media.add_argument("--g1-media", type=Path, metavar="PUBLIC_ANCHOR",
                       help="F37 only: request HS-G1 and trace signed policy loading")
    media.add_argument("--verified-media", type=Path, metavar="PUBLIC_ANCHOR",
                       help="F36 only: require signed 24B156 read-only UFS data before copy-out")
    media.add_argument("--trace-boot", action="store_true",
                       help="F35 only: read-only sdc93 experiment and bounded startup diagnostics")
    media.add_argument("--appos-media", action="store_true",
                        help="build the optional DEVELOPMENT-only 24B156 read-only memory transport")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--incremental", action="store_true",
                      help="reuse the same dedicated owner-trust work directory and XNU objects")
    mode.add_argument("--prepare-only", action="store_true")
    mode.add_argument("--release-reference", action="store_true",
                      help="also build the symbol-bearing RELEASE LTO kernel for strict prelink")
    args = parser.parse_args()
    require(sys.platform == "linux", "Run on Linux with the UniXNU toolchain")
    require(args.j > 0, "Job count must be positive")
    require(not args.work.resolve().is_relative_to(ROOT), "Use a separate work directory")
    if args.release_reference:
        linker = os.environ.get("UNIXNU_LTO_LD") or os.environ.get("UNIXNU_KERNEL_LD")
        require(linker and Path(linker).is_absolute() and Path(linker).is_file()
                and os.access(linker, os.X_OK), "set UNIXNU_LTO_LD to an absolute LTO-enabled ld64 path")
        os.environ["UNIXNU_LTO_LD"] = linker
    matching = "trust" if args.trust_media else "audit" if args.audit_media else "wake" if args.trace_wake else "sample" if args.sample_os else "sync" if args.sync_os else None
    probe = args.probe_media or args.sync_os or args.sample_os or args.trace_wake or args.audit_media or args.trust_media
    build(args.deps.resolve(), args.work.resolve(), args.j, args.prepare_only, args.release_reference,
          args.appos_media, args.trace_boot, args.verified_media or args.g1_media or probe,
          bool(args.g1_media or probe), bool(probe), matching, args.audit_crypto, args.ram_var, args.fast_reset, args.graphics_seconds, args.boot_frame, args.mobile_display, args.cpu_compositor, args.incremental, args.focal_probe, args.focal_start, args.focal_hid, args.lab_transport_probe, args.lab_acm, args.live_acm, args.lab_g3, args.small_reads, args.ram_var_mib, args.lab_g4_x2, args.lab_ecm, args.lab_ip, args.lab_varstore, args.lab_meters, args.lab_gpueb, args.lab_gpu_id, args.lab_csf, args.lab_as0, args.lab_mcu, args.lab_compute, args.lab_gpu_hold, args.lab_display_ab, args.lab_ssh, args.lab_keys, args.lab_backlight, args.lab_low_log, args.lab_core_sample, args.lab_offscreen, args.lab_cpu_step, args.lab_ram_sweep, args.lab_gpu_tile, args.lab_gpu_air, args.lab_cpu_all, args.lab_gpu_release, args.lab_cpu_mid_900, args.lab_gpu_pair, args.lab_gpu_blend, args.lab_gpu_surface, args.lab_gpu_stream, args.lab_damage, args.lab_gpu_over, args.lab_gpu_client, args.lab_gpu_band, args.lab_gpu_all_cores, args.lab_gpu_recycle, args.lab_mali_csf, args.lab_mali_live, args.lab_mali_metal, args.resident, args.lab_timed_return, args.lab_swipe)

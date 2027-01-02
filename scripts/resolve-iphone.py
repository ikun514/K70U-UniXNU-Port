#!/usr/bin/env python3
"""Resolve a clean iPhone config and replay the selected patches without a phone."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import tomllib

ROOT = Path(__file__).resolve().parents[1]
PROFILE = "ios-27.2.1-24B156"
CORE = "988d8affbe863b62a4101cef5164b8acfd1e555e"


DEVICE_PATCHES = (
    "patches/xnu/ios27/0001-guarded-stack-alignment.patch",
    "patches/xnu/ios27/0002-typed-notification-handler.patch",
    "patches/xnu/ios27/0003-optional-appos-media.patch",
    "patches/xnu/ios27/0004-boot-trace.patch",
    "patches/xnu/ios27/0005-wake-trace.patch",
    "patches/xnu/ios27/0006-audit-only.patch",
    "patches/xnu/ios27/0007-systemos-union.patch",
    "patches/xnu/ios27/0008-cache-trace.patch",
    "patches/xnu/ios27/0009-cache-steps.patch",
    "patches/xnu/ios27/0010-ram-var.patch",
    "patches/xnu/ios27/0011-user-va.patch",
    "patches/xnu/ios27/0012-public-state.patch",
    "patches/xnu/ios27/0013-display-handoff.patch",
    "patches/xnu/ios27/0014-display-clients.patch",
    "patches/xnu/ios27/0015-display-discovery.patch",
    "patches/xnu/ios27/0016-display-send.patch",
    "patches/xnu/ios27/0017-display-wait.patch",
    "patches/xnu/ios27/0018-lsd-exit.patch",
    "patches/xnu/ios27/0019-spawn-limits.patch",
    "patches/xnu/ios27/0020-lsd-footprint.patch",
    "patches/xnu/ios27/0021-window-memory-excluded-ranges.patch",
    "patches/xnu/ios27/0022-efi-map-trace.patch",
    "patches/xnu/ios27/0023-ram-data-directories.patch",
    "patches/xnu/ios27/0024-secondary-reset-trace.patch",
    "patches/xnu/ios27/0025-late-display-context.patch",
    "patches/xnu/ios27/0026-display-fault.patch",
    "patches/xnu/ios27/0027-setup-census.patch",
    "patches/xnu/ios27/0028-secondary-mmu-stages.patch",
    "patches/xnu/ios27/0029-setup-wait.patch",
    "patches/xnu/ios27/0030-iig-ptrauth-member-cast.patch",
    "patches/xnu/ios27/0031-block-descriptor-pac.patch",
    "patches/xnu/ios27/0032-action-block-trace.patch",
    "patches/xnu/ios27/0033-dram-rt-normal.patch",
    "patches/xnu/ios27/0034-setup-relaunch.patch",
    "patches/xnu/ios27/0035-read-failures.patch",
    "patches/xnu/ios27/0036-secondary-poc.patch",
    "patches/xnu/ios27/0037-align-mapping.patch",
    "patches/xnu/ios27/0038-launchd-latency.patch",
    "patches/xnu/ios27/0039-panic-context.patch",
    "patches/xnu/ios27/0040-activity-reply-and-handoff.patch",
    "patches/xnu/ios27/0041-reopen-data.patch",
    "patches/xnu/ios27/0042-panel-wcomb.patch",
    "patches/xnu/ios27/0043-usb-owner-service.patch",
    "patches/xnu/ios27/0044-usb-service-trace.patch",
    "patches/xnu/ios27/0045-timed-runtime.patch",
    "patches/xnu/ios27/0046-usb-ssh-constraint.patch",
    "patches/xnu/ios27/0047-var-root-owner.patch",
    "patches/xnu/ios27/0048-lab-ram-sweep.patch",
    "patches/xnu/ios27/0049-rothko-staged-apps.patch",
    "patches/xnu/ios27/0050-rothko-app-migration.patch",
    "patches/xnu/ios27/0051-app-service-trace.patch",
    "patches/xnu/ios27/0052-app-lookups.patch",
    "patches/xnu/ios27/0053-preferences-trap.patch",
    "patches/xnu/ios27/0054-lab-cache-slide.patch",
    "patches/xnu/ios27/0055-rothko-app-view.patch",
    "patches/xnu/ios27/0056-rothko-app-cache.patch",
    "patches/xnu/ios27/0057-rothko-ls-lookups.patch",
    "patches/xnu/ios27/0058-rothko-ls-rename.patch",
    "patches/xnu/ios27/0059-rothko-over-program.patch",
    "patches/xnu/ios27/0060-rothko-app-lookups.patch",
    "patches/xnu/ios27/0061-rothko-mali-smoke-constraint.patch",
    "patches/xnu/ios27/0062-rothko-apps-bindfs-browsable.patch",
    "patches/xnu/ios27/0063-rothko-ls-v2.patch",
    "patches/xnu/ios27/0064-rothko-mali-surface-trace.patch",
    "patches/xnu/ios27/0065-rothko-full-staged-apps.patch",
    "patches/xnu/ios27/0066-rothko-resident-ui.patch",
    "patches/xnu/ios27/0067-rothko-resident-exits.patch",
    "patches/xnu/ios27/0068-rothko-icon-size.patch",
    "patches/xnu/ios27/0069-rothko-ca-sync.patch",
    "patches/xnu/ios27/0070-rothko-full-view.patch",
    "patches/xnu/ios27/0071-rothko-ls-refresh.patch",
    "patches/xnu/ios27/0072-rothko-ls-full-refresh.patch",
    "patches/xnu/ios27/0073-rothko-metal-plugin-view.patch",
    "patches/xnu/ios27/0074-rothko-systemos-root-ref.patch",
    "patches/xnu/ios27/0075-rothko-metal-staging.patch",
    "patches/xnu/ios27/0076-rothko-early-io-span.patch",
    "patches/xnu/ios27/0077-rothko-timeout-stages.patch",
    "patches/xnu/ios27/0078-rothko-ls-full16-refresh.patch",
    "patches/xnu/ios27/0079-rothko-preemption-sites.patch",
    "patches/xnu/ios27/0080-rothko-pmap-remove-batch.patch",
    "patches/xnu/ios27/0081-rothko-ticket-timeout.patch",
)


def validate_patches(order, core, device):
    patches = [Path(p).resolve() for p in order]
    expected = [(device / name).resolve() for name in DEVICE_PATCHES]
    check(len(patches) == len(set(patches)) == 103 + len(expected),
          "Unexpected patch count or duplicates")
    check(patches[-len(expected):] == expected
          and all(p.is_relative_to((core / "patches/xnu-12377").resolve())
                  for p in patches[:-len(expected)]), "Unexpected patch source or order")
    return patches


def run(*cmd, cwd=ROOT):
    return subprocess.check_output(cmd, cwd=cwd)


def git(repo, *args):
    return run("git", "-C", repo, *args).decode("utf-8").strip()


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def resolve(deps, tmp):
    pins = tomllib.loads((ROOT / "iphone-reference.toml").read_text(encoding="utf-8"))
    ref = pins["iphone_reference"]
    core, soc, donor, xnu = (deps / name for name in ("core", "soc", "diting", "iphone-xnu.git"))
    for repo, pin in ((core, CORE), (soc, pins["source"]["mt6989"]["commit"]),
                      (donor, ref["revision"]), (xnu, ref["xnu_revision"])):
        check(git(repo, "rev-parse", "HEAD") == pin, f"Wrong revision: {repo}")
    # Stage only the three OS profile files in a temporary device checkout.
    device = tmp / "device"
    run("git", "clone", "-q", "--no-hardlinks", "--depth=1", ROOT.as_uri(), device)
    for name in ("profile.toml", "configs/ios.config", "patches/xnu/series"):
        path = f"os-profiles/{PROFILE}/{name}"
        dest = device / path
        dest.parent.mkdir(exist_ok=True, parents=True)
        dest.write_bytes(run("git", "-C", donor, "show", f"HEAD:{path}"))
    run(sys.executable, device / "scripts/verify-rothko.py", "--profile", device / ref["path"])
    args = ["-D", device, "--local-module", f"soc:mt6989={soc}", "--out", tmp / "out"]
    run(sys.executable, core / "unixnu", "defconfig", "rothko_defconfig", *args)
    status = json.loads(run(sys.executable, core / "unixnu", "status", "--json", *args))
    board = status["board"]
    check(status["configured"] and status["name"] == "rothko", "Wrong device")
    check(board["os"]["name"] == PROFILE and board["arch"]["name"] == "arm64e"
          and board["ipsw"]["product"] == "iPhone18,2"
          and board["adt"]["product"]["string"]["artwork-device-idiom"] == "phone",
          "Resolved identity mismatch")
    check("root_match_volume_uuid" not in board["payload"]["adt"],
          "CPU-only ADT inherited a root volume selector")
    refs = [m["pin"] for m in status["modules"] if m["kind"] == "refer" and m["name"] == "xnu"]
    check(refs == [ref["xnu_revision"]], "Wrong XNU source")
    sys.path.insert(0, str(core / "scripts"))
    from unixnu import cli, kernel
    ctx = cli.Context(cli.parser().parse_args(["build", "prelink", *map(str, args)]))
    env = kernel.xnu_env(ctx)
    check(env.get("XNU_ARM64_16K_PAGES") == "1" and env.get("XNU_NATIVE_CS_HASH_CACHE") == "0",
          "Wrong CPU page or native signing configuration")
    patches = validate_patches(status["patch_order"], core, device)
    index = tmp / "xnu.git"
    run("git", "init", "--quiet", "--bare", index)
    (index / "objects/info/alternates").write_text(
        (xnu / "objects").as_posix() + "\n", encoding="utf-8", newline="\n")
    git(index, "read-tree", refs[0])
    for start in range(0, len(patches), 12):
        git(index, "apply", "--cached", "--whitespace=nowarn", *patches[start:start+12])
    source = git(index, "show", ":osfmk/kern/stack.c")
    check("roundup_pow2(kernel_stack_size + ptoa(3))" in source and
          "unixnu_kernel_stack_shift = (uint32_t)__builtin_ctzl(allocation_align)" in source,
          "Missing guarded-stack ABI")
    print(f"OK {git(device, 'rev-parse', '--short', 'HEAD')} {PROFILE} arm64e "
          f"16384 bytes | {len(patches)} patches")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("deps", type=Path, help="Folder containing the four pinned checkouts")
    args = parser.parse_args()
    for key in list(os.environ):
        if key.startswith("GIT_"):
            del os.environ[key]
    try:
        with tempfile.TemporaryDirectory(prefix="rothko-") as folder:
            resolve(args.deps.resolve(), Path(folder))
    except (OSError, KeyError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"FAIL: {error}")

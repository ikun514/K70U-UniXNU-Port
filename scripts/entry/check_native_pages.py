# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Verify the CPU granule independently of CSF rings and disk sector sizes."""
import argparse
from pathlib import Path

from boot_trace import START, decode


def scanout(lines):
    """Require both N12 mappings, the display service and a completed visible pulse."""
    required = ((9, 0, 1), (16, 1, 1), (12, 1, 0))
    phase = 0
    mapped = panel = False
    mirrored = 0
    first = None
    for line in lines:
        tag, *fields = line.split()
        if tag not in {"FBMAP", "FBPAGE", "MIRROR", "PANEL", "MOBILE", "MCOMMIT"}:
            continue
        data = {k: int(v, 0) for k, v in (f.split("=", 1) for f in fields)}
        if tag == "FBPAGE":
            raise ValueError(f"console mismatch at 4 KiB index {data['mismatch']}")
        if tag == "FBMAP":
            if (data["width"], data["pitch"], data["aligned"]) != (1220, 4992, 1):
                raise ValueError("unexpected N12 console mapping")
            mapped = True
        if tag == "MIRROR":
            if not mapped or mirrored or not (data["mapped"] == 1 and
                    0 < data["copied"] == data["readback"] <= 384 * 384):
                raise ValueError("packed layer readback failed")
            mirrored = data["copied"]
        if tag == "PANEL":
            if not mirrored or panel or not (data["ink"] == data["readback"] == mirrored
                                              and data["pulse"] in (3, 5)):
                raise ValueError("inconsistent panel handoff")
            panel = True
        if tag == "MOBILE":
            stage = data["stage"]
            if stage == 2:
                raise ValueError("panel not ready")
            if stage in (9, 16, 12):
                if (not panel or phase >= len(required) or
                        (stage, data["status"], data["detail"]) != required[phase]):
                    raise ValueError("default surface or display registration failed")
                phase += 1
        if tag == "MCOMMIT" and first is None and data["pulse"] == 3 and data["nonblack"]:
            if (phase != len(required) or not 0 < data["nonblack"] <= 1220 * 2712 or data["sequence"] <= 0):
                raise ValueError("invalid frame or display not registered")
            first = data["sequence"]
    if first is None:
        raise ValueError("no nonblack MCOMMIT with completed pulse")
    return f"N12 readback matched, display started, first observed nonblack full pulse #{first}"


def shutdown(raw, lines):
    """Check ordered shutdown receipts independently of the scanout test."""
    if any(t in raw for t in (b"[S]K70PAN", b"[S]K70DAT", b"[S]K70TIME", b"[S]K70SITE",
                              b"[S]K70LOCK", b"[S]K70WAIT")):
        raise ValueError("panic or fatal timeout in boot trace")
    if not any(row in ("RESET remaining=4 crc=ok trailing=0",
                       "RESET remaining=5 crc=ok trailing=0") for row in lines):
        raise ValueError("missing sealed reset log")
    stages = ["K70ROOT: balanced"]
    stages.extend("K70DOWN: " + name for name in
                  ("swap", "processes", "sync", "notify", "volumes", "dexts", "final"))
    stages.extend(("K70VFS: final pass returned", "K70BUF: idle"))
    if [s for s in lines if s.startswith(("K70ROOT:", "K70DOWN:", "K70VFS:", "K70BUF:"))] != stages:
        raise ValueError("incomplete shutdown, wrong stage order or busy buffers")
    return "VFS final pass returned, buffers idle, reset CRC verified"


def audit(raw, *, require_scanout=False, require_shutdown=False):
    if len(START.findall(raw)) != 1:
        raise ValueError("need a single boot")
    lines = list(decode(raw))

    def rows(tag):
        return [dict(item.split("=", 1) for item in line.split()[1:])
                for line in lines if line.startswith(tag + " ")]

    start, active = rows("VMSTART"), rows("VMABI")
    if len(start) != 1 or start != active or active[0]["tg0"] != "2":
        raise ValueError("no consistent 16 KiB VMSTART and VMABI")
    cpus = rows("CPUPAGE")
    if sorted(int(c["cpu"]) for c in cpus) != list(range(8)):
        raise ValueError("need one TCR sample per core")
    for c in cpus:
        if c["tgran16"] not in ("1", "2") or c["tg1_tg0"] != "6":
            raise ValueError(f"CPU{c['cpu']} does not report 16 KiB at both translation bases")
    active_cpus = rows("CPUS")
    if not active_cpus or active_cpus[-1] != dict(requested="7", secondaries="7", timers="255"):
        raise ValueError("missing secondary or timer evidence")
    extra = ", " + scanout(lines) if require_scanout else ""
    if require_shutdown:
        extra += ", " + shutdown(raw, lines)
    return (f"8 CPUs, TG0=2 TG1=1, 16 KiB, user={active[0]['user_bits']} bits, "
            f"kernel={active[0]['kernel_bits']} bits, timers=0xff{extra}")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("pmsg", type=Path)
    cli.add_argument("--scanout", action="store_true", help="also require N12 readback and a nonblack full pulse")
    cli.add_argument("--shutdown", action="store_true", help="require 0077 stages and a sealed log without panic")
    args = cli.parse_args()
    try:
        print(audit(args.pmsg.read_bytes(), require_scanout=args.scanout, require_shutdown=args.shutdown))
    except (KeyError, ValueError) as exc:
        cli.error(str(exc))

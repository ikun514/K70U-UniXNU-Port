# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Verify the CPU granule independently of CSF rings and disk sector sizes."""
import argparse
from pathlib import Path

from boot_trace import START, decode


def audit(raw):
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
    return (f"8 CPUs, TG0=2 TG1=1, 16 KiB, user={active[0]['user_bits']} bits, "
            f"kernel={active[0]['kernel_bits']} bits, timers=0xff")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("pmsg", type=Path)
    args = cli.parse_args()
    try:
        print(audit(args.pmsg.read_bytes()))
    except (KeyError, ValueError) as exc:
        cli.error(str(exc))

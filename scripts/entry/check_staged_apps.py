# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check the five-bundle 24B156 copy on reopened Data. Installation is separate."""
import argparse
from pathlib import Path

import boot_trace


def service_events(rows):
    """Correlate successful execs with later events in the same sealed trace."""
    active = {}
    exited = {}
    for row in rows:
        kind = row.partition(" ")[0]
        if kind not in ("APPEXEC", "APPLOOK", "CHILD", "APPTRAP", "APPESR",
                        "APPFAULT", "APPSTACK", "APPFRAME"):
            continue
        fields = dict(field.split("=", 1) for field in row.split()[1:])
        pid = int(fields["pid"])
        if kind == "APPLOOK":
            yield row
        elif kind == "APPEXEC":
            yield row
            if fields["error"] == "0" and pid > 1:
                exited.pop(pid, None)
                active[pid] = fields["service"]
        elif kind == "CHILD":
            exited.pop(pid, None)
            if pid in active:
                name = exited[pid] = active.pop(pid)
                yield f"{row} service={name}"
        elif kind in ("APPSTACK", "APPFRAME"):
            # kern_exit emits these after CHILD for the exiting process.
            if pid in exited:
                yield f"{row} service={exited[pid]}"
        elif pid in active:
            yield f"{row} service={active[pid]}"


def check(raw, migration=False, services=False):
    if len(boot_trace.START.findall(raw)) != 1:
        raise ValueError("expected one boot")
    rows = list(boot_trace.decode(raw))
    if (len(rows) < 2 or not rows[0].startswith("RESET ") or not rows[0].endswith("crc=ok trailing=0")
            or not rows[1].startswith("F44 media ")):
        raise ValueError("expected a sealed F44 trace")
    if [r for r in rows if r.startswith("VARSTORE VST=")] != ["VARSTORE VST=2"]:
        raise ValueError("expected reopened persistent Data")
    for row in rows:
        if row.startswith(("NOSPACE ", "VRERR ", "BIOERR ", "VMERR ", "VARSTORE VFL=")) or (
                row.startswith("UFSERR ") and " volume=unknown block=0x1 stage=5 error=0x60102" not in row):
            raise ValueError("storage error during app trial: " + row)
    tags = ("RAMDIR2", "VARMNT", "APPSEED", "APPFILES", "RAMVAR")
    if migration:
        tags = tags[:-1] + ("APPMIG", "RAMVAR")
    events = [r for r in rows if r.partition(" ")[0] in tags]
    if tuple(r.split()[0] for r in events) != tags:
        raise ValueError("missing, repeated or reordered staging records")
    action = ""
    if services:
        images = list(service_events(rows))
        if not any(row.startswith("APPEXEC service=SpringBoard error=0 ") for row in images):
            raise ValueError("missing successful SpringBoard image control")
        action = "\n" + "\n".join(images)
    if migration:
        result = events.pop(-2)
        if result == "APPMIG phase=2 error=0 rollback=0":
            action = ", requested migration" + action
        elif result == "APPMIG phase=3 error=0 rollback=0":
            action = ", saved preference already present, skipped request" + action
        else:
            raise ValueError("migration request failed: " + result)
    layout, mount, seed, files, ready = events
    if (layout != "RAMDIR2 dirs=197 layout_bytes=14580 capacity_mib=2048" or
            mount != "VARMNT error=0 flags=24 reserved=0" or ready != "RAMVAR stage=8 error=0 dirs=197"):
        raise ValueError("unexpected Data layout or mount")
    if not migration and seed == "APPSEED stage=2 error=0 bytes=17818063" and files == "APPFILES dirs=595 files=126 failed=0":
        return "published five staged bundles (17818063 bytes)" + action
    if seed == "APPSEED stage=3 error=0 bytes=0" and files == "APPFILES dirs=0 files=0 failed=0":
        return "previous publication marker observed, no copy" + action
    raise ValueError(f"staging incomplete: {seed}, {files}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pmsg", type=Path)
    parser.add_argument("--migration", action="store_true", help="also require a one-shot migration decision")
    parser.add_argument("--services", action="store_true", help="show image activation, traps and observed exits with a SpringBoard control")
    args = parser.parse_args()
    try:
        print(check(args.pmsg.read_bytes(), args.migration, args.services))
        print("Installation, registration, launch and interaction require separate evidence.")
    except (OSError, ValueError) as exc:
        parser.error(str(exc))

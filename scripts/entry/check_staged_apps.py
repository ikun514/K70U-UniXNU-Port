# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check 24B156 app publication on persistent Data or a fresh sparse RAM boot."""
import argparse
from pathlib import Path

import boot_trace


def service_events(rows):
    """Correlate successful execs with later events in the same sealed trace."""
    active = {}
    exited = {}
    for row in rows:
        kind = row.partition(" ")[0]
        if kind not in ("APPEXEC", "APPLOOK", "LSRENAME", "CHILD", "APPTRAP", "APPESR",
                        "APPFAULT", "APPSTACK", "APPFRAME"):
            continue
        fields = dict(field.split("=", 1) for field in row.split()[1:])
        pid = int(fields["pid"])
        if kind in ("APPLOOK", "LSRENAME"):
            yield row + (f" service={active[pid]}" if pid in active else "")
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


def installer_lookups(images):
    """Require all five Info.plist hits in one observed installd lifetime."""
    required = {f"view-{app}-info" for app in ("calculator","contacts","files","mobilecal","mobiletimer")}
    live = {}
    best = set()
    for line in images:
        name, _, rest = line.partition(" ")
        fields = dict(item.split("=",1) for item in rest.split())
        pid = int(fields["pid"])
        if name=="CHILD" or (name=="APPEXEC" and fields["error"]=="0"):
            live.pop(pid,None)
            if name=="APPEXEC" and fields["service"]=="installd" and pid>1:
                live[pid] = set()
        elif (name=="APPLOOK" and pid in live and fields.get("service")=="installd"
              and fields["result"]=="0" and fields["path"] in required):
            live[pid].add(fields["path"])
            if len(live[pid])>len(best):
                best = live[pid]
            if best==required:
                return f"installd pid={pid} found all five Info.plist paths"
    raise ValueError("no single installd observed all five metadata paths, missing from best sample " +
                     ", ".join(sorted(required-best)))


def check(raw, migration=False, services=False, view=False, rebuild=False, installer=False, full=False, volatile=False):
    if full and (migration or view or rebuild or installer):
        raise ValueError("full staging requires native migration and no app view")
    if installer and not (services and view):
        raise ValueError("--installer requires --services --view")
    if len(boot_trace.START.findall(raw)) != 1:
        raise ValueError("expected one boot")
    rows = list(boot_trace.decode(raw))
    if (len(rows) < 2 or not rows[0].startswith("RESET ") or not rows[0].endswith("crc=ok trailing=0")
            or not rows[1].startswith("F44 media ")):
        raise ValueError("expected a sealed F44 trace")
    store = [r for r in rows if r.startswith("VARSTORE VST=")]
    ram_markers = rows[1].split().count("RAM4G!")
    if volatile:
        if not full or ram_markers != 1 or any(r.startswith("VARSTORE ") for r in rows):
            raise ValueError("expected only the 4 GiB RAM backend")
        pages = [dict(field.split("=") for field in r.split()[1:])
                 for r in rows if r.startswith("VARPAGES ")]
        if not pages or any(int(r["blocks"]) != 1048576 or not 0 < int(r["resident"]) <= 1048576
                            for r in pages):
            raise ValueError("missing or invalid sparse RAM usage")
    elif ram_markers or (store != ["VARSTORE VST=2"] and not (full and store == ["VARSTORE VST=1"])):
        raise ValueError("unexpected persistent Data open")
    for row in rows:
        if row.startswith(("NOSPACE ", "VRERR ", "BIOERR ", "VMERR ", "VARSTORE VFL=")) or (
                row.startswith("UFSERR ") and " volume=unknown block=0x1 stage=5 error=0x60102" not in row):
            raise ValueError("storage error during app trial: " + row)
    has_ls = any(r.startswith("APPLS ") for r in rows)
    if (rebuild and not has_ls) or (has_ls and not view):
        raise ValueError("expected an app-view cache rebuild decision")
    if view and migration:
        raise ValueError("the OS app view and Data migration are exclusive")
    tags = ("RAMDIR2", "VARMNT", "APPSEED", "APPFILES", "RAMVAR")
    if view:
        tags = ("RAMDIR2", "APPVIEW", "VARMNT", "APPLIVE", "RAMVAR")
    if has_ls:
        tags = tags[:-1] + ("APPLS", "RAMVAR")
    if migration:
        tags = tags[:-1] + ("APPMIG", "RAMVAR")
    forbidden = ("APPSEED", "APPFILES", "APPMIG") if view else ("APPVIEW", "APPLIVE")
    if any(r.partition(" ")[0] in forbidden for r in rows):
        raise ValueError("unexpected records for this app mode")
    events = [r for r in rows if r.partition(" ")[0] in tags]
    if tuple(r.split()[0] for r in events) != tags:
        raise ValueError("missing, repeated or reordered staging records")
    action = ""
    if services:
        images = list(service_events(rows))
        if not any(row.startswith("APPEXEC service=SpringBoard error=0 ") for row in images):
            raise ValueError("missing successful SpringBoard image control")
        action = "\n" + "\n".join(images)
        if installer:
            action += "\n" + installer_lookups(images)
    if migration:
        result = events.pop(-2)
        if result == "APPMIG phase=2 error=0 rollback=0":
            action = ", requested migration" + action
        elif result == "APPMIG phase=3 error=0 rollback=0":
            action = ", saved preference already present, skipped request" + action
        else:
            raise ValueError("migration request failed: " + result)
    if view:
        if has_ls:
            result = events.pop(-2)
            if result == "APPLS phase=2 error=0 reserved=0":
                action = ", original LaunchServices cache retained" + action
            elif result == "APPLS phase=3 error=0 reserved=0":
                action = ", previous cache backup present, skipped" + action
            else:
                raise ValueError("cache rebuild precondition or rename failed: " + result)
        layout, bind, mount, live, ready = events
    else:
        layout, mount, seed, files, ready = events
    capacity = 4096 if full else 2048
    if (layout != f"RAMDIR2 dirs=197 layout_bytes=14580 capacity_mib={capacity}" or
            mount != "VARMNT error=0 flags=24 reserved=0" or ready != "RAMVAR stage=8 error=0 dirs=197"):
        raise ValueError("unexpected Data layout or mount")
    if view:
        if bind != "APPVIEW stage=5 error=0 reserved=0" or live != "APPLIVE mask=127 error=0 reserved=0":
            raise ValueError(f"incomplete read-only app view: {bind}, {live}")
        return "read-only app view, two lower and five upper executables verified" + action
    if full:
        if seed == "APPSEED stage=2 error=0 bytes=1243458174" and files == "APPFILES dirs=14692 files=6016 failed=0":
            mode = "volatile RAM, " if volatile else ""
            return mode + "published full 24B156 tree (52 bundles, 1243458174 bytes)" + action
        if store != ["VARSTORE VST=2"]:
            raise ValueError("fresh Data must have complete staging evidence")
    if not full and not migration and seed == "APPSEED stage=2 error=0 bytes=17818063" and files == "APPFILES dirs=595 files=126 failed=0":
        return "published five staged bundles (17818063 bytes)" + action
    if seed == "APPSEED stage=3 error=0 bytes=0" and files == "APPFILES dirs=0 files=0 failed=0":
        return "previous publication marker observed, no copy" + action
    raise ValueError(f"staging incomplete: {seed}, {files}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pmsg", type=Path)
    parser.add_argument("--full", action="store_true", help="verify the complete 4 GiB profile")
    parser.add_argument("--volatile", action="store_true", help="require a fresh --full RAM boot without UFS Data")
    parser.add_argument("--migration", action="store_true", help="also require a one-shot migration decision")
    parser.add_argument("--services", action="store_true", help="show image activation, traps and observed exits with a SpringBoard control")
    parser.add_argument("--view", action="store_true", help="require the OS app view across Data mount")
    parser.add_argument("--rebuild", action="store_true", help="also require the cache rebuild decision")
    parser.add_argument("--installer", action="store_true", help="require five successful Info.plist lookups by one installd")
    args = parser.parse_args()
    try:
        print(check(args.pmsg.read_bytes(), args.migration, args.services, args.view, args.rebuild, args.installer, args.full, args.volatile))
        print("Installation, registration, launch and interaction require separate evidence.")
    except (OSError, ValueError) as exc:
        parser.error(str(exc))

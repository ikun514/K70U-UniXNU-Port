# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Join bounded Preferences SIGTRAP stacks to matching Data crash reports."""
import json
import re
import stat

import boot_trace
from check_staged_apps import check


def stacks(raw):
    active, found = {}, {}
    # The app view excludes the migration request. Validate its own mount
    # sequence and service control instead of requiring APPMIG on every boot.
    view = any(row.startswith("APPVIEW ") for row in boot_trace.decode(raw))
    for line in check(raw, migration=not view, services=True, view=view).splitlines():
        if "service=Preferences" not in line:
            continue
        tag, *parts = line.split()
        fields = dict(item.split("=", 1) for item in parts)
        pid = int(fields["pid"])
        if tag == "APPEXEC" and fields["error"] == "0":
            if pid in active:
                raise ValueError("ambiguous Preferences PID")
            active[pid] = {}
        elif pid in active:
            entry = active[pid]
            if tag == "APPFRAME":
                if "APPSTACK" not in entry or len(entry["frames"]) != int(fields["index"]):
                    raise ValueError("missing or reordered stack frame")
                entry["frames"].append(int(fields["pc"], 16))
            elif tag in ("APPTRAP", "APPESR", "CHILD", "APPSTACK"):
                if tag in entry:
                    raise ValueError("duplicate Preferences event")
                entry[tag] = fields
                if tag == "APPSTACK":
                    entry["frames"] = []
    for pid, entry in active.items():
        exit_row = entry.get("CHILD", {})
        if exit_row.get("namespace") != "2" or exit_row.get("reason32") != "5":
            continue
        frames = entry.get("frames", [])
        stack = entry.get("APPSTACK", {})
        if (exit_row["status"] != "5" or entry.get("APPESR", {}).get("role") != "Preferences"
                or stack.get("error") != "0" or not 3 <= len(frames) <= 16
                or len(frames) != int(stack["frames"])
                or frames[0] != int(entry.get("APPTRAP", {}).get("pc", "0"), 16)):
            raise ValueError("incomplete Preferences trap stack")
        found[pid] = frames
    if not found:
        raise ValueError("no Preferences SIGTRAP with stack")
    return found


def match(report, pending):
    if (report.get("procName") != "Preferences" or report.get("pid") not in pending
            or report["exception"]["signal"] != "SIGTRAP"):
        return None
    thread, = [t for t in report["threads"] if t.get("triggered") is True]
    trace = pending[report["pid"]]
    if thread["threadState"]["pc"]["value"] != trace[0]:
        return None
    images = report["usedImages"]
    frames = thread["frames"]
    if len(frames) < len(trace):
        return None
    for frame, pc in zip(frames, trace):
        index, offset = frame["imageIndex"], frame["imageOffset"]
        if (type(index) is not int or not 0 <= index < len(images)
                or type(offset) is not int or not 0 <= offset < images[index]["size"]
                or images[index]["base"] + offset != pc):
            return None
    first = frames[0]
    image = images[first["imageIndex"]]["name"]
    if image not in ("_IconServices_SwiftUI", "IconFoundation", "SwiftUICore",
                     "Preferences", "UIKitCore", "CoreGraphics", "AttributeGraph"):
        image = "other"
    return f"{image}+{first['imageOffset']:#x} frames={len(trace)}"


def correlate(volume, raw):
    pending = stacks(raw)
    folder = volume.lookup("/mobile/Library/Logs/CrashReporter")
    if not folder or folder[1] != 4:
        raise ValueError("missing crash report directory")
    results = {}
    for name, oid, kind in volume.dir_entries(folder[0]):
        if kind != 8 or not re.fullmatch(r"Preferences-[^/]+\.ips(?:\.ca\.synced)?", name):
            continue
        node = volume.inode(oid)
        if not stat.S_ISREG(node.mode) or not 0 < node.size <= 4 * 1024**2:
            continue
        data = node.contents()
        if len(data) != node.size:
            raise ValueError("short crash report read")
        try:
            report = json.loads(data.split(b"\n", 1)[1])
            result = match(report, pending)
        except (KeyError, TypeError, ValueError, IndexError, AttributeError, RecursionError):
            continue  # A partial or foreign record cannot identify this crash.
        if result:
            pid = report["pid"]
            if pid in results:
                raise ValueError("ambiguous crash report match")
            results[pid] = result
    if results.keys() != pending.keys():
        raise ValueError("not all Preferences traps matched a report")
    return [f"Preferences pid={pid} SIGTRAP {results[pid]}" for pid in sorted(results)]

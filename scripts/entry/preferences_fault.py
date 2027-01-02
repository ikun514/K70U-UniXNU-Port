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


def _icon_event(report):
    """Recognize two distinct 24B156 symptoms. Never include a report's free text."""
    exc = report.get("exception") or {}
    fault = report.get("os_fault") or {}
    name = report.get("procName")
    if (str(report.get("bug_type")) == "308" and report.get("isLightWeightCorpse") == 1
            and exc.get("type") == "EXC_GUARD" and exc.get("subtype") == "GUARD_TYPE_USER"
            and fault.get("subsystem") == "com.apple.iconservices"
            and fault.get("format", "").startswith("Failed to create placeholder image.")):
        return name if name in ("Preferences", "SpringBoard") else "other"
    if (name != "Preferences" or str(report.get("bug_type")) != "309"
            or exc.get("type") != "EXC_BREAKPOINT" or exc.get("signal") != "SIGTRAP"):
        return None
    thread = report["faultingThread"]
    if type(thread) is not int or not 0 <= thread < len(report["threads"]):
        return None
    frame = report["threads"][thread]["frames"][0]
    index = frame["imageIndex"]
    if type(index) is not int or not 0 <= index < len(report["usedImages"]):
        return None
    image = report["usedImages"][index]
    if (image.get("name") == "_IconServices_SwiftUI" and frame.get("imageOffset") == 0x5eec
            and type(image.get("size")) is int and image["size"] > 0x5eec):
        return "trap"
    return None


def _known_context_trap(report):
    """Match the 24B156 bitmap-context failure. Return no addresses or image IDs."""
    from uuid import UUID

    def u64(value):
        return type(value) is int and 0 <= value < 2**64

    try:
        thread = report["threads"][report["faultingThread"]]
        frame = thread["frames"][0]
        image = report["usedImages"][frame["imageIndex"]]
        if (thread.get("triggered") is not True or
                UUID(image["uuid"]) != UUID("f4a6a477-1b2e-3459-95bc-d42ba3ef3f38")):
            return False
        state = thread["threadState"]
        base = image["base"]
        if not u64(base) or base > (2**64 - 1) - 0x5eec:
            return False
        regs = [state["x"][i]["value"] for i in (0, 19, 20, 21)]
        pc, lr, esr = (state[k]["value"] for k in ("pc", "lr", "esr"))
        return (all(u64(v) for v in [*regs, pc, lr, esr]) and
                regs[1] != 0 and regs[0] == regs[2] == regs[3] == 0 and
                pc == base + 0x5eec and lr == base + 0x5e5c and esr == 0xf2000001)
    except (KeyError, TypeError, ValueError, IndexError, AttributeError):
        return False


def icon_fault_summary(volume):
    """Bounded aggregate only. A 308 placeholder *image* failure is not an LS flag."""
    from datetime import datetime
    from uuid import UUID

    folder = volume.lookup("/mobile/Library/Logs/CrashReporter")
    if not folder or folder[1] != 4:
        raise ValueError("missing crash report directory")
    counts = dict(eligible=0, skipped=0, SpringBoard=0, Preferences=0, other=0, trap=0, context_signature=0,
                  ungrouped=0)
    groups = {}
    for name, oid, kind in volume.dir_entries(folder[0]):
        if kind != 8 or not name.endswith((".ips", ".ips.ca.synced")):
            continue
        counts["eligible"] += 1
        node = volume.inode(oid)
        if not stat.S_ISREG(node.mode) or not 0 < node.size <= 4 * 1024**2:
            counts["skipped"] += 1
            continue
        data = node.contents()
        if len(data) != node.size:
            raise ValueError("short crash report read")
        try:
            report = json.loads(data.split(b"\n", 1)[1])
            event = _icon_event(report)
        except (KeyError, TypeError, ValueError, IndexError, AttributeError, RecursionError):
            counts["skipped"] += 1
            continue
        if not event:
            continue
        counts[event] += 1
        if event == "trap" and _known_context_trap(report):
            counts["context_signature"] += 1
        if event not in ("Preferences", "trap"):
            continue
        try:
            boot = UUID(report["bootSessionUUID"])
            pid, start = report["pid"], report["procStartAbsTime"]
            if not boot.int or type(pid) is not int or pid <= 0 or type(start) is not int or start <= 0:
                raise ValueError("missing process identity")
        except (KeyError, TypeError, ValueError, AttributeError):
            counts["ungrouped"] += 1
            continue
        try:
            stamp = datetime.strptime(report["captureTime"], "%Y-%m-%d %H:%M:%S.%f %z")
        except (KeyError, TypeError, ValueError):
            stamp = None
        group = groups.setdefault((boot, pid, start), {"Preferences": [], "trap": []})
        group[event].append(stamp)

    # Do not publish identifiers, timestamps, file names, image details or raw logs.
    summaries = []
    for group in groups.values():
        faults, traps = group["Preferences"], group["trap"]
        relative = []
        if len(traps) == 1 and traps[0] is not None:
            relative = [round((s-traps[0]).total_seconds()*1000, 2) for s in faults if s is not None]
        summaries.append((len(faults), len(traps), sorted(relative)))
    counts["processes"] = sorted(summaries)
    return counts

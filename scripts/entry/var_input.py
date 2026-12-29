#!/usr/bin/env python3
"""Collect a local 24B156 first-install Data input without mounting the OS on Windows.

The tar is not an APFS volume. Process links only as metadata inside an
isolated target filesystem. Do not extract into a live host root.
"""
import argparse
import collections
import io
import json
from pathlib import Path
import plistlib
import re
import stat
import subprocess
import tarfile
import tempfile
import tomllib
import types
import uuid

from exec_trace import Raw

ROOT = Path(__file__).resolve().parents[2]
VOLUME = uuid.UUID("2913A3C9-CACD-44DB-A47E-90F19C3610A5")


def full_layout(members):
    """Export only directory metadata, parent first. Omit the mount root."""
    if len(members) != 246 or not members["private/var"].isdir():
        raise ValueError("unexpected first-install seed")
    rows = {}
    for name, entry in members.items():
        if not entry.isdir() or name == "private/var":
            continue
        path = name.removeprefix("private/var/")
        if (name == path or not 0 < len(path) < 192 or
                not re.fullmatch(r"[a-zA-Z0-9_./ -]+", path) or
                any(not s or s.startswith(".") for s in path.split("/")) or
                not 0 <= entry.uid < 65536 or not 0 <= entry.gid < 65536 or entry.mode & ~0o1777):
            raise ValueError("unsafe directory metadata")
        rows[path] = [path, entry.uid, entry.gid, entry.mode]
    if len(rows) != 188 or any("/" in s and s.rsplit("/", 1)[0] not in rows for s in rows):
        raise ValueError("incomplete directory tree")
    return [rows[k] for k in sorted(rows, key=lambda p: (p.count("/"), p))]


def startup_layout(members):
    """Export only fixed paths and numeric attributes. No archive bytes leave the host."""
    names = (
        "db", "db/com.apple.xpc.launchd", "db/com.apple.xpc.launchd/config",
        "db/DarwinDirectory", "db/DarwinDirectory/local", "db/DarwinDirectory/local/groups",
        "db/DarwinDirectory/local/users", "db/timezone", "log", "log/com.apple.xpc.launchd",
        "run", "tmp", "Keychains", "mobile", "mobile/Library", "mobile/Library/Preferences",
        "root", "root/Library", "root/Library/Preferences", "preferences", "empty", "folders",
        "db/lsd",
    )
    result = []
    for name in names:
        entry = members.get("private/var/" + name)
        if (not entry or not entry.isdir() or entry.uid not in (0, 64, 501) or
                entry.gid not in (0, 1, 3, 501) or entry.mode & ~0o1777):
            raise ValueError(f"unexpected startup directory {name}")
        result.append([name, entry.uid, entry.gid, entry.mode])
    record = members.get("private/var/db/DarwinDirectory/local/recordStore.data")
    if not record or not record.isfile() or (record.uid, record.gid, record.mode, record.size) != (0, 0, 0o644, 43016):
        raise ValueError("unexpected 24B156 directory store")
    return result


def job_id(program):
    """Match the trace identifier. Collisions and shared programs are possible."""
    if not isinstance(program, str) or not program.startswith(("/usr/", "/System/", "/bin/", "/sbin/")):
        return 0
    result = 2166136261
    for byte in program.encode("utf8"):
        result = ((result ^ byte) * 16777619) & 0xffffffff
    return result


def inspect_spawns(volume, jobs, trace):
    from boot_trace import decode

    programs = collections.defaultdict(set)
    for job in jobs.values():
        path = job.get("Program") or (job.get("ProgramArguments") or [None])[0]
        key = job_id(path)
        if key:
            programs[key].add(path)
    # Early startup helpers may be invoked before the LaunchDaemons catalog.
    # Match complete XML strings or NUL-terminated system paths in the local OS.
    for helper in ("/sbin/launchd", "/usr/libexec/MSUEarlyBootTask"):
        found = volume.lookup(helper)
        if not found or found[1] != 8:
            continue
        node = volume.inode(found[0])
        if not 0 < node.size <= 40 << 20:
            raise ValueError("unexpected startup helper size")
        pattern = (rb"(?:(<string>)|^|\0)(/(?:usr|bin|sbin|System)/[a-zA-Z0-9_/.+@~-]{1,1000})"
                   rb"(?(1)</string>|(?=\0))")
        for match in re.finditer(pattern, node.contents()):
            path = match[2].decode("ascii")
            if not any(part in ("", ".", "..") for part in path[1:].split("/")):
                key = job_id(path)
                if key:
                    programs[key].add(path)
    for line in decode(trace.read_bytes()):
        match = re.fullmatch(r"(?:SPAWN|EXEC) pid=(\d+) job=(\d+) error=(\d+)", line)
        if not match:
            continue
        candidates = programs[int(match[2])]
        if len(candidates) != 1:
            print(line, "local candidates", len(candidates))
            continue
        path, = candidates
        found = volume.lookup(path)
        print(line, "candidate", path, "OS type", found[1] if found else "missing")


def inspect_seed(volume, archive, layout=None, spawns=None, all_dirs=False):
    """Compare an existing seed to the startup directories and launch jobs without extracting."""
    with tarfile.open(archive, "r:gz") as source:
        members = {}
        for item in source:
            name = item.name
            if (name in members or name.split("/")[:2] != ["private", "var"] or
                    any(x in ("", ".", "..") for x in name.split("/")) or
                    not (item.isdir() or item.isfile() or item.issym())):
                raise ValueError("unexpected Data archive entry")
            members[name] = item
    if layout:
        if layout.resolve().is_relative_to(ROOT):
            raise ValueError("write startup metadata outside the checkout")
        rows = full_layout(members) if all_dirs else startup_layout(members)
        with layout.open("x", encoding="ascii") as stream:
            json.dump(rows, stream)
        print("Startup directories:", len(rows))
    print("Seed entries:", len(members))
    # These are the directories created by the pinned core's make-data-seed.py,
    # plus the launchd paths that occur in the supplied OS.
    for relative in ("db/lsd", "db/com.apple.xpc.launchd", "db/com.apple.xpc.launchd/config",
                     "log/com.apple.xpc.launchd", "keybags", "mobile/tmp", "tmp", "run",
                     "containers/Bundle", "containers/Data/System",
                     "containers/Shared/SystemGroup", "containers/Temp"):
        entry = members.get("private/var/" + relative)
        if entry and not entry.isdir():
            raise ValueError(f"non-directory at {relative}")
        state = f"{entry.uid}:{entry.gid} {entry.mode:04o}" if entry else "absent"
        print(relative, state)

    oid, kind = volume.lookup("/System/Library/xpc/launchd.plist")
    if kind != 8:
        raise ValueError("missing launchd job catalog")
    jobs = plistlib.loads(volume.inode(oid).contents())["LaunchDaemons"]
    print("LaunchDaemons catalog entries:", len(jobs))
    if spawns:
        inspect_spawns(volume, jobs, spawns)
    for label in ("logd", "notifyd", "configd", "securityd", "mobile.keybagd",
                  "watchdogd", "backboardd", "SpringBoard", "runningboardd", "WindowServer",
                  "mobileactivationd", "applekeystored", "trustd"):
        matches = [job for job in jobs.values() if job.get("Label") == "com.apple." + label]
        if len(matches) != 1:
            print(label, "catalog entries", len(matches))
            continue
        job, = matches
        program = job.get("Program") or (job.get("ProgramArguments") or [None])[0]
        found = volume.lookup(program) if program and program.startswith("/") else None
        state = "regular" if found and found[1] == 8 else "unresolved"
        # Only summarize static configuration. Do not print service names,
        # activation parameters or arbitrary nested KeepAlive conditions.
        keep = job.get("KeepAlive", "unset")
        print(label, state, "RunAtLoad", job.get("RunAtLoad", "unset"),
              "KeepAlive", "conditional" if isinstance(keep, dict) else keep,
              "MachServices", len(job.get("MachServices", {})))
    print("Static inputs only. No writable mount, service publication or process start inferred.")


def make(diting, os_image, output, inspect=False, layout=None, spawns=None, all_dirs=False):
    if all_dirs and not layout:
        raise ValueError("--all-dirs requires --layout")
    if (layout or spawns) and not inspect:
        raise ValueError("--layout and --spawns require --inspect")
    if output.resolve().is_relative_to(ROOT) or (not inspect and output.exists()):
        raise ValueError("use a fresh output outside Git")
    if os_image.stat().st_size != 10580131840:
        raise ValueError("require raw OS")
    pin = tomllib.loads((ROOT / "iphone-reference.toml").read_text("utf8"))["iphone_reference"]
    code = subprocess.check_output(["git", "-C", diting, "show",
                                    pin["revision"] + ":tools/apfs/apfs.py"])
    apfs = types.ModuleType("apfs")
    exec(compile(code, "apfs.py", "exec"), apfs.__dict__)
    apfs.open_image = Raw
    c = apfs.Container(os_image)
    try:
        v, = (v for v in c.volumes() if v.vol_uuid == VOLUME.bytes)
        oid, _ = v.lookup("/System/Library/CoreServices/SystemVersion.plist")
        version = plistlib.loads(v.inode(oid).contents())
        if (version.get("ProductName"), version.get("ProductVersion"), version.get("ProductBuildVersion")) != (
                "iPhone OS", "27.2.1", "24B156") or version.get("ReleaseType") == "Restore":
            raise ValueError("unexpected OS")
        if inspect:
            return inspect_seed(v, output, layout, spawns, all_dirs)
        start, kind = v.lookup("/private/var")
        counts = collections.Counter()
        seen = set()
        links = []
        total = 0

        def append(oid, kind, relative, archive):
            nonlocal total
            node = v.inode(oid)
            if node is None or node.ifmt != {4: stat.S_IFDIR, 8: stat.S_IFREG, 10: stat.S_IFLNK}[kind]:
                raise ValueError("unexpected var entry type")
            entry = tarfile.TarInfo(relative)
            entry.mode = stat.S_IMODE(node.mode)
            entry.uid, entry.gid = node.owner, node.group
            entry.mtime = node.mod_time // 1_000_000_000
            counts[kind] += 1
            if kind == 4:
                if oid in seen:
                    raise ValueError("directory cycle")
                seen.add(oid)
                entry.type = tarfile.DIRTYPE
                archive.addfile(entry)
                for name, child, t in sorted(v.dir_entries(oid)):
                    if name == "staged_system_apps":
                        continue
                    if name in ("", ".", "..") or "/" in name or "\\" in name or ":" in name:
                        raise ValueError("invalid APFS basename")
                    append(child, t, relative + "/" + name, archive)
            elif kind == 8:
                content = node.contents()
                if len(content) != node.size:
                    raise ValueError(f"short Data file {relative}")
                entry.size = len(content)
                total += entry.size
                archive.addfile(entry, io.BytesIO(content))
            else:
                entry.type = tarfile.SYMTYPE
                entry.linkname = node.symlink_target_bytes().decode("utf8")
                links.append(entry)

        with tempfile.TemporaryDirectory(dir=output.parent) as t:
            candidate = Path(t) / "input.tar.gz"
            with tarfile.open(candidate, "w:gz", compresslevel=3) as archive:
                append(start, kind, "private/var", archive)
                for link in links:
                    archive.addfile(link)
            candidate.rename(output)
        print(f"24B156 var including root: dirs={counts[4]} files={counts[8]} "
              f"links={counts[10]} file bytes={total} packed={output.stat().st_size}")
    finally:
        c.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ("diting", "os_image", "output"):
        parser.add_argument(field, type=Path)
    parser.add_argument("--inspect", action="store_true",
                        help="read an existing seed at OUTPUT and inspect the OS job catalog")
    parser.add_argument("--layout", type=Path, help="export startup directory metadata with --inspect")
    parser.add_argument("--all-dirs", action="store_true", help="include every seed directory below the mount point")
    parser.add_argument("--spawns", type=Path, help="match pmsg job IDs to local jobs and startup helpers")
    make(**vars(parser.parse_args()))

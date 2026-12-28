#!/usr/bin/env python3
"""Collect a local 24B156 first-install Data input without mounting the OS on Windows.

The tar is not an APFS volume. Process links only as metadata inside an
isolated target filesystem. Do not extract into a live host root.
"""
import argparse
import collections
import io
from pathlib import Path
import plistlib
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


def inspect_seed(volume, archive):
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
    print("Seed entries:", len(members))
    # These are the directories created by the pinned core's make-data-seed.py,
    # plus the launchd paths that occur in the supplied OS.
    for relative in ("db/com.apple.xpc.launchd", "db/com.apple.xpc.launchd/config",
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
    for label in ("logd", "notifyd", "configd", "securityd", "mobile.keybagd",
                  "watchdogd", "backboardd", "SpringBoard"):
        matches = [job for job in jobs.values() if job.get("Label") == "com.apple." + label]
        if len(matches) != 1:
            print(label, "catalog entries", len(matches))
            continue
        job, = matches
        program = job.get("Program") or (job.get("ProgramArguments") or [None])[0]
        found = volume.lookup(program) if program and program.startswith("/") else None
        state = "regular" if found and found[1] == 8 else "unresolved"
        print(label, state, "RunAtLoad", job.get("RunAtLoad", "unset"))
    print("Static inputs only. No writable mount, service publication or process start inferred.")


def make(diting, os_image, output, inspect=False):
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
            return inspect_seed(v, output)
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
    make(**vars(parser.parse_args()))

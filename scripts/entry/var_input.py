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


def make(diting, os_image, output):
    if output.resolve().is_relative_to(ROOT) or output.exists():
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
    make(**vars(parser.parse_args()))

#!/usr/bin/env python3
"""Read a local raw 24B156 APFS image through the driver's host block callback."""
import argparse
from pathlib import Path
import runpy
import subprocess
import tempfile
import tomllib
import types
import uuid

from boot_files import PREFIX, RESTORE_UUID, boot_files, command

HERE = Path(__file__).resolve().parent


class CallbackImage:
    def __init__(self, proc, size, source, offset, android):
        self.source, self.offset, self.android = source, offset, android
        self.proc, self.size, self.requests = proc, size, 0

    def read(self, off, length):
        if off < 0 or length <= 0 or (off | length) % 4096 or off + length > self.size:
            raise ValueError("outside aligned image bounds")
        out = bytearray()
        while length:
            n = min(512, length // 4096)
            self.proc.stdin.write(f"{off//4096} {n}\n".encode())
            self.proc.stdin.flush()
            if self.android:
                # Windows adb 1.0.40 translates binary LF even in shell -T.
                data = bytes.fromhex(self.proc.stdout.read(n * 8192).decode("ascii"))
            else:
                data = self.proc.stdout.read(n * 4096)
            if len(data) != n * 4096:
                raise IOError("callback failed or returned a short read")
            self.source.seek(self.offset + off)
            if self.source.read(len(data)) != data:
                raise IOError(f"callback data mismatch at offset {off}")
            self.requests += 1
            out.extend(data)
            length -= len(data)
            off += len(data)
        return bytes(out)

    def close(self):
        self.source.close()
        try:
            self.proc.stdin.write(b"0 0\n")
            self.proc.stdin.close()
        except BrokenPipeError:
            pass


def replay(repo, path, role, compiler, directory, serial=None, check_boot=False):
    pins = tomllib.loads((HERE.parents[2] / "iphone-reference.toml").read_text("utf8"))
    rev = pins["iphone_reference"]["revision"]

    def ref(name):
        return subprocess.check_output(["git", "-C", repo, "show", f"{rev}:{name}"])

    target = tomllib.loads(ref("migration/ios27/target.toml").decode())["images"]
    if check_boot and role not in ("OS", "RestoreRamDisk"):
        raise ValueError("boot files require an OS or RestoreRamDisk")
    offset = 0
    if role == "RestoreRamDisk":
        # v54ap erase restore disk, not the OS. Exclude IM4P from APFS offsets.
        offset, size, wanted = len(PREFIX), 59904 * 4096, RESTORE_UUID
    else:
        size = target[role.lower() + "_bytes"]
        wanted = target[role.lower() + "_volume_uuid"]
    if not path.is_file() or path.stat().st_size != size + offset:
        raise ValueError(f"unexpected {role} image size")
    with path.open("rb") as stream:
        if offset and stream.read(offset) != PREFIX:
            raise ValueError("unexpected 24B156 IM4P rdsk")
        if stream.read(36)[32:] != b"NXSB":
            raise ValueError("expected a raw APFS container")

    # Use the pinned reference parser without its native file backend.
    apfs = types.ModuleType("apfs")
    exec(compile(ref("tools/apfs/apfs.py"), "apfs.py", "exec"), apfs.__dict__)
    harness = runpy.run_path(str(HERE / "async-read.py"))
    source = harness["STUBS"] + harness["callback"]() + (HERE / "replay.cpp.in").read_text()
    with tempfile.TemporaryDirectory() as tmp:
        cpp, exe = Path(tmp)/"replay.cpp", Path(tmp)/"replay.exe"
        cpp.write_text(source, encoding="utf8")
        flags = ["-target", "aarch64-linux-musl", "-static", "-Os", "-DADB_TEXT", "-fno-exceptions",
                 "-fno-rtti"] if serial else []
        subprocess.run([*compiler, *flags, "-std=c++17", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                        "-DAPFS_REPLAY", "-I", HERE.parent, cpp, "-o", exe], check=True)
        kind = "rdsk" if offset else "raw"
        backend = "Android A" if serial else "host"
        with command(exe, path, size, kind, serial) as cmd, subprocess.Popen(
                cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
            disk = CallbackImage(proc, size, path.open("rb"), offset, bool(serial))
            apfs.open_image = lambda _: disk
            try:
                c = apfs.Container(str(path))
                if c.block_size != 4096 or c.nx["block_count"] * 4096 > size:
                    raise ValueError("invalid APFS geometry")
                volumes = [v for v in c.volumes() if uuid.UUID(bytes=v.vol_uuid) == uuid.UUID(wanted)]
                if len(volumes) != 1:
                    raise ValueError(f"expected one {role} volume with UUID {wanted}")
                v = volumes[0]
                # Compare the real destination across a split transfer and
                # at the end of the container, without copying the whole image.
                last = (c.nx["block_count"] - 1) * 4096
                disk.read(0, 33 * 4096)
                disk.read(last, 4096)
                print(f"{role} {v.volname} {wanted} xid={c.xid} sealed={v.sealed} "
                      f"callbacks={disk.requests} ({backend} file, no UFS driver or mount)", flush=True)
                if directory:
                    root = v.lookup("/")
                    if not root or root[1] != 4:
                        raise ValueError("no root directory")
                    try:
                        print("root entries", len(list(v.dir_entries(root[0]))))
                    except apfs.ApfsError as exc:
                        raise SystemExit(f"Reference directory reader failed after {disk.requests} "
                                         f"byte-matched callbacks: {exc}") from exc
                if check_boot:
                    boot_files(v, role)
                    print("matched block requests", disk.requests)
            finally:
                disk.close()
            if proc.wait(timeout=5):
                raise RuntimeError("callback process failed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--directory", action="store_true",
                        help="Also attempt directory traversal with the unmodified reference reader")
    parser.add_argument("--android", metavar="SERIAL", help="Replay in a temporary Android A shell process")
    parser.add_argument("--boot-files", action="store_true", help="Inspect launchd, dyld and SystemVersion")
    parser.add_argument("repo", type=Path, help="Local pinned diting repository")
    parser.add_argument("role", choices=("OS", "SystemOS", "AppOS", "RestoreRamDisk"))
    parser.add_argument("image", type=Path)
    parser.add_argument("compiler", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    replay(args.repo, args.image, args.role, args.compiler or ["clang++"], args.directory,
           args.android, args.boot_files)

"""Read-only APFS replay on an Android A lab phone, with host-side file inspection."""
from contextlib import contextmanager
import plistlib
import struct
import subprocess
import uuid

PREFIX = bytes.fromhex("30840ea000151604494d345016047264736b16013004840ea00000")
RESTORE_UUID = "41676158-FC39-48C0-B858-0A3A58807025"


@contextmanager
def command(exe, path, size, kind, serial):
    if not serial:
        yield [exe, path, str(size), kind]
        return
    adb = ["adb", "-s", serial]
    for prop, value in (("ro.product.device", "rothko"), ("ro.product.model", "2407FRK8EC"),
                        ("ro.boot.slot_suffix", "_a"), ("sys.boot_completed", "1")):
        if subprocess.check_output([*adb, "shell", "getprop", prop], timeout=8).strip().decode() != value:
            raise ValueError("expected the running Android A lab phone")
    remote = "/data/local/tmp/rothko-read-" + uuid.uuid4().hex

    def run(*args, timeout=12):
        subprocess.run([*adb, *args], check=True, timeout=timeout, stdout=subprocess.DEVNULL)

    run("shell", "mkdir", "-m", "700", remote)
    try:
        run("push", exe, remote + "/reader")
        run("shell", "chmod", "700", remote + "/reader")
        run("push", path, remote + "/image", timeout=120 + size // (4 << 20))
        yield [*adb, "shell", "-T", remote + "/reader", remote + "/image", str(size), kind]
    finally:
        run("shell", "rm", "-f", remote + "/reader", remote + "/image")
        run("shell", "rmdir", remote)


def boot_files(volume, role):
    def read(name, limit):
        entry = volume.lookup(name)
        if not entry or entry[1] != 8:
            raise ValueError(f"expected a regular file: {name}")
        inode = volume.inode(entry[0])
        if not inode or not inode.is_reg or not 0 < inode.size <= limit:
            raise ValueError(f"unexpected inode: {name}")
        raw = inode.contents()
        if len(raw) != inode.size:
            raise ValueError(f"short file: {name}")
        return raw

    version = plistlib.loads(read("/System/Library/CoreServices/SystemVersion.plist", 1 << 20))
    if (version.get("ProductName"), version.get("ProductVersion"),
        version.get("ProductBuildVersion")) != ("iPhone OS", "27.2.1", "24B156"):
        raise ValueError("unexpected system identity")
    restore = version.get("ReleaseType") == "Restore"
    if restore != (role == "RestoreRamDisk"):
        raise ValueError("restore and installed OS volumes are not interchangeable")
    print("iPhone OS 27.2.1 24B156", version.get("ReleaseType", "unspecified"))
    for name, kind in (("/sbin/launchd", 2), ("/usr/lib/dyld", 7)):
        raw = read(name, 32 << 20)
        magic, cpu, subtype, filetype, count, length = struct.unpack_from("<6I", raw)
        if ((magic, cpu, subtype & 0xffffff, filetype) != (0xfeedfacf, 0x100000c, 2, kind)
                or not count or count * 8 > length or length > len(raw) - 32):
            raise ValueError(f"unexpected arm64e Mach-O: {name}")
        print(name, len(raw), "arm64e", filetype)

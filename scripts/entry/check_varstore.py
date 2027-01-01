# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read F46al APFS metadata and optionally compare fixed settings on Android A."""
import argparse
import hashlib
import json
import plistlib
import runpy
from pathlib import Path
import stat
import struct
import tomllib
import types
import subprocess
import sys
from uuid import UUID

SIZE = 4096
BLOCKS = 2048 * 256
FIRST = 17409 * 256
UUID_BYTES = UUID("7ad6bd15-57cf-4a67-8800-8386fe888123").bytes
MARKER = b"K70U-VAR-1/17409/2048/24B156".ljust(SIZE, b"\0")


def valid(page):
    if len(page) != SIZE:
        return False
    a = b = 0
    mod = (1 << 32) - 1
    for word, in struct.iter_unpack("<I", page[8:]):
        a = (a + word) % mod
        b = (b + a) % mod
    lo = mod - (a+b) % mod
    hi = mod - (a+lo) % mod
    return struct.unpack_from("<II", page) == (lo, hi)


def superblock(page):
    return (valid(page) and page[72:88] == UUID_BYTES and
            struct.unpack_from("<4sIQ", page, 32) == (b"NXSB", SIZE, BLOCKS))


def inspect(read):
    if read(FIRST-256, 1) != MARKER:
        raise ValueError("missing or foreign varstore marker")
    nx = read(FIRST, 1)
    if not superblock(nx):
        raise ValueError("unexpected APFS container or checksum")
    count, _, base = struct.unpack_from("<IIQ", nx, 104)
    if not 0 < count <= 4096 or not 0 < base <= BLOCKS - count:
        raise ValueError("unexpected APFS checkpoint extent")
    data = read(FIRST+base, count)
    if len(data) != count * SIZE:
        raise ValueError("short checkpoint extent")
    xids = []
    for i in range(count):
        page = data[i*SIZE:(i+1)*SIZE]
        if page[32:36] == b"NXSB" and superblock(page):
            xids.append(struct.unpack_from("<Q", page, 16)[0])
    if not xids:
        raise ValueError("no valid checkpoint superblock")
    return len(xids), max(xids)


def space_blocks(read, xid):
    """Read free blocks from the main device of this checkpoint's space manager."""
    head = read(FIRST, 1)
    if not superblock(head):
        raise ValueError("invalid APFS header")
    count, _, base = struct.unpack_from("<IIQ", head, 104)
    if not 0 < count <= 4096 or not 0 < base <= BLOCKS-count:
        raise ValueError("invalid descriptor ring")
    data = read(FIRST+base, count)
    pages = [data[i*SIZE:(i+1)*SIZE] for i in range(count)]
    nx = [p for p in pages if superblock(p) and struct.unpack_from("<Q", p, 16)[0] == xid]
    if len(nx) != 1:
        raise ValueError("missing or duplicate checkpoint")
    desc, blocks, start, addr = struct.unpack_from("<IIQQ", nx[0], 104)
    index, length, first, used, oid = struct.unpack_from("<IIIIQ", nx[0], 136)
    if (desc != count or base != start or not 2 <= length <= count or index >= count
            or pages[(index+length-1) % count] != nx[0] or not oid
            or not 0 < used <= blocks <= BLOCKS or first >= blocks
            or addr < base+count or addr > BLOCKS-blocks):
        raise ValueError("invalid checkpoint geometry")
    matches = []
    for i in range(length-1):
        page = pages[(index+i) % count]
        tx, kind = struct.unpack_from("<QI", page, 16)
        flags, entries = struct.unpack_from("<II", page, 32)
        if (not valid(page) or tx != xid or kind & 0xffff != 12
                or entries > (SIZE-40)//40 or flags != int(i == length-2)):
            raise ValueError("invalid checkpoint mapping")
        for j in range(entries):
            obj, subtype, size, _, fs, key, pos = struct.unpack_from("<IIIIQQQ", page, 40+j*40)
            if key == oid and not fs:
                if (obj & 0xffff != 5 or subtype or size != SIZE or not addr <= pos < addr+blocks
                        or (pos-addr-first) % blocks >= used):
                    raise ValueError("unsupported space manager mapping")
                matches.append(pos)
    if len(matches) != 1:
        raise ValueError("missing or duplicate space manager")
    sm = read(FIRST+matches[0], 1)
    key, tx, kind, subtype, block_size = struct.unpack_from("<QQIII", sm, 8)
    total, free, tier2 = struct.unpack_from("<Q16xQ16xQ", sm, 48)
    if (not valid(sm) or key != oid or tx != xid or kind & 0xffff != 5 or subtype
            or block_size != SIZE or total != BLOCKS or tier2 or free > total):
        raise ValueError("invalid space manager")
    return free


def adb(*args):
    p = subprocess.run(["adb", *args], capture_output=True, timeout=45)
    if p.returncode:
        raise OSError("ADB read failed, check the Android A lab target")
    return p.stdout


def root(cmd):
    return adb("exec-out", "su", "-c", cmd)


def read(block, count):
    if not ((block == FIRST-256 and count == 1) or
            (FIRST <= block and 1 <= count <= 4096 and block+count <= FIRST+BLOCKS)):
        raise ValueError("outside the reserved varstore")
    page = root(f"dd if=/dev/block/sdc93 bs={SIZE} skip={block} count={count} 2>/dev/null")
    if len(page) != count * SIZE:
        raise OSError("short APFS metadata read")
    return page


PREFERENCES = (
    "/db/DarwinDirectory/local/recordStore.data",
    "/mobile/Library/Preferences/.GlobalPreferences.plist",
    "/mobile/Library/Preferences/com.apple.SetupAssistant.plist",
    "/mobile/Library/Preferences/com.apple.springboard.plist",
    "/preferences/SystemConfiguration/preferences.plist",
    "/mobile/Library/Preferences/com.apple.Preferences.plist",
)


class DataImage:
    """Bound APFS reads to the existing volume, including file extents."""
    def __init__(self, unused):
        self.size = SIZE * BLOCKS
        self.head = read(FIRST, 1)
        if not superblock(self.head):
            raise ValueError("unexpected APFS header")
        count, _, base = struct.unpack_from("<IIQ", self.head, 104)
        if not 0 < count <= 4096 or not 0 < base <= BLOCKS - count:
            raise ValueError("unexpected APFS extent")
        self.start = base * SIZE
        self.ring = read(FIRST + base, count)

    def read(self, off, length):
        if off < 0 or off % SIZE or length <= 0 or off + length > self.size:
            raise ValueError("invalid APFS read")
        if not off and length == SIZE:
            return self.head
        pos = off - self.start
        if 0 <= pos and pos + length <= len(self.ring):
            return self.ring[pos:pos+length]
        return read(FIRST + off // SIZE, (length + SIZE - 1) // SIZE)[:length]

    def close(self):
        pass


def validate_preference(contents):
    # Never print keys, values or parser errors containing private data.
    try:
        record = plistlib.loads(contents)
    except Exception:
        raise ValueError("unreadable settings plist") from None
    if not isinstance(record, dict):
        raise ValueError("expected a settings dictionary")


# Executables on the pinned 24B156 OS under /private/var/staged_system_apps.
SYSTEM_APPS = {
    "Calculator": ("com.apple.calculator", 1708192, "cc0c1bf62a97905e78c58a00c3b1136a86c88657ddc549c2717b559ecf51718c"),
    "Contacts": ("com.apple.MobileAddressBook", 246240, "384747a33437c84728129f5ec1f3581bd8be1346d27f74d4a6880ae5758535b3"),
    "Files": ("com.apple.DocumentsApp", 805696, "4c57fe0becfa8c83c0db65d5a48fc7261ac3332ddbe9820daaf773f80e6f7736"),
    "MobileCal": ("com.apple.mobilecal", 2832848, "e46f7d07d8d785f1fcc6ab4d6f94b3ea3e2b3fb75b5c97f51c0140c8882196ce"),
    "MobileTimer": ("com.apple.mobiletimer", 1197056, "c37662cb5b7d93cf3780cb66ea93a1252e24a8f4b8600c466058c34b2c6982e2"),
}


def system_apps(volume):
    """Locate only selected Apple bundles. Never report unrelated names or UUIDs."""
    marker = volume.lookup("/db/.rothko-24B156-apps-full" if BLOCKS == 4096 * 256
                           else "/db/.rothko-24B156-apps-v1")
    if not marker or marker[1] != 8 or volume.lookup("/.rothko-24B156-apps.tmp"):
        raise ValueError("no completion marker or partial app copy remains")
    found = {}

    def inspect_dir(oid, location):
        for name, bundle, kind in volume.dir_entries(oid):
            app = name.removesuffix(".app")
            if app not in SYSTEM_APPS or name != app+".app":
                continue
            if kind != 4 or app in found:
                raise ValueError(f"duplicate or invalid {app} bundle")
            identifier, size, digest = SYSTEM_APPS[app]
            entries = {n: obj for n, obj, t in volume.dir_entries(bundle) if t == 8}
            if not {app, "Info.plist"} <= entries.keys():
                raise ValueError(f"incomplete {app} bundle")
            plist, binary = (volume.inode(entries[n]) for n in ("Info.plist", app))
            if not 0 < plist.size <= 1 << 20 or binary.size != size:
                raise ValueError(f"unexpected {app} file size")
            try:
                info = plistlib.loads(plist.contents())
            except Exception:
                raise ValueError(f"unreadable {app} metadata") from None
            if (not isinstance(info, dict) or info.get("CFBundleIdentifier") != identifier or
                    info.get("CFBundleExecutable") != app or
                    hashlib.sha256(binary.contents()).hexdigest() != digest):
                raise ValueError(f"unexpected {app} identity or executable")
            found[app] = location

    staged = volume.lookup("/staged_system_apps")
    if staged and staged[1] == 4:
        inspect_dir(staged[0], "staged")
    for root in ("/containers/Bundle/Application", "/containers/Bundle/iOSSystem"):
        parent = volume.lookup(root)
        if parent and parent[1] == 4:
            for _, oid, kind in volume.dir_entries(parent[0]):
                if kind == 4:
                    inspect_dir(oid, "container")
    if found.keys() != SYSTEM_APPS.keys():
        raise ValueError("missing selected bundles: " + ", ".join(sorted(SYSTEM_APPS.keys()-found.keys())))
    return found


def icon_entries(node):
    """Report only known identifiers in the dock and page lists, including folders."""
    if not 0 < node.size <= 2 << 20:
        raise ValueError("unexpected icon state size")
    data = node.contents()
    if len(data) != node.size:
        raise ValueError("short icon state read")
    try:
        root = plistlib.loads(data)
    except Exception:
        raise ValueError("unreadable icon state") from None
    if not isinstance(root, dict) or not isinstance(root.get("iconLists"), list):
        raise ValueError("unknown icon state layout")
    known = {"com.apple.Preferences": "Preferences", "com.apple.mobilephone": "MobilePhone"}
    known.update({spec[0]: name for name, spec in SYSTEM_APPS.items()})
    counts = dict.fromkeys(known.values(), 0)
    stack = [root["iconLists"], root.get("buttonBar", [])]
    for _ in range(16384):
        if not stack:
            return counts
        item = stack.pop()
        if isinstance(item, list):
            if len(stack) + len(item) > 16384:
                break
            stack.extend(item)
        elif isinstance(item, dict):
            for key in ("iconLists", "displayIdentifier"):
                if key in item:
                    stack.append(item[key])
        elif isinstance(item, str) and item in known:
            counts[known[item]] += 1
    raise ValueError("oversized or cyclic icon lists")


def migration_state(volume, app_paths=False):
    """Inspect only the migration request and known installation records."""
    def entries(path):
        directory = volume.lookup(path)
        if not directory:
            return []
        if directory[1] != 4:
            raise ValueError("unexpected migration directory type")
        return volume.dir_entries(directory[0])

    result = {}
    preferences = {}
    saved_store = None
    for key, path in (
        ("ls_saved", "/db/.rothko-24B156-ls-v1"),
        ("saved", "/db/.rothko-24B156-migration-v1.plist"),
        ("current", "/mobile/Library/Preferences/com.apple.migration.plist"),
        ("trigger", "/datamigrator/migrate"),
        ("icons", "/mobile/Library/SpringBoard/IconState.plist"),
        ("desired", "/mobile/Library/SpringBoard/DesiredIconState.plist"),
    ):
        item = volume.lookup(path)
        result[key] = bool(item)
        if not item:
            continue
        node = volume.inode(item[0])
        if item[1] != 8 or not stat.S_ISREG(node.mode):
            raise ValueError(f"invalid migration file type for {key}")
        if app_paths and key in ("icons", "desired"):
            # A newer SpringBoard layout must not hide independent LS evidence.
            try:
                result[key + "_entries"] = icon_entries(node)
            except ValueError:
                result[key + "_entries"] = "unverified"
        if key == "ls_saved":
            if node.size != 10108928:
                raise ValueError("unexpected size of retained LaunchServices cache")
            saved_store = item[0]
        if key == "trigger" and node.size:
            raise ValueError("expected an empty migration trigger")
        if key in ("saved", "current"):
            if not 0 < node.size <= 1 << 20:
                raise ValueError("invalid migration preference length")
            data = node.contents()
            if len(data) != node.size:
                raise ValueError("short migration preference read")
            validate_preference(data)
            preferences[key] = data

    # Compare the saved and regenerated bytes without disclosing keys or values.
    # Equal preferences cannot establish that any migrator ran.
    result["preferences_identical"] = (preferences["current"] == preferences["saved"]
                                       if len(preferences) == 2 else None)

    # Include containerized daemons without printing their names or identifiers.
    def libraries(base):
        names = [name for name, _, kind in entries(base) if kind == 4]
        if len(names) > 256 or any("/" in n or n in ("", ".", "..") for n in names):
            raise ValueError("unexpected daemon directory layout")
        return [f"{base}/{name}/Library" for name in names]

    leaves = ("SystemAppState.plist", "LastBuildInfo.plist",
              "LastLaunchServicesMap.plist", "PreInstallConsentSet.plist")
    result.update(dict.fromkeys(leaves, 0))
    for lib in ["/mobile/Library", "/installd/Library", *libraries("/containers/Data/System")]:
        for name, _, kind in entries(lib + "/MobileInstallation"):
            if kind == 8 and name in leaves:
                result[name] += 1
    stores, system_stores = [], []
    prefix = "com.apple.LaunchServices-"
    for lib in ["/mobile/Library", *libraries("/mobile/Containers/Data/InternalDaemon")]:
        for name, oid, kind in entries(lib + "/Caches"):
            if kind != 8:
                continue
            if name.startswith(prefix):
                stores.append((lib, name, oid))
            elif name.startswith("SystemDataOnly-" + prefix):
                system_stores.append((lib, name.removeprefix("SystemDataOnly-"), oid))
    result["ls_caches"] = len(stores)
    result["ls_system_caches"] = len(system_stores)
    if app_paths:
        if len(stores) != 1:
            raise ValueError("expected exactly one user LaunchServices cache")
        lib, leaf, active = stores[0]
        if saved_store == active:
            raise ValueError("active and retained caches share an inode")

        def read_cache(oid):
            node = volume.inode(oid)
            if not stat.S_ISREG(node.mode) or not 0 < node.size <= 32 << 20:
                raise ValueError("unexpected LaunchServices cache")
            data = node.contents()
            if len(data) != node.size:
                raise ValueError("short LaunchServices cache read")
            return data

        data = read_cache(active)
        # Names and bundle identifiers can exist before registration. Report
        # only known path tokens, never unrelated strings from the database.
        def hits(blob):
            return {name: blob.count(f"/Applications/{name}.app".encode())
                    for name in ("Preferences", "MobilePhone", *SYSTEM_APPS)}

        result["app_path_hits"] = hits(data)
        result["ls_bytes"] = len(data)
        if system_stores:
            if len(system_stores) != 1 or system_stores[0][:2] != (lib, leaf):
                raise ValueError("unpaired SystemDataOnly cache")
            system = system_stores[0][2]
            if system in (active, saved_store):
                raise ValueError("SystemDataOnly cache shares an inode")
            blob = read_cache(system)
            result["ls_system_bytes"] = len(blob)
            result["system_path_hits"] = hits(blob)
        if saved_store is not None:
            old = volume.inode(saved_store).contents()
            if len(old) != 10108928:
                raise ValueError("short retained cache read")
            result["ls_identical"] = old == data
            result["saved_path_hits"] = hits(old)
    return result


def check_over_program(volume, expected):
    directory = volume.lookup("/ngpu")
    if not directory or directory[1] != 4:
        raise ValueError("missing owner directory")
    root = volume.inode(directory[0])
    if not stat.S_ISDIR(root.mode) or root.owner or stat.S_IMODE(root.mode) != 0o755:
        raise ValueError("unexpected owner directory metadata")
    item = volume.lookup("/ngpu/rothko-over")
    if not item or item[1] != 8:
        raise ValueError("missing standalone GPU client")
    binary = volume.inode(item[0])
    if (not stat.S_ISREG(binary.mode) or stat.S_IMODE(binary.mode) != 0o755 or
            binary.owner != 0 or binary.parent_id != directory[0] or
            binary.nlink != 1 or not 0 < binary.size <= 1 << 20):
        raise ValueError("unexpected GPU client metadata")
    data = binary.contents()
    if len(data) != binary.size or hashlib.sha256(data).hexdigest() != expected:
        raise ValueError("unexpected GPU client executable")
    return binary.size, binary.group


def fingerprints(diting, xid, validate=False, apps=False, migration=False, preferences_pmsg=None, app_paths=False,
                 over_program=False):
    pin = Path(__file__).resolve().parents[2] / "iphone-reference.toml"
    rev = tomllib.loads(pin.read_text(encoding="utf8"))["iphone_reference"]["revision"]
    code = subprocess.check_output(["git", "-C", diting, "show", rev + ":tools/apfs/apfs.py"])
    apfs = types.ModuleType("apfs")
    exec(compile(code, "apfs.py", "exec"), apfs.__dict__)
    apfs.open_image = DataImage
    container = apfs.Container("varstore")
    if container.xid != xid:
        raise ValueError("checkpoint changed or does not match APFS parser")
    volume, = container.volumes()
    if volume.vol_uuid != UUID("11d026ae-d2ce-41fb-bdc3-61ad7a156e55").bytes:
        raise ValueError("unexpected Data UUID")
    if over_program:
        package = runpy.run_path(str(pin.parent / "kits/rothko/ssh/package.py"))
        size, gid = check_over_program(volume, package["OVER_SHA256"])
        print(f"rothko-over: {size} bytes, 0:{gid} mode 0755, single link, pinned SHA-256 matched")
    if preferences_pmsg:
        from preferences_fault import correlate
        for row in correlate(volume, preferences_pmsg.read_bytes()):
            print(row)
    if migration or app_paths:
        print("Migration records", migration_state(volume, app_paths))
        if app_paths:
            print("Cache paths and stored icon entries do not prove visibility or launch.")
        print("Presence or removal of a trigger alone cannot establish migration success.")
    if apps:
        for name, location in sorted(system_apps(volume).items()):
            print(f"{name} {location}, 24B156 bundle identity and executable SHA-256 OK")
        print("Bundle presence alone does not verify registration or launch.")
    found = {}
    for name in PREFERENCES:
        entry = volume.lookup(name)
        if not entry:
            continue
        node = volume.inode(entry[0])
        if not stat.S_ISREG(node.mode) or not 0 < node.size <= 1024 * 1024:
            raise ValueError("expected a small regular settings file")
        contents = node.contents()
        if len(contents) != node.size:
            raise ValueError("short settings read")
        if validate and name.endswith(".plist"):
            validate_preference(contents)
        found[name] = [entry[0], node.create_time, hashlib.sha256(contents).hexdigest()]
    if not found:
        raise ValueError("no settings records found")
    if validate:
        count = sum(name.endswith(".plist") for name in found)
        if not count:
            raise ValueError("no settings plists found")
        print(f"Parsed {count} settings dictionaries")
    return found


def compare(baseline, current):
    if not baseline or not set(baseline) <= set(PREFERENCES):
        raise ValueError("unexpected baseline")
    same = 0
    for name, before in baseline.items():
        now = current.get(name)
        obj = bool(now and before[:2] == now[:2])
        digest = bool(now and before[2] == now[2])
        same += int(obj and digest)
        print(f"{Path(name).name} same_object={obj} same_bytes={digest}")
    if same != len(baseline):
        raise ValueError("settings changed, check whether user space updated them")


def select_layout(mib):
    global BLOCKS, FIRST, MARKER
    version, start = {2048: (1, 17409), 4096: (2, 16384)}[mib]
    BLOCKS, FIRST = mib * 256, start * 256
    MARKER = f"K70U-VAR-{version}/{start}/{mib}/24B156".encode().ljust(SIZE, b"\0")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data-mib", type=int, choices=(2048, 4096), default=2048)
    parser.add_argument("--space", action="store_true", help="read the APFS main-device free block count")
    parser.add_argument("--after", type=int, help="require a newer checkpoint than this xid")
    parser.add_argument("--diting", type=Path, help="pinned APFS reader repository")
    parser.add_argument("--preferences-pmsg", type=Path, help="match Preferences trap stacks to Data crash reports")
    parser.add_argument("--over-program", action="store_true", help="verify owner GPU client metadata and digest")
    parser.add_argument("--app-paths", action="store_true", help="compare selected LS cache paths and SpringBoard icon entries")
    parser.add_argument("--migration-state", action="store_true",
                        help="inspect trigger, saved preferences and installation cache counts")
    parser.add_argument("--staged-apps", action="store_true", help="check selected 24B156 bundle locations and executables")
    parser.add_argument("--validate-plists", action="store_true",
                        help="parse present settings dictionaries without printing any contents")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--save", type=Path, help="new private settings fingerprint file")
    mode.add_argument("--compare", type=Path, help="compare against private fingerprints")
    args = parser.parse_args()
    select_layout(args.data_mib)
    if bool(args.diting) != bool(args.save or args.compare or args.validate_plists or args.staged_apps
                                or args.migration_state or args.preferences_pmsg or args.app_paths or args.over_program):
        parser.error("use --diting with --save, --compare, --staged-apps, --validate-plists, --migration-state, --app-paths, --over-program or --preferences-pmsg")
    for name, want in (("ro.product.device", b"rothko"), ("ro.product.model", b"2407FRK8EC"),
                       ("ro.boot.slot_suffix", b"_a"), ("sys.boot_completed", b"1")):
        if adb("shell", "getprop", name).strip() != want:
            raise ValueError("expected the K70U lab phone on Android A")
    if (root("readlink -f /dev/block/by-name/unixnu").strip() != b"/dev/block/sdc93" or
            root("blockdev --getsize64 /dev/block/sdc93").strip() != b"21475852288" or
            root("cat /sys/class/block/sdc93/start").strip() != b"991262720"):
        raise ValueError("unexpected lab disk layout")
    count, xid = inspect(read)
    print(f"varstore marker, NXSB and UUID OK, valid checkpoints={count} newest_xid={xid}")
    if args.after is not None and xid <= args.after:
        raise ValueError("checkpoint did not advance")
    if args.space:
        free = space_blocks(read, xid)
        print(f"APFS free_blocks={free}/{BLOCKS} free_bytes={free*SIZE} free_MiB={free/256:.2f}")
    if args.diting:
        records = fingerprints(args.diting, xid, args.validate_plists, args.staged_apps,
                               args.migration_state, args.preferences_pmsg, args.app_paths, args.over_program)
        if args.save:
            with args.save.open("x", encoding="utf8") as out:
                json.dump(records, out)
            print(f"Saved {len(records)} local fingerprints")
        elif args.compare:
            compare(json.loads(args.compare.read_text(encoding="utf8")), records)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.TimeoutExpired) as exc:
        sys.exit(str(exc))

# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read K70U APFS metadata and optionally compare fixed settings on Android A."""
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
RECORD = FIRST - 256
PARTITION = "sdc93"
DEDICATED_MIB = 262144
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
    if read(RECORD, 1) != MARKER:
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
    if not ((block == RECORD and count == 1) or
            (FIRST <= block and 1 <= count <= 4096 and block+count <= FIRST+BLOCKS)):
        raise ValueError("outside the reserved varstore")
    page = root(f"dd if=/dev/block/{PARTITION} bs={SIZE} skip={block} count={count} 2>/dev/null")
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
        blocks = (length + SIZE - 1) // SIZE
        return b"".join(read(FIRST + off // SIZE + i, min(blocks-i, 4096))
                        for i in range(0, blocks, 4096))[:length]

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


FULL_SYSTEM_APPS = {
    **SYSTEM_APPS,
    "AegirProxyApp": ("com.apple.NanoUniverse.AegirProxyApp", 73104, "40d3e8509a45c262483aa7ede433a7f1ad38eca2748e7f86c9b43b1463166350"),
    "AppStore": ("com.apple.AppStore", 12323280, "adc6fb242ec7b813ab914e33fb742dfa3bac45ec759e48ebd1c3c13bf20ddcd9"),
    "AppleTV": ("com.apple.tv", 199488, "0df7d609e612293862335925c2263bc5c944959057bbd788f185277236ada38f"),
    "AppleVisionProApp": ("com.apple.visionproapp", 2278176, "e3934d422a6ec86edc560993925e883c0d1d8335740189d7967764adbfd9cdb8"),
    "Books": ("com.apple.iBooks", 13274656, "72371ef0a8abcb1ff2e319a890820cb55d7bd7c96621e05657356bef139d5b8d"),
    "Bridge": ("com.apple.Bridge", 4473312, "c337e87e4840b1ee8e012fd777d67b45b52a78f2947c8e8bffa7b2b95e7b6348"),
    "Camera": ("com.apple.camera", 115632, "627df654ec71562535a31b069e47a66dfba0ad917fb9bf40ec853eeea6cf1dd5"),
    "Compass": ("com.apple.compass", 208880, "1b5c878cbe9c32e6655b0e46ca19b3163e78567f4e49e55315c183ddc9fa5056"),
    "EmojiPoster": ("com.apple.EmojiPoster", 90320, "baf7c000ac370121cac16b2b9d46aec0a545c962c099f54cac957616d3c66306"),
    "FaceTime": ("com.apple.facetime", 1475808, "d3b1cc7d66843b26a7f921798ae3c9f339b6cf39b64db50cb115d95a457dd413"),
    "FindMy": ("com.apple.findmy", 9591312, "b0c5e5ce91305d1fbf84f502e2718d2339b07e81815b5bce4ba4b14dcfb91bce"),
    "Fitness": ("com.apple.Fitness", 11797776, "8f8697c2b890b29dadfe4e2967472f42f7ddd0e155d7ed4fc88a321826fc6576"),
    "Freeform": ("com.apple.freeform", 30267088, "e4bbd1e2623de9e169c8dde32eaca6581387fd15cdaf06960bb5580a2a3f1069"),
    "Games": ("com.apple.games", 414512, "bc500679ccf5d0e474d9de48e907f276f97f9bfbd68cff3c3175ae3642ec5d42"),
    "GradientPoster": ("com.apple.GradientPoster", 73408, "02ebe4af33e3f481db13600c1bc6cea956cb5db7597ec560c489d188365ed0e5"),
    "Health": ("com.apple.Health", 5170928, "ffcae5b04eb91707de846b7c2c1b6f920af01f68e7f29e4605ccd66e0c081d10"),
    "Home": ("com.apple.Home", 1683504, "5bf522e2f3d5b72b3989c927eaa58318e393335e2c6e37d89a27eb2ba3eb11b9"),
    "Image Playground": ("com.apple.GenerativePlaygroundApp", 263600, "1311959e2cd1945a029187fd393028dbe9b7ff3dfe895d3668768ae84f333200"),
    "Journal": ("com.apple.journal", 13619440, "87548998497fb2e711f35caba2383d40a93c4270d0027c9d8b6f84ef5def095c"),
    "KaleidoscopePosterApp": ("com.apple.Posters.KaleidoscopePosterApp", 74416, "e0bfd6500579b461c6a2fc48f3b9ee8ee236b10931899603093e8d49231c9b84"),
    "Magnifier": ("com.apple.Magnifier", 83024, "669acf12f15a43316c585f18132d0cd39b2a865051fcec5ae84b18c1f5b132b2"),
    "Maps": ("com.apple.Maps", 31768320, "ffd33e787868e1249013ccceca11d137a5142c8244688d32752c429dc9b9bf31"),
    "Measure": ("com.apple.measure", 5280704, "c6c3cf9200a9d4254fb5e11cd99587529639d1019918a5c99d49a4926c02ed7c"),
    "MobileMail": ("com.apple.mobilemail", 10145152, "86a5bf1ade7f94614d6d932ec3f7582d18ab8546af4533ddaa2a15cfca50b0e4"),
    "MobileNotes": ("com.apple.mobilenotes", 8164880, "5fb89ae51a52288e78514e4145546405d13361727f16ea46533371a852642716"),
    "MobileSMS": ("com.apple.MobileSMS", 357216, "aef0b272e57568c663457692133b8938cbe5e23f4c34e1eb3d0f48e66502bfe0"),
    "MobileSafari": ("com.apple.mobilesafari", 95120, "55254d6e66f174211885b6bfe9dff44d696762257fdecb877dd1a3a5b0bfe999"),
    "MobileStore": ("com.apple.MobileStore", 136688, "fae4aa52ade51665c8472ccff077ffbb60f218cde33effabfae871be09d38346"),
    "Music": ("com.apple.Music", 23930000, "c9ef76e0674b785fcebec515c643eec4f325f2d5b87698c796c8cbd22578259b"),
    "News": ("com.apple.news", 1011840, "ffec1d0bb2ec6ca7009502e5f22fb0ed4ca5512235570a7d83b529bc1d92f072"),
    "Passbook": ("com.apple.Passbook", 238240, "cdbb51a28800a3fe6665b37800027fca87d86bd6a106853e51b67b2c4edc08d9"),
    "Passwords": ("com.apple.Passwords", 157200, "b1acda2ae49c4dbe50c2c844579e29bbd3fd187a8c0093e44989e23ef8d0de90"),
    "Photos": ("com.apple.mobileslideshow", 587872, "a47b78d695923325aaecd87bc469a785521f93b669632450cfb2d2eae54df927"),
    "Podcasts": ("com.apple.podcasts", 6991040, "451b17b4fe5fb78ba8c418e415b3bb48f7894097fc1f135fed3d4d818364970b"),
    "Preview": ("com.apple.Preview", 2778992, "74d441551a80b546f552729b92565f4176a1c8aab2ee83f925401ded750eed7d"),
    "PridePosterApp": ("com.apple.PridePoster", 74352, "96782f68a6c9cd231efcebccf91559a6ca29f557ac0c6b002eb7fdfaa6dc6d31"),
    "Reminders": ("com.apple.reminders", 9112096, "833650c37ab97e7521949506885cbf70f1919e9006fec7e0e2bc3dc537026cb8"),
    "SequoiaTranslator": ("com.apple.Translate", 4945008, "4c714916549bbc7e2b231011c10a442ca132b5e09d25680a091aac2c11f4e4d0"),
    "Shortcuts": ("com.apple.shortcuts", 1545168, "eaefe2937a94104ed6eaf67e61e84eb30a95f43a33b3abd47f3d46791467c10f"),
    "SiriApp": ("com.apple.SiriApp", 97440, "a16562bafb89b31fda2e190ddae1566a6ef96511e45d54c8e91b4437e436fd06"),
    "Stocks": ("com.apple.stocks", 549024, "ba03a3db120c3f9a7298de4ded9723533123dd898e553ef81c5027533db14d1f"),
    "TVRemote": ("com.apple.TVRemoteApp", 198112, "5c88fa25ee90b0a7edabfc636e9d3d8fc3c2a7f3fb05ccfdb08b09f212f10255"),
    "Tips": ("com.apple.tips", 1226336, "6a840a0cf6bf442102157a7d054ef85a9f32896d7c24be6636472513298aacf9"),
    "UnityPosterApp": ("com.apple.Posters.UnityPosterApp", 74128, "9760755c4077f4f0d95936131ea1ffa543bfd8e59f7498cf901342ae03846a22"),
    "VoiceMemos": ("com.apple.VoiceMemos", 3850576, "9571da9b6793a07f0f276bd52b5b3b5a5d627dba487b2f9d12ab7ac8dad52796"),
    "Weather": ("com.apple.weather", 17719952, "173e4e426077a920ed9013c087535e954d778754f2a5a1459195cde027282bbf"),
    "WeatherPosterApp": ("com.apple.Posters.WeatherPosterApp", 73584, "b42f41ad90b381b16bc54d97d1eac5eb1e14f8fa80e161c34d033d2b9b99f481"),
}


def full_layout():
    return BLOCKS in (4096 * 256, DEDICATED_MIB * 256)


def poster_providers(volume, bundle):
    """Count embedded PosterKit providers without disclosing extension identities."""
    count = 0
    directories, seen = set(), set()
    for name, directory, kind in volume.dir_entries(bundle):
        if name not in ("Extensions", "PlugIns"):
            continue
        if kind != 4 or name in directories or directory in directories:
            raise ValueError("invalid extension directory")
        directories.update((name, directory))
        for leaf, child, child_kind in volume.dir_entries(directory):
            if not leaf.endswith(".appex"):
                continue
            if child_kind != 4 or child in seen or len(seen) >= 64:
                raise ValueError("invalid embedded extension")
            seen.add(child)
            nodes = [(oid, typ) for tag, oid, typ in volume.dir_entries(child)
                     if tag == "Info.plist"]
            if len(nodes) != 1 or nodes[0][1] != 8:
                raise ValueError("missing or invalid extension metadata")
            node = volume.inode(nodes[0][0])
            if not 0 < node.size <= 1 << 20:
                raise ValueError("unexpected extension metadata size")
            data = node.contents()
            if len(data) != node.size:
                raise ValueError("short extension metadata")
            try:
                info = plistlib.loads(data)
                points = [info.get(section, {}).get(key) for section, key in (
                    ("EXAppExtensionAttributes", "EXExtensionPointIdentifier"),
                    ("NSExtension", "NSExtensionPointIdentifier"))]
            except Exception:
                raise ValueError("unreadable extension metadata") from None
            if "com.apple.posterkit.provider" in points:
                count += 1
    return count


def system_apps(volume, *, providers=None):
    """Locate only selected Apple bundles. Never report unrelated names or UUIDs."""
    expected = FULL_SYSTEM_APPS if full_layout() else SYSTEM_APPS
    marker = volume.lookup("/db/.rothko-24B156-apps-full" if full_layout()
                           else "/db/.rothko-24B156-apps-v1")
    if not marker or marker[1] != 8 or volume.lookup("/.rothko-24B156-apps.tmp"):
        raise ValueError("no completion marker or partial app copy remains")
    found = {}

    def inspect_dir(oid, location):
        for name, bundle, kind in volume.dir_entries(oid):
            app = name.removesuffix(".app")
            if app not in expected or name != app+".app":
                continue
            if kind != 4 or app in found:
                raise ValueError(f"duplicate or invalid {app} bundle")
            identifier, size, digest = expected[app]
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
            if providers is not None:
                count = poster_providers(volume, bundle)
                if count:
                    providers[app] = count

    staged = volume.lookup("/staged_system_apps")
    if staged and staged[1] == 4:
        inspect_dir(staged[0], "staged")
    for root in ("/containers/Bundle/Application", "/containers/Bundle/iOSSystem"):
        parent = volume.lookup(root)
        if parent and parent[1] == 4:
            for _, oid, kind in volume.dir_entries(parent[0]):
                if kind == 4:
                    inspect_dir(oid, "container")
    if found.keys() != expected.keys():
        raise ValueError("missing selected bundles: " + ", ".join(sorted(expected.keys()-found.keys())))
    return found


def icon_entries(node, apps=None):
    """Count known identifiers in the dock and pages, including folders."""
    return icon_layout(node, apps)[0]


def icon_layout(node, apps=None):
    """Keep explicit SpringBoard exclusions separate from absent page entries."""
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
    if apps is None:
        apps = SYSTEM_APPS
    known.update({spec[0]: name for name, spec in apps.items()})
    excluded = root.get("ignored", [])
    if (isinstance(excluded, list) and len(excluded) <= 16384 and
            all(isinstance(item, str) for item in excluded)):
        ignored = sorted({known[item] for item in excluded if item in known})
    else:
        ignored = "unverified"
    counts = dict.fromkeys(known.values(), 0)
    stack = [root["iconLists"], root.get("buttonBar", [])]
    for _ in range(16384):
        if not stack:
            return counts, ignored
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
    saved_stores = {}
    apps = FULL_SYSTEM_APPS if full_layout() else SYSTEM_APPS
    for key, path in (
        ("ls_saved", "/db/.rothko-24B156-ls-v1"),
        ("ls_saved_v2", "/db/.rothko-24B156-ls-v2"),
        ("ls_last", "/db/.rothko-24B156-ls-last"),
        ("ls_full_last", "/db/.rothko-24B156-ls-full-last"),
        ("ls_full16_last", "/db/.rothko-24B156-ls-full16-last"),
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
                result[key + "_entries"], result[key + "_ignored"] = icon_layout(node, apps)
            except ValueError:
                result[key + "_entries"] = result[key + "_ignored"] = "unverified"
        if key in ("ls_saved", "ls_saved_v2", "ls_last", "ls_full_last", "ls_full16_last"):
            expected = {"ls_saved": 10108928, "ls_full_last": 11489280,
                        "ls_full16_last": 11501568}.get(key, 10158080)
            if node.size != expected or item[0] in saved_stores:
                raise ValueError("unexpected size or alias of retained LaunchServices cache")
            suffix = {"ls_saved": "", "ls_saved_v2": "_v2", "ls_last": "_last",
                      "ls_full_last": "_full_last", "ls_full16_last": "_full16_last"}[key]
            saved_stores[item[0]] = (suffix, expected)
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
        if active in saved_stores:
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
                    for name in ("Preferences", "MobilePhone", *apps)}

        result["app_path_hits"] = hits(data)
        result["ls_bytes"] = len(data)
        if system_stores:
            if len(system_stores) != 1 or system_stores[0][:2] != (lib, leaf):
                raise ValueError("unpaired SystemDataOnly cache")
            system = system_stores[0][2]
            if system == active or system in saved_stores:
                raise ValueError("SystemDataOnly cache shares an inode")
            blob = read_cache(system)
            result["ls_system_bytes"] = len(blob)
            result["system_path_hits"] = hits(blob)
        for saved_store, (suffix, expected) in saved_stores.items():
            old = volume.inode(saved_store).contents()
            if len(old) != expected:
                raise ValueError("short retained cache read")
            result["ls_identical" + suffix] = old == data
            result["saved_path_hits" + suffix] = hits(old)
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
                 over_program=False, icon_faults=False, icon_cache=False):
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
    if icon_cache:
        from icon_cache import summary
        known = {app: spec[0] for app, spec in FULL_SYSTEM_APPS.items()}
        known.update(Preferences="com.apple.Preferences", MobilePhone="com.apple.mobilephone")
        print("24B156 icon cache", summary(volume, known))
        print("Assumes tight RGBA16F at 204x204. Cache contents do not prove texture use or visibility.")
    if icon_faults:
        from preferences_fault import icon_fault_summary
        print("IconServices reports", icon_fault_summary(volume))
        print("Processes show image faults, matching traps and relative capture times in ms.")
        print("Image failures do not establish LS placeholder state or cause of a trap.")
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
        providers = {} if app_paths else None
        found_apps = system_apps(volume, providers=providers)
        staged = sum(v == "staged" for v in found_apps.values())
        print(f"Verified bundles staged={staged} container={len(found_apps)-staged}")
        for name, location in sorted(found_apps.items()):
            print(f"{name} {location}, 24B156 bundle identity and executable SHA-256 OK")
        print("Bundle presence alone does not verify registration or launch.")
        if providers is not None:
            print("Embedded PosterKit provider counts by verified host", providers)
            print("A provider does not establish the host's SpringBoard visibility.")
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


def check_dedicated(original):
    """Check the new GPT against the private 93-entry baseline before reading Data."""
    from dual_boot_budget import TOTAL, check_projection
    if (root("blockdev --getss /dev/block/sdc").strip() != b"4096" or
            int(root("blockdev --getsize64 /dev/block/sdc")) != TOTAL * SIZE):
        raise ValueError("unexpected LU2 geometry")
    head = root("dd if=/dev/block/sdc bs=4096 skip=1 count=5 2>/dev/null")
    tail = root(f"dd if=/dev/block/sdc bs=4096 skip={TOTAL-8} count=8 2>/dev/null")
    if len(head) != 5*SIZE or len(tail) != 8*SIZE:
        raise ValueError("short GPT read")
    start, first, end = check_projection(original, head + tail, 256, mirrored=True)
    if ((start, first, end) != (56798464, 56798976, 123907840) or
            root("readlink -f /dev/block/by-name/unixnu_data").strip() != b"/dev/block/sdc94" or
            int(root("cat /sys/class/block/sdc94/start")) != start * 8 or
            int(root("cat /sys/class/block/sdc94/size")) != (end-start) * 8 or
            int(root("cat /sys/class/block/sdc91/size")) != (start-2963712) * 8 or
            int(root("blockdev --getsize64 /dev/block/sdc94")) != (end-start) * SIZE or
            root("blockdev --getss /dev/block/sdc94").strip() != b"4096"):
        raise ValueError("dedicated Data partition mismatch")


def select_layout(mib, original=None):
    global BLOCKS, FIRST, MARKER, RECORD, PARTITION
    if mib == DEDICATED_MIB:
        if original is None:
            raise ValueError("dedicated Data requires the original GPT extract")
        check_dedicated(original)
        BLOCKS, FIRST, RECORD, PARTITION = mib * 256, 512, 0, "sdc94"
        MARKER = b"K70U-VAR-3/unixnu_data/512/262144/24B156".ljust(SIZE, b"\0")
        return
    if original is not None:
        raise ValueError("unexpected GPT extract for legacy Data")
    version, start = {2048: (1, 17409), 4096: (2, 16384)}[mib]
    BLOCKS, FIRST = mib * 256, start * 256
    RECORD, PARTITION = FIRST - 256, "sdc93"
    MARKER = f"K70U-VAR-{version}/{start}/{mib}/24B156".encode().ljust(SIZE, b"\0")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data-mib", type=int, choices=(2048, 4096, DEDICATED_MIB), default=2048)
    parser.add_argument("--original-gpt", type=Path,
                        help="private 13-block pre-split extract, required only with --data-mib 262144")
    parser.add_argument("--space", action="store_true", help="read the APFS main-device free block count")
    parser.add_argument("--after", type=int, help="require a newer checkpoint than this xid")
    parser.add_argument("--diting", type=Path, help="pinned APFS reader repository")
    parser.add_argument("--icon-cache", action="store_true",
                        help="aggregate known system icon cache candidates without exporting pixels")
    parser.add_argument("--icon-faults", action="store_true",
                        help="count IconServices image faults and correlate Settings traps by process")
    parser.add_argument("--preferences-pmsg", type=Path, help="match Preferences trap stacks to Data crash reports")
    parser.add_argument("--over-program", action="store_true", help="verify owner GPU client metadata and digest")
    parser.add_argument("--app-paths", action="store_true", help="compare selected LS cache paths and SpringBoard icon entries")
    parser.add_argument("--migration-state", action="store_true",
                        help="inspect trigger, saved preferences and installation cache counts")
    parser.add_argument("--staged-apps", action="store_true", help="check 5 legacy or 52 full 24B156 bundle locations and executables")
    parser.add_argument("--validate-plists", action="store_true",
                        help="parse present settings dictionaries without printing any contents")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--save", type=Path, help="new private settings fingerprint file")
    mode.add_argument("--compare", type=Path, help="compare against private fingerprints")
    args = parser.parse_args()
    if (args.data_mib == DEDICATED_MIB) != bool(args.original_gpt):
        parser.error("use --data-mib 262144 and --original-gpt together")
    original = None
    if args.original_gpt:
        from dual_boot_budget import extracts
        original, = extracts([args.original_gpt], 13 * SIZE)
    if bool(args.diting) != bool(args.save or args.compare or args.validate_plists or args.staged_apps
                                or args.migration_state or args.preferences_pmsg or args.app_paths or args.over_program
                                or args.icon_faults or args.icon_cache):
        parser.error("use --diting with --save, --compare, --staged-apps, --validate-plists, --migration-state, --app-paths, --over-program, --icon-cache, --icon-faults or --preferences-pmsg")
    for name, want in (("ro.product.device", b"rothko"), ("ro.product.model", b"2407FRK8EC"),
                       ("ro.boot.slot_suffix", b"_a"), ("sys.boot_completed", b"1")):
        if adb("shell", "getprop", name).strip() != want:
            raise ValueError("expected the K70U lab phone on Android A")
    if (root("readlink -f /dev/block/by-name/unixnu").strip() != b"/dev/block/sdc93" or
            root("blockdev --getsize64 /dev/block/sdc93").strip() != b"21475852288" or
            root("cat /sys/class/block/sdc93/start").strip() != b"991262720"):
        raise ValueError("unexpected lab disk layout")
    select_layout(args.data_mib, original)
    count, xid = inspect(read)
    print(f"varstore marker, NXSB and UUID OK, valid checkpoints={count} newest_xid={xid}")
    if args.after is not None and xid <= args.after:
        raise ValueError("checkpoint did not advance")
    if args.space:
        free = space_blocks(read, xid)
        print(f"APFS free_blocks={free}/{BLOCKS} free_bytes={free*SIZE} free_MiB={free/256:.2f}")
    if args.diting:
        records = fingerprints(args.diting, xid, args.validate_plists, args.staged_apps,
                               args.migration_state, args.preferences_pmsg, args.app_paths, args.over_program,
                               icon_faults=args.icon_faults, icon_cache=args.icon_cache)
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

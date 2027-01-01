# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Synthetic APFS checkpoint rings for the read-only Android verifier."""
from pathlib import Path
import hashlib
import plistlib
import struct
import sys
import unittest
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "scripts/entry"))
import check_varstore as vs


def nx(xid, base=16, count=4, uuid=vs.UUID_BYTES):
    data = bytearray(vs.SIZE)
    struct.pack_into("<Q", data, 16, xid)
    struct.pack_into("<4sIQ", data, 32, b"NXSB", vs.SIZE, vs.BLOCKS)
    data[72:88] = uuid
    struct.pack_into("<IIQ", data, 104, count, 0, base)
    return seal(data)


def seal(data):
    words = struct.unpack_from("<1022I", data, 8)
    mod = 0xffffffff
    total = sum(words)
    weighted = sum(i * v for i, v in enumerate(reversed(words), 1))
    struct.pack_into("<II", data, 0, mod - (total + weighted) % mod,
                     mod - (-weighted) % mod)
    return bytes(data)


class CheckpointTests(unittest.TestCase):
    def test_large_geometry(self):
        old = nx(7)
        self.addCleanup(vs.select_layout, 2048)
        vs.select_layout(4096)
        self.assertFalse(vs.superblock(old))
        self.assertTrue(vs.superblock(nx(7)))
        self.assertEqual(vs.FIRST + vs.BLOCKS, 20480 * 256)
        self.assertEqual(vs.MARKER.rstrip(b"\0"), b"K70U-VAR-2/16384/4096/24B156")
        with self.assertRaises(ValueError):
            vs.read(vs.FIRST + vs.BLOCKS, 1)
        with self.assertRaises(ValueError):
            vs.read(17408 * 256 - 1025 * 256, 2)

    def test_dedicated_geometry(self):
        from test_dual_boot_budget import primary, checksum
        import dual_boot_budget as db
        old = nx(7)
        self.addCleanup(vs.select_layout, 2048)
        head, tail = primary(), bytes(8*4096)
        original = head + tail
        with self.assertRaises(ValueError):
            vs.select_layout(262144)
        with self.assertRaises(ValueError):
            vs.select_layout(4096, original)
        replies = {
            "blockdev --getss /dev/block/sdc": b"4096",
            "blockdev --getsize64 /dev/block/sdc": str(db.TOTAL*4096).encode(),
            "dd if=/dev/block/sdc bs=4096 skip=1 count=5 2>/dev/null": head,
            f"dd if=/dev/block/sdc bs=4096 skip={db.TOTAL-8} count=8 2>/dev/null": tail,
            "readlink -f /dev/block/by-name/unixnu_data": b"/dev/block/sdc94",
            "cat /sys/class/block/sdc94/start": str(56798464*8).encode(),
            "cat /sys/class/block/sdc94/size": str(67109376*8).encode(),
            "cat /sys/class/block/sdc91/size": str(53834752*8).encode(),
            "blockdev --getsize64 /dev/block/sdc94": str(67109376*4096).encode(),
            "blockdev --getss /dev/block/sdc94": b"4096",
        }
        with patch.object(vs, "root", side_effect=replies.__getitem__):
            with self.assertRaises(ValueError):
                vs.select_layout(262144, original)  # still the 93-entry table
            struct.pack_into("<Q", head, 4096+90*128+40, 56798463)
            struct.pack_into("<16s16sQQQ72s", head, 4096+93*128, b"type", b"new",
                             56798464, 123907839, 0, "unixnu_data".encode("utf-16-le"))
            checksum(head)
            with self.assertRaises(ValueError):
                vs.select_layout(262144, original)  # missing mirror
            import zlib
            spare = head[:4096]
            struct.pack_into("<I", spare, 16, 0)
            struct.pack_into("<QQ", spare, 24, db.TOTAL-1, 1)
            struct.pack_into("<Q", spare, 72, db.TOTAL-5)
            struct.pack_into("<I", spare, 16, zlib.crc32(spare[:92]))
            tail = bytes(3*4096) + head[4096:] + spare
            tail_cmd = f"dd if=/dev/block/sdc bs=4096 skip={db.TOTAL-8} count=8 2>/dev/null"
            replies[tail_cmd] = tail
            for offset in (0, 3*4096, 7*4096-1, 7*4096+16, 7*4096+24, 7*4096+72, len(tail)-1):
                bad = bytearray(tail)
                bad[offset] ^= 1
                with patch.dict(replies, {tail_cmd: bad}), self.assertRaises(ValueError):
                    vs.select_layout(262144, original)
            for key in replies:
                with self.subTest(key=key), patch.dict(replies, {key: b"0"}), self.assertRaises(ValueError):
                    vs.select_layout(262144, original)
            self.assertEqual(vs.PARTITION, "sdc93")
            vs.select_layout(262144, original)
            self.assertTrue(vs.full_layout())
            self.assertFalse(vs.superblock(old))
            self.assertEqual((vs.RECORD, vs.FIRST, vs.BLOCKS), (0, 512, 67108864))
            self.assertEqual(vs.MARKER.rstrip(b"\0"), b"K70U-VAR-3/unixnu_data/512/262144/24B156")
            for block, count in [(0, 2), (1, 1), (256, 1), (511, 1), (67109375, 2), (67109376, 1)]:
                with self.assertRaises(ValueError):
                    vs.read(block, count)
            for block, count, data in [(0, 1, vs.MARKER), (512, 1, nx(1)), (528, 4, nx(9)*4)]:
                replies[f"dd if=/dev/block/sdc94 bs=4096 skip={block} count={count} 2>/dev/null"] = data
            self.assertEqual(vs.inspect(vs.read), (4, 9))
            vs.select_layout(4096)
            self.assertEqual((vs.PARTITION, vs.RECORD), ("sdc93", 16383*256))

    def test_owner_program(self):
        data = b"program"
        digest = hashlib.sha256(data).hexdigest()
        root = SimpleNamespace(mode=0o40755, owner=0)
        binary = SimpleNamespace(mode=0o100755, owner=0, group=0, parent_id=10, nlink=1,
                                 size=len(data), contents=lambda: data)
        files = {"/ngpu": (10, 4), "/ngpu/rothko-over": (11, 8)}
        volume = SimpleNamespace(lookup=files.get, inode={10: root, 11: binary}.get)
        self.assertEqual(vs.check_over_program(volume, digest), (7, 0))
        for obj, field, bad in ((root, "owner", 501), (root, "mode", 0o40777),
                                (binary, "mode", 0o120755), (binary, "mode", 0o100644),
                                (binary, "owner", 501), (binary, "parent_id", 7),
                                (binary, "nlink", 2), (binary, "size", 8),
                                (binary, "contents", lambda: data[::-1])):
            with patch.object(obj, field, bad), self.assertRaises(ValueError):
                vs.check_over_program(volume, digest)
        files.pop("/ngpu/rothko-over")
        with self.assertRaises(ValueError):
            vs.check_over_program(volume, digest)

    def test_preference_structure(self):
        for fmt in (plistlib.FMT_XML, plistlib.FMT_BINARY):
            vs.validate_preference(plistlib.dumps({"flag": True}, fmt=fmt))
            with self.assertRaises(ValueError):
                vs.validate_preference(plistlib.dumps([True], fmt=fmt))
        with self.assertRaisesRegex(ValueError, "^unreadable settings plist$"):
            vs.validate_preference(b"bad settings")

    def setUp(self):
        self.pages = {(vs.FIRST - 256, 1): vs.MARKER,
                      (vs.FIRST, 1): nx(1),
                      (vs.FIRST + 16, 4): nx(33) + nx(21) + nx(36, uuid=bytes(16)) +
                      nx(55)[:-1] + bytes([1])}

    def inspect(self):
        return vs.inspect(lambda block, count: self.pages[block, count])

    def test_ring_wrap_and_invalid_entries(self):
        self.assertEqual(self.inspect(), (2, 33))

    def test_invalid_descriptor_bounds_stop_before_read(self):
        for base, count in ((0, 4), (16, 0), (vs.BLOCKS - 2, 4), (16, 4097)):
            with self.subTest(base=base, count=count), self.assertRaises(ValueError):
                self.pages[vs.FIRST, 1] = nx(1, base, count)
                self.inspect()

    def test_incomplete_ring(self):
        self.pages[vs.FIRST + 16, 4] = nx(33)
        with self.assertRaises(ValueError):
            self.inspect()

    def test_metadata_and_file_reads(self):
        def fetch(block, count):
            return self.pages.get((block, count), bytes(count * vs.SIZE))
        with patch.object(vs, "read", side_effect=fetch) as reader:
            image = vs.DataImage(None)
            self.assertEqual(image.read(16 * vs.SIZE, vs.SIZE), nx(33))
            self.assertEqual(reader.call_count, 2)
            self.assertEqual(image.read(40 * vs.SIZE, 4100), bytes(4100))
            reader.assert_called_with(vs.FIRST + 40, 2)
            with self.assertRaises(ValueError):
                image.read(image.size, 1)

    def test_comparison(self):
        name = vs.PREFERENCES[0]
        with patch("builtins.print"):
            vs.compare({name: [1, 2, "a"]}, {name: [1, 2, "a"]})
            for other in ({}, {name: [1, 2, "b"]}, {name: [2, 2, "a"]}):
                with self.assertRaises(ValueError):
                    vs.compare({name: [1, 2, "a"]}, other)

    def test_large_application_read(self):
        self.addCleanup(vs.select_layout, 2048)
        vs.select_layout(4096)
        image = vs.DataImage.__new__(vs.DataImage)
        image.start, image.ring, image.size = 4096, b"", 4096 << 20
        with patch.object(vs, "read", side_effect=lambda off, n: bytes(n * vs.SIZE)) as read:
            n = 4096 * vs.SIZE + 17
            self.assertEqual(len(image.read(8192, n)), n)
            self.assertEqual([c.args for c in read.call_args_list],
                             [(vs.FIRST + 2, 4096), (vs.FIRST + 4098, 1)])
            with self.assertRaises(ValueError):
                image.read(image.size-4096, 4097)

    def test_full_app_scope(self):
        self.assertEqual(len(vs.FULL_SYSTEM_APPS), 52)
        self.assertEqual(len({item[0] for item in vs.FULL_SYSTEM_APPS.values()}), 52)
        self.assertTrue(vs.SYSTEM_APPS.items() <= vs.FULL_SYSTEM_APPS.items())
        self.addCleanup(vs.select_layout, 2048)
        vs.select_layout(4096)
        roots = {"/db/.rothko-24B156-apps-v1": (0, 8)}
        vol = SimpleNamespace(lookup=roots.get)
        with self.assertRaisesRegex(ValueError, "completion marker"):
            vs.system_apps(vol)
        roots["/db/.rothko-24B156-apps-full"] = (1, 8)
        with self.assertRaisesRegex(ValueError, "WeatherPosterApp"):
            vs.system_apps(vol)

    def test_system_app_locations(self):
        binary = b"test executable"
        manifest = {"Test": ("com.example.Test", len(binary), hashlib.sha256(binary).hexdigest())}
        info = plistlib.dumps({"CFBundleIdentifier": "com.example.Test", "CFBundleExecutable": "Test"})
        files = {5: info, 6: binary}
        roots = {"/db/.rothko-24B156-apps-v1": (0, 8), "/staged_system_apps": (1, 4)}
        dirs = {1: [("Test.app", 2, 4)], 2: [("Info.plist", 5, 8), ("Test", 6, 8)],
                3: [("unrelated", 4, 4)], 4: [("Test.app", 2, 4)]}
        vol = SimpleNamespace(lookup=roots.get, dir_entries=dirs.get,
                              inode=lambda i: SimpleNamespace(size=len(files[i]), contents=lambda: files[i]))
        with patch.object(vs, "SYSTEM_APPS", manifest):
            self.assertEqual(vs.system_apps(vol), {"Test": "staged"})
            roots["/containers/Bundle/Application"] = (3, 4)
            with self.assertRaises(ValueError):
                vs.system_apps(vol)
            del roots["/staged_system_apps"]
            self.assertEqual(vs.system_apps(vol), {"Test": "container"})
            for bad in [binary[::-1], b""]:
                files[6] = bad
                with self.assertRaises(ValueError):
                    vs.system_apps(vol)
            files[6] = binary
            files[5] = plistlib.dumps({"CFBundleIdentifier": "com.example.Other", "CFBundleExecutable": "Test"})
            with self.assertRaises(ValueError):
                vs.system_apps(vol)
            files[5] = info
            roots["/.rothko-24B156-apps.tmp"] = (7, 4)
            with self.assertRaises(ValueError):
                vs.system_apps(vol)

    def test_poster_provider_roles(self):
        provider = "com.apple.posterkit.provider"
        modern = {"EXAppExtensionAttributes": {"EXExtensionPointIdentifier": provider}}
        legacy = {"NSExtension": {"NSExtensionPointIdentifier": provider}}
        files = {10: plistlib.dumps({**modern, **legacy}), 11: plistlib.dumps(legacy),
                 12: plistlib.dumps({"unrelated": provider})}
        dirs = {1: [("Extensions", 2, 4), ("PlugIns", 3, 4)],
                2: [("one.appex", 4, 4), ("two.appex", 5, 4)],
                3: [("private.appex", 6, 4), ("ignored", 7, 8)],
                4: [("Info.plist", 10, 8)], 5: [("Info.plist", 11, 8)],
                6: [("Info.plist", 12, 8)]}
        vol = SimpleNamespace(dir_entries=dirs.get, inode=lambda i:
                              SimpleNamespace(size=len(files[i]), contents=lambda: files[i]))
        self.assertEqual(vs.poster_providers(vol, 1), 2)
        for invalid in (b"", b"broken", b"x" * 1048577, plistlib.dumps({"NSExtension": 1})):
            files[11] = invalid
            with self.assertRaises(ValueError):
                vs.poster_providers(vol, 1)
        files[11] = plistlib.dumps(legacy)
        for entry in (("alias.appex", 4, 4), ("link.appex", 9, 10)):
            dirs[2].append(entry)
            with self.assertRaises(ValueError):
                vs.poster_providers(vol, 1)
            dirs[2].pop()
        dirs[5].append(("Info.plist", 12, 8))
        with self.assertRaises(ValueError):
            vs.poster_providers(vol, 1)

    def test_icon_entries(self):
        record = {"buttonBar": ["com.apple.mobilephone"],
                  "iconLists": [[{"displayIdentifier": "com.apple.Preferences"},
                                 {"iconLists": [["com.apple.calculator", "private.app"]]}]],
                  "hidden": ["com.apple.mobiletimer"]}
        for fmt in (plistlib.FMT_XML, plistlib.FMT_BINARY):
            data = plistlib.dumps(record, fmt=fmt)
            node = SimpleNamespace(size=len(data), contents=lambda: data)
            entries = vs.icon_entries(node)
            self.assertEqual(sum(entries.values()), 3)
            self.assertEqual(entries["Calculator"], 1)
            self.assertNotIn("private", repr(entries))
            node.size += 1
            with self.assertRaisesRegex(ValueError, "short icon"):
                vs.icon_entries(node)
        for data in (b"private", plistlib.dumps({"unexpected": []})):
            with self.assertRaisesRegex(ValueError, "icon state"):
                vs.icon_entries(SimpleNamespace(size=len(data), contents=lambda: data))

    def test_icon_exclusions(self):
        tv = vs.FULL_SYSTEM_APPS["TVRemote"][0]
        for raw, expected in (([tv, "private.app", tv], ["TVRemote"]), ([], []),
                              ([{}], "unverified"), (tv, "unverified")):
            data = plistlib.dumps({"iconLists": [["com.apple.calculator"]], "ignored": raw})
            node = SimpleNamespace(size=len(data), contents=lambda: data)
            entries, ignored = vs.icon_layout(node, vs.FULL_SYSTEM_APPS)
            self.assertEqual(ignored, expected)
            self.assertEqual(entries["TVRemote"], 0)
            self.assertEqual(entries["Calculator"], 1)
            self.assertNotIn("private", repr((entries, ignored)))

    def test_paired_launchservices(self):
        user = "com.apple.LaunchServices-private"
        system = "SystemDataOnly-" + user
        paths = {"/mobile/Library/Caches": (1, 4)}
        entries = [(user, 2, 8), (system, 3, 8)]
        def file(blob):
            return SimpleNamespace(mode=0o100660, size=len(blob), contents=lambda: blob)
        files = {2: file(b"/Applications/Preferences.app"), 3: file(b"/Applications/Calculator.app")}
        vol = SimpleNamespace(lookup=paths.get, inode=files.get, dir_entries=lambda _: entries)
        report = vs.migration_state(vol, True)
        self.assertEqual(report["app_path_hits"]["Calculator"], 0)
        self.assertEqual(report["system_path_hits"]["Calculator"], 1)
        self.assertNotIn("private", repr(report))
        for extra in ([(system, 2, 8)], [(system+"other", 3, 8)], [(system, 3, 8)]*2):
            entries[1:] = extra
            with self.assertRaisesRegex(ValueError, "SystemDataOnly"):
                vs.migration_state(vol, True)
        entries[1:] = [(system, 3, 8)]
        files[3].size += 1
        with self.assertRaisesRegex(ValueError, "short LaunchServices"):
            vs.migration_state(vol, True)

    def test_full_cache_and_layout(self):
        self.addCleanup(vs.select_layout, 2048)
        vs.select_layout(4096)
        paths = {"/mobile/Library/Caches": (1, 4), "/db/.rothko-24B156-ls-v2": (3, 8),
                 "/mobile/Library/SpringBoard/IconState.plist": (4, 8)}
        files = {2: b"/Applications/Image Playground.app", 3: b"/Applications/Weather.app".ljust(10158080),
                 4: plistlib.dumps({"iconLists": [[vs.FULL_SYSTEM_APPS["Weather"][0]]]})}
        def inode(i):
            return SimpleNamespace(mode=0o100660, size=len(files[i]), contents=lambda: files[i])
        vol = SimpleNamespace(lookup=paths.get, inode=inode, dir_entries=lambda _:
                              [("com.apple.LaunchServices-private", 2, 8)])
        result = vs.migration_state(vol, True)
        self.assertEqual(result["app_path_hits"]["Image Playground"], 1)
        self.assertEqual(result["saved_path_hits_v2"]["Weather"], 1)
        self.assertEqual(result["icons_entries"]["Weather"], 1)
        self.assertEqual(result["icons_ignored"], [])
        self.assertFalse(result["ls_identical_v2"])
        self.assertEqual(len(result["icons_entries"]), 54)
        paths["/db/.rothko-24B156-ls-last"] = (3, 8)
        with self.assertRaisesRegex(ValueError, "alias"):
            vs.migration_state(vol, True)
        paths["/db/.rothko-24B156-ls-last"] = (5, 8)
        files[5] = b"/Applications/MobileSMS.app".ljust(10158080)
        result = vs.migration_state(vol, True)
        self.assertFalse(result["ls_identical_last"])
        self.assertEqual(result["saved_path_hits_last"]["MobileSMS"], 1)
        self.assertEqual(result["saved_path_hits_v2"]["MobileSMS"], 0)
        files[3] = files[3][:-1]
        with self.assertRaisesRegex(ValueError, "retained"):
            vs.migration_state(vol, True)

    def test_migration_records(self):
        paths = {
            "/db/.rothko-24B156-migration-v1.plist": (1, 8),
            "/datamigrator/migrate": (2, 8),
            "/containers/Data/System": (3, 4),
            "/containers/Data/System/private-id/Library/MobileInstallation": (4, 4),
            "/mobile/Library/Caches": (5, 4),
        }
        data = plistlib.dumps({"private-key": 1})
        files = {1: SimpleNamespace(mode=0o100600, size=len(data), contents=lambda: data),
                 2: SimpleNamespace(mode=0o100644, size=0)}
        dirs = {3: [("private-id", 10, 4)], 4: [("SystemAppState.plist", 11, 8)],
                5: [("com.apple.LaunchServices-private", 12, 8), ("unrelated", 13, 8)]}
        vol = SimpleNamespace(lookup=paths.get, inode=files.get, dir_entries=dirs.get)
        cache = b"private com.apple.calculator\0/Applications/Preferences.app/Preferences\0"
        files[12] = SimpleNamespace(mode=0o100660, size=len(cache), contents=lambda: cache)
        measured = vs.migration_state(vol, True)
        self.assertNotIn("private", repr(measured))
        self.assertEqual(measured["app_path_hits"]["Calculator"], 0)
        self.assertEqual(measured["app_path_hits"]["Preferences"], 1)
        layout = "/mobile/Library/SpringBoard/IconState.plist"
        paths[layout] = (16, 8)
        files[16] = SimpleNamespace(mode=0o100600, size=7, contents=lambda: b"private")
        self.assertEqual(vs.migration_state(vol, True)["icons_entries"], "unverified")
        del paths[layout]
        saved = "/db/.rothko-24B156-ls-v1"
        paths[saved] = (15, 8)
        old = b"/Applications/Calculator.app".ljust(10108928, b" ")
        files[15] = SimpleNamespace(mode=0o100660, size=len(old), contents=lambda: old)
        measured = vs.migration_state(vol, True)
        self.assertFalse(measured["ls_identical"])
        self.assertEqual(measured["saved_path_hits"]["Calculator"], 1)
        self.assertEqual(measured["app_path_hits"]["Calculator"], 0)
        self.assertNotIn("private", repr(measured))
        dirs[5][0] = ("com.apple.LaunchServices-private", 15, 8)
        with self.assertRaisesRegex(ValueError, "share an inode"):
            vs.migration_state(vol, True)
        dirs[5][0] = ("com.apple.LaunchServices-private", 12, 8)
        old = old[:-1]
        with self.assertRaisesRegex(ValueError, "short retained"):
            vs.migration_state(vol, True)
        del paths[saved]
        files[12].size += 1
        with self.assertRaises(ValueError):
            vs.migration_state(vol, True)
        files[12].size -= 1
        dirs[5].append(("com.apple.LaunchServices-second", 14, 8))
        with self.assertRaises(ValueError):
            vs.migration_state(vol, True)
        dirs[5].pop()
        state = vs.migration_state(vol)
        self.assertTrue(state["saved"] and state["trigger"])
        self.assertFalse(state["current"])
        self.assertNotIn("private", repr(state))
        self.assertIsNone(state["preferences_identical"])
        current = "/mobile/Library/Preferences/com.apple.migration.plist"
        paths[current] = (6, 8)
        regenerated = data
        files[6] = SimpleNamespace(mode=0o100600, size=len(regenerated), contents=lambda: regenerated)
        self.assertIs(vs.migration_state(vol)["preferences_identical"], True)
        regenerated = plistlib.dumps({"private-key": 2})
        self.assertIs(vs.migration_state(vol)["preferences_identical"], False)
        del paths[current]
        self.assertEqual((state["ls_caches"], state["SystemAppState.plist"]), (1, 1))
        files[2].size = 1
        with self.assertRaises(ValueError):
            vs.migration_state(vol)
        del paths["/datamigrator/migrate"]
        self.assertFalse(vs.migration_state(vol)["trigger"])
        data = b"invalid plist"
        files[1].size = len(data)
        with self.assertRaises(ValueError):
            vs.migration_state(vol)

    def test_space_manager(self):
        sb = bytearray(nx(33))
        struct.pack_into("<IIQQ", sb, 104, 4, 8, 16, 28)
        struct.pack_into("<IIIIQ", sb, 136, 3, 2, 7, 3, 42)
        cp = bytearray(vs.SIZE)
        struct.pack_into("<QII", cp, 16, 33, 0x4000000c, 0)
        struct.pack_into("<II", cp, 32, 1, 1)
        struct.pack_into("<IIIIQQQ", cp, 40, 0x80000005, 0, vs.SIZE, 0, 0, 42, 29)
        sm = bytearray(vs.SIZE)
        struct.pack_into("<QQIII", sm, 8, 42, 33, 0x80000005, 0, vs.SIZE)
        struct.pack_into("<Q16xQ", sm, 48, vs.BLOCKS, 10123)

        def read(block, count):
            if block == vs.FIRST:
                return nx(1)
            if (block, count) == (vs.FIRST+16, 4):
                return seal(sb) + bytes(2*vs.SIZE) + seal(cp)
            self.assertEqual((block, count), (vs.FIRST+29, 1))
            return seal(sm)
        self.assertEqual(vs.space_blocks(read, 33), 10123)
        for page, pos, value in ((sb, 140, 5), (cp, 16, 30), (cp, 36, 102),
                                 (cp, 72, 30), (cp, 72, vs.BLOCKS), (cp, 48, 8192),
                                 (sm, 16, 32), (sm, 72, vs.BLOCKS+1), (sm, 96, 2)):
            saved = page[pos:pos+4]
            struct.pack_into("<I", page, pos, value)
            with self.subTest(pos=pos), self.assertRaises(ValueError):
                vs.space_blocks(read, 33)
            page[pos:pos+4] = saved

    def test_read_guard(self):
        with patch.object(vs, "root") as root:
            for start, count in ((vs.FIRST - 256, 2), (vs.FIRST - 1, 1),
                                 (vs.FIRST + vs.BLOCKS - 1, 2)):
                with self.assertRaises(ValueError):
                    vs.read(start, count)
            root.assert_not_called()


if __name__ == "__main__":
    unittest.main()

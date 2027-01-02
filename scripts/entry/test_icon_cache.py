# SPDX-License-Identifier: BSD-2-Clause-Patent
import stat
import struct
import unittest
from types import SimpleNamespace
from uuid import UUID

from icon_cache import BIAS, BODY, GROUP, PIXELS, key_links, populated, summary


KEY = UUID(int=123)
KNOWN = {"one": "com.example.one", "two": "com.example.two"}


def record(app, uid=KEY):
    return uid.bytes.ljust(BIAS-1, b"\0") + b" " + app.encode("ascii") + b" "


def data(pixel=(0x3800, 0, 0, 0x3c00)):
    return struct.pack("<4I", 9, BODY, 0, 3).ljust(48, b"\0") + struct.pack("<4H", *pixel)*PIXELS


class Volume:
    def __init__(self):
        self.tree = {n: [(s, n+1, 4)] for n, s in enumerate(
            ("systemgroup.com.apple.IconsCache", "Library", "Caches", "com.apple.IconsCache", "cache"))}
        self.tree[5] = [("sample.map", 6, 8), (str(KEY)+".isdata", 7, 8)]
        self.nodes = {}
        for n, raw in [(6, record(KNOWN["one"])), (7, data())]:
            self.nodes[n] = SimpleNamespace(mode=stat.S_IFREG, nlink=1, size=len(raw), contents=lambda x=raw: x)

    def lookup(self, path):
        return (0, 4) if path == GROUP else None

    def dir_entries(self, oid):
        return self.tree[oid]

    def inode(self, oid):
        return self.nodes[oid]


class IconCacheTest(unittest.TestCase):
    def test_exact_keys_only(self):
        a = record(KNOWN["one"])
        self.assertEqual(key_links(a+a, KNOWN, {KEY.bytes}), (2, {KEY.bytes: "one"}))
        for v in (a[1:], a[:-1], record(KNOWN["one"]+".more"), record("unknown"),
                  record(KNOWN["two"], UUID(int=1))):
            self.assertEqual(key_links(v, KNOWN, {KEY.bytes}), (0, {}))
        with self.assertRaises(ValueError):
            key_links(a+record(KNOWN["two"]), KNOWN, {KEY.bytes})

    def test_rgba_hypothesis(self):
        self.assertEqual(populated(data()), PIXELS)
        for pixel in ((0, 0, 0, 0x3c00), (0x8000, 0, 0, 0x3c00),
                      (0x7e00, 0, 0, 0x3c00), (0x3c00, 0, 0, 0)):
            self.assertEqual(populated(data(pixel)), 0)
        for raw in (data()[:-1], b"\1"+data()[1:]):
            with self.assertRaises(ValueError):
                populated(raw)

    def test_aggregates_only(self):
        self.assertEqual(summary(Volume(), KNOWN),
                         dict(entries=1, key_hits=1, linked=1, system_apps=1,
                              candidates_204=1, opaque_rgb_majority=1, apps_with_color=1))

    def test_fail_closed(self):
        for field, value in (("mode", stat.S_IFLNK), ("nlink", 2), ("contents", lambda: b"")):
            vol = Volume()
            setattr(vol.nodes[7], field, value)
            with self.assertRaises(ValueError):
                summary(vol, KNOWN)
        vol = Volume()
        vol.tree[5].append(("another.map", 6, 8))
        with self.assertRaises(ValueError):
            summary(vol, KNOWN)

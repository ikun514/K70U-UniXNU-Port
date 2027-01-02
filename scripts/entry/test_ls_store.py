# SPDX-License-Identifier: BSD-2-Clause-Patent
import stat
from types import SimpleNamespace
import unittest

from check_varstore import migration_state


class StoreVolume:
    def __init__(self, size=11501568, active=3):
        self.active = active
        self.size = size

    def lookup(self, path):
        return {
            "/db/.rothko-24B156-ls-full-last": (1, 8),
            "/db/.rothko-24B156-ls-full16-last": (2, 8),
            "/mobile/Library/Caches": (4, 4),
        }.get(path)

    def inode(self, oid):
        size = {1: 11489280, 2: self.size, 3: 20}[oid]
        return SimpleNamespace(mode=stat.S_IFREG | 0o660, size=size, contents=lambda: bytes(size))

    def dir_entries(self, oid):
        assert oid == 4
        return [("com.apple.LaunchServices-12345678-v2.csstore", self.active, 8)]


class SavedStores(unittest.TestCase):
    def test_distinct_full_stores(self):
        result = migration_state(StoreVolume(), True)
        for suffix in ("_full_last", "_full16_last"):
            self.assertTrue(result["ls" + suffix])
            self.assertFalse(result["ls_identical" + suffix])
            self.assertIn("saved_path_hits" + suffix, result)

    def test_wrong_size_and_active_alias(self):
        for size in (11489280, 11501567, 11501569):
            with self.assertRaisesRegex(ValueError, "unexpected size"):
                migration_state(StoreVolume(size), True)
        with self.assertRaisesRegex(ValueError, "share an inode"):
            migration_state(StoreVolume(active=2), True)


if __name__ == "__main__":
    unittest.main()

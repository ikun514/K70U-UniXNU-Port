# SPDX-License-Identifier: BSD-2-Clause-Patent
import struct
import sys
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "scripts/entry"))
import dual_boot_budget as budget


def primary():
    b = bytearray(4096*5)
    for i in range(1, 94):
        name, start, end = budget.FIXED.get(i, (f"test{i}", i+200, i+201))
        struct.pack_into("<16s16sQQQ72s", b, 4096+128*(i-1), b"type", bytes([i]),
                         start, end-1, 0, name.encode("utf-16-le"))
    struct.pack_into("<8sIIIIQQQQ16sQII", b, 0, b"EFI PART", 65536, 92, 0, 0, 1,
                     budget.TOTAL-1, 34, budget.TOTAL-9, bytes(16), 2, 128, 128)
    checksum(b)
    return b


def checksum(b):
    struct.pack_into("<I", b, 88, zlib.crc32(b[4096:]))
    b[16:20] = bytes(4)
    struct.pack_into("<I", b, 16, zlib.crc32(b[:92]))


def f2fs():
    page = bytearray(4096)
    struct.pack_into("<IHH6I", page, 1024, 0xf2f52010, 1, 16, 12, 0, 12, 9, 1, 1)
    struct.pack_into("<Q", page, 1024+36, 120944128)
    return page*2


class Budget(unittest.TestCase):
    def test_tail_usage(self):
        head = b"format: segment_type|valid_blocks\nsegment_type(0:HD, 1:WD)\n"
        rows = b"0    0|512 1|10 2|42\n3    3|512 4|0 5|3  \n"
        self.assertEqual(budget.tail_usage(head+rows, 6, 2), (3, 557))
        self.assertEqual(budget.tail_usage(head+rows, 6, 5), (1, 3))
        self.assertEqual(budget.tail_usage(head+rows.replace(b"5|3", b"5|0"), 6, 4), (0, 0))
        for bad in (b"", rows.splitlines()[0], rows.replace(b"3    ", b"4    "),
                    rows.replace(b"512", b"513"), rows+b"6 0|0", rows.replace(b"5|3", b"5:-1")):
            with self.assertRaises(ValueError):
                budget.tail_usage(head+bad, 6, 2)

    def test_lab(self):
        budget.lab_layout(primary(), bytes(32768))
        self.assertEqual(budget.estimate(f2fs(), 100000000, 256),
                         (53834752, 56798464, 56798976, 123907840))

    def test_offline_candidate(self):
        tail = bytes(32768)
        initial = primary() + tail
        for gib in (1, 64, 128, 256):
            candidate = primary()
            # Synthetic array only. There is no device or file writer here.
            first = 123907840 - gib * 262144
            struct.pack_into("<Q", candidate, 4096+90*128+40, first-513)
            struct.pack_into("<16s16sQQQ72s", candidate, 4096+93*128, b"type", b"unique",
                             first-512, 123907839, 0, "unixnu_data".encode("utf-16-le"))
            checksum(candidate)
            self.assertEqual(budget.check_projection(initial, candidate+tail, gib),
                             (first-512, first, 123907840))
        self.assertEqual(initial, primary()+tail)
        with self.assertRaises(ValueError):
            budget.check_projection(initial, candidate+tail, 128)
        with self.assertRaises(ValueError):
            budget.check_projection(initial, candidate+tail[:-1]+b"x", 256)
        # Mutate valid rows and recompute both CRCs. Reject even changes to
        # unrelated attributes, GUIDs, padding or a single boundary block.
        for pos in (128, 4096+3*128+16, 4096+90*128+40, 4096+91*128+48,
                    4096+92*128+16, 4096+93*128, 4096+93*128+32, 4096+93*128+48):
            bad = candidate.copy()
            bad[pos] ^= 1
            checksum(bad)
            with self.subTest(pos=pos), self.assertRaises(ValueError):
                budget.check_projection(initial, bad+tail, 256)

    def test_roundtrip(self):
        for size, sector in ((4096, 12), (512, 9)):
            def fixture(n):
                page = f2fs()[:4096]
                struct.pack_into("<II", page, 1032, sector, 12-sector)
                seg = n//512-1
                struct.pack_into("<Q13I", page, 1060, n, seg-584, seg, 2, 18, 102, 462,
                                 seg-584, 512, 512, 1536, 10752, 62976, 299520)
                page[1132] = 1
                struct.pack_into("<I", page, 3204, 0x1499)
                return page*2

            initial, small = fixture(120944128), fixture(53834752)
            check = budget.check_roundtrip
            self.assertEqual(check(initial, small, initial, 256, size), (120944128, 53834752))
            with self.assertRaises(ValueError):
                check(initial, small, initial, 256, 4608-size)
            with self.assertRaises(ValueError):
                check(initial, small, initial, 128, size)
            with self.assertRaises(ValueError):
                check(initial, small, small, 256, size)
            for pos in (36, 44, 48, 52, 68, 92, 108, 2180):
                bad = small.copy()
                bad[1024+pos] ^= 1
                bad[5120+pos] ^= 1
                with self.subTest(pos=pos), self.assertRaises(ValueError):
                    check(initial, bad, initial, 256, size)
            if size == 512:
                with self.assertRaises(ValueError):
                    budget.estimate(initial, 100000000, 256)

    def test_layout_changes(self):
        with self.assertRaises(ValueError):
            budget.lab_layout(primary(), b"x"+bytes(32767))
        for pos in [16, 4100]:
            bad = primary()
            bad[pos] ^= 1
            with self.assertRaises(ValueError):
                budget.lab_layout(bad, bytes(32768))
        for index, value in [(2, 8), (3, 202), (91, 2963713), (93, 123907841)]:
            bad = primary()
            struct.pack_into("<Q", bad, 4096+128*(index-1)+32, value)
            checksum(bad)
            with self.assertRaises(ValueError):
                budget.lab_layout(bad, bytes(32768))

    def test_space_and_superblocks(self):
        for free, gib in [(67109376, 256), (100000000, 257), (100000000, 0)]:
            with self.assertRaises(ValueError):
                budget.estimate(f2fs(), free, gib)
        for offset in (0, 24, 36, 2201):
            s = f2fs()
            s[1024+offset] ^= 1
            with self.assertRaises(ValueError):
                budget.estimate(s, 100000000, 256)
            s[5120+offset] ^= 1
            with self.assertRaises(ValueError):
                budget.estimate(s, 100000000, 256)


if __name__ == "__main__":
    unittest.main()

# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest
import zlib

from check_offscreen import readback, png, check_power, compare_buffer


def capture(rows):
    raw = bytearray(b"K70U-F44:UFSIN!\n")
    for tag, a, b, c in rows:
        raw.extend(f"[S]{tag}: 0x0 {a:#x} {b:#x} {c:#x}\n".encode())
    return raw + f"F44:R5:{zlib.crc32(raw):08x}\n".encode()


class Gradient(unittest.TestCase):
    def test_reference_order(self):
        prefix = [("GREF", 31, 0, 0), ("GREF", 38, 1, 0), ("GREF", 39, 1, 1),
                  ("GQUEUE", 2480, 1, 6), ("GRESET", 256, 0, 0),
                  ("GASEND", 1, 0, 0), ("GQUIET", 63, 7, 0)]
        held = prefix + [("GREF", 48, 1, 1)]
        released = prefix + [("GREF", 40, 1, 1), ("GREF", 41, 1, 1),
                             ("GREF", 32, 1, 0), ("GREF", 33, 1, 0), ("GREF", 34, 0, 0)]
        check_power(capture(held), "held")
        check_power(capture(released), "released")
        for rows in (held, released[:-3], released[:-1], released + held,
                     released[:-1] + [("GREF", 34, 1, 0)],
                     released[:5] + [("GASEND", 1, 0, 1)] + released[6:]):
            with self.assertRaises(ValueError):
                check_power(capture(rows), "released")

    def test_capture(self):
        rows = [("GQUEUE", 2480, 1, 6), ("GRESULT", 0x4b37305543534631, 1, 4095)]
        for y in range(12):
            for x in range(0, 16, 4):
                data = bytes(v for i in range(x, x+4) for v in (240-y*16, y*20, i*16, 255))
                rows.append(("GPIXEL", 8*y+x//2, int.from_bytes(data[:8], "little"),
                             int.from_bytes(data[8:], "little")))
        raw = capture(rows)
        rgb = readback(raw)
        self.assertEqual(len(rgb), 576)
        guard = bytes.fromhex("5aa596693cc3965a")
        data = bytearray()
        for y in range(12):
            data.extend(guard)
            for x in range(16):
                data.extend((240-y*16, y*20, x*16, 255))
            data.extend(guard)
        compare_buffer(rgb, data)
        for pos in (0, 7, 8, 11, 79, 80, 482, 951, 959):
            bad = data.copy()
            bad[pos] ^= 1
            with self.assertRaises(ValueError):
                compare_buffer(rgb, bad)
        for bad in (data[:-8], data+guard):
            with self.assertRaises(ValueError):
                compare_buffer(rgb, bad)
        self.assertEqual(rgb[-3:], bytes([240, 220, 64]))
        self.assertTrue(png(rgb, 1).startswith(b"\x89PNG"))
        for i in (0, 1, 2, 24, 49):
            for field in (1, 2, 3):
                other = list(rows)
                item = list(rows[i])
                item[field] ^= 1
                other[i] = tuple(item)
                with self.assertRaises(ValueError):
                    readback(capture(other))
        for bad in (raw+raw, raw+b"x", raw[:-1], raw.replace(b"0xfff", b"0xaaa"),
                    capture(rows[:-1]), capture(rows+rows[-1:])):
            with self.assertRaises(ValueError):
                readback(bad)


if __name__ == "__main__":
    unittest.main()

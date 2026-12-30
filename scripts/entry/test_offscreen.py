# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest
import zlib

from check_offscreen import readback, png


def capture(rows):
    raw = bytearray(b"K70U-F44:UFSIN!\n")
    for tag, a, b, c in rows:
        raw.extend(f"[S]{tag}: 0x0 {a:#x} {b:#x} {c:#x}\n".encode())
    return raw + f"F44:R5:{zlib.crc32(raw):08x}\n".encode()


class Gradient(unittest.TestCase):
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

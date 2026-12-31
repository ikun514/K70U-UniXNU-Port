# SPDX-License-Identifier: BSD-2-Clause-Patent
import struct
import unittest
import zlib

from check_surface import GPU_TAGS, records


def usb(rows):
    body = b"GPU1" + struct.pack("<I", len(rows))
    for tag, a, b, c in rows:
        body += struct.pack("<IIQQQ", GPU_TAGS.index(tag)+1, 1 if tag=="MCOMMIT" else 0, a,b,c)
    return body + struct.pack("<I", zlib.crc32(body))


class SurfaceTest(unittest.TestCase):
    def test_same_frame_result(self):
        rows = [
            ("MSWAP", 65, 0, 0x42475241), ("MQUEUE", 1, 1, 0),
            ("GSOURCE", 1, 72, 1), ("GREF", 31, 0, 0), ("GREF", 38, 1, 0), ("GREF", 39, 1, 1),
            ("GFENCE", 168, 1, 1), ("GAPPEND", 256, 224, 480),
            ("GFIRST", 168, 0x4b37305543534630, 1), ("GQUEUE", 480, 1, 6),
            ("GRESULT", 0x4b37305543534631, 1, 0xffffff), ("GBLEND", 1, 0xffffff, 0xffffff),
            ("GPRE", 0x86, 0x87, 0x100), ("GRESET", 256, 0, 0), ("GASEND", 1, 0, 0),
            ("GQUIET", 63, 7, 0), ("GREF", 40, 1, 1), ("GWAIT", 1, 12000, 3),
            ("GTILE", 1, 768, 768), ("MCOMMIT", 1, 3100, 3), ("GSCAN", 1, 1, 1),
            ("GREF", 41, 1, 1), ("GREF", 32, 1, 0), ("GREF", 33, 0, 0), ("GREF", 34, 0, 0)]
        self.assertEqual(records(usb(rows))[1:], (1, 1))
        for bad in [("GSOURCE", 1, 0, 1), ("GBLEND", 2, 0xffffff, 0xffffff),
                    ("GBLEND", 1, 0xfffffe, 0xffffff), ("GTILE", 1, 768, 767),
                    ("GWAIT", 1, 32000, 3), ("GWAIT", 1, 10, 1), ("GWAIT", 2, 1, 3),
                    ("GTILE", 2, 768, 768),
                    ("GSCAN", 2, 1, 1), ("GFENCE", 168, 0, 1)]:
            with self.assertRaises(ValueError):
                records(usb([bad if t[0]==bad[0] else t for t in rows]))
        with self.assertRaises(ValueError):
            records(usb(rows+[("GPIXEL",0,1,2)]))


if __name__ == "__main__":
    unittest.main()

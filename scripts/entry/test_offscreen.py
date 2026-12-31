# SPDX-License-Identifier: BSD-2-Clause-Patent
import struct
import unittest
import zlib

from check_offscreen import GPU_TAGS, timing, readback, png, check_power, compare_buffer, check_scanout, check_repeat, check_pair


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
        prepared = [("GPRE", 0x2a030186, 0x2a030187, 0x100)]
        released = prefix[:4] + prepared + prefix[4:] + [("GREF", 40, 1, 1), ("GREF", 41, 1, 1),
                             ("GREF", 32, 1, 0), ("GREF", 33, 1, 0), ("GREF", 34, 0, 0)]
        check_power(capture(held), "held")
        with self.assertRaises(ValueError):
            check_power(capture(released), "released")
        retired = [("GSCAN", 3, 1, 1)]
        complete = released[:9] + retired + released[9:]
        check_power(capture(complete), "released")
        for bad in [("GSCAN", 0, 1, 1), ("GSCAN", 3, 0, 1), ("GSCAN", 3, 1, 0)]:
            with self.assertRaises(ValueError):
                check_power(capture(released[:9] + [bad] + released[9:]), "released")
        for pos in (8, 10, 13):
            with self.assertRaises(ValueError):
                check_power(capture(released[:pos] + retired + released[pos:]), "released")
        for bad in ([], prepared*2, [("GPRE", 0, 0x87, 0x100)], [("GPRE", 0x86, 0x86, 0x100)],
                    [("GPRE", 0x86, 0x87, 0)], [("GPRE", 0x86, 0x87, 0x102)],
                    [("GPRE", 0x86, 0x87, 0x120)]):
            with self.assertRaises(ValueError):
                check_power(capture(complete[:4] + bad + complete[5:]), "released")
        for rows in (held, complete[:-3], complete[:-1], complete + held,
                     complete[:-1] + [("GREF", 34, 1, 0)],
                     complete[:6] + [("GASEND", 1, 0, 1)] + complete[7:]):
            with self.assertRaises(ValueError):
                check_power(capture(rows), "released")

    def test_timing(self):
        def events(indices, same=False, pulse=3, first=3):
            rows = b"".join(struct.pack("<IIQQQ", GPU_TAGS.index("MCOMMIT")+1,
                                        20000 if same else 20000*i, i, int(i >= first), pulse)
                            for i in indices)
            body = b"GPU1" + struct.pack("<I", len(indices)) + rows
            return body + struct.pack("<I", zlib.crc32(body))
        dense = list(range(1, 49))
        report = timing(events(dense + [128, 256]))
        self.assertIn("0.020000 s, first nonblack 0.060000 s", report)
        self.assertIn("47 adjacent intervals median 20.000 ms", report)
        for bad in (events(dense[:-1]), events(dense + [48]), events(dense, True),
                    events(dense[::-1]), events(dense[:10] + [128] + dense[10:]),
                    events(dense, pulse=2), events(dense, first=49)):
            with self.assertRaises(ValueError):
                timing(bad)

    def test_scanout(self):
        rows = [("GQUEUE", 9392, 1, 6), ("GRESULT", 0x4b37305543534631, 1, 0xffffff)]
        guard = bytes.fromhex("5aa596693cc3965a")
        buf = bytearray()
        for y in range(24):
            buf.extend(guard)
            for x in range(0, 32, 4):
                data = bytes(v for i in range(x, x+4) for v in (240-y*8, y*10, i*8, 255))
                buf.extend(data)
                rows.append(("GPIXEL", 16*y+x//2, int.from_bytes(data[:8], "little"),
                             int.from_bytes(data[8:], "little")))
            buf.extend(guard)
        rows.extend([("GQUIET", 63, 7, 0), ("MSWAP", 1, 0, 0x42475241),
                     ("MQUEUE", 1, 1, 0), ("GTILE", 1, 12288, 12288),
                     ("MCOMMIT", 1, 42, 3), ("GSCAN", 1, 1, 1)])
        def example(events):
            raw = capture(events).split(b"F44:R5:")[0].replace(b"MCOMMIT: 0x0", b"MCOMMIT: 0x1")
            return raw + f"F44:R5:{zlib.crc32(raw):08x}\n".encode()
        raw = example(rows)
        compiled = example([("GQUEUE", 224, 1, 6)] + rows[1:])
        self.assertIn("both scanout copies", check_scanout(compiled, air=True))
        prefix = [("GFIRST", 168, 0x4b37305543534630, 1), ("GQUEUE", 480, 1, 6)]
        from check_offscreen import check_fence
        paired = example(prefix + rows[1:])
        mixed = []
        for tag, index, lo, hi in rows[1:]:
            if tag == "GPIXEL":
                y, pair = divmod(index, 16)
                base = (31, 65, 217, 255) if (pair//2 ^ y//4) & 1 else (206, 154, 24, 255)
                data = bytes((a+b)//2 for a,b in zip(struct.pack("<QQ", lo, hi), base*4))
                lo, hi = struct.unpack("<QQ", data)
            mixed.append((tag, index, lo, hi))
        blended = example(prefix + mixed)
        self.assertIn("both scanout copies", check_scanout(blended, air=True, pair=True, blend=True))
        for data, mode in ((blended, False), (paired, True)):
            with self.assertRaises(ValueError):
                check_scanout(data, air=True, pair=True, blend=mode)
        fence = ("GFENCE", 168, 1, 4)
        self.assertEqual(check_fence(example([fence] + prefix + rows[1:])), 4)
        append = ("GAPPEND", 256, 224, 480)
        self.assertEqual(check_fence(example([fence, append]+prefix), True), 4)
        for bad in ([fence], [append, fence], [fence, append, append], [fence, ("GAPPEND", 256, 0, 480)]):
            with self.assertRaises(ValueError):
                check_fence(example(bad+prefix), True)
        for bad in (prefix, [fence, fence]+prefix, prefix+[fence],
                    [("GFENCE", 168, 2, 1)]+prefix, [("GFENCE", 168, 1, 5001)]+prefix,
                    [("GFENCE", 168, 1, 0)]+prefix, [("GFENCE", 160, 1, 2)]+prefix):
            with self.assertRaises(ValueError):
                check_fence(example(bad + rows[1:]))
        self.assertIn("both scanout copies", check_scanout(paired, air=True, pair=True))
        with self.assertRaises(ValueError):
            check_scanout(paired, air=True)
        for bad in (prefix[1:], prefix[::-1], prefix[:1]+prefix, [("GQUEUE", 224, 1, 6)],
                    [("GFIRST", 168, 0x4b37305543534630, 2), prefix[1]],
                    [("GFIRST", 168, 0x4b37305543534631, 1), prefix[1]],
                    [("GFIRST", 160, 0x4b37305543534630, 1), prefix[1]],
                    [prefix[0], ("GQUEUE", 224, 1, 6)]):
            with self.assertRaises(ValueError):
                check_scanout(example(bad + rows[1:]), air=True, pair=True)
        def released(seq, usb=False, pair=False):
            events = [("GREF", 31, 0, 0), ("GREF", 38, 1, 0), ("GREF", 39, 1, 1),
                      ("GQUEUE", 224, 1, 6)] + rows[1:-6]
            if pair:
                events[3:4] = prefix
            events += [("GPRE", 0x86, 0x87, 0x100), ("GRESET", 256, 0, 0),
                       ("GASEND", 1, 0, 0), rows[-6], ("GREF", 40, 1, 1)]
            events += rows[-5:-3] + [("GTILE", seq, 12288, 12288), ("MCOMMIT", seq, 42, 3),
                                     ("GSCAN", seq, 1, 1), ("GREF", 41, 1, 0),
                                     ("GREF", 32, 1, 0), ("GREF", 33, 0, 0), ("GREF", 34, 0, 0)]
            if usb:
                body = b"GPU1" + struct.pack("<I", len(events))
                for name, a, b, c in events:
                    body += struct.pack("<IIQQQ", GPU_TAGS.index(name)+1, int(name == "MCOMMIT"), a, b, c)
                return body + struct.pack("<I", zlib.crc32(body))
            return example(events)
        snapshot = released(3, True)
        two = released(3, True, True)
        self.assertEqual(check_pair(released(3, pair=True), two, pair=True), (len(two)-12)//32)
        self.assertEqual(len(check_repeat(two, released(4, True, True), pair=True)), 2)
        with self.assertRaises(ValueError):
            check_repeat(two, snapshot, pair=True)
        self.assertEqual(len(check_repeat(snapshot, released(4, True))), 2)
        for bad in (snapshot[:-1], snapshot+b"x", snapshot[:4], snapshot[:-4]+bytes(4), snapshot*2):
            with self.assertRaises(ValueError):
                check_repeat(snapshot, bad)
        first, second = released(3), released(4)
        self.assertEqual(len(check_repeat(first, second)), 2)
        self.assertEqual(check_pair(first, snapshot), (len(snapshot)-12)//32)
        for a, b in ((first, second), (snapshot, first), (second, snapshot), (first, snapshot[:-1])):
            with self.assertRaises(ValueError):
                check_pair(a, b)
        for bad in (first, compiled, raw, second[:-1], first + second):
            with self.assertRaises(ValueError):
                check_repeat(first, bad)
        with self.assertRaises(ValueError):
            check_scanout(compiled)
        with self.assertRaises(ValueError):
            check_scanout(raw, air=True)
        rgb = readback(raw, True)
        self.assertEqual(len(rgb), 2304)
        compare_buffer(rgb, buf)
        self.assertIn("both scanout copies", check_scanout(raw))
        with self.assertRaises(ValueError):
            readback(raw)
        self.assertEqual(png(rgb, 1)[16:24], bytes.fromhex("0000002000000018"))
        for index, field in [(0, 1), (1, 2), (1, 3), (-7, 3), (-6, 1), (-5, 3),
                             (-4, 1), (-4, 2), (-3, 2), (-3, 3), (-2, 3), (-1, 1), (-1, 3)]:
            bad = list(rows)
            event = list(bad[index])
            event[field] ^= 1
            bad[index] = tuple(event)
            with self.subTest(index=index, field=field), self.assertRaises(ValueError):
                check_scanout(example(bad))
        for bad in (rows[:-1], rows + rows[-1:], rows[:-2] + rows[-2:][::-1]):
            with self.assertRaises(ValueError):
                check_scanout(example(bad))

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

"""Synthetic F44 pmsg fixtures for the high window check."""
import unittest
import zlib

from check_memory_window import check

START = b"K70U-F44:UFSIN!\n"
SPAN = b"[S]EFISPAN: 0x0 0x16d004000 0xa0000000 0x1\n"
HOLE = b"[S]EFIHOLE: 0x0 0x0 0x1be000000 0x4000000\n"
SAMPLE = b"[S]MEMORY: 0x0 0x1 0x9c000000 0x1\n"
BOOT = START + SPAN + HOLE + SAMPLE


def seal(data):
    return data + b"F44:R5:%08x\n" % zlib.crc32(data)


class MemoryWindow(unittest.TestCase):
    def test_valid(self):
        self.assertIn("max=2496 MiB", check(seal(BOOT)))

    def test_high_window(self):
        large = BOOT.replace(b"0xa0000000", b"0xb0000000")
        with self.assertRaises(ValueError):
            check(seal(large), 2816)
        valid = seal(large.replace(b"0x9c000000", b"0xac000000"))
        self.assertIn("max=2752 MiB", check(valid, 2816))
        with self.assertRaises(ValueError):
            check(valid)
        with self.assertRaises(ValueError):
            check(seal(BOOT), 2816)

    def test_four_gib(self):
        data = BOOT.replace(b"0xa0000000", b"0x104000000").replace(b"0x9c000000", b"0x100000000")
        self.assertIn("max=4096 MiB", check(seal(b"W:X\n"+data), 4160))
        with self.assertRaises(ValueError):
            check(seal(data.replace(b"0x100000000", b"0x0")), 4160)

    def test_six_gib(self):
        span = BOOT.replace(b"0xa0000000", b"0x184000000")
        valid = span.replace(b"0x9c000000", b"0x180000000")
        self.assertIn("max=6144 MiB", check(seal(valid), 6208))
        for raw in (span, valid.replace(b"0x180000000", b"0x80000000"),
                    valid.replace(HOLE, b""), valid + HOLE,
                    valid.replace(b"0x184000000", b"0x84000000")):
            with self.subTest(raw=raw), self.assertRaises(ValueError):
                check(seal(raw), 6208)
        with self.assertRaises(ValueError):
            check(seal(valid), 2816)

    def test_seven_and_a_half_gib(self):
        data = BOOT.replace(b"0x16d004000", b"0x145004000")
        data = data.replace(b"0xa0000000", b"0x1e4000000").replace(b"0x9c000000", b"0x1e0000000")
        self.assertIn("max=7680 MiB", check(seal(data), 7744))
        for bad in (b"0x143fff000", b"0x146004000", b"0x16d004000"):
            with self.assertRaises(ValueError):
                check(seal(data.replace(b"0x145004000", bad)), 7744)
        with self.assertRaises(ValueError):
            check(seal(data.replace(b"0x1e0000000", b"0xe0000000")), 7744)

    def test_sweep(self):
        data = BOOT.replace(b"0x16d004000", b"0x145004000")
        data = data.replace(b"0xa0000000", b"0x1e4000000").replace(b"0x9c000000", b"0x1e0000000")
        start = b"[S]RAMBEGIN: 0x0 0x140000 0x1c0000 0x55\n"
        counts = b"[S]RAMCHECK: 0x0 0x140000 0x140000 0x140000\n"
        banks = b"[S]RAMBANK: 0x0 0x40000 0x100000 0x80000\n"
        end = b"[S]RAMEND: 0x0 0x0 0x1c0000 0x1234\n"
        run = start + counts + banks + end
        self.assertIn("sweep=5120", check(seal(data + run), 7744, True))
        for bad in (b"", run + end, start + banks + counts + end, run[:-3],
                    run.replace(b"0x0 0x0 0x1c", b"0x0 0x6 0x1c"),
                    run.replace(b"0x140000\n", b"0x13ffff\n"),
                    run.replace(b"0x40000 0x100000", b"0x90000 0xb0000"),
                    run.replace(b"0x80000", b"0x5ffff"),
                    run.replace(b"0x1c0000 0x1234", b"0x90000 0x1234")):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                check(seal(data + bad), 7744, True)

    def test_bad_envelope(self):
        for raw in [BOOT, seal(START + BOOT), seal(BOOT) + b"x",
                    seal(BOOT).replace(b"0x16d", b"0x16e")]:
            with self.subTest(raw=raw), self.assertRaises(ValueError):
                check(raw)

    def test_bad_map(self):
        for raw in [BOOT + SPAN, BOOT + HOLE, BOOT.replace(HOLE, b""),
                    BOOT.replace(b"0x16d", b"0x16f"),  # within the banks, beyond BLOCK_SIZE
                    BOOT.replace(b"0x16d", b"0x19d"), BOOT.replace(b"4000 ", b"4001 "),
                    BOOT.replace(b"0xa0000000", b"0xb0000000"),
                    BOOT.replace(b"0x1be", b"0x1bf"), BOOT.replace(SAMPLE, b""),
                    BOOT + SAMPLE.replace(b"0x9c", b"0x9d")]:
            with self.subTest(raw=raw), self.assertRaises(ValueError):
                check(seal(raw))


if __name__ == "__main__":
    unittest.main()

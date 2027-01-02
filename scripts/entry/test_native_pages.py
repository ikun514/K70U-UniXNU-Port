# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from boot_trace import decode
from check_native_pages import audit, scanout, shutdown


class NativePages(unittest.TestCase):
    def test_per_cpu_granule(self):
        def capture(tg0=2, last=7, support=1, pair=6, timers=255):
            rows = [("VMSTART", 47, 39, tg0), ("VMABI", 47, 39, tg0),
                    ("CPUS", 7, 7, timers)]
            rows.extend(("CPUPAGE", i, 2, 6) for i in range(7))
            rows.append(("CPUPAGE", last, support, pair))
            return b"K70U-F44:UFSIN!\n" + b"".join(
                f"[S]{t}: 0x0 {a:#x} {b:#x} {c:#x}\n".encode() for t, a, b, c in rows)

        self.assertIn("TG0=2 TG1=1", audit(capture()))
        for bad in (capture(tg0=0), capture(last=6), capture(support=0),
                    capture(pair=10), capture(timers=127), capture() + capture()):
            with self.assertRaises(ValueError):
                audit(bad)

    def test_n12_handoff(self):
        rows = [
            "FBMAP width=1220 pitch=4992 aligned=1",
            "MIRROR mapped=1 copied=100 readback=100",
            "PANEL ink=100 readback=100 pulse=5",
            "MOBILE stage=9 status=0 detail=1",
            "MOBILE stage=16 status=1 detail=1",
            "MOBILE stage=12 status=1 detail=0",
            "MCOMMIT sequence=1 nonblack=1 pulse=3",
        ]
        self.assertIn("pulse #1", scanout(rows))
        for i in range(len(rows)):
            with self.assertRaises(ValueError):
                scanout(rows[:i] + rows[i+1:])
        for bad in (rows + ["FBPAGE mismatch=3305 reserved1=0 reserved2=0"],
                    rows + ["MOBILE stage=2 status=1 detail=0"],
                    rows[:-1] + ["MCOMMIT sequence=1 nonblack=10 pulse=5"],
                    rows[:-1] + ["MCOMMIT sequence=1 nonblack=0 pulse=3"],
                    rows[:1] + ["MIRROR mapped=1 copied=99 readback=99"] + rows[2:],
                    rows[:4] + rows[5:6] + rows[4:5] + rows[6:]):
            with self.assertRaises(ValueError):
                scanout(bad)

    def test_ticket_timeout(self):
        start = b"K70U-F44:UFSIN!\n"
        lock = b"[S]K70LOCK: cpu=7 owner=255 ticket8=254\n"
        wait = b"[S]K70WAIT: e=00000000" + b",00abcdec" * 7 + b"\n"
        lines = list(decode(start + lock + wait))
        self.assertIn("K70LOCK cpu=7 owner=255 ticket8=254", lines)
        self.assertIn("K70WAIT e=00000000" + ",00abcdec" * 7, lines)
        for malformed in (lock.replace(b"cpu=7", b"cpu=8"), lock.replace(b"255", b"256"),
                          lock.replace(b"254", b"300"), wait.replace(b"00abcdec", b"00abcded"),
                          wait.replace(b"00abcdec", b"10abcdec"), wait[:-10] + b"\n"):
            self.assertFalse(any("K70LOCK" in s or "K70WAIT" in s for s in decode(start + malformed)))

    def test_shutdown(self):
        import zlib

        start = b"K70U-F44:UFSIN!\n[S]K70ROOT: balanced\n"
        stages = b"".join(b"[S]K70DOWN: " + s + b"\n" for s in
                          b"swap processes sync notify volumes dexts final".split())
        tail = b"[S]K70VFS: final pass returned\n[S]K70BUF: idle\n"

        def seal(data):
            return data + f"F44:R5:{zlib.crc32(data):08x}\n".encode()

        raw = seal(start + stages + tail)
        self.assertIn("buffers idle", shutdown(raw, list(decode(raw))))
        timeout = b"[S]K70TIME: type=1 gross_us=400 net_us=321 limit_us=300\n"
        self.assertIn(timeout[3:-1].decode(), list(decode(start + timeout)))
        self.assertFalse(any("K70TIME" in s for s in decode(start + timeout.replace(b"321", b"unknown"))))
        site = b"[S]K70SITE: s=00000000,001234ac,00010000 e=000abc00" + b",00000afc" * 7 + b"\n"
        self.assertIn(site[3:-1].decode(), list(decode(start + site)))
        for malformed in (site.replace(b"000abc00", b"100abc00"), site[:-10] + b"\n",
                          site.replace(b"001234ac", b"0x1234ac"), site.replace(b"000abc00", b"ffffffff000abc00")):
            self.assertFalse(any("K70SITE" in s for s in decode(start + malformed)))
        for bad in (seal(start + stages + tail + b"[S]K70LOCK: truncated"),
                    seal(start + stages + tail + b"[S]K70WAIT: truncated"),
                    seal(start + stages + tail + site), raw[:-1], raw + b"x", seal(start + tail), seal(start + tail + stages),
                    seal(start + stages + tail + timeout), seal(start + stages + tail + b"[S]K70PAN: test\n"),
                    seal(start + stages + tail.replace(b"idle", b"busy")), seal(start + stages + stages + tail)):
            with self.assertRaises(ValueError):
                shutdown(bad, list(decode(bad)))

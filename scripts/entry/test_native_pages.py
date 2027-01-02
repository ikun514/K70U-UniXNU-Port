# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from check_native_pages import audit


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

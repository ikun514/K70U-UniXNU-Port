# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from check_metal_live import audit


def sample(t, n, frame, live=True):
    return [
        f"status uptime_ms={t} frame={frame}",
        f"ioerrors uptime_ms={t+1} vrerr=0 bioerr=0 nospace=0",
        f"faults uptime_ms={t+2} kstate=0 vmerr=0",
        f"csfstage uptime_ms={t+3} stage={n} allocation=43808 shared_offset={min(n,65535)} shared_bytes=16821024",
        *([f"csflive uptime_ms={t+4} jobs={n} successful={n} failed=0 large={n}"] if live else []),
        f"csfpower uptime_ms={t+5} steps=0x7 mmu_irq=0x0 final_status=0",
    ]


class WorkerAudit(unittest.TestCase):
    def test_live(self):
        rows = sample(100, 44, 42) + sample(200, 50, 44)
        self.assertIn("successful=50 failed=0", audit(rows))
        rows[4] = sample(100, 45, 42)[4]  # job between two USB reads
        self.assertIn("frame_delta=2", audit(rows))
        self.assertIn("large=65537", audit(sample(100, 65535, 41) + sample(200, 65537, 42)))

    def test_timing(self):
        def timed(t):
            return sample(t, 44, 43) + [
                f"csffail uptime_ms={t+6} phase=0 extract=0 group_ack=0x0 stream_ack=0x0",
                f"csftime uptime_ms={t+7} max_us=180000 extended=1 recovered=1 failure_us=0"]
        rows = timed(100) + timed(200)
        self.assertIn("extended=1 recovered=1", audit(rows))
        for bad in (rows[:-1], rows[:8]+sample(200, 44, 43),
                    [r.replace("phase=0", "phase=7") for r in rows],
                    [r.replace("recovered=1", "recovered=0") for r in rows]):
            with self.assertRaises(ValueError):
                audit(bad)

    def test_guarded(self):
        def snapshot(t, jobs=44):
            return sample(t, jobs, 43) + [
                f"csffail uptime_ms={t+6} phase=0 extract=0 group_ack=0x0 stream_ack=0x0",
                f"csftime uptime_ms={t+7} max_us=12000 extended=0 recovered=0 failure_us=0",
                f"csfedge uptime_ms={t+8} guarded=3 passed=3 last_bytes=8168 last_span=16384",
                f"csfexcept uptime_ms={t+9} fatal=0x0 fault=0x0 failed_bytes=0 failed_span=0"]
        rows = snapshot(100) + snapshot(200)
        self.assertIn("guarded=3 passed=3 guarded_delta=0", audit(rows))
        first_page = [s.replace("last_bytes=8168 last_span=16384",
                                "last_bytes=4080 last_span=8192") for s in rows]
        self.assertIn("guarded=3 passed=3 guarded_delta=0", audit(first_page))
        with self.assertRaisesRegex(ValueError, "invalid guarded"):
            audit([s.replace("last_bytes=4080", "last_bytes=4032") for s in first_page])
        for stale in (rows, sample(100, 43, 42) + sample(200, 44, 43)):
            with self.assertRaisesRegex(ValueError, "no new guarded"):
                audit(stale, require_guard=True)
        before = [r.replace("guarded=3 passed=3", "guarded=2 passed=2")
                  for r in snapshot(100, 43)]
        with self.assertRaisesRegex(ValueError, "matching completions"):
            audit(before + snapshot(200), require_guard=True)
        with self.assertRaisesRegex(ValueError, "matching completions"):
            audit(before + snapshot(200, 43) + snapshot(300, 43), require_guard=True)
        complete = before + snapshot(200) + snapshot(300)
        self.assertIn("guarded_delta=1", audit(complete, require_guard=True))
        # A guard at 4080 bytes increments successes, not the >4096 counter.
        small = [r.replace("shared_offset=44", "shared_offset=43").replace("large=44", "large=43")
                 for r in complete]
        with self.assertRaisesRegex(ValueError, "matching completions"):
            audit(small, require_guard=True)
        small = [r.replace("last_bytes=8168 last_span=16384", "last_bytes=4080 last_span=8192")
                 for r in small]
        self.assertIn("guarded_delta=1", audit(small, require_guard=True))
        for old, new in (("8168", "8128"), ("16384", "8192"), ("passed=3", "passed=2"),
                         ("fatal=0x0", "fatal=0x42"), ("failed_bytes=0", "failed_bytes=8168")):
            with self.assertRaises(ValueError):
                audit([r.replace(old, new) for r in rows])
        with self.assertRaises(ValueError):
            audit(rows[:-1])

    def test_no_inference(self):
        rows = sample(100, 43, 42, False) + sample(200, 44, 43, False)
        rows[0] = "[2 21:35:53] " + rows[0]
        with self.assertRaises(ValueError):
            audit(rows)
        self.assertIn("completion count unknown", audit(rows, allow_legacy=True))

    def test_reject(self):
        rows = sample(100, 44, 42) + sample(200, 50, 44)
        for old, new in (("shared_bytes=16821024", "shared_bytes=50347976"),
                         ("allocation=43808", "allocation=65544"),
                         ("failed=0", "failed=1"), ("successful=50", "successful=49"),
                         ("mmu_irq=0x0", "mmu_irq=1"), ("nospace=0", "nospace=1"),
                         ("shared_offset=50", "shared_offset=51")):
            with self.assertRaises(ValueError):
                audit([r.replace(old, new) for r in rows])
        for bad in (rows[:-1], rows + rows, rows[:6]+rows[7:],
                    sample(100, 44, 42) + sample(200, 43, 49),
                    sample(100, 44, 42) + sample(200, 45, 41)):
            with self.assertRaises(ValueError):
                audit(bad)

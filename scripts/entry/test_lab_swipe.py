# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from check_lab_swipe import audit
from test_metal_live import sample


def acm():
    lines = ["1.5 K70U WINDOW 0000000000 0000000000 0000088000"]
    for step, start in enumerate((288000, 328000, 368000), 1):
        for code, t in enumerate((start, start + 280), 1):
            lines.append(f"12.345 K70U SWIPE {step:010} {code:010} {t:010}")
    return lines


def live(*, stale_jobs=False, stale_frames=False):
    lines = []
    for i, t in enumerate((287000, 291000, 327000, 331000, 367000, 371000)):
        rows = sample(t, 1 + (0 if stale_jobs else i), 1 + (0 if stale_frames else i))
        rows[0] += " reports=0"
        lines.extend(rows)
    return lines


class TestLabSwipe(unittest.TestCase):
    def test_progress(self):
        results = audit(acm(), live())
        self.assertEqual(len(results), 3)
        self.assertIn("duration_ms=280", results[0])
        self.assertIn("frames=1 successful=1", results[2])

    def test_early(self):
        for first in (87, 92, 97, 117, 122, 127):
            self.check_early((first, 137, 152))
        self.check_early((112, 127, 142))
        for first in (82, 102, 107):
            with self.assertRaises(ValueError):
                self.check_early((first, 137, 152))

    def check_early(self, seconds):
        events = ["0.5 K70U WINDOW 0000000000 0000000000 0000088000"]
        watch = []
        for i, t in enumerate((88000 + t * 1000 for t in seconds), 1):
            for code, end in enumerate((t, t + 310), 1):
                events.append(f"K70U SWIPE {i:010} {code:010} {end:010}")
            for ms in (t - 1200, t + 3000):
                rows = sample(ms, ms // 1000, ms // 1000)
                rows[0] += " reports=0"
                watch.extend(rows)
        self.assertEqual(len(audit(events, watch)), 3)
        with self.assertRaises(ValueError):
            audit(events[:-2] + acm()[-2:], watch)

    def test_retry(self):
        events = acm()[:1]
        watch = []
        for step, t, duration, frame, endframe in ((1, 215000, 300, 5, 5), (4, 220000, 160, 5, 88),
                                                  (2, 225000, 301, 100, 142), (3, 240000, 300, 150, 189)):
            for code, end in enumerate((t, t + duration), 1):
                events.append(f"K70U SWIPE {step:010} {code:010} {end:010}")
            for ms, n in ((t - 500, frame), (t + 2900, endframe)):
                rows = sample(ms, n + 1, n)
                rows[0] += " reports=0"
                watch.extend(rows)
        report = audit(events, watch)
        self.assertIn("frames=0", report[0])
        self.assertIn("step=4", report[1])
        for wrong in (events[0:3] + events[5:], events[:5] + events[3:],
                      [s.replace("220160", "220010") for s in events]):
            with self.assertRaises(ValueError):
                audit(wrong, watch)
        for t in (217900, 219500):
            with self.assertRaisesRegex(ValueError, "frame"):
                audit(events, [row.replace("frame=5 ", "frame=6 ") if any(
                    f"uptime_ms={ts} " in row for ts in (t, 219500)) else row
                               for row in watch])

    def test_bad_events(self):
        e = acm()
        for lines in (e[1:], e[:-1], e + e, e[:2] + e[3:4] + e[2:3] + e[4:],
                      e[:-1]+[e[-1].replace("0000000002", "0000000004")],
                      e[:-1]+[e[-1][:-1]], [e[0].replace("88000", "48000")] + e[1:],
                      e[:-1]+[e[-1].replace("368280", "368005")]):
            with self.subTest(lines=lines), self.assertRaises(ValueError):
                audit(lines, live())

    def test_no_qualifying_samples(self):
        for lines in (live(stale_jobs=True), live(stale_frames=True), live()[:-6],
                      [r.replace("reports=0", "reports=1") for r in live()],
                      [r.replace("failed=0", "failed=1") for r in live()],
                      [r.replace("28700", "28800") for r in live()]):
            with self.subTest(lines=lines), self.assertRaises(ValueError):
                audit(acm(), lines)


if __name__ == "__main__":
    unittest.main()

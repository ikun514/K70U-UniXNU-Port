# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from check_resident import check


def capture():
    lines = []
    for t in range(270000, 370000, 4000):
        phase = 180 + (t-270000)//10000*10
        for i, (name, fields) in enumerate([
                ("status", "active=18"),
                ("boot", "tries=5 ring=0 armed=5 wdt_ready=1"),
                ("data", "vst=1 stage=8 error=0 dirs=197"),
                ("progress", "timed=1 mismatches=0"),
                ("ioerrors", "ufserr=1 vrerr=0 bioerr=0 nospace=0"),
                ("spring", f"sample_s={phase} pid=30"),
                ("backboard", f"sample_s={phase} pid=65")]):
            lines.append(f"{name} uptime_ms={t+i} {fields}")
    return lines


class Resident(unittest.TestCase):
    def test_link(self):
        lines = capture()
        self.assertIn("95994 ms", check(lines))
        for bad in [lines[:70], lines + lines, lines[:14] + lines[49:], lines[:15]+lines[16:],
                    [r for r in lines if not r.startswith("spring ")]]:
            with self.assertRaises(ValueError):
                check(bad)

    def test_stale_or_restarted(self):
        lines = capture()
        for bad in [
            [r.split("sample_s=")[0]+"sample_s=180 pid=30" if r.startswith("spring ") else r for r in lines],
            [r.split("sample_s=")[0]+"sample_s=180 pid="+r.split("pid=")[1]
             if "sample_s=" in r else r for r in lines],
            [r.replace("sample_s=220 pid=65", "sample_s=220 pid=66") for r in lines],
            [r.replace("sample_s=240", "sample_s=210") for r in lines],
            [r.replace("sample_s=260", "sample_s=262") for r in lines],
        ]:
            with self.assertRaises(ValueError):
                check(bad)
        # The ten-second update may fall between the two USB requests.
        lines[26] = lines[26].replace("sample_s=190", "sample_s=180")
        self.assertIn("UI sampling advanced 90 s", check(lines))

    def test_input_after_transition(self):
        def rows(polls, reports, frames):
            result = []
            for i, line in enumerate(capture()):
                if line.startswith("status "):
                    j = i // 7
                    line += f" polls={polls(j)} reports={reports(j)} frame={frames(j)}"
                result.append(line)
            return result

        active = rows(lambda j: (0xfffff000 + 500*j) & 0xffffffff, lambda j: j, lambda j: 4*j)
        self.assertIn("polls=10500, mean_ms=8.000, zero_poll_intervals=0, HID_reports=21, frame_delta=84",
                      check(active))
        self.assertIn("no poll advancement", check(rows(lambda j: 10000, lambda j: 5, lambda j: 6)))
        self.assertIn("no continuous", check(capture()))
        for bad in (rows(lambda j: 10000-j, lambda j: 1, lambda j: 1),
                    rows(lambda j: j, lambda j: 2*j, lambda j: 1),
                    rows(lambda j: 1, lambda j: 1, lambda j: -1)):
            with self.assertRaises(ValueError):
                check(bad)

    def test_exit_counts(self):
        rows = []
        for line in capture():
            if line.startswith("spring "):
                ms = int(line.split()[1].split("=")[1])
                rows.append(f"faults uptime_ms={ms} apptrap={int(ms > 300000)} appfault=2")
            rows.append(line)
        self.assertIn("apptrap=0->1 appfault=2->2", check(rows))
        self.assertIn("fault counters incomplete", check(capture()))
        for value in (-1, 3, 1 << 32):
            with self.assertRaises(ValueError):
                check([r.replace("apptrap=0", f"apptrap={value}") for r in rows])

    def test_dedicated_without_log(self):
        for ring in ("2", "3"):
            rows = [r.replace("ring=0 armed=5", f"ring={ring} armed=0").replace("vst=1", "vst=2")
                    for r in capture()]
            self.assertIn("no retained log", check(rows, dedicated_no_log=True))
            with self.assertRaises(ValueError):
                check(rows)
            for field, bad in [("vst=2", "vst=1"), ("tries=5", "tries=4"), ("armed=0", "armed=5"),
                               ("wdt_ready=1", "wdt_ready=0"), ("timed=1", "timed=0"),
                               (f"ring={ring}", "ring=5"), ("sample_s=240", "sample_s=210")]:
                with self.assertRaises(ValueError):
                    check([r.replace(field, bad) for r in rows], dedicated_no_log=True)
            rows[-6] = rows[-6].replace(f"ring={ring}", f"ring={5-int(ring)}")
            with self.assertRaises(ValueError):
                check(rows, dedicated_no_log=True)

    def test_fallback(self):
        for field in ("wdt_ready=1", "armed=5", "sample_s=180", "pid=30", "vst=1",
                      "bioerr=0", "nospace=0", "mismatches=0"):
            with self.assertRaises(ValueError):
                check([r.replace(field, "pid=65" if field == "pid=30" else field+"1") for r in capture()])

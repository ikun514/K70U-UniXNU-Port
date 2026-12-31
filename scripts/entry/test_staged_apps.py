# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest
import zlib

from check_staged_apps import check

FIRST = [("APPSEED", 2, 0, 17818063), ("APPFILES", 595, 126, 0)]
REUSED = [("APPSEED", 3, 0, 0), ("APPFILES", 0, 0, 0)]


def capture(events, mode=2, flags=24):
    raw = f"K70U-F44:UFSIN!\nK70U-F44:VST{mode:08x}\n".encode()
    rows = [("RAMDIR2", 197, 14580, 2048), ("VARMNT", 0, flags, 0), *events, ("RAMVAR", 8, 0, 197)]
    for tag, a, b, c in rows:
        raw += f"[S]{tag}: 0x0 {a:#x} {b:#x} {c:#x}\n".encode()
    return raw + f"F44:R5:{zlib.crc32(raw):08x}\n".encode()


class Staging(unittest.TestCase):
    def test_migration(self):
        request = ("APPMIG", 2, 0, 0)
        self.assertIn("requested migration", check(capture(REUSED+[request]), True))
        self.assertIn("skipped request", check(capture(REUSED+[("APPMIG", 3, 0, 0)]), True))
        for events in (REUSED, FIRST+[request], [request]+REUSED, REUSED+[request, request],
                       REUSED+[("APPMIG", 8, 17, 0)], REUSED+[("APPMIG", 2, 0, 17)]):
            with self.assertRaises(ValueError):
                check(capture(events), True)

    def test_services(self):
        base = REUSED + [("APPMIG", 3, 0, 0)]
        control = ("APPEXEC", 1, 0, 30)
        report = check(capture(base + [control, ("APPEXEC", 6, 2, 111)]), True, True)
        event = capture(base + [control, ("APPLOOK", 3, 126, 2)])
        self.assertIn("path=system-app-plugin pid=126 result=2", check(event, True, True))
        with self.assertRaises(ValueError):
            check(capture(base + [control, ("APPLOOK", 12, 126, 0)]), True, True)
        self.assertIn("skipped request", report)
        self.assertIn("service=installd error=2 pid=111", report)
        for records in ([], [("APPEXEC", 1, 5, 30)], [control, ("APPEXEC", 9, 0, 101)]):
            with self.assertRaises(ValueError):
                check(capture(base + records), True, True)

    def test_complete(self):
        self.assertIn("published", check(capture(FIRST)))
        self.assertIn("marker", check(capture(REUSED)))

    def test_invalid(self):
        complete = capture(FIRST)
        for raw in (complete + complete, complete + b"x", complete[:-5],
                    complete.replace(b"0x18", b"0x10"), capture(FIRST, mode=1),
                    capture(FIRST, flags=0), capture(FIRST[::-1]), capture(FIRST[:1]),
                    capture(FIRST*2), capture([FIRST[0], REUSED[1]]),
                    capture([("APPSEED", 1, 28, 0), REUSED[1]]),
                    capture([FIRST[0], ("APPFILES", 595, 125, 1)])):
            with self.assertRaises(ValueError):
                check(raw)


if __name__ == "__main__":
    unittest.main()

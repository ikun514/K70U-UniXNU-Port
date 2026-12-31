# SPDX-License-Identifier: BSD-2-Clause-Patent
import json
import stat
import unittest
from types import SimpleNamespace

from preferences_fault import correlate, stacks
from test_staged_apps import REUSED, capture


def events():
    return REUSED + [("APPMIG", 3, 0, 0), ("APPEXEC", 1, 0, 30),
                     ("APPEXEC", 8, 0, 317), ("APPTRAP", 317, 100, 220),
                     ("APPESR", 317, 23, 0xf2000001),
                     ("CHILD", 317, 5, (2 << 32) | 5), ("APPSTACK", 317, 3, 0),
                     ("APPFRAME", 317, 0, 100), ("APPFRAME", 317, 1, 104),
                     ("APPFRAME", 317, 2, 108)]


def report():
    return dict(procName="Preferences", pid=317, exception=dict(signal="SIGTRAP"),
                threads=[dict(triggered=True, threadState=dict(pc=dict(value=100)),
                              frames=[dict(imageIndex=0, imageOffset=i) for i in (0, 4, 8)])],
                usedImages=[dict(base=100, size=12, name="_IconServices_SwiftUI")])


def volume(*reports):
    def inode(index):
        data = b"{}\n" + json.dumps(reports[index]).encode()
        return SimpleNamespace(size=len(data), mode=stat.S_IFREG, contents=lambda: data)
    return SimpleNamespace(lookup=lambda _: (1, 4), inode=inode, dir_entries=lambda _:
                           [(f"Preferences-{i}.ips", i, 8) for i in range(len(reports))])


class Preferences(unittest.TestCase):
    def test_view_boot(self):
        before = [("APPVIEW", 5, 0, 0)]
        records = [("APPLIVE", 127, 0, 0)] + events()[3:]
        self.assertEqual(stacks(capture(records, before=before)), {317: [100, 104, 108]})
        with self.assertRaises(ValueError):
            stacks(capture(records + [("APPMIG", 3, 0, 0)], before=before))

    def test_full_correlation(self):
        stale = report()
        stale["threads"][0]["frames"][2]["imageOffset"] = 4
        current = report()
        self.assertEqual(correlate(volume(stale, current), capture(events())),
                         ["Preferences pid=317 SIGTRAP _IconServices_SwiftUI+0x0 frames=3"])
        current["usedImages"][0]["name"] = "private"
        self.assertIn(" other+", correlate(volume(current), capture(events()))[0])

    def test_bad_report(self):
        for field in ("size", "base"):
            wrong = report()
            wrong["usedImages"][0][field] -= 4
            with self.assertRaises(ValueError):
                correlate(volume(wrong), capture(events()))
        wrong = report()
        wrong["threads"][0]["frames"][0]["imageIndex"] = -1
        for reports in ((wrong,), (report(), report()), (dict(pid=317),)):
            with self.assertRaises(ValueError):
                correlate(volume(*reports), capture(events()))

    def test_missing_or_reordered_frame(self):
        rows = events()
        for bad in (rows[:-1], rows[:-2] + rows[-2:][::-1], rows + rows[-1:]):
            with self.assertRaises(ValueError):
                stacks(capture(bad))


if __name__ == "__main__":
    unittest.main()

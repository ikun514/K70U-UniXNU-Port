# SPDX-License-Identifier: BSD-2-Clause-Patent
import json
import stat
import unittest
from types import SimpleNamespace

from preferences_fault import correlate, icon_fault_summary, stacks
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


class IconReports(unittest.TestCase):
    def diagnostics(self):
        common = dict(procName="Preferences", pid=300, bootSessionUUID="1"*32, procStartAbsTime=40)
        fault = dict(common, bug_type="308", isLightWeightCorpse=1,
                     captureTime="2026-12-30 08:00:00.0000 -0800",
                     exception=dict(type="EXC_GUARD", subtype="GUARD_TYPE_USER"),
                     os_fault=dict(subsystem="com.apple.iconservices",
                                   format="Failed to create placeholder image. private"))
        trap = dict(common, bug_type="309", faultingThread=0,
                    captureTime="2026-12-30 08:00:00.0250 -0800",
                    exception=dict(type="EXC_BREAKPOINT", signal="SIGTRAP"),
                    threads=[dict(frames=[dict(imageIndex=0, imageOffset=0x5eec)])],
                    usedImages=[dict(name="_IconServices_SwiftUI", size=0x6000)])
        return fault, trap

    def test_contents_and_scope(self):
        fault, trap = self.diagnostics()
        v = volume(fault, trap, dict(fault, procName="SpringBoard"), dict(fault, procName="private"))
        v.dir_entries = lambda _: [(f"prefixed-{i}.ips.ca.synced", i, 8) for i in range(4)]
        summary = icon_fault_summary(v)
        self.assertEqual(summary["processes"], [(1, 1, [-25.0])])
        for key in ("Preferences", "SpringBoard", "other", "trap"):
            self.assertEqual(summary[key], 1)
        for text in ("private", "1"*32, "prefixed", "2026-"):
            self.assertNotIn(text, str(summary))

    def test_no_pid_only_or_time_only_match(self):
        fault, trap = self.diagnostics()
        for extra in (dict(pid=301), dict(procStartAbsTime=41), dict(bootSessionUUID="2"*32)):
            summary = icon_fault_summary(volume(fault, dict(trap, **extra)))
            self.assertEqual(summary["processes"], [(0, 1, []), (1, 0, [])])
        summary = icon_fault_summary(volume(dict(fault, procStartAbsTime=0), trap))
        self.assertEqual(summary["ungrouped"], 1)
        self.assertEqual(summary["processes"], [(0, 1, [])])
        summary = icon_fault_summary(volume(dict(fault, captureTime="missing"), trap))
        self.assertEqual(summary["processes"], [(1, 1, [])])

    def test_distinct_faults(self):
        fault, trap = self.diagnostics()
        extra = dict(fault["os_fault"], subsystem="other")
        summary = icon_fault_summary(volume(dict(fault, os_fault=extra), dict(fault, isLightWeightCorpse=0),
                                            dict(trap, faultingThread=-1),
                                            dict(trap, usedImages=[dict(name="other", size=0x6000)])))
        self.assertEqual(summary["processes"], [])
        self.assertEqual(summary["trap"] + summary["Preferences"], 0)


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

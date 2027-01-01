# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest
import zlib

from check_staged_apps import check

FIRST = [("APPSEED", 2, 0, 17818063), ("APPFILES", 595, 126, 0)]
REUSED = [("APPSEED", 3, 0, 0), ("APPFILES", 0, 0, 0)]


def capture(events, mode=2, flags=24, before=(), mib=2048, ram=False):
    raw = f"K70U-F44:UFSIN!\nK70U-F44:VST{mode:08x}\n".encode()
    if ram:
        raw = b"K70U-F44:UFSIN!\nK70U-F44:RAM4G!\n"
    rows = [("RAMDIR2", 197, 14580, mib), *before, ("VARMNT", 0, flags, 0), *events, ("RAMVAR", 8, 0, 197)]
    for tag, a, b, c in rows:
        raw += f"[S]{tag}: 0x0 {a:#x} {b:#x} {c:#x}\n".encode()
    return raw + f"F44:R5:{zlib.crc32(raw):08x}\n".encode()


class Staging(unittest.TestCase):
    def test_ls_rebuild(self):
        bind = [("APPVIEW", 5, 0, 0)]
        live = ("APPLIVE", 127, 0, 0)
        move = ("APPLS", 2, 0, 0)
        old = ("APPLS", 3, 0, 0)
        self.assertIn("retained", check(capture([live, move], before=bind), view=True, rebuild=True))
        self.assertIn("skipped", check(capture([live, old], before=bind), view=True))
        for events in ([live], [move, live], [live, move, old], [live, ("APPLS", 5, 22, 0)]):
            with self.assertRaises(ValueError):
                check(capture(events, before=bind), view=True, rebuild=True)
        with self.assertRaises(ValueError):
            check(capture(REUSED+[move]))

    def test_full_view(self):
        bind = [("APPVIEW", 5, 0, 0)]
        live = ("APPLIVE", 127, 0, 0)
        first = [("APPSEED", 2, 0, 1243458174), ("APPFILES", 14692, 6016, 0)]
        for mib in (4096, 262144):
            def trace(rows, mode=2):
                return capture(rows, before=bind, mib=mib, mode=mode)
            flags = dict(view=True, dedicated=mib == 262144)
            self.assertIn("read-only", check(trace([live]), **flags))
            self.assertIn("retained", check(trace([live, ("APPLS", 2, 0, 0)]), rebuild=True, **flags))
            self.assertIn("52 bundles", check(trace([live]+first), full=True, **flags))
            self.assertIn("marker", check(trace([live]+REUSED), full=True, **flags))
            for rows in ([live], [live]+FIRST, first+[live], [live]+first+[("APPLS", 2, 0, 0)],
                         [("APPLIVE", 126, 0, 0)]+first, [live]+REUSED+[("APPMIG", 2, 0, 0)]):
                with self.assertRaises(ValueError):
                    check(trace(rows), full=True, **flags)
            with self.assertRaises(ValueError):
                check(trace([live]+first), view=True, full=True, dedicated=mib != 262144)
        with self.assertRaises(ValueError):
            check(trace([live]+first, mode=1), view=True, full=True, dedicated=True)

    def test_view(self):
        bind = ("APPVIEW", 5, 0, 0)
        live = ("APPLIVE", 127, 0, 0)
        apps = [("APPEXEC", 1, 0, 30), ("APPLOOK", 16, 37, 0),
                ("APPLOOK", 14, 37, 0), ("APPEXEC", 9, 0, 376), ("APPEXEC", 13, 0, 391)]
        raw = capture([live] + apps, before=[bind])
        result = check(raw, services=True, view=True)
        for marker in ("five upper", "path=view-calculator-info", "service=Calculator", "service=MobileTimer"):
            self.assertIn(marker, result)
        for flags in ({}, {"migration": True, "view": True}):
            with self.assertRaises(ValueError):
                check(raw, **flags)
        for before, events in [([], [bind, live]), ([bind], []), ([bind], [live, live]),
                               ([bind], REUSED+[live]), ([bind], [live, ("APPMIG", 3, 0, 0)]),
                               ([("APPVIEW", 4, 2, 0)], [live]), ([bind], [("APPLIVE", 127, 1, 0)])]:
            with self.assertRaises(ValueError):
                check(capture(events, before=before), view=True)
        for bit in range(7):
            with self.assertRaises(ValueError):
                check(capture([("APPLIVE", 127 ^ (1 << bit), 0, 0)], before=[bind]), view=True)

    def test_installer(self):
        def verify(rows):
            raw = capture([("APPLIVE",127,0,0),("APPEXEC",1,0,30)] + rows,
                          before=[("APPVIEW",5,0,0)])
            return check(raw,services=True,view=True,installer=True)
        start = ("APPEXEC",6,0,287)
        hits = [("APPLOOK",i,287,0) for i in (14,25,27,29,31)]
        self.assertIn("installd pid=287 found all five", verify([start]+hits))
        for middle in ([], [("APPLOOK",31,288,0)], [("APPLOOK",31,287,2)],
                       [("APPLOOK",32,287,0)], [("CHILD",287,0,0),start,hits[-1]],
                       [("APPEXEC",14,0,287),hits[-1]]):
            with self.assertRaises(ValueError):
                verify([start]+hits[:-1]+middle)
        with self.assertRaises(ValueError):
            verify(hits+[start])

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
            check(capture(base + [control, ("APPLOOK", 33, 126, 0)]), True, True)
        self.assertIn("skipped request", report)
        self.assertIn("service=installd error=2 pid=111", report)
        for records in ([], [("APPEXEC", 1, 5, 30)], [control, ("APPEXEC", 16, 0, 101)]):
            with self.assertRaises(ValueError):
                check(capture(base + records), True, True)

    def test_rename_result(self):
        events = REUSED + [("APPEXEC", 1, 0, 30), ("APPEXEC", 14, 0, 118),
                           ("APPLOOK", 20, 118, 0), ("LSRENAME", 1, 118, 1 << 32),
                           ("LSRENAME", 2, 118, (2 << 32) | 13), ("CHILD", 118, 0, 0),
                           ("LSRENAME", 1, 118, 22)]
        report = check(capture(events), services=True)
        self.assertIn("leaf=user pid=118 attempts=1 error=0 us32=0 service=lsd", report)
        self.assertIn("leaf=system pid=118 attempts=2 error=13 us32=0 service=lsd", report)
        self.assertIn("leaf=user pid=118 attempts=0 error=22 us32=0", report)
        self.assertNotIn("error=22 us32=0 service=", report)
        with self.assertRaises(ValueError):
            check(capture(events+[("LSRENAME", 3, 118, 1 << 32)]), services=True)

    def test_ls_intent(self):
        events = REUSED + [("APPEXEC", 1, 0, 30), ("APPEXEC", 14, 0, 120),
                           ("APPLOOK", 17, 120, 0), ("APPLOOK", 24, 120, 2),
                           ("CHILD", 120, 0, 0), ("APPLOOK", 18, 120, 0)]
        report = check(capture(events), services=True)
        self.assertIn("path=ls-user-lookup pid=120 result=0 service=lsd", report)
        self.assertIn("path=ls-system-rename pid=120 result=2 service=lsd", report)
        self.assertNotIn("path=ls-user-create pid=120 result=0 service=", report)

    def test_signal_after_exec(self):
        signal = ("CHILD", 381, 5, (2 << 32) | 5)
        events = REUSED + [("APPEXEC", 1, 0, 30), signal, ("APPEXEC", 8, 0, 381),
                           ("APPTRAP", 381, 0x1234, 0x2000), ("APPESR", 381, 23, 0xf2000001),
                           ("CHILD", 38, 5, (2 << 32) | 5), signal, ("APPSTACK", 381, 1, 0),
                           ("APPFRAME", 381, 0, 0x1234), ("APPEXEC", 6, 0, 381),
                           ("APPFRAME", 381, 1, 0x3000), ("CHILD", 381, 0, 0)]
        report = check(capture(events), services=True)
        self.assertEqual(report.count("CHILD pid="), 2)
        self.assertIn("status=5 namespace=2 reason32=5 service=Preferences", report)
        self.assertIn("APPESR pid=381 role=Preferences", report)
        self.assertIn("APPFRAME pid=381 index=0 pc=0x1234 service=Preferences", report)
        self.assertNotIn("index=1", report)
        self.assertIn("status=0 namespace=0 reason32=0 service=installd", report)

    def test_failed_exec_not_linked(self):
        events = REUSED + [("APPEXEC", 1, 0, 30), ("APPEXEC", 8, 2, 99),
                           ("CHILD", 99, 5, (2 << 32) | 5), ("APPSTACK", 99, 0, 1)]
        report = check(capture(events), services=True)
        self.assertNotIn("CHILD", report)
        self.assertNotIn("APPSTACK", report)

    def test_ram_staging(self):
        events = [("APPSEED", 2, 0, 1243458174), ("APPFILES", 14692, 6016, 0)]
        def run(data, blocks=1048576, ram=True):
            return capture(data + [("VARPAGES", 1234, 400000, blocks)], mib=4096, ram=ram)
        self.assertIn("volatile RAM", check(run(events), full=True, volatile=True))
        for bad in (run(REUSED), run(events, 524288), run(events, ram=False),
                    capture(events, ram=True, mib=4096)):
            with self.assertRaises(ValueError):
                check(bad, full=True, volatile=True)
        with self.assertRaises(ValueError):
            check(run(events), full=True)

    def test_full_staging(self):
        events = [("APPSEED", 2, 0, 1243458174), ("APPFILES", 14692, 6016, 0)]
        raw = capture(events, mode=1, mib=4096)
        self.assertIn("52 bundles", check(raw, full=True))
        self.assertIn("marker", check(capture(REUSED, mib=4096), full=True))
        for bad in [capture(events), capture(REUSED, mode=1, mib=4096), capture(FIRST, mib=4096),
                    capture([events[0], ("APPFILES", 14692, 6015, 0)], mib=4096)]:
            with self.assertRaises(ValueError):
                check(bad, full=True)
        for flags in ({}, {"full": True, "migration": True}, {"full": True, "view": True}):
            with self.assertRaises(ValueError):
                check(raw, **flags)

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

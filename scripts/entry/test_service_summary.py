"""Replay service diagnostics with no owner package or device identifiers."""
import unittest

from boot_trace import decode
from check_smp import check_all_votes, check_core_samples, check_timed_vote, check_vote_trial
from usb_summary import csf_summary, summary as usb_summary
from window_summary import summary


def replay(*rows):
    raw = b"K70U-F44:UFSIN!\n"
    for name, a, b, c in rows:
        raw += f"[S]{name}: 0x0 {a:#x} {b:#x} {c:#x}\n".encode()
    return "\n".join(summary(raw))


class ServiceSummary(unittest.TestCase):
    def test_acm_paired_jobs(self):
        def result(extract, sync, phase=6, guards=0xffffff):
            pairs = [(50,0),(55,extract),(57,1),(58,0x43534631),(59,0x4b373055),
                     (60,sync),(61,phase),(62,0xffffff),(63,guards)]
            return " ".join(csf_summary([(k,v,i) for i,(k,v) in enumerate(pairs)]))
        for extract, count in [(480,1),(992,3),(6368,24)]:
            self.assertIn("final_tile_confirmed=True scanout_requires_gpu1=True", result(extract,count))
            self.assertIn("final_tile_confirmed=False",result(extract,count,guards=0xfffffe))
        self.assertIn("store_confirmed=False",result(992,1))
        self.assertIn("store_confirmed=False",result(992,3,phase=7))
        self.assertIn("gradient_confirmed=True",result(224,1))

    def test_capture_loss(self):
        for tag,reason,name in ((12,3,"MCOMMIT reason=append-lock"),
                                (24,6,"GCORES reason=usb-capacity"), (0,100,"unknown reason=unknown")):
            self.assertIn("GPU1 incomplete first_drop="+name,
                          replay(("WINDOW",120,4096,0),("GLOSS",tag,reason,150)))

    def test_touch_window(self):
        head = b"K70U-F44:UFSIN!\n[S]WINDOW: 0x0 0x78 0x1000 0x0\n[S]FTSEND: 0x64 0x0 0x0 0x59\n"
        def sample(i, entry, end, pulse=3):
            key = (89+i)<<16 | i<<8 | pulse
            return f"[S]MTOUCH: 0x0 {key:#x} 0x100000064 {(entry<<32)|end:#x}\n".encode()
        first = sample(1,1000,8000)
        second = sample(2,12000,24000)
        self.assertIn("down_to_entry_ms=1.000 down_to_submit_end_ms=8.000 adjacent_median_ms=16.000",
                      "\n".join(summary(head+first+second)))
        for raw in (head+second, head+first+first, head+sample(1,1,10,2),
                    head+first+sample(2,7999,8100), head+sample(1,2000000,2100000),
                    head.replace(b"0x64",b"0x65")+first, head+sample(1,33,22)):
            self.assertIn("incomplete or unmatched","\n".join(summary(raw)))

    def test_damage(self):
        events = [("WINDOW",120,4096,0), ("GTILE",1,768,768)]
        for i in range(1,49):
            events.extend([("MDIRTY",i,13234560 if i<=2 else 0,1000), ("MCOMMIT",i,1,3)])
        self.assertIn("full=2 unchanged=46 avoided_cpu_store_bytes=1217579520", replay(*events))
        self.assertIn("MDIRTY incomplete", replay(*events[:-1]))
        events[4] = ("MDIRTY",2,16,1000)
        self.assertIn("missing full refresh", replay(*events))
        events[4] = ("MDIRTY",2,0xffffffff,1000)
        self.assertIn("MDIRTY fallback", replay(*events))

    def test_band_history(self):
        events = [("WINDOW",120,4096,0), ("MDIRTY",1,13234560,12000),
                  ("GTILE",1,14640,14640), ("MBAND",1,14640,301),
                  ("MCOMMIT",1,300,3), ("GSCAN",1,1,1)]
        for i in range(2,49):
            events.extend([("MDIRTY",i,58560,1000), ("MCOMMIT",i,300,3)])
        self.assertIn("full=1 unchanged=0",replay(*events))
        for index, bad in ((2,("GTILE",1,384,384)), (3,("MBAND",1,14640,14941)),
                           (3,("MBAND",2,14640,301)), (5,("GSCAN",1,1,0))):
            self.assertIn("invalid band history",replay(*events[:index],bad,*events[index+1:]))
        self.assertIn("invalid band history",replay(*events,events[3]))
        self.assertIn("missing full refresh",replay(*events[:3],*events[4:]))

    def test_usb_cpu_observations(self):
        acm = ["K70U WINDOW 0000000000 0000000000 0000000010"]
        watch = ["status uptime_ms=10", "cpu4 uptime_ms=11 request=910000",
                 "cpu4 uptime_ms=20 request=910000", "cpu4 uptime_ms=30 request=702000",
                 "lvts0 uptime_ms=50 mC=invalid,34000,-123,34670",
                 "lvts1 uptime_ms=51 msr0=16000"]
        lines = list(usb_summary(acm, watch))
        self.assertIn("cpu4 request_khz=910000 samples=2 first_ms=11 last_ms=20", lines)
        self.assertIn("cpu4 request_khz=702000 samples=1 first_ms=30 last_ms=30", lines)
        self.assertIn("LVTS bank_samples=1,1,0,0 uncalibrated_rows=1 "
                      "valid=3 invalid=1 min_mC=-123 max_mC=34670", lines)
        empty = list(usb_summary(acm, [watch[0], "lvts3 uptime_ms=20 mC=invalid,invalid,invalid,invalid"]))
        self.assertIn("LVTS bank_samples=0,0,0,1 uncalibrated_rows=0 valid=0 invalid=4", empty)
        with self.assertRaises(ValueError):
            list(usb_summary(acm, watch + ["lvts0 uptime_ms=60 mC=23000,invalid"]))

    def test_vote_fault(self):
        vote = ("CPUVOTE", 4, 3, 27)
        text = replay(vote, ("VOTELVT", 10123, 2, (16 << 17) | 16000))
        self.assertIn("worker_ms=10123 retries=2 sensor=15 valid=0 raw=16000", text)
        self.assertNotIn("sensor=", replay(vote, vote, ("VOTELVT", 1, 0, 123)))

    def test_adjacent_cycles(self):
        raw = b"K70U-F44:UFSIN!\n"
        raw += b"[S]WINDOW: 0x1 0x78 0x1000 0x0\n"
        for i, pulse, ink in [(1, 3, 0), (2, 3, 4), (3, 3, 2), (4, 5, 2), (6, 3, 2)]:
            raw += f"[S]MCOMMIT: {i*20000:#x} {i:#x} {ink:#x} {pulse:#x}\n".encode()
        self.assertIn("Nonblack BUSY cycles samples=1 median_ms=20.000", list(summary(raw)))

    def test_timed_vote(self):
        lines = []
        for i, (phase, vote, t) in enumerate(((0, 27, 3000), (1, 39, 5006), (9, 27, 155004))):
            lines += [f"CPUVOTE phase={phase} mode=3 vote4={vote}",
                      f"VOTELVT worker_ms={t} retries={i} fault=0",
                      f"VOTERAW min_count={16000-i} max_count=16823 grace_samples={i}"]
        self.assertIn("149.998 s", check_timed_vote(lines))
        lower = [line.replace("vote4=39", "vote4=35") for line in lines]
        self.assertIn("27 -> 35 -> 27", check_timed_vote(lower, True))
        with self.assertRaises(ValueError):
            check_timed_vote(lower)
        with self.assertRaises(ValueError):
            check_timed_vote(lines, True)
        warmup = lines.copy()
        warmup[1] = "VOTELVT worker_ms=3000 retries=1 fault=147592"
        warmup[2] = "VOTERAW min_count=18000 max_count=15000 grace_samples=0"
        warmup[4] = warmup[4].replace("5006", "5507")
        self.assertIn("149.497 s", check_timed_vote(warmup))
        delayed = lower.copy()
        delayed[4] = delayed[4].replace("5006", "7761")
        delayed[7] = delayed[7].replace("155004", "155131")
        with self.assertRaisesRegex(ValueError, "begin=7761 ms, end=155131 ms, duration=147370 ms"):
            check_timed_vote(delayed, True)
        for idx, before, after in ((1, "147592", str((1 << 17) | 14999)),
                                   (1, "147592", str((1 << 17) | 65536 | 16520)),
                                   (1, "147592", str((2 << 17) | 16520)),
                                   (1, "retries=1", "retries=0"), (2, "18000", "16000"),
                                   (2, "samples=0", "samples=1"), (4, "5507", "5006"),
                                   (4, "fault=0", "fault=147592"), (7, "fault=0", "fault=147592")):
            bad = warmup.copy()
            bad[idx] = bad[idx].replace(before, after)
            with self.subTest(idx=idx, after=after), self.assertRaises(ValueError):
                check_timed_vote(bad)
        for idx, before, after in ((6, "phase=9", "phase=4"), (6, "vote4=27", "vote4=39"),
                                   (3, "mode=3", "mode=1"), (3, "vote4=39", "vote4=47"),
                                   (7, "155004", "154999"), (4, "5006", "6100"),
                                   (7, "fault=0", "fault=1"), (7, "retries=2", "retries=0"),
                                   (8, "15998", "14999"), (8, "15998", "16001")):
            bad = lines.copy()
            bad[idx] = bad[idx].replace(before, after)
            with self.subTest(idx=idx, before=before), self.assertRaises(ValueError):
                check_timed_vote(bad)
        for bad in (lines[:-1], lines + lines, lines[::-1]):
            with self.assertRaises(ValueError):
                check_timed_vote(bad)

    def test_vote_trial(self):
        lines = []
        for i, (phase, mid, t, tag) in enumerate(((0, 27, 3000, "FDVOTE"),
                                                  (1, 35, 5006, "FDAPPLY"),
                                                  (9, 27, 155004, "FDRESET"))):
            votes = [43 if i == 1 else 39]*4 + [mid]*3 + [54 if i == 1 else 49]
            rows = [f"{tag} cpu={j} vote={v} request_khz={v*26000}" for j,v in enumerate(votes)]
            state = [f"CPUVOTE phase={phase} mode=3 vote4={mid}",
                     f"VOTELVT worker_ms={t} retries={i} fault=0",
                     f"VOTERAW min_count={16000-i} max_count=16823 grace_samples={i}"]
            lines += state + rows if i else rows + state
        self.assertEqual(len(check_vote_trial(lines, True, True)), 2)
        with self.assertRaisesRegex(ValueError, "requires --all-votes"):
            check_vote_trial(lines, False, True)
        with self.assertRaisesRegex(ValueError, "incomplete or reordered all-core"):
            check_vote_trial(lines[:-1], True, True)
        early = [r.replace("phase=9", "phase=4") for r in lines]
        with self.assertRaisesRegex(ValueError, "early stop.*restored"):
            check_vote_trial(early, True, True)
        with self.assertRaisesRegex(ValueError, "early stop.*incomplete"):
            check_vote_trial(early[:-1], True, True)

    def test_all_votes(self):
        def group(tag, values):
            return [f"{tag} cpu={i} vote={v} request_khz={v*26000}" for i, v in enumerate(values)]
        before = [39]*4 + [27]*3 + [49]
        lines = (group("FDVOTE", before) + ["CPUVOTE phase=0", "CPUVOTE phase=1"]
                 + group("FDAPPLY", [43]*4+[39]*3+[54]) + ["CPUVOTE phase=9"]
                 + group("FDRESET", before))
        self.assertIn("restored", check_all_votes(lines))
        lower = lines[:10] + group("FDAPPLY", [43]*4+[35]*3+[54]) + lines[18:]
        self.assertIn("1118/910/1404", check_all_votes(lower, True))
        with self.assertRaises(ValueError):
            check_all_votes(lines, True)
        with self.assertRaises(ValueError):
            check_all_votes(lower)
        for i in range(14, 17):
            mixed = lower.copy()
            mixed[i] = lines[i]
            with self.assertRaises(ValueError):
                check_all_votes(mixed, True)
        for i, line in enumerate(lines):
            with self.assertRaises(ValueError):
                check_all_votes(lines[:i] + lines[i+1:])
            if line.startswith("FD"):
                for old, new in (("vote=", "vote=0"), ("request_khz=", "request_khz=0"),
                                 ("cpu=", "cpu=9")):
                    bad = lines.copy()
                    bad[i] = line.replace(old, new)
                    with self.assertRaises(ValueError):
                        check_all_votes(bad)

    def test_core_sample(self):
        def sample(flags):
            raw = b"K70U-F44:UFSIN!\n" + b"[S]CORECHECK: 0x0 0x7 0x%x 0x%x\n" % (
                (13000000 << 32) | (6 << 8) | flags, (130 << 32) | 20000)
            return next(s for s in decode(raw) if s.startswith("CORECHECK "))
        self.assertIn("cpu=7 signed_changed=1 authenticated=1", sample(0x8f))
        self.assertIn("sample_mhz=2000.00", sample(0x8f))
        for flags in (0x83, 0x87, 0x8b, 0x9f, 0xaf):
            self.assertIn("sample_mhz=unknown", sample(flags))

    def test_missing_or_failed_samples(self):
        row = dict(cpu="0", signed_changed="1", authenticated="1", hz="13000000",
                   enabled="0", cc_enabled="0", sample_mhz="unknown")
        for rows in ([row], [row, row], [dict(row, authenticated="0"), dict(row, cpu="1")]):
            with self.assertRaises(ValueError):
                check_core_samples(rows, 2)

    def test_light_timing(self):
        light = ("DSILIGHT", 512, 3, 0x800a5014)
        wait = ("DSIWAIT", 512, 3, 1300000)
        self.assertIn("busy=1 intsta=0x800a5014 transaction_ms=100.000", replay(light, wait))
        self.assertIn("transaction_ms=unknown", replay(light))
        self.assertIn("transaction_ms=unknown", replay(light, wait, light))
        self.assertIn("transaction_ms=unknown", replay(light, ("DSIWAIT", 1500, 3, 10)))

    def test_light_path(self):
        events = [("DSILIGHT", 512, 3, 0x800a5014), ("DSIPULSE", 512, 5, 650000)]
        for i in range(3):
            events += [("DSIPATH", i, ((i != 1) << 32) | 0x800a5014, 0x01000008),
                       ("DSIGATE", i, 0, 0xe2f12332)]
        text = replay(*events)
        self.assertIn("after start=0 intsta=0x800a5014 cmd=0x8", text)
        self.assertIn("DSIPULSE state=5 submit_ms=50.000", text)
        self.assertIn("DSIPATH incomplete", replay(*events[:-1]))

    def test_launch_constraint(self):
        text = replay(("SSHLOAD", 3, 0, 5), ("SSHLOAD", 4, 1, 5),
                      ("SSHIMAGE", 4, 0, 22), ("SSHPOL", 22, 0, 2),
                      ("SSHSTART", 5, 1, 22), ("SSHEXIT", 22, 9, 0x300000004))
        self.assertIn("mount_steps=[3] starts=1 exits=1", text)
        self.assertIn("SSHPOL mac_error=0 csflags=0x2 samples=1", text)
        self.assertIn("CODESIGNING/LAUNCH_CONSTRAINT_VIOLATION samples=1", text)

    def test_same_process_constraint(self):
        steps = [("SSHIMAGE", 4, 0, 22), ("SSHPOL", 22, 0, 2),
                 ("SSHSTART", 5, 1, 22), ("SSHEXIT", 22, 9, 0x300000004)]
        self.assertIn("same_pid_launch_constraint=1 other_or_incomplete=0", replay(*steps))
        for bad in (steps[::-1], steps*2, steps[:-1], [*steps[:3], ("SSHEXIT", 23, 9, 0x300000004)]):
            self.assertIn("same_pid_launch_constraint=0", replay(*bad))

    def test_other_namespace(self):
        text = replay(("SSHSTART", 3, 1, 12), ("SSHEXIT", 12, 9, 0x100000004))
        self.assertNotIn("LAUNCH_CONSTRAINT", text)

    def test_accepted_key_edges(self):
        text = replay(("KEYSEND", 4, 1, 1), ("KEYSEND", 0, 0, 2),
                      ("KEYSEND", 4, 0, 3), ("KEYSEND", 12, 0, 4),
                      ("KEYSEND", 8, 0, 5), ("KEYSEND", 0, 1, 6))
        self.assertIn("power=0 up=1 down=0 held=0x8 errors=2", text)


if __name__ == "__main__":
    unittest.main()

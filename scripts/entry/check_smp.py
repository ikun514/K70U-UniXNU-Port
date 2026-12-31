"""Verify a timed MT6989 SMP trace using the retained CRC and per-CPU counters."""
import argparse
from pathlib import Path

from boot_trace import START, decode


def require(ok, message):
    if not ok:
        raise ValueError(message)


def timer_state(row, ticks):
    tick = ticks.get((row["call"], row["cpu"]))
    if not tick:
        return "unavailable"
    if int(tick["sgi"]) != (int(row["sgi"]) & 0x1fffffff):
        return "IPI counter changed during sample"
    ctl = int(tick["ctl"])
    if not ctl & 1:
        return "disabled"
    mask = "masked" if ctl & 2 else "unmasked"
    status = "expired" if ctl & 4 else "pending deadline"
    return f"{mask}, {status}, remaining_ticks={tick['remaining_ticks']}"


def check_core_samples(rows, count):
    ordered = sorted(rows, key=lambda r: int(r["cpu"]))
    require([int(r["cpu"]) for r in ordered] == list(range(count)),
            "missing or duplicate per-core check")
    for row in ordered:
        cpu = row["cpu"]
        require(row["signed_changed"] == row["authenticated"] == "1",
                f"CPU{cpu} PAC round trip unconfirmed")
        require(int(row["hz"]) == 13000000, f"CPU{cpu} unexpected counter frequency")
        print(f"CPU{cpu} PACIA/AUTIA passed, PMU enabled={row['enabled']} "
              f"cycle_counter={row['cc_enabled']} sample_mhz={row['sample_mhz']}")


def check_timed_vote(lines, mid_900=False):
    """Require the timed CPU4-6 request and CPU4 restore readback."""
    mid = 35 if mid_900 else 39
    tags = ["CPUVOTE", "VOTELVT", "VOTERAW"]
    records = [line.split() for line in lines if line.partition(" ")[0] in tags]
    require([r[0] for r in records] == tags * 3, "incomplete or reordered vote observations")
    values = [{k: int(v, 0) for k, v in (field.split("=") for field in r[1:])}
              for r in records]
    votes, sensors, ranges = (values[i::3] for i in range(3))
    require([v["phase"] for v in votes] == [0, 1, 9],
            "expected admission and timed exit, check CPUVOTE and VOTELVT for early stop")
    require(all(v["mode"] == 3 for v in votes) and [v["vote4"] for v in votes] == [27, mid, 27],
            "unexpected FDVFS mode, request or restore")
    start, begin, end = [r["worker_ms"] for r in sensors]
    require(3000 <= start < begin < 155000 <= end and
            149000 <= end - begin <= 151000,
            f"vote outside the 150 s trial (begin={begin} ms, end={end} ms, "
            f"duration={end-begin} ms, expected 149000..151000 ms)")
    # CpuStep can report a first conversion before sensor 0 has VALID set.
    # In this case no channel has contributed to the range yet.
    require(all(v["fault"] == 0 for v in sensors[1:]), "unresolved sensor fault")
    first = sensors[0]["fault"]
    if first:
        require(15000 <= first - (1 << 17) <= 18000 and sensors[0]["retries"] == 1
                and ranges[0] == dict(min_count=18000, max_count=15000, grace_samples=0)
                and begin - start >= 2250, "unexpected initial LVTS fault")
    for row in ranges[int(bool(first)):]:
        require(15000 <= row["min_count"] <= row["max_count"] <= 18000,
                "LVTS samples outside the admitted band")
    for rows, key in ((sensors, "retries"), (ranges, "grace_samples"), (ranges, "max_count")):
        require(rows[0][key] <= rows[1][key] <= rows[2][key], f"decreasing {key}")
    require(ranges[0]["min_count"] >= ranges[1]["min_count"] >= ranges[2]["min_count"],
            "increasing LVTS low watermark")
    return (f"CPU4 vote 27 -> {mid} -> 27, worker interval {(end-begin)/1000:.3f} s, "
            f"LVTS counts {ranges[-1]['min_count']}..{ranges[-1]['max_count']}")


def check_all_votes(lines, mid_900=False):
    """Require three ordered snapshots with both vote and cluster request."""
    baseline = (39, 39, 39, 39, 27, 27, 27, 49)
    mid = 35 if mid_900 else 39
    raised = (43, 43, 43, 43, mid, mid, mid, 54)
    tags = ("FDVOTE", "FDAPPLY", "FDRESET")
    events = [line.split() for line in lines if line.partition(" ")[0] in (*tags, "CPUVOTE")]
    order = [tags[0]]*8 + ["CPUVOTE"]*2 + [tags[1]]*8 + ["CPUVOTE"] + [tags[2]]*8
    require([row[0] for row in events] == order, "incomplete or reordered all-core trial")
    for tag, expected in zip(tags, (baseline, raised, baseline)):
        for i, row in enumerate(r for r in events if r[0] == tag):
            require(row[1:] == [f"cpu={i}", f"vote={expected[i]}",
                                f"request_khz={expected[i]*26000}"],
                    f"{tag} CPU{i} vote or cluster request mismatch")
    return f"CPU0-3/4-6/7 requests 1014/702/1274 -> 1118/{mid*26}/1404 MHz and restored"


def check_vote_trial(lines, all_votes=False, mid_900=False):
    """Separate time at the requested point from proof of restoration."""
    require(not mid_900 or all_votes, "--mid-900 requires --all-votes")
    checks = [check_timed_vote]
    if all_votes:
        checks.append(check_all_votes)
    results = []
    ok = True
    for check in checks:
        try:
            results.append(check(lines, mid_900))
        except (ValueError, KeyError) as exc:
            results.append(str(exc))
            ok = False
    require(ok, " / ".join(results))
    return results


def verify(data, count, core_sample=False, timed_vote=False, all_votes=False, mid_900=False):
    require(not mid_900 or all_votes, "--mid-900 requires --all-votes")
    require(len(START.findall(data)) == 1, "expected a single boot")
    lines = list(decode(data))
    require(lines[0] == "RESET remaining=5 crc=ok trailing=0", "incomplete first-try evidence")

    def events(tag):
        return [dict(field.split("=", 1) for field in line.split()[1:] if "=" in field)
                for line in lines if line.startswith(tag + " ")]

    if core_sample:
        check_core_samples(events("CORECHECK"), count)
    window = events("WINDOW")
    require([e["state"] for e in window] == ["0", "1"], "missing timed window")
    seconds = int(window[0]["seconds"])
    require(seconds in (80, 120, 240, 300) and int(window[1]["seconds"]) == seconds,
            "expected a matching 80, 120, 240 or 300 s trial")
    span = (int(window[1]["us32"]) - int(window[0]["us32"])) & 0xffffffff
    require(span >= seconds * 1000000, "short window")
    if timed_vote or all_votes:
        require(count == 8 and seconds == 120, "expected the 120 s eight-core trial")
        for result in check_vote_trial(lines, all_votes, mid_900):
            print(result)
    summaries = events("CPUS")
    require(len(summaries) >= 2, "insufficient snapshots")
    full = (1 << count) - 1
    previous = 0
    for s in summaries:
        mask = int(s["timers"])
        require(int(s["requested"]) == int(s["secondaries"]) == count-1, "missing secondary")
        # A timer bit means at least one IRQ observed. Idle CPUs may have none
        # in the first snapshot. Once observed, a bit must stay set.
        require(mask & previous == previous and not mask & ~full, "invalid timer mask")
        previous = mask
    require(all(int(s["timers"]) == full for s in summaries[-2:]), "incomplete final timer mask")
    cores, handoffs = events("SMPCORE"), events("SMPHAND")
    require(len(cores) == count*len(summaries), "incomplete per-CPU series")
    ticks = {(r["call"], r["cpu"]): r for r in events("SMPTICK")}
    stalled = []
    for i in range(count):
        rows = [r for r in cores if int(r["cpu"]) == i]
        require(len(rows) == len(summaries), f"CPU{i} missing samples")
        require(all(not (int(s["timers"]) & (1 << i)) or int(r["timer"]) > 0
                    for s, r in zip(summaries, rows)), f"CPU{i} timer mask contradicts counter")
        require(all(int(r["cpus"]) == count and r["step"] == "7" and r["failure"] == "0"
                    for r in rows), f"CPU{i} did not reach step 7")
        if i:
            h = [r for r in handoffs if int(r["cpu"]) == i]
            require(h and h[-1]["phase"] == "25" and h[-1]["call"] == "2" and
                    h[-1]["psci_u32"] == "0" and
                    (int(h[-1]["affinity"], 0) & 0xffffff) == (int(h[-1]["mpidr"], 0) & 0xffffff) == i << 8,
                    f"CPU{i} affinity or handoff mismatch")
        for key in ("timer", "sgi"):
            series = [int(r[key]) for r in rows]
            for index, (x, y) in enumerate(zip(series, series[1:]), 1):
                require(y >= x, f"CPU{i} {key} decreased at snapshot {index + 1} ({x} to {y})")
            if series[-1] == series[-2]:
                stalled.append(f"CPU{i} {key} unchanged at {series[-1]} across final two snapshots")
        def deltas(field):
            values = [int(row[field]) for row in rows[-3:]]
            return "/".join(str(b-a) for a, b in zip(values, values[1:]))
        print(f"CPU{i} timer {rows[0]['timer']}..{rows[-1]['timer']} SGI {rows[0]['sgi']}..{rows[-1]['sgi']}"
              f" last deltas timer={deltas('timer')} SGI={deltas('sgi')}")
        if ticks:
            last = rows[-1]
            fresh = int(last["sgi"]) > int(rows[-2]["sgi"])
            print(f"CPU{i} timer after IPI {last['sgi']} new_in_interval={fresh}: "
                  f"{timer_state(last, ticks)}")
    require(not stalled, ", ".join(stalled))
    print(f"{count} CPUs, {len(summaries)} snapshots, {span/1e6:.6f} s, CRC OK")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("pmsg", type=Path)
    cli.add_argument("--cpus", required=True, type=int, choices=(2, 4, 8))
    cli.add_argument("--core-sample", action="store_true",
                     help="require one PAC round trip per CPU and report optional rate samples")
    cli.add_argument("--timed-vote", action="store_true",
                     help="require F46bx 39-vote admission, full timed interval and CPU4 restoration")
    cli.add_argument("--all-votes", action="store_true",
                     help="require the timed vote and all eight admission, raised and restored requests")
    cli.add_argument("--mid-900", action="store_true",
                     help="require the guarded 35-vote CPU4-6 trial with --all-votes")
    args = cli.parse_args()
    try:
        verify(args.pmsg.read_bytes(), args.cpus, args.core_sample, args.timed_vote, args.all_votes, args.mid_900)
    except (ValueError, KeyError) as exc:
        cli.error(str(exc))

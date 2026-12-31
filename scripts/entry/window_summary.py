"""Summarize observed graphics, Setup and input milestones in a retained F44 trace."""
import argparse
from collections import Counter, defaultdict
from pathlib import Path
from statistics import median

from boot_trace import START, decode


def damage_summary(rows):
    """Count CPU stores only. GPU overlays and DSI transfers are separate."""
    if not rows["MDIRTY"]:
        return
    size = 1220*2712*4
    copies = rows["MDIRTY"]
    commits = rows["MCOMMIT"][:48]
    expected = list(range(1,49))
    if ([int(r["sequence"]) for r in copies] != expected or
            [int(r["sequence"]) for r in commits] != expected or
            any(int(r["pulse"]) != 3 for r in commits)):
        yield "MDIRTY incomplete sample or missing BUSY cycle"
        return
    written = [int(r["bytes_per_layer"],0) for r in copies]
    times = [int(r["copy_us"]) for r in copies]
    if 0xffffffff in written:
        yield "MDIRTY fallback to full writes, no comparison"
        return
    remembered = set()
    for band in rows["MBAND"]:
        seq = int(band["sequence"])
        tile = [r for r in rows["GTILE"] if int(r["sequence"])==seq]
        scan = [r for r in rows["GSCAN"] if int(r["sequence"])==seq]
        if (seq in remembered or len(remembered)>=24 or seq not in expected or
                len(tile)!=1 or len(scan)!=1 or int(scan[0]["mask"])!=1 or int(scan[0]["complete"])!=1 or
                int(tile[0]["primary"])!=14640 or int(tile[0]["packed"])!=14640 or
                int(band["pixels"])!=14640 or not 0<=int(band["nonblack"])<=size//4 or
                abs(int(commits[seq-1]["nonblack"])-int(band["nonblack"]))>14640):
            yield "MDIRTY invalid band history"
            return
        remembered.add(seq)
    refresh = {0, *(int(r["sequence"]) for r in rows["GTILE"])} - remembered
    if remembered:
        yield f"MBAND verified history updates={len(remembered)}"
    if (any(x<0 or x>size or x%16 for x in written) or min(times)<=0 or
            any(written[i]!=size for i in refresh if 0<=i<len(written))):
        yield "MDIRTY invalid sample or missing full refresh"
        return
    saved = 2*(len(written)*size-sum(written))
    yield (f"MDIRTY samples=48 full={written.count(size)} unchanged={written.count(0)} "
           f"avoided_cpu_store_bytes={saved} median_copy_ms={median(times)/1000:.3f}")


def touch_summary(rows):
    """Post-HID controller observations, independent of boot RGB sampling."""
    windows = defaultdict(list)
    downs = Counter(int(r["us32"]) for r in rows["FTSEND"] if "us32" in r
                    and r["event"] == "0" and r["result"] == "0")
    for r in rows["MTOUCH"]:
        windows[int(r["down_us"])].append({k:int(v) for k,v in r.items()})
    for stamp, frames in windows.items():
        first = frames[0]["sequence"]
        if (not stamp or downs[stamp & 0xffffffff] != 1 or not first or len(frames)>16 or
                any(f["sample"]!=i+1 or f["sequence"]!=first+i or f["pulse"]!=3 or
                    not 0<=f["entry_delta_us"]<2000000 or
                    f["end_delta_us"]<f["entry_delta_us"] or
                    (i and f["entry_delta_us"]<frames[i-1]["end_delta_us"])
                    for i,f in enumerate(frames))):
            yield f"MTOUCH sequence={first} incomplete or unmatched"
            continue
        start = frames[0]
        ends = [f["end_delta_us"] for f in frames]
        gaps = [b-a for a,b in zip(ends,ends[1:])]
        cadence = f"{median(gaps)/1000:.3f}" if gaps else "unknown"
        yield (f"MTOUCH sequence={first} samples={len(frames)} "
               f"down_to_entry_ms={start['entry_delta_us']/1000:.3f} "
               f"down_to_submit_end_ms={ends[0]/1000:.3f} adjacent_median_ms={cadence}")


def present_summary(rows, checked):
    tails = {r["sequence"]: r for r in rows["MTAIL"]}
    for legacy in ("1", "0"):
        both = [dict(r, **tails[r["sequence"]]) for r in rows["MCPY"]
                if r["legacy"] == legacy and r["sequence"] in tails
                and tails[r["sequence"]]["legacy"] == legacy]
        if not both:
            continue
        for r in both:
            r["copy_us"] = sum(int(r[k]) for k in ("primary_us", "second_us", "ink_us"))
        stats = []
        for stage in ("primary", "second", "ink", "copy", "submit", "tail", "gap", "check"):
            times = [int(r[stage+"_us"]) for r in both
                     if (stage != "check" or r["sequence"] in checked)
                     and (stage != "gap" or int(r["sequence"]) > 1)]
            if times:
                stats.append(f"{stage}_ms={median(times)/1000:.3f}")
        yield f"Present legacy={legacy} samples={len(both)} " + " ".join(stats)

def backlight_summary(rows):
    lights, waits = rows["DSILIGHT"], rows["DSIWAIT"]
    def key(row):
        return row["level"], row["result"]
    matched = bool(waits) and list(map(key, lights)) == list(map(key, waits))
    if waits and not matched:
        yield "DSIWAIT incomplete or inconsistent timing records"
    paths, gates, pulses = rows["DSIPATH"], rows["DSIGATE"], rows["DSIPULSE"]
    stages = ["0", "1", "2"] * len(lights)
    complete = (bool(lights) and [r["level"] for r in pulses] == [r["level"] for r in lights]
                and all([r["stage"] for r in group] == stages for group in (paths, gates)))
    if (paths or gates or pulses) and not complete:
        yield "DSIPATH incomplete or inconsistent samples"
    for i, light in enumerate(lights):
        level, rc = key(light)
        status = int(light["intsta"], 0)
        elapsed = f"{int(waits[i]['ticks'])/13000:.3f}" if matched else "unknown"
        yield (f"DSILIGHT level={level} result={rc} busy={status >> 31 & 1} "
               f"intsta={status:#x} transaction_ms={elapsed}")
        if complete:
            for j, phase in enumerate(("before", "after", "resubmit"), 3*i):
                state = int(paths[j]["start_status"])
                gate = int(gates[j]["mutex_cg"])
                yield (f"DSIPATH {phase} start={state>>32} intsta={state&0xffffffff:#x} "
                       f"cmd={int(paths[j]['dbg6'])&0xffff:#x} mutex={gate>>32} "
                       f"cg={gate&0xffffffff:#x} dis1={int(gates[j]['dis1']):#x}")
            yield (f"DSIPULSE state={pulses[i]['state']} "
                   f"submit_ms={int(pulses[i]['ticks'])/13000:.3f}")


def service_summary(rows):
    if rows["SSHLOAD"] or rows["SSHSTART"]:
        mounts = sorted({int(r["step"]) for r in rows["SSHLOAD"]
                         if r["error"] == "0" and r["detail"] == "5"
                         and 3 <= int(r["step"]) <= 6})
        yield f"SSH mount_steps={mounts} starts={len(rows['SSHSTART'])} exits={len(rows['SSHEXIT'])}"
        for tag, fields in (("SSHIMAGE", ("step", "error")), ("SSHPOL", ("mac_error", "csflags")),
                            ("SSHSTART", ("step", "error")), ("SSHEXIT", ("status", "namespace", "reason32"))):
            counts = Counter(tuple(r[k] for k in fields) for r in rows[tag])
            for values, count in sorted(counts.items()):
                detail = " ".join(f"{k}={v}" for k, v in zip(fields, values))
                if tag == "SSHEXIT" and values[1:] == ("3", "4"):
                    detail += " CODESIGNING/LAUNCH_CONSTRAINT_VIOLATION"
                yield f"{tag} {detail} samples={count}"
    if rows["KEYHID"] or rows["KEYSEND"]:
        held = errors = 0
        pairs = dict(power=0, up=0, down=0)
        for r in rows["KEYSEND"]:
            if int(r["error"]):
                errors += 1
                continue
            mask = int(r["mask"])
            for name, bit in (("power", 2), ("up", 4), ("down", 8)):
                if held & bit and not mask & bit:
                    pairs[name] += 1
            held = mask
        yield ("KEYSEND accepted_pairs " + " ".join(f"{k}={v}" for k, v in pairs.items())
               + f" held={held:#x} errors={errors}")


def summary(data):
    if len(START.findall(data)) != 1:
        raise ValueError("expected one boot")
    tags = "K70PAN K70DAT KSTATE APPFAULT APPTRAP VMERR VRERR BIOERR UFSERR UTPEND".split()
    wanted = set(tags + "RESET WINDOW ACTIVE VARPAGES VARSTORE VARMNT RAMVAR MTU3 NOSPACE MCOMMIT GLOSS MDIRTY MBAND MTOUCH GTILE GSCAN MREAD MCPY MTAIL FBATTR APPSTART LIVE CHILD FTHID FTSEND FTSCAN".split())
    wanted.update("CPUVOTE VOTELVT VOTERAW DSIDRAIN".split())
    wanted.update("SSHLOAD SSHSTART SSHIMAGE SSHPOL SSHEXIT KEYHID KEYSEND DSILIGHT DSIWAIT DSIPATH DSIGATE DSIPULSE".split())
    rows = defaultdict(list)
    attempts = defaultdict(list)
    for line in decode(data):
        tag, _, rest = line.partition(" ")
        if tag not in wanted:
            continue
        record = dict(item.split("=", 1) for item in rest.split() if "=" in item)
        rows[tag].append(record)
        if tag in ("SSHIMAGE", "SSHPOL", "SSHSTART", "SSHEXIT"):
            attempts[record["pid"]].append((tag, record))

    reset = rows["RESET"]
    yield "CRC " + ("ok" if reset else "missing")
    for loss in rows["GLOSS"]:
        from check_offscreen import GPU_TAGS
        causes = {1:"sealed", 2:"unavailable", 3:"append-lock", 4:"header",
                  5:"pmsg-capacity", 6:"usb-capacity"}
        code = int(loss["tag"])
        tag = GPU_TAGS[code-1] if 1<=code<=len(GPU_TAGS) else "unknown"
        cause = causes.get(int(loss["reason"]), "unknown")
        yield f"GPU1 incomplete first_drop={tag} reason={cause} observed_us={loss['observed_us']}"
    for i, vote in enumerate(rows["CPUVOTE"]):
        line = "CPUVOTE " + " ".join(f"{k}={v}" for k, v in vote.items())
        if len(rows["VOTELVT"]) == len(rows["CPUVOTE"]):
            sensor = rows["VOTELVT"][i]
            line += f" worker_ms={sensor['worker_ms']} retries={sensor['retries']}"
            fault = int(sensor["fault"])
            if fault:
                line += f" sensor={(fault >> 17)-1} valid={(fault >> 16)&1} raw={fault&65535}"
        if len(rows["VOTERAW"]) == len(rows["CPUVOTE"]):
            line += " " + " ".join(f"{k}={v}" for k, v in rows["VOTERAW"][i].items())
        yield line
    for drain in rows["DSIDRAIN"]:
        yield (f"DSIDRAIN level={drain['level']} armed={drain['armed']} "
               f"dbg6={int(drain['dbg6']):#x}")
    yield from service_summary(rows)
    if attempts:
        # Aggregate counts alone cannot establish that a policy sample and
        # an exit refer to the same process. Require a unique ordered chain.
        expected = [("SSHIMAGE", dict(step="4", error="0")),
                    ("SSHPOL", dict(mac_error="0")),
                    ("SSHSTART", dict(step="5", error="1")),
                    ("SSHEXIT", dict(status="9", namespace="3", reason32="4"))]
        matched = sum(pid != "0" and len(events) == len(expected)
                      and all(tag == name and fields.items() <= record.items()
                              for (tag, record), (name, fields) in zip(events, expected))
                      for pid, events in attempts.items())
        yield f"SSH same_pid_launch_constraint={matched} other_or_incomplete={len(attempts)-matched}"
    yield from backlight_summary(rows)
    store = {k: int(v) for r in rows["VARSTORE"] for k, v in r.items()}
    if store:
        phase = {1: "provision", 2: "reopen"}.get(store.get("VST"), "unknown")
        mounted = any(r.get("error") == "0" for r in rows["VARMNT"])
        ready = any(r.get("error") == "0" and r.get("stage") == "8" for r in rows["RAMVAR"])
        yield (f"VARSTORE phase={phase} mounted={mounted} ready={ready} "
               f"read_blocks={store.get('VRD')} written_blocks={store.get('VWR')} "
               f"open_failure={'VFL' in store}")
    usb = {k: int(v, 16) for r in rows["MTU3"] for k, v in r.items()}
    if "NIP" in usb:
        yield (f"ECM ifnet_status={usb['NIP']} in={usb.get('NIN')} out={usb.get('NOU')} "
               f"drops={usb.get('NDR')} bad={usb.get('EBD')} captures={usb.get('EFB')}")
    windows = rows["WINDOW"]
    if not windows or windows[0]["state"] != "0":
        yield "WINDOW missing start"
        return
    base = windows[0].get("us32")

    def elapsed(row):
        if base is None or "us32" not in row:
            return "unknown"
        seconds = ((int(row["us32"]) - int(base)) & 0xffffffff) / 1e6
        return f"{seconds:.6f}s"

    target = int(windows[0]["seconds"])
    end = windows[-1]
    duration = elapsed(end) if end["state"] == "1" else "missing end"
    yield f"WINDOW target={target}s observed={duration}"
    times = [int(r["us"]) for r in rows["ACTIVE"]]
    if len(times) > 1:
        gap = max(b - a for a, b in zip(times, times[1:]))
        yield f"ACTIVE count={len(times)} max_gap={gap/1e6:.6f}s"

    pages = rows["VARPAGES"]
    if pages:
        peak = max(int(r["resident"]) for r in pages)
        yield f"VARPAGES peak={peak}/{pages[-1]['blocks']} blocks ({peak/256:.2f} MiB)"
    full = rows["NOSPACE"]
    if full:
        first = min(int(r["us"]) for r in full)
        count = max(int(r["count"]) for r in full)
        yield f"NOSPACE at_least={count} first_boot_time={first/1e6:.6f}s"
    elif pages or store.get("VST"):
        yield "NOSPACE not observed"

    commits = rows["MCOMMIT"]
    visible = [r for r in commits if int(r["nonblack"]) and int(r["pulse"])]
    yield f"MCOMMIT samples={len(commits)} nonblack_with_pulse={len(visible)}"
    if visible:
        yield (f"Observed nonblack frames {visible[0]['sequence']}..{visible[-1]['sequence']} "
               f"at {elapsed(visible[0])}..{elapsed(visible[-1])}")
    reads = rows["MREAD"]
    yield f"MREAD samples={len(reads)} mismatched_samples={sum(int(r['different']) != 0 for r in reads)}"

    # A trace may sample only every 128th commit after the first 48.
    # Only compare consecutive successful commits, across a single timer wrap.
    checked = {r["sequence"] for r in reads}
    modes = {r["sequence"]: r["legacy"] for r in rows["MCPY"]}
    by_mode = defaultdict(list)
    gaps = defaultdict(list)
    cycles = []
    for prev, cur in zip(commits, commits[1:]):
        if (int(cur["sequence"]) != int(prev["sequence"]) + 1
                or not int(prev["pulse"]) or not int(cur["pulse"])
                or "us32" not in prev or "us32" not in cur):
            continue
        delta = (int(cur["us32"]) - int(prev["us32"])) & 0xffffffff
        seq = cur["sequence"]
        gaps[seq in checked].append(delta)
        # Require two adjacent nonblack submissions with both BUSY edges.
        # This is a controller observation, not a panel scanout timestamp.
        if (seq not in checked and prev["pulse"] == cur["pulse"] == "3" and
                int(prev["nonblack"]) and int(cur["nonblack"])):
            cycles.append(delta)
        if seq in modes and seq not in checked and int(prev["nonblack"]) and int(cur["nonblack"]):
            mode = "mirror" if modes[seq] == "1" else "direct" if int(seq) <= 24 else "steady"
            by_mode[mode].append(delta)
    for row in rows["FBATTR"]:
        yield "FBATTR " + " ".join(f"{k}={v}" for k, v in row.items())
    for mode, samples in by_mode.items():
        yield (f"Display mode={mode} samples={len(samples)} "
               f"median_ms={int(median(samples) + 0.5)/1000:.3f}")
    for has_read, samples in sorted(gaps.items()):
        yield (f"Commit intervals readback_observed={has_read} samples={len(samples)} "
               f"median_ms={median(samples)/1000:.3f}")

    if cycles:
        yield (f"Nonblack BUSY cycles samples={len(cycles)} "
               f"median_ms={median(cycles)/1000:.3f}")
    yield from damage_summary(rows)
    yield from touch_summary(rows)
    yield from present_summary(rows, checked)

    starts = {r["pid"]: r for r in rows["APPSTART"] if r["role"] == "Setup"}
    live = {r["pid"]: r for r in rows["LIVE"] if r["role"] == "Setup"}
    if not starts and not live:
        yield "Setup not observed"
    for pid in sorted(starts.keys() | live.keys(), key=int):
        start = starts.get(pid, {})
        first = elapsed(start)
        last = live[pid]["seconds"] + "s" if pid in live else "unknown"
        exits = [r for r in rows["CHILD"] if r["pid"] == pid]
        watchdog = sum(r["namespace"] == "10" and int(r["reason32"]) == 0x8badf00d for r in exits)
        yield (f"Setup pid={pid} start={first} last_live={last} "
               f"observed_exits={len(exits)} watchdog={watchdog}")

    client = any(r["step"] == "4" and r["result"] == "15" for r in rows["FTHID"])
    sent = rows["FTSEND"]
    accepted = [r for r in sent if r["result"] == "0"]
    down, up = (sum(r["event"] == e for r in accepted) for e in ("0", "1"))
    reports = max([len(accepted)] + [int(r["reports"]) for r in rows["FTSCAN"]])
    yield (f"HID client_seen={client} reports_at_least={reports} sampled_down={down} "
           f"sampled_up={up} sampled_errors={len(sent) - len(accepted)}")
    yield " ".join(f"{tag}={len(rows[tag])}" for tag in tags)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("pmsg", type=Path)
    args = cli.parse_args()
    try:
        for message in summary(args.pmsg.read_bytes()):
            print(message)
    except (ValueError, KeyError) as exc:
        cli.error(str(exc))

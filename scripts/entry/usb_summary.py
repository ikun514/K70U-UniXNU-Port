# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Summarize a matching ACM and WinUSB watch capture when pmsg is unavailable."""
import argparse
from collections import defaultdict
from itertools import groupby
from pathlib import Path
import re
from statistics import median

EVENT = re.compile(r"(?:[0-9.,]+ )?K70U ([A-Z]+) ([0-9]{10}) ([0-9]{10}) ([0-9]{10})")
VALUE = re.compile(r"([a-z0-9_]+)=(0x[0-9a-f]+|[0-9]+)(?: |$)")


def csf_summary(steps):
    """Treat the job result and power-down as separate observations."""
    if not steps:
        return
    values = {step: value for step, value, _ in steps}
    if len(values) != len(steps) or any(a[2] > b[2] for a, b in zip(steps, steps[1:])):
        raise ValueError("ambiguous MCU trial")
    if 9 in values:
        ok = values.get(14) == 0x7000f and values.get(13) == 0
        yield f"CSF version={values[9]:#x} handshake_confirmed={ok}"
    if 50 in values:
        if all(step in values for step in (55, 57, 58, 59, 60, 61)):
            result = (values[59] << 32) | values[58]
            image = values[55] in (2480, 9392, 224, 480, 992, 6368)
            sync = {992:3, 6368:24}.get(values[55],1)
            passed = ((values[55] == 168 or image) and values[57] == 1 and result == 0x4b37305543534631
                      and values[60] == sync and values[61] == 6)
            yield (f"CSF extract={values[55]} result={result:#018x} sync={values[60]} "
                   f"store_confirmed={passed}")
            if image:
                mask = 0xfff if values[55] == 2480 else 0xffffff
                ok = passed and values.get(62) == values.get(63) == mask
                if values[55] in (480, 992, 6368):
                    # ACM has only the final row and guard masks. It cannot
                    # prove the source, preceding frames or display retirement.
                    yield f"CSF final_tile_confirmed={ok} scanout_requires_gpu1=True"
                else:
                    yield f"CSF gradient_confirmed={ok}"
        else:
            yield "CSF incomplete compute observations"
    if any(i in values for i in range(69, 76)):
        stages = [step for step, _, _ in steps if step in (69, 74, 70, 71, 72, 73, 75, 17)]
        complete = (stages == [69, 74, 70, 71, 72, 73, 75, 17] and
                    values[74] == values[75] == 2 and
                    values[69] & 255 == 0x86 and values[70] == 17 and values[71] == 2 and
                    values[72] & 255 == 0x87 and (values[73] & 0x122) == 0x100)
        yield f"GPUEB pre_sleep_confirmed={complete}"
    if 64 in values:
        yield f"GPU reset interrupt cleared={values[64] == 1}"
    for step, label in ((65, "before"), (66, "after")):
        if step in values:
            yield (f"IDLE {label} SPM_SEMA_M3_bit3={values[step] & 1} "
                   f"MFG0_ack={(values[step] >> 1) & 3}")
    if 67 in values:
        yield f"IDLE tx={int(bool(values[67] & 2))} rx={int(bool(values[67] & 4))}"
    if 68 in values:
        yield f"IDLE GPUEB footprint={values[68]:#x}"
    if 48 in values:
        yield "GPUEB held_until_reset=True"
    if 41 in values:
        # 47 samples the raw reply opcode. 32 is reached only when the
        # worker has accepted that reply and checked the shared counts.
        boundary = [(step, value) for step, value, _ in steps
                    if step in (40, 41, 47, 32, 33, 34, 35, 36, 37, 48)]
        idle = boundary[:4] == [(40, 1), (41, 1), (47, 7), (32, 0)]
        off = idle and boundary[4:] == [(33, 0), (34, 0)]
        yield (f"GPUEB release_confirmed={off} last_step={steps[-1][0]} "
               f"idle_reply={values.get(47, 'missing')} idle_confirmed={idle}")


def off_samples(watch, done_ms):
    """Count consistent shared-page reads after the worker accepted POWER_OFF."""
    expected = {
        "gpupower": dict(state=4, on_result=1, off_result=0, power_count=0),
        "gpuactive": dict(enabled=1, active_result=1, idle_result=0, active_count=0),
        "gpuclock": dict(power_count=0),
    }
    series = [[r for r in watch.get(tag, ()) if r["uptime_ms"] > done_ms] for tag in expected]
    counts = {len(rows) for rows in series}
    if len(counts) != 1:
        return None
    last = done_ms
    for batch in zip(*series):
        times = [r["uptime_ms"] for r in batch]
        if min(times) <= last:
            return None
        for fields, row in zip(expected.values(), batch):
            if any(row.get(k) != v for k, v in fields.items()):
                return None
        if (batch[2].get("dvfs", 0) & 0x122) != 0x122:
            return None
        last = max(times)
    return len(series[0])


def display_intervals(frames):
    """Only for --lab-display-ab. Attribute intervals to the ending frame."""
    gaps = defaultdict(list)
    for (i, ink, start), (j, next_ink, end) in zip(frames, frames[1:]):
        if j != i+1 or not ink or not next_ink or j in (1, 2, 17, 18) or end <= start:
            continue
        mode = "steady" if j > 24 else "mirror" if j & 1 else "direct"
        gaps[mode].append(end-start)
    for mode, times in gaps.items():
        yield f"Display mode={mode} samples={len(times)} median_ms={median(times)}"


def cpu_observations(watch):
    """Show sampled requests only. Actual rates and timed trials need kernel evidence."""
    for tag in ("cpu0", "cpu4", "cpu7"):
        for khz, group in groupby(watch.get(tag, ()), key=lambda r: r.get("request")):
            if khz is None:
                continue
            times = [r["uptime_ms"] for r in group]
            yield (f"{tag} request_khz={khz} samples={len(times)} "
                   f"first_ms={times[0]} last_ms={times[-1]}")
    # Calibration is optional and device specific. Never treat raw MSRs as temperatures.
    banks = [watch.get(f"lvts{i}", ()) for i in range(4)]
    if not any(banks):
        return
    values = [v for bank in banks for r in bank for v in r.get("mC", ())]
    valid = [v for v in values if v is not None]
    missing = sum("mC" not in r for bank in banks for r in bank)
    counts = ",".join(str(len(bank)) for bank in banks)
    bounds = f" min_mC={min(valid)} max_mC={max(valid)}" if valid else ""
    yield (f"LVTS bank_samples={counts} uncalibrated_rows={missing} "
           f"valid={len(valid)} invalid={len(values)-len(valid)}{bounds}")


def summary(acm, ecm, display_ab=False):
    events = defaultdict(list)
    for line in acm:
        match = EVENT.fullmatch(line.strip())
        if match:
            tag, a, b, ms = match.groups()
            events[tag].append((int(a), int(b), int(ms)))
    watch = defaultdict(list)
    timings = defaultdict(list)
    for line in ecm:
        tag, _, fields = line.partition(" ")
        if display_ab and tag in ("MCPY", "MTAIL"):
            timings[tag].append(dict(VALUE.findall(fields)))
        if not fields.startswith("uptime_ms="):
            continue
        row = {k: int(v, 0) for k, v in VALUE.findall(fields)}
        if "uptime_ms" not in row:
            continue
        if watch[tag] and row["uptime_ms"] < watch[tag][-1]["uptime_ms"]:
            raise ValueError(f"{tag} uptime went backwards")
        if tag in ("lvts0", "lvts1", "lvts2", "lvts3") and " mC=" in fields:
            readings = fields.split(" mC=", 1)[1].strip().split(",")
            if len(readings) != 4:
                raise ValueError("expected four LVTS channels per bank")
            row["mC"] = [None if v == "invalid" else int(v) for v in readings]
        watch[tag].append(row)
    if not events or not watch.get("status"):
        raise ValueError("expected one ACM capture and one watch capture")
    yield "USB observations only, no pmsg CRC or per-frame pulse"
    yield from cpu_observations(watch)
    for step, value, ms in events["MCUSTEP"]:
        yield f"MCUSTEP step={step} value={value:#x} ms={ms}"
    yield from csf_summary(events["MCUSTEP"])
    for step, _, ms in events["MCUSTEP"]:
        if step == 34:
            count = off_samples(watch, ms)
            yield f"GPUEB post_off_reads={count if count is not None else 'inconsistent'}"
    for tag, first, second in (("SSHLOAD", "step", "error"), ("SSHSTART", "step", "error"),
                               ("SSHIMAGE", "step", "error"), ("SSHEXIT", "pid", "status"), ("KEYHID", "step", "result"),
                               ("KEYSEND", "mask", "error"), ("DSILIGHT", "level", "result")):
        for a, b, ms in events[tag]:
            yield f"{tag} {first}={a} {second}={b} ms={ms}"
    windows = events["WINDOW"]
    if [a for a, _, _ in windows] == [0, 1] and windows[1][2] > windows[0][2]:
        start, end = windows[0][2], windows[1][2]
        yield f"WINDOW start_ms={start} end_ms={end} elapsed_ms={end-start}"
    elif len(windows) > 1:
        raise ValueError("ambiguous window markers")
    else:
        yield "WINDOW incomplete"
    active = events["ACTIVE"]
    if len(active) >= 2:
        gaps = [y[2]-x[2] for x,y in zip(active, active[1:])]
        yield f"ACTIVE observed={len(active)} max_observed_gap_ms={max(gaps)}"
    frames = events["MCOMMIT"]
    ink = [(i,ms) for i,n,ms in frames if n]
    if ink:
        delta = [t-s for (i,s),(j,t) in zip(ink, ink[1:]) if j == i+1 and t >= s]
        yield (f"MCOMMIT observed={len(frames)} nonblack={len(ink)} first_seq={ink[0][0]} "
               f"first_ms={ink[0][1]} last_seq={ink[-1][0]} last_ms={ink[-1][1]} "
               f"consecutive_median_ms={median(delta) if delta else 'unknown'}")
    if display_ab:
        yield from display_intervals(frames)
        if timings:
            from window_summary import present_summary
            yield from present_summary(timings, {"1", "2", "17", "18"})
    reads = events["MREAD"]
    yield f"MREAD observed={len(reads)} mismatches={sum(b != 0 for _,b,_ in reads)}"
    for tag, keys in (
        ("boot", "tries ring armed wdt_ready"), ("progress", "gear timed mread mismatches"),
        ("data", "vst stage error dirs"), ("faults", "kstate appfault apptrap vmerr"),
        ("ioerrors", "ufserr vrerr bioerr nospace"), ("firstio", "volume block stage error"),
        ("setupwait", "pid sample_s receive error"), ("status", "frame active reports polls"),
        ("gpueb", "gpr13_present tx_bit rx_bit stable"),
        ("csfmcu", "phase flags version status"),
        ("csfpower", "steps gpu_irq mmu_irq final_status"),
        ("as0trial", "phase pinned checks transcfg faults"),
        ("csfstage", "stage allocation shared_offset shared_bytes"),
        ("gpuas0", "sampled table_set as_status transcfg fault"),
        ("gpusmmu", "idr0 cr0 cr0ack gbpa"),
        ("gpupresent", "shaders tilers l2 coherency"),
        ("gpummu", "mmu va_bits pa_bits as_mask csf_id mcu"),
        ("gpuactive", "enabled active_result idle_result active_count"),
        ("gpupeak", "gpu_khz stack_khz dvfs active_count"),
        ("gpupower", "state on_result off_result power_count"),
        ("gpuid", "gpu_id shader_ready tiler_ready l2_ready"),
        ("gpuisolation", "mfg1 sleep_protect emi0 emi1"),
        ("gpustatus", "phase result_zero power_control shaders"),
        ("gpuclock", "power_count gpu_khz stack_khz dvfs"),
    ):
        if watch[tag]:
            row = watch[tag][-1]
            def field(key):
                value = row[key]
                if (key in ("gpu_id", "shaders", "mfg1", "sleep_protect", "dvfs") or
                        tag in ("gpuid", "gpupresent", "gpusmmu") or key in ("checks", "transcfg", "faults", "flags", "version", "gpu_irq", "mmu_irq", "steps") or key in ("mmu", "as_mask", "csf_id", "mcu") or (tag == "firstio" and key in ("block", "error"))):
                    return hex(value)
                return str(value)
            if tag == "gpuid":
                for old, name in zip(("shaders", "tiler", "l2"), ("shader_ready", "tiler_ready", "l2_ready")):
                    if old in row:
                        row[name] = row[old]
            fields = " ".join(f"{key}={field(key)}" for key in keys.split() if key in row)
            yield f"{tag} samples={len(watch[tag])} last_ms={row['uptime_ms']} {fields or 'pending'}"
    for cpu in range(8):
        tag = f"core{cpu}"
        if not watch[tag]:
            continue
        rows = []
        for row in watch[tag]:
            if "sample" not in row:
                continue
            if rows and row["sample"] == rows[-1]["sample"]:
                continue
            rows.append(row)
        if any(b["sample"] < a["sample"] for a,b in zip(rows, rows[1:])):
            raise ValueError(f"{tag} sample number decreased")
        if len(rows) < 2:
            yield f"{tag} insufficient samples"
            continue
        count = rows[-1]["cores"]
        ready = all(r["cores"] == count and cpu < count and r["step"] == 7 and not r["fail"]
                    for r in rows)
        latest = []
        for key in ("timer", "sgi"):
            diffs = [b[key]-a[key] for a,b in zip(rows, rows[1:])]
            if min(diffs) < 0:
                raise ValueError(f"{tag} {key} decreased")
            latest.append(f"{key}_delta={diffs[-1]}")
        yield f"{tag} samples={len(rows)} ready={ready} " + " ".join(latest)


def read(path):
    data = path.read_bytes()
    encoding = "utf-16" if data.startswith((b"\\xff\\xfe", b"\\xfe\\xff")) else "utf-8-sig"
    return data.decode(encoding, errors="replace").splitlines()


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("acm", type=Path)
    cli.add_argument("watch", type=Path)
    cli.add_argument("--display-ab", action="store_true", help="compare only captures built with --lab-display-ab")
    args = cli.parse_args()
    try:
        for message in summary(read(args.acm), read(args.watch), args.display_ab):
            print(message)
    except (ValueError, KeyError, OSError) as exc:
        cli.error(str(exc))

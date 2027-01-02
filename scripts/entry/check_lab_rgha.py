# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check one synchronous RGhA pilot against its own timed boot."""
from collections import Counter
import re

RG = re.compile(r"(?:\d+(?:[.,]\d+)? )?K70U RGFRAME (\d{10}) (\d{10}) (\d{10})")
PULSE = re.compile(r"MCOMMIT sequence=(\d+) nonblack=(\d+) pulse=(\d+) us32=(\d+)")


def audit(lines, commits=None):
    """Require the single-producer trace order. Missing events are inconclusive."""
    pending = None
    stamp = last = 0
    accepted = {}
    replaced_ms, discarded_ms = [], []
    steps = Counter()
    for line in lines:
        if "K70U RGFRAME" not in line:
            continue
        match = RG.fullmatch(line.strip())
        if not match:
            raise ValueError("malformed RGFRAME")
        step, value, ms = map(int, match.groups())
        if not stamp <= ms < 2**32 or not ms:
            raise ValueError("non-monotone or invalid event time")
        stamp = ms
        steps[step] += 1
        if step in (1, 12, 13, 14):
            if not 9760 <= value <= 16384 or value % 8:
                raise ValueError("invalid source pitch")
            if step in (1, 14):
                if bool(pending) != (step == 14):
                    raise ValueError("snapshot offer or replacement out of order")
                if pending:
                    replaced_ms.append(ms - pending[0])
                pending = ms, value
        elif 2 <= step <= 11:
            if value:
                raise ValueError("nonzero error payload")
        elif step in (20, 21, 22):
            if not pending or not last < value < 2**32:
                raise ValueError("unpaired result or repeated frame")
            if step == 20:
                accepted[value] = (*pending, ms)
            elif step == 22:
                discarded_ms.append(ms - pending[0])
            last, pending = value, None
        else:
            raise ValueError("unexpected RGFRAME step")
    attempts = sum(steps[i] for i in range(1, 15))
    if not 1 <= attempts <= 8 or pending:
        raise ValueError("missing, incomplete or mixed pilot")
    full = []
    if commits is not None:
        seen = set()
        for line in commits:
            if not line.startswith("MCOMMIT "):
                continue
            match = PULSE.fullmatch(line)
            if not match:
                raise ValueError("malformed pulse")
            seq, ink, pulse, us = map(int, match.groups())
            if seq in seen:
                raise ValueError("duplicate commit")
            seen.add(seq)
            if seq in accepted:
                start, _, finish = accepted[seq]
                if not start <= us // 1000 <= finish or us >= 2**32:
                    raise ValueError("commit outside matching offer and result")
                if ink and pulse == 3:
                    full.append(seq)
    return dict(attempts=attempts, steps=dict(sorted(steps.items())),
                matched=list(accepted), pitch=[item[1] for item in accepted.values()],
                elapsed_ms=[end-start for start, _, end in accepted.values()],
                replaced_ms=replaced_ms, discarded_ms=discarded_ms,
                full_pulse=full if commits is not None else None)


if __name__ == "__main__":
    import argparse
    from pathlib import Path
    import boot_trace

    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("acm", type=Path)
    cli.add_argument("--pmsg", type=Path, help="same boot only, require nonblack dual pulses for every match")
    args = cli.parse_args()
    try:
        data = args.acm.read_bytes()
        encoding = "utf-16" if data.startswith(b"\xff\xfe") else "utf-8-sig"
        commits = None
        if args.pmsg:
            raw = args.pmsg.read_bytes()
            if len(boot_trace.START.findall(raw)) != 1:
                raise ValueError("expected exactly one pmsg boot")
            commits = boot_trace.decode(raw)
        report = audit(data.decode(encoding).splitlines(), commits)
        print(report)
        if not report["matched"] or (args.pmsg and report["matched"] != report["full_pulse"]):
            raise ValueError("no match or missing full pulse confirmation")
    except (ValueError, OSError) as exc:
        cli.error(str(exc))

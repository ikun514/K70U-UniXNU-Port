#!/usr/bin/env python3
"""Decode F35 pmsg records without printing unrelated console or userspace data."""
import argparse
from pathlib import Path
import re

FIELDS = {
    "ROOT": "rootdev", "AUTH": "apfs_errno owner_authorized rootdev", "ACCEPT": "rootdev",
    "ENTRY": "entry stack", "SWITCH": "new_pid old_shadow new_shadow",
    "INIT": "index errno", "REASON": "status namespace reason",
    "CLEAN": "status shadow current_init", "CALL": "syscall", "RETURN": "call syscall error",
    "RESUME": "syscall error", "FAULT": "pc esr far", "RESULT": "fault result",
    "FAIL": "pc result far", "BREAK": "pc esr",
}
MARK = b"K70U-F35:UFSIN!\n"
EVENT = re.compile(rb"\[S\]([A-Z]+): ((?:0x[0-9a-f]{1,16} ){3}0x[0-9a-f]{1,16})\r?\n")


def decode(log):
    if MARK not in log:
        raise ValueError("no F35 UFS start marker")
    # A retry can leave earlier attempts in the persistent RAM region.
    log = MARK + log.rsplit(MARK, 1)[1]
    if re.search(rb"K70U-F(?!35:)\d\d:", log):
        raise ValueError("mixed image markers after last F35 start")
    yield "media " + " ".join(m.decode() for m in re.findall(rb"K70U-F35:([A-Z0-9!]{6})\n", log))
    pending = {"CALL": {}, "FAULT": {}}
    responses = {"RETURN": "CALL", "RESULT": "FAULT"}
    for record in EVENT.finditer(log):
        kind = record[1].decode()
        if kind not in FIELDS:
            continue
        ticket, *words = [int(x, 16) for x in record[2].split()]
        label = kind
        if kind in pending:
            if not ticket or ticket in pending[kind]:
                raise ValueError("invalid request ticket")
            pending[kind][ticket] = words[0]
            label += f" #{ticket}"
        elif kind in responses:
            first = pending[responses[kind]].pop(words[0], None)
            if first is None or (kind == "RETURN" and first != words[1]):
                label += " [unmatched]"
        fields = []
        for name, value in zip(FIELDS[kind].split(), words):
            radix = "#x" if name in ("rootdev", "entry", "stack", "esr", "far", "pc") else "d"
            fields.append(f"{name}={value:{radix}}")
        yield label + " " + " ".join(fields)
    for name, tickets in pending.items():
        if tickets:
            yield f"{name} without logged reply: " + ", ".join(map(str, tickets))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pmsg", type=Path)
    args = parser.parse_args()
    try:
        for line in decode(args.pmsg.read_bytes()):
            print(line)
    except ValueError as exc:
        parser.error(str(exc))

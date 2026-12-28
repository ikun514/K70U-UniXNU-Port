#!/usr/bin/env python3
"""Decode F35 through F42 pmsg records without printing unrelated console or userspace data."""
import argparse
from pathlib import Path
import re

FIELDS = {
    "BIND": "owner readonly mount_device", "POLICY": "selected_device trust apple_autherr",
    "ROOT": "rootdev", "AUTH": "apfs_errno owner_authorized rootdev", "ACCEPT": "rootdev",
    "ENTRY": "entry stack", "SWITCH": "new_pid old_shadow new_shadow",
    "INIT": "index errno", "REASON": "status namespace reason",
    "CLEAN": "status shadow current_init", "CALL": "syscall", "RETURN": "call syscall error",
    "RESUME": "syscall error", "FAULT": "pc esr far", "RESULT": "fault result",
    "FAIL": "pc result far", "BREAK": "pc esr",
}
START = re.compile(rb"K70U-(F35|F36|F37|F38|F39|F40|F41|F42|F43):UFSIN!\n")
EVENT = re.compile(rb"\[S\]([A-Z]+): ((?:0x[0-9a-f]{1,16} ){3}0x[0-9a-f]{1,16})\r?\n")


def decode(log):
    starts = list(START.finditer(log))
    if not starts:
        raise ValueError("no F35 through F42 UFS start marker")
    latest = starts[-1]
    tag = latest[1]
    log = log[latest.start():]
    if any(t != tag for t in re.findall(rb"K70U-(F\d\d):", log)):
        raise ValueError("mixed image markers after last start")
    pattern = rb"K70U-" + tag + rb":([A-Z0-9!]{6})\n"
    yield tag.decode() + " media " + " ".join(m.decode() for m in re.findall(pattern, log))
    if tag in (b"F37", b"F38", b"F39", b"F40", b"F41", b"F42", b"F43"):
        for key, raw in re.findall(tag + rb":(PRE|REJ|BAD|GOT|PMC|ERR|TMO)([0-9a-f]{8})\n", log):
            yield f"link {key.decode()}={int(raw, 16):#x}"
        timings = tag + rb":BLK([0-9a-f]{8})\n" + tag + rb":USE([0-9a-f]{8})\n"
        end = None
        for blocks, usecs in re.findall(timings, log):
            count, us = int(blocks, 16), int(usecs, 16)
            if count == 32241:
                if end is not None:
                    if tag in (b"F38", b"F39", b"F40", b"F41", b"F42", b"F43") and us >= end:
                        yield f"policy authentication us={us-end}"
                    continue
                end = us
            if 0 < count <= 32241 and us:
                yield f"policy blocks={count} us={us} cumulative={count * 1e6 / 256 / us:.2f} MiB/s"
    if tag in (b"F39", b"F40", b"F41"):
        for key, raw in re.findall(tag + rb":(STA|BSY|TUS|CST|CBS)([0-9a-f]{8})\n", log):
            value = int(raw, 16)
            who = "client" if key in (b"CST", b"CBS") else "OS"
            if key == b"TUS":
                yield f"sample us={value}"
            elif key in (b"BSY", b"CBS"):
                yield f"{who} busy={value}"
            else:
                flags = ("inactive", "registered", "matched", "first-publish", "first-match")
                names = [f for i, f in enumerate(flags) if value & (1 << i)]
                yield f"{who} state={value:#x} " + " ".join(names)
    if tag == b"F41":
        for source, fmt in re.findall(rb"\[S\](K70PAN|K70DAT): ([ -~]{1,176})", log):
            # Only the format string is recorded. Never expand panic arguments.
            yield f"{source.decode()} format={fmt.decode()!r}"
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
            radix = "#x" if name in ("mount_device", "selected_device", "rootdev", "entry", "stack", "esr", "far", "pc") else "d"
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

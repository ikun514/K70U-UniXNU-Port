"""Compare the opt-in physical entry probe with the mapped display snapshot."""
from pathlib import Path
import re
import runpy

ROOT = Path(__file__).resolve().parents[3]
asm = (ROOT / "patches/xnu/ios27/0013-display-handoff.patch").read_text()
frame = (ROOT / "drivers/RothkoRamMedia/BootFrame.cpp").read_text()
trace = runpy.run_path(str(ROOT / "scripts/entry/boot_trace.py"))
assert "#if defined(ROTHKO_DSI_HANDOFF)" in asm
assert "tbnz\tx9, #0, Lrothko_handoff_done" in asm
assert "ldr\tx9, [x20, #40]" in asm
assert "EXT(rothkoDisplayHandoff)@pageoff" in asm
assert "movk\tx10, #0xfd91, lsl #16" in asm

# Neither phase should acknowledge display interrupts or change a clock.
bases = {"control": 0x1420a000, "units[0]": 0x14402000, "mm": 0x14000000,
         "disp": 0x14200000, "ovlsys": 0x14400000, "spm": 0x1c001000,
         "banks[1]": 0x14201000}
values = frame.split("uint32_t values[] = {")[1].split("};")[0]
mapped = [(bases[key], int(off, 16)) for key, off in
          re.findall(r"(\w+(?:\[\d\])?)\[(0x[\da-f]+) / 4\]", values)]
physical = []
for line in asm.splitlines():
    if m := re.search(r"movz\s+x10, #(0x[\da-f]+)", line):
        base = int(m[1], 16)
    if m := re.search(r"movk\s+x10, #(0x[\da-f]+), lsl #16", line):
        base |= int(m[1], 16) << 16
    if m := re.search(r"ldr\s+w11, \[x10, #(0x[\da-f]+)\]", line):
        physical.append((base, int(m[1], 16)))
    if re.search(r"^\+\s*st", line):
        assert re.fullmatch(r"\+\s*str\s+w11, \[x9(?:, #\d+)?\]", line)
stores = [int(x) for x in re.findall(r"str\s+w11, \[x9, #(\d+)\]", asm)]
assert physical == mapped and len(mapped) == 28
assert stores == list(range(4, 116, 4))
assert set(bases.values()) == {a for a, _ in physical}
assert re.search(r"rothkoDisplayHandoff\[29\] = \{0x524b4453\}", frame)

events = re.findall(r'rothkoTrace35\("(\w+)", (v\[[^;]+)\);', frame)
slots = []
raw = b"K70U-F44:UFSIN!\n"
for tag, args in events:
    indices = list(map(int, re.findall(r"v\[(\d+)\]", args)))
    slots.extend(indices)
    assert len(trace["FIELDS"][tag].split()) == len(indices)
    raw += f"[S]{tag}: 0x0 0x1 0x2 0x80000004\n".encode()
assert slots == list(range(1, 29))
decoded = list(trace["decode"](raw))
assert "DSISTART start=0x00000001 inten=0x00000002 intsta=0x80000004" in decoded
print("28 handoff reads match the mapped snapshot and decoder")

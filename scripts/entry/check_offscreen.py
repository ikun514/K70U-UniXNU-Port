# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Validate a single G720 gradient capture and export only its observed pixels."""
import argparse
from pathlib import Path
from statistics import median
import struct
import zlib

from boot_trace import START, FIELDS, decode as decode_pmsg

GPU_TAGS = "GREF GQUEUE GRESULT GPIXEL GPRE GRESET GASEND GQUIET MSWAP MQUEUE GTILE MCOMMIT GSCAN GFIRST GFENCE GAPPEND GSOURCE GBLEND GWAIT GSTEP GSTREAM GOVER GWORK GCORES".split()


def decode(raw):
    if not raw.startswith(b"GPU1"):
        yield from decode_pmsg(raw)
        return
    if len(raw) < 12:
        raise ValueError("short USB GPU capture")
    count, = struct.unpack_from("<I", raw, 4)
    if not 1 <= count <= 384 or len(raw) != 12 + count*32:
        raise ValueError("invalid USB GPU record count")
    if zlib.crc32(raw[:-4]) != struct.unpack_from("<I", raw, len(raw)-4)[0]:
        raise ValueError("USB GPU CRC mismatch")
    yield "GPU1 crc=ok trailing=0"
    for tag, ticket, a, b, c in struct.iter_unpack("<IIQQQ", raw[8:-4]):
        if not 1 <= tag <= len(GPU_TAGS):
            raise ValueError("unknown USB GPU event")
        name = GPU_TAGS[tag-1]
        values = dict(zip(FIELDS[name].split(), (a, b, c), strict=True))
        if name == "MCOMMIT":
            values["us32"] = ticket
        yield name + " " + " ".join(f"{k}={v}" for k, v in values.items())


def geometry(rgb):
    if len(rgb) == 16*12*3:
        return 16, 12
    if len(rgb) == 32*24*3:
        return 32, 24
    raise ValueError("unknown gradient size")


def queue_bytes(width, height, air, pair=False):
    if pair:
        return 256 + 224
    return 224 if air else 176 + width*height*12


def check_fence(raw, append=False):
    """Verify the live sync observation independently of the post-clean result."""
    tags = ["GFENCE", "GFIRST", "GQUEUE"]
    rows = [r for r in decode(raw) if r.partition(" ")[0] in (*tags, "GAPPEND")]
    if append or any(r.startswith("GAPPEND ") for r in rows):
        tags.insert(1, "GAPPEND")
        if len(rows) < 2 or rows[1] != "GAPPEND offset=256 written=224 target=480":
            raise ValueError("missing or incomplete live queue append")
    if [r.split()[0] for r in rows] != tags:
        raise ValueError("missing, duplicate or late CS0 fence")
    row = dict(s.split("=") for s in rows[0].split()[1:])
    if row["extract"] != "168" or row["sync"] != "1" or not 1 <= int(row["polls"]) <= 5000:
        raise ValueError("first CS0 fence failed")
    return int(row["polls"])


def readback(raw, tile=False, air=False, pair=False, blend=False):
    if blend and not (air and pair):
        raise ValueError("blend requires paired AIR")
    if pair and not air:
        raise ValueError("paired submission requires AIR")
    if air and not tile:
        raise ValueError("AIR requires the wide tile")
    factor = 2 if tile else 1
    width, height = 16*factor, 12*factor
    usb = raw.startswith(b"GPU1")
    if not usb and len(START.findall(raw)) != 1:
        raise ValueError("expected one boot")
    image = bytearray()
    order = ["GPU1" if usb else "RESET", "GQUEUE", "GRESULT"] + ["GPIXEL"] * (width*height//4)
    if pair:
        order.insert(1, "GFIRST")
    for line in decode(raw):
        tag, _, rest = line.partition(" ")
        if tag not in ("GPU1", "RESET", "GFIRST", "GQUEUE", "GRESULT", "GPIXEL"):
            continue
        if not order or order.pop(0) != tag:
            raise ValueError("duplicate or out-of-order GPU records")
        row = dict(s.split("=") for s in rest.split())
        if tag in ("GPU1", "RESET"):
            if row["crc"] != "ok" or row["trailing"] != "0":
                raise ValueError("incomplete boot trace")
            continue
        if tag == "GFIRST":
            if row != dict(extract="168", marker=str(0x4b37305543534630), sync="1"):
                raise ValueError("first extract, marker or sync failed")
        elif tag == "GQUEUE":
            if row != dict(extract=str(queue_bytes(width, height, air, pair)), terminated="1", phase="6"):
                raise ValueError("queue or termination failed")
        elif tag == "GRESULT":
            if row != dict(marker=str(0x4b37305543534631), sync="1", guards=str((1 << height)-1)):
                raise ValueError("store, sync or row guards failed")
        else:
            if int(row["pair"]) != len(image)//6:
                raise ValueError("wrong pair index")
            for name in ("first", "second"):
                for b, g, r, a in struct.iter_unpack("4B", int(row[name]).to_bytes(8, "little")):
                    y, x = divmod(len(image)//3, width)
                    wanted = (16*x//factor, 20*y//factor, 240-16*y//factor, 255)
                    if blend:
                        base = (217, 65, 31, 255) if (x//4 ^ y//4) & 1 else (24, 154, 206, 255)
                        wanted = tuple((src+dst)//2 for src, dst in zip(wanted, base))
                    if (r, g, b, a) != wanted:
                        raise ValueError(f"mismatch at ({x},{y})")
                    image.extend((r, g, b))
    if order:
        raise ValueError("incomplete GPU capture")
    return bytes(image)


def compare_buffer(rgb, data):
    """Compare the completed padded Metal buffer with observed CSF pixels."""
    width, height = geometry(rgb)
    stride = width*4 + 16
    if len(data) != height*stride:
        raise ValueError("unexpected gradient buffer extent")
    guard = struct.pack("<Q", 0x5a96c33c6996a55a)
    for y in range(height):
        row = data[y*stride:(y+1)*stride]
        if row[:8] != guard or row[-8:] != guard:
            raise ValueError(f"damaged guard on row {y}")
        for x, (b, g, r, a) in enumerate(struct.iter_unpack("4B", row[8:-8])):
            i = (y*width+x)*3
            if a != 255 or rgb[i:i+3] != bytes((r, g, b)):
                raise ValueError(f"candidate mismatch at ({x},{y})")


def check_power(raw, expected, *, stream=False, client=False, swaps=3):
    """Check a sealed F46bw or later capture after readback(raw)."""
    events = []
    retired = []
    for line in decode(raw):
        name, _, rest = line.partition(" ")
        if client and name == "GCLIENT" and rest.startswith("step=4 "):
            if stream or not rest.startswith("step=4 value=1 detail=0 "):
                raise ValueError("invalid owner delivery")
            retired.append(events[-1] if events else None)
        if client and name == "GSCAN":
            raise ValueError("private result reached display")
        if name == "GSCAN":
            seq, mask, complete = (int(item.split("=")[1], 0) for item in rest.split())
            if not seq or (mask, complete) != (1, 1):
                raise ValueError("incomplete GPU tile retirement")
            # Stream results are immutable CPU copies. The final display
            # acknowledgement may overlap CSG termination and MCU reset.
            prior = next((event for event in reversed(events) if event[0] == "GREF"), None)
            retired.append(prior if stream else (events[-1] if events else None))
        if name not in ("GREF", "GPRE", "GRESET", "GASEND", "GQUIET", "GQUEUE"):
            continue
        row = tuple(int(item.split("=")[1], 0) for item in rest.split())
        events.append((name, row))

    # The first three samples include two asynchronous requests. Only
    # require the count for a given transition after its acknowledgement.
    def take(name):
        if not events or events[0][0] != name:
            raise ValueError(f"missing or out-of-order {name}")
        return events.pop(0)[1]

    def refs(step, power, active):
        observed, p, a = take("GREF")
        if (observed != step or p not in (0, 1) or a not in (0, 1) or a > p or
                (power is not None and p != power) or (active is not None and a != active)):
            raise ValueError(f"unexpected references at step {step}")

    refs(31, None, 0)
    refs(38, 1, None)
    refs(39, 1, 1)
    take("GQUEUE")
    if expected == "released":
        prior, after, dvfs = take("GPRE")
        if prior & 255 != 0x86 or after & 255 != 0x87 or (dvfs & 0x122) != 0x100:
            raise ValueError("missing MFG2 transition or premature sleep")
    if (take("GRESET") != (0x100, 0, 0) or take("GASEND") != (1, 0, 0) or
            take("GQUIET") != (63, 7, 0)):
        raise ValueError("incomplete reset, AS0 restoration or MCU shutdown")
    if expected == "held":
        refs(48, 1, 1)
    elif expected == "released":
        refs(40, 1, 1)
        running = ("GREF", (39, 1, 1))
        reset = ("GREF", (40, 1, 1))
        if swaps not in (3,24):
            raise ValueError("unsupported stream length")
        allowed = [[running]*(swaps-1)+[final] for final in (running, reset)] if stream else [[reset]]
        if retired not in allowed:
            raise ValueError("release did not follow retirement")
        refs(41, 1, None)
        refs(32, 1, 0)
        refs(33, None, 0)
        refs(34, 0, 0)
    else:
        raise ValueError("unknown power expectation")
    if events:
        raise ValueError("extra GPU transitions")


def check_scanout(raw, air=False, pair=False, blend=False):
    """Require a verified tile, both destination reads and a completed IOSurface swap."""
    readback(raw, tile=True, air=air, pair=pair, blend=blend)
    events = []
    for line in decode(raw):
        name, _, fields = line.partition(" ")
        if name not in ("GPIXEL", "GQUIET", "MSWAP", "MQUEUE", "GTILE", "MCOMMIT", "GSCAN"):
            continue
        events.append((name, {k: int(v, 0) for k, v in
                              (field.split("=") for field in fields.split())}))
    names = [e[0] for e in events]
    if any(names.count(tag) != 1 for tag in ("GTILE", "GSCAN", "GQUIET")):
        raise ValueError("expected one GPU shutdown, layer and completed swap")
    pos = names.index("GTILE")
    if (pos < 2 or names[pos-2:pos+3] != ["MSWAP", "MQUEUE", "GTILE", "MCOMMIT", "GSCAN"] or
            names.index("GQUIET") >= pos or "GPIXEL" in names[names.index("GQUIET"):]):
        raise ValueError("incomplete or reordered tile path")
    if events[names.index("GQUIET")][1] != dict(steps=63, as_phase=7, pinned=0):
        raise ValueError("incomplete MCU or AS0 restoration")
    swap, queue, tile, frame, retired = [e[1] for e in events[pos-2:pos+3]]
    if (swap["check"] or swap["format"] != 0x42475241 or
            queue["layers"] != 1 or queue["validated"] != 1):
        raise ValueError("expected one validated BGRA IOSurface")
    seq = tile["sequence"]
    if (not seq or tile["primary"] != 12288 or tile["packed"] != 12288 or
            frame["sequence"] != seq or not frame["nonblack"] or frame["pulse"] != 3 or
            not frame.get("us32") or retired != dict(sequence=seq, mask=1, complete=1)):
        raise ValueError("tile readback, BUSY cycle or retirement did not match")
    if any(k == "MCOMMIT" and (r["nonblack"] or r["sequence"] >= seq)
           for k, r in events[:pos]):
        raise ValueError("expected first nonblack frame")
    return f"IOSurface swap {seq}, both scanout copies 12288/12288, DSI pulse=3, retired"


def timing(raw):
    """Use the dense prefix only. Exclude sampled tail commits and gaps."""
    commits = []
    for line in decode(raw):
        if not line.startswith("MCOMMIT "):
            continue
        row = {k: int(v, 0) for k, v in (item.split("=") for item in line.split()[1:])}
        if len(commits) < 48 or row["sequence"] <= 48:
            commits.append(row)
    if ([r["sequence"] for r in commits] != list(range(1, 49)) or
            any(not r.get("us32") or r["pulse"] != 3 for r in commits)):
        raise ValueError("expected 48 consecutive timed submissions with complete BUSY cycles")
    # The timed 120-second AIR trial finishes well before the first u32 wrap.
    gaps = [b["us32"] - a["us32"] for a, b in zip(commits, commits[1:])]
    visible = [r for r in commits if r["nonblack"]]
    if not visible or min(gaps) <= 0:
        raise ValueError("no visible frame or non-increasing commit times")
    return (f"First submission {commits[0]['us32']/1e6:.6f} s, "
            f"first nonblack {visible[0]['us32']/1e6:.6f} s, "
            f"47 adjacent intervals median {median(gaps)/1000:.3f} ms")


def check_pair(pmsg, usb, pair=False, blend=False):
    """Match the complete GPU1 stream to the same boot up to POWER_OFF."""
    if not usb.startswith(b"GPU1") or pmsg.startswith(b"GPU1"):
        raise ValueError("expected a pmsg and its WinUSB GPU1 capture")
    for raw in (pmsg, usb):
        check_scanout(raw, air=True, pair=pair, blend=blend)
        check_power(raw, "released")
    def records(raw):
        return [row for row in decode(raw) if row.partition(" ")[0] in GPU_TAGS]
    events = records(usb)
    if not events or events[-1] != "GREF step=34 power=0 active=0":
        raise ValueError("USB capture did not end on POWER_OFF")
    if events != records(pmsg)[:len(events)]:
        raise ValueError("GPU events disagree between pmsg and USB")
    return len(events)


def check_repeat(first, second, pair=False, blend=False):
    """Require two distinct sealed AIR captures with the same verified output."""
    if first.startswith(b"GPU1") != second.startswith(b"GPU1"):
        raise ValueError("repeat requires the same capture format")
    if first == second:
        raise ValueError("repeat is a duplicate capture")
    swaps = []
    for raw in (first, second):
        swaps.append(check_scanout(raw, air=True, pair=pair, blend=blend))
        check_power(raw, "released")
    # readback() checks each pixel against the same fixed gradient on both runs.
    return swaps


def png(rgb, scale):
    width, height = geometry(rgb)
    pitch = width * 3
    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data
                + struct.pack(">I", zlib.crc32(kind+data)))
    header = struct.pack(">2I5B", width*scale, height*scale, 8, 2, 0, 0, 0)
    rows = bytearray()
    for i in range(0, len(rgb), pitch):
        row = b"".join(rgb[p:p+3]*scale for p in range(i, i+pitch, 3))
        rows.extend((b"\0"+row)*scale)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pmsg", type=Path, help="sealed pmsg or GPU1 WinUSB capture")
    parser.add_argument("--power", choices=("held", "released"), help="also check F46bw reset and GPUEB counts")
    parser.add_argument("--blend", action="store_true", help="require channel averages from the in-place AIR blend")
    parser.add_argument("--pair", action="store_true", help="require both same-CS0 submissions (168 then 480)")
    parser.add_argument("--fence", action="store_true", help="require a live CS0 sync before the second INSERT")
    parser.add_argument("--append", action="store_true", help="require publication of the second stream after sync")
    parser.add_argument("--air", action="store_true", help="require the 224-byte NativeMetal tile queue")
    parser.add_argument("--tile", action="store_true", help="require the 32x24 F46bz target")
    parser.add_argument("--scanout", action="store_true", help="also require the one-shot tile on a completed swap")
    parser.add_argument("--compare-bgra", type=Path, help="completed padded buffer with both guards")
    parser.add_argument("--repeat", type=Path, help="second independent released AIR scanout trace")
    parser.add_argument("--timing", action="store_true", help="require and summarize the first 48 commits")
    parser.add_argument("--match-usb", type=Path, help="match a GPU1 file to this boot's sealed pmsg")
    parser.add_argument("--png", type=Path)
    parser.add_argument("--scale", type=int, choices=(1, 8, 16, 32), default=1)
    args = parser.parse_args()
    try:
        raw = args.pmsg.read_bytes()
        if raw.startswith(b"GPU1"):
            print("WinUSB GPU-only capture, no system reset or pmsg evidence")
            if not (args.scanout and args.air and args.power == "released"):
                raise ValueError("GPU1 requires --air --scanout --power released")
        rgb = readback(raw, args.tile or args.scanout or args.air, args.air, args.pair, args.blend)
        width, height = geometry(rgb)
        if args.fence or args.append:
            if not args.pair:
                raise ValueError("--fence requires --pair")
            print(f"First live CS0 sync verified, polls={check_fence(raw, args.append)}")
        if args.pair:
            print("First CS0 marker verified, extract=168, sync=1")
        if args.repeat:
            if not args.scanout or not args.air or args.power != "released":
                raise ValueError("--repeat requires --air --scanout --power released")
            second = args.repeat.read_bytes()
            if args.fence or args.append:
                check_fence(second, args.append)
            for i, report in enumerate(check_repeat(raw, second, args.pair, args.blend), 1):
                print(f"Run {i}: {report}, GPUEB references released")
                if args.timing:
                    print(timing(raw if i == 1 else second))
        elif args.scanout:
            print(check_scanout(raw, args.air, args.pair, args.blend))
        if args.power and not args.repeat:
            check_power(raw, args.power)
            print("GPU reset, AS0 and MCU verified, GPUEB references", args.power)
        if args.timing and not args.repeat:
            if not args.scanout:
                raise ValueError("--timing requires --scanout")
            print(timing(raw))
        if args.match_usb:
            if not (args.air and args.scanout and args.power == "released"):
                raise ValueError("--match-usb requires --air --scanout --power released")
            count = check_pair(raw, args.match_usb.read_bytes(), args.pair, args.blend)
            print(f"All {count} GPU and display events through POWER_OFF match WinUSB")
        if args.compare_bgra:
            if args.compare_bgra.stat().st_size != (width*4+16)*height:
                raise ValueError("incorrect padded gradient size")
            compare_buffer(rgb, args.compare_bgra.read_bytes())
            print("Candidate matches all observed pixels and guards")
        if args.png:
            with args.png.open("xb") as out:
                out.write(png(rgb, args.scale))
        print(f"G720 {width}x{height} BGRA8 verified, {width*height} pixels, "
              f"{2*height} guards, extract={queue_bytes(width, height, args.air, args.pair)}, sync=1")
    except (OSError, ValueError) as exc:
        parser.error(str(exc))

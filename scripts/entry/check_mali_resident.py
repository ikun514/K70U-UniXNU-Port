# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Validate a resident eight-submit G720 smoke run and its retained F44 trace."""
import argparse
from pathlib import Path
import re

from boot_trace import START, EVENT, decode

CORES = 0x7700BB
TAGS = {"MALISVC", "MLIVE", "GREF", "MLIVECMP", "GQUIET", "GRESET", "GASEND",
        "MALICLOSE", "MSYNCMAP"}


def require(ok, msg):
    if not ok:
        raise ValueError(msg)


def session(raw, reuse=False):
    return check_session(raw, (0,1)*4, (2,3,2) if reuse else None)


def check_session(raw, queues, map_counts, *, require_wb=False):
    count = len(queues)
    start = list(START.finditer(raw))
    require(len(start)==1 and start[0][1]==b"F44", "expected one F44 boot")
    require(next(decode(raw)).endswith("crc=ok trailing=0"), "expected intact reset trailer")
    records = []
    for name, fields in EVENT.findall(raw[start[0].end():]):
        tag = name.decode()
        if tag in TAGS:
            records.append((tag, *(int(n,16) for n in fields.split()[1:])))
    it = iter(records)

    def take(tag, *values):
        row = next(it, ())
        require(len(row)==4 and row[0]==tag and
                all(v is None or v==n for v,n in zip(values,row[1:])),
                f"missing, out of order or invalid {tag} {values}")
        return row[-1]

    # GPU_WB is optional on older services. A cache comparison must use it.
    base, wb = 0x0b, 1 << 6
    flags = records[0][2] if records and len(records[0]) == 4 else 0
    require(flags == (base | wb) or (flags == base and not require_wb),
            f"unexpected MALISVC flags {flags:#x}")
    take("MALISVC", 1, flags, 1)
    times = []
    for i,queue in enumerate(queues):
        take("MLIVE",1,1 | (queue<<16),168)
        if not i:
            require(0 < take("MLIVE",3,196,None) < 1<<28, "invalid PGD page")
            take("GREF",40,1,1)
            take("MLIVE",4,0x03060000,CORES)
        peak = take("MLIVE",6,(12<<16)|168,None)
        require(0 < peak and not peak & ~CORES, "unexpected ready mask")
        us = take("MLIVE",5,7 if i else 15,None)
        require(us>0, "missing hardware time")
        times.append(us)
        take("MLIVECMP",0,i+1,0)
    for row in [("GQUIET",31,7,0),("GRESET",256,0,0),("GASEND",1,0,0),
                ("MLIVE",7,1,7),("GREF",41,1,0),("GREF",42,0,0),("MLIVE",8,1,count),
                ("MLIVE",9,0,15),("MALICLOSE",0,count,count)]:
        take(*row)
    if map_counts is not None:
        take("MSYNCMAP",*map_counts)
    require(next(it,None) is None, "extra session records or wrong mapping profile")
    return times


def latency(raw, hardware, entry=False, *, count=8):
    """Correlate worker and completion times only after session validation."""
    stamps = []
    tags = (b"MPOST",b"MRUN",b"MRETURN")
    if entry:
        tags = (b"MENTRY",) + tags
    for tag, fields in EVENT.findall(raw):
        if tag in tags:
            stamps.append((tag, *(int(x,16) for x in fields.split()[1:])))
    require(len(stamps)==count*len(tags) and len(hardware)==count, "incomplete timing trace")
    last = 0
    for i,hw in enumerate(hardware):
        group = stamps[len(tags)*i:len(tags)*(i+1)]
        require([r[:2] for r in group]==[(t,i+1) for t in tags],
                "incorrect fence timing order")
        ts = [v for row in group for v in row[2:]]
        require(ts[0]>0 and ts[0]>=last and ts==sorted(ts) and ts[-3]-ts[-4]==hw,
                "inconsistent worker clock or hardware time")
        last = ts[-1]
        yield tuple(b-a for a,b in zip(ts,ts[1:]))


def read_client_log(path):
    data = path.read_bytes()
    return data.decode("utf-16" if data.startswith(b"\xff\xfe") else "utf-8-sig")


def smoke(text, *, with_waits=False):
    lines = text.splitlines()
    require(not any(s.startswith(("FAIL","MISS","HMISS")) for s in lines),
            "client reported a failure")
    rows = [s for s in lines if s.startswith(("INFO ", "PASS ", "MALI_RC="))]
    require(len(rows)==12 and rows[0]=="INFO ok ver=1 id=0xc8700008 arch=12 pg=4096 cores=0x7700bb flags=0x3f nc=1"
            and rows[2]=="PASS mali_ro_import_guard" and rows[-2:]==[
                "PASS mali_csf_smoke sub=8 cmp=8 faults=0 q=0 def=0","MALI_RC=0"],
            "missing client capability, guard or final status")
    ts = re.fullmatch(r"PASS mali_read_timestamp t0=(\d+) t1=(\d+) dt=(\d+) hz=13000000",rows[1])
    require(ts and int(ts[2])-int(ts[1])==int(ts[3])>0, "bad timestamp")
    require(re.fullmatch(r"PASS mali_csf_submit\[0\] subq=0 va=0x10000000 marker=0x4b37305543534631 sync=1 fence=1 state=0 wait_us=\d+",rows[3]),
            "marker failed")
    for i,alpha in enumerate((160,96,224),1):
        name = "import_over_bo" if i==3 else "over_bo"
        require(re.fullmatch(rf"PASS mali_csf_{name}\[{i}\] subq={i%2} tile_va=0x[0-9a-f]+ alpha={alpha} "
                             rf"px=384/384 fg=384/384 guards=48/48 sync=1 fence={i+1} state=0 wait_us=\d+",
                             rows[i+3]), "band or import failed")
    require(re.fullmatch(r"PASS mali_csf_tiler_heap handle=1 ctx_va=0xfc0000000000 chunk0_va=0xfc0000010000 "
                         r"hdr0=0xfc0000210200 wait_sync_us=\(\d+,\d+\)",rows[7]), "tiler readback failed")
    passes = []
    for i, head in enumerate(("iosurface_over_linear[6]","hot_wait_sync_over_linear[7] subq=1")):
        prefix = f"PASS mali_csf_{head} backing=mmap 1220x2712 "
        if not i:
            prefix += "bpr=4928 pages=3263 "
        prefix += "px=3308640/3308640 pad=130176/130176 "
        prefix += "fence=8 " if i else "sync=1 fence=7 state=0 "
        wait = "wait_sync" if i else "wait"
        m = re.fullmatch(re.escape(prefix)+rf"sync_to_us=(\d+) {wait}_us=(\d+) sync_from_us=(\d+)",rows[8+i])
        require(m and all(int(n)>0 for n in m.groups()), "incomplete full-screen mmap pass")
        passes.append(tuple(map(int,m.groups())))
    if with_waits:
        waits = [int(r.rsplit("=",1)[1]) for r in rows[3:7]]
        waits.extend(map(int,rows[7].rsplit("(",1)[1][:-1].split(",")))
        waits.extend(p[1] for p in passes)
        require(len(waits)==8 and min(waits)>0, "invalid client wait")
        return passes, waits
    return passes


if __name__=="__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pmsg", type=Path)
    parser.add_argument("client", type=Path)
    parser.add_argument("--reuse", action="store_true", help="require retained mapping counts 2/3/2")
    parser.add_argument("--latency", action="store_true", help="require eight worker timelines")
    parser.add_argument("--entry", action="store_true",
                        help="require eight MENTRY records as well as the worker timelines")
    args = parser.parse_args()
    try:
        raw = args.pmsg.read_bytes()
        hw = session(raw, args.reuse)
        intervals = list(latency(raw,hw,args.entry)) if args.latency or args.entry else []
        phases, waits = smoke(read_client_log(args.client), with_waits=True)
    except (ValueError, OSError) as error:
        parser.error(str(error))
    print("8 completions, one power cycle, close clean", "maps 2/3/2" if args.reuse else "")
    for i,spans in enumerate(intervals,1):
        queue,setup,run,finish,observe = spans[-5:]
        extra = f"entry_to_lock_us={spans[0]} dispatch_us={spans[1]} " if args.entry else ""
        # Compare durations only. CLOCK_MONOTONIC and the kernel clock can
        # round differently. This residual is not a direct syscall measurement.
        wait = waits[i-1]
        print(f"fence={i} {extra}queue_us={queue} setup_us={setup} run_us={run} "
              f"finish_us={finish} observe_us={observe} client_us={wait} "
              f"residual_us={wait-sum(spans)}")
    for i,(to, wait, back) in enumerate(phases):
        print(f"fence={7+i} sync_to_us={to} wait_us={wait} hw_us={hw[6+i]} "
              f"sync_from_us={back} three_phases_us={to+wait+back}")

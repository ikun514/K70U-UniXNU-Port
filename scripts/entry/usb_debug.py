# SPDX-License-Identifier: BSD-2-Clause-Patent
"""K70U opt-in lab ECM diagnostics. Windows, Python stdlib only."""
import argparse
import ctypes as ct
from pathlib import Path
import re
import secrets
import struct
import sys
import time
import uuid
import zlib

GUID = "b41730db-1940-4906-91b9-3bcc0cd94eb7"
DEVICE = bytes.fromhex("024b37305502")
HOST = bytes.fromhex("024b37305501")
MAGIC = b"\x88\xb5K70D"
WIDTH, HEIGHT = 610, 1356
SIZE = WIDTH * HEIGHT * 2
LIGHT_PRESETS = {"dim": 147, "medium": 148, "bright": 149}
ICON_FIELDS = {
    "icimport": "surface small near size204",
    "icresult": "direct shadow failed half",
    "icpitch": "row1632 row1664 other64 other",
    "iccenter": "sampled color alpha bgra",
    "icbuf": "buffer size204 shadow failed",
    "icupload": "ios buf skip failed",
    "iccopy": "sampled color alpha padded",
    "icbind": "sampled small near size204",
    "icformat": "half bgra alignErr offset",
    "icpass": "load clear dontcare discard",
    "icdraw": "display partial with204 partial204",
    "icother": "nocopy nc204 fs204offscreen completed",
}
FORMAT_FIELDS = {
    "icmask": "fmt0 fmt24 fmt48 fmt72",
    "icview": "fmt96 outside override swizzle",
    "iclayout": "tiled nativePitch baked missingVa",
    "ictypes": "rgba8 r8 rg8 packed10",
}
ORIGIN_FIELDS = {
    "icorig": "newtex heaptex replace blitdst",
    "icrt204": "rt204 repnz repcolor repzero",
    "icbindpx": "sampled zero gray color",
    "icbindfmt": "rgba8zero rgba8nz halfzero halfnz",
}
GLASS_FIELDS = {
    "icglass": "offscreenRp computeDisp pipeFail afbcTex",
}
CONVERSION_OPS = {f"rglog{i}": 170+i for i in range(12)}
OPS = {**CONVERSION_OPS,
       "shutdown": 193, "g_unlock": 194, "g_cc_open": 195, "g_cc_next": 196,
       "g_swipe_left": 197, "g_swipe_right": 198, "rgcounts": 199,
       **{k: 192+i for i, k in enumerate(GLASS_FIELDS)},
       **{k: 188+i for i, k in enumerate(ORIGIN_FIELDS)},
       **{k: 184+i for i, k in enumerate(FORMAT_FIELDS)},
       "icbounds": 182, "icclip": 183, **LIGHT_PRESETS, **{k: 158+i for i, k in enumerate(ICON_FIELDS)},
       "backlight": 146, "ping": 1, "status": 2, "screen": 3, "spring": 4, "backboard": 5,
       "lsd": 6, "setup": 7, "setupwait": 8, "data": 9, "mfg": 10,
       "cpu0": 11, "cpu4": 12, "cpu7": 13, "lvts0": 14, "lvts1": 15, "lvts2": 16, "lvts3": 17, "boot": 18,
       "gpupath": 19, "gpu": 20, "volup": 21,
       "faults": 22, "ioerrors": 23, "progress": 24, "gpueb": 25, "firstio": 26, "gpustatus": 35, "gpuclock": 36,
       "gpupower": 37, "gpuid": 38, "gpuisolation": 39, "gpuactive": 40, "gpupeak": 41,
       "gpupresent": 42, "gpummu": 43, "gpuas0": 44, "gpusmmu": 45, "csfstage": 46, "as0trial": 47, "csfmcu": 48, "csfpower": 49, "gpucheck": 150, "iconsize": 151,
       "tur": 152, "csflive": 153, "csffail": 154, "csftime": 155, "csfedge": 156, "csfexcept": 157,
       **{f"core{i}": 27+i for i in range(8)}}
P, U, B = ct.c_void_p, ct.c_uint32, ct.c_ubyte


def function(lib, name, result, *args):
    f = getattr(lib, name)
    f.restype, f.argtypes = result, args
    return f


def check(value):
    if not value:
        raise ct.WinError(ct.get_last_error())


def paths():
    cm = ct.WinDLL("cfgmgr32")
    size = function(cm, "CM_Get_Device_Interface_List_SizeW", U, P, P, P, U)
    listing = function(cm, "CM_Get_Device_Interface_ListW", U, P, P, P, U, U)
    guid = uuid.UUID(GUID).bytes_le
    n = U()
    if size(ct.byref(n), guid, None, 0) or not n.value:
        return []
    buf = ct.create_unicode_buffer(n.value)
    if listing(guid, None, buf, n, 0):
        return []
    return [s for s in buf[:].split("\0") if "vid_1209&pid_0002&mi_02#" in s.lower()]


class Link:
    def __init__(self, path):
        k = ct.WinDLL("kernel32", use_last_error=True)
        w = ct.WinDLL("winusb", use_last_error=True)
        create = function(k, "CreateFileW", P, ct.c_wchar_p, U, U, P, U, U, P)
        self.close_handle = function(k, "CloseHandle", ct.c_int, P)
        init = function(w, "WinUsb_Initialize", ct.c_int, P, P)
        self.free = function(w, "WinUsb_Free", ct.c_int, P)
        associated = function(w, "WinUsb_GetAssociatedInterface", ct.c_int, P, B, P)
        self.alt = function(w, "WinUsb_SetCurrentAlternateSetting", ct.c_int, P, B)
        self.policy = function(w, "WinUsb_SetPipePolicy", ct.c_int, P, B, U, U, P)
        self.read = function(w, "WinUsb_ReadPipe", ct.c_int, P, B, P, U, P, P)
        self.write = function(w, "WinUsb_WritePipe", ct.c_int, P, B, P, U, P, P)
        self.ctrl, self.data = P(), P()
        self.file = create(path, 0xc0000000, 3, None, 3, 0x40000000, None)
        check(self.file != P(-1).value)
        try:
            check(init(self.file, ct.byref(self.ctrl)))
            check(associated(self.ctrl, 0, ct.byref(self.data)))
            check(self.alt(self.data, 1))
            timeout = U(3000)
            for pipe in (4, 0x84):
                check(self.policy(self.data, pipe, 3, 4, ct.byref(timeout)))
        except BaseException:
            self.close()
            raise

    def close(self):
        if self.data:
            self.alt(self.data, 0)
            self.free(self.data)
        if self.ctrl:
            self.free(self.ctrl)
        self.close_handle(self.file)

    def read_timeout(self, milliseconds):
        timeout = U(milliseconds)
        check(self.policy(self.data, 0x84, 3, 4, ct.byref(timeout)))

    def send(self, frame):
        n = U()
        check(self.write(self.data, 4, frame, len(frame), ct.byref(n), None))
        if n.value != len(frame):
            raise OSError("short ECM write")

    def receive(self):
        n = U()
        buf = ct.create_string_buffer(1536)
        check(self.read(self.data, 0x84, buf, len(buf), ct.byref(n), None))
        return buf.raw[:n.value]


def connect(wait):
    end = time.monotonic() + wait
    error = "K70U ECM interface unavailable"
    while True:
        found = paths()
        if len(found) > 1:
            raise OSError("multiple K70U ECM interfaces")
        if found:
            try:
                return Link(found[0])
            except OSError as exc:
                error = str(exc)
        if time.monotonic() >= end:
            raise OSError(error)
        time.sleep(.25)


# Private link-local peers, host IDs follow the two lab MAC addresses.
PREFIX = bytes((169, 254))
LOCAL, PEER = PREFIX + HOST[-2:], PREFIX + DEVICE[-2:]
ARP, IPV4 = b"\x08\x06", b"\x08\x00"


def checksum(data):
    words = struct.iter_unpack("!H", data + bytes(len(data) & 1))
    value = sum(w for (w,) in words)
    while value >> 16:
        value = (value & 65535) + (value >> 16)
    return 65535 - value


def arp(reply=False):
    dest = DEVICE if reply else b"\xff" * 6
    body = struct.pack("!HHBBH", 1, 2048, 6, 4, 2 if reply else 1)
    return (dest + HOST + ARP + body + HOST + LOCAL +
            (DEVICE if reply else bytes(6)) + PEER).ljust(60, b"\0")


def resolve(link, p):
    if (len(p) >= 42 and p[6:14] == DEVICE + ARP and p[14:20] == arp()[14:20]
            and p[22:32] == DEVICE + PEER and p[38:42] == LOCAL):
        if p[20:22] == b"\0\1":
            link.send(arp(True))
        return p[20:22] == b"\0\2" and p[32:38] == HOST
    return False


def ip_packet(proto, payload):
    head = struct.pack("!BBHHHBBH4s4s", 0x45, 0, 20+len(payload), secrets.randbits(16),
                       0, 64, proto, 0, LOCAL, PEER)
    packet = head[:10] + struct.pack("!H", checksum(head)) + head[12:] + payload
    return (DEVICE + HOST + IPV4 + packet).ljust(60, b"\0")


def ip_payload(p, proto):
    if len(p) < 34 or p[:14] != HOST + DEVICE + IPV4 or p[14] != 0x45:
        return None
    size, = struct.unpack_from("!H", p, 16)
    if (size < 20 or len(p) < size + 14 or p[23] != proto or p[26:34] != PEER + LOCAL
            or checksum(p[14:34])):
        return None
    return p[34:14+size]


def exchange(link, wire, accept):
    start = time.perf_counter()
    link.send(wire)
    while time.perf_counter() - start < 5:
        p = link.receive()
        resolved = resolve(link, p)
        if (resolved if accept is None else accept(p)):
            return (time.perf_counter() - start) * 1000
    raise TimeoutError("no matching network reply")


def ipcheck(link):
    print(f"ARP ok rtt_ms={exchange(link, arp(), None):.2f}", flush=True)
    for length in (32, 900, 1472):
        body = secrets.token_bytes(4 + length)
        req = b"\x08\0\0\0" + body
        req = req[:2] + struct.pack("!H", checksum(req)) + body

        def match(p):
            icmp = ip_payload(p, 1)
            return icmp and icmp[:2] == b"\0\0" and icmp[4:] == body and not checksum(icmp)

        elapsed = exchange(link, ip_packet(1, req), match)
        print(f"ICMP echo ok payload={length} rtt_ms={elapsed:.2f}", flush=True)


class MeterUnavailable(OSError):
    """The board has gated this meter, but the USB transport is still usable."""


def command(link, op):
    token = secrets.randbits(32)
    link.send((DEVICE + HOST + MAGIC + struct.pack("<BxI", op, token)).ljust(60, b"\0"))
    data = bytearray()
    first = None
    deadline = time.monotonic() + 45
    while time.monotonic() < deadline:
        p = link.receive()
        if p[12:14] in (ARP, IPV4, b"\x86\xdd"):
            resolve(link, p)
            continue
        if len(p) not in (60, 508) or p[:18] != HOST + DEVICE + MAGIC:
            raise ValueError("invalid Ethernet reply")
        code, error, cookie, seq, pos, n, total, ms = struct.unpack_from("<BB6I", p, 18)
        if cookie != token:
            continue
        if code != op:
            raise ValueError("wrong reply opcode")
        if error == 1:
            raise BlockingIOError("no committed preview available yet")
        if error == 4:
            raise MeterUnavailable("board meter unavailable")
        if error == 5 and op == OPS["gpucheck"]:
            raise OSError("GPU capture incomplete, use the sealed pmsg trace")
        if error == 3:
            raise BlockingIOError("snapshot busy")
        if error:
            raise OSError("capture allocation unavailable")
        if op not in (OPS["screen"], OPS["gpucheck"]):
            if len(p) != 60 or total or pos or n:
                raise ValueError("invalid status")
            return seq, ms, struct.unpack_from("<4I", p, 44)
        if first is None:
            first = seq, ms, total
        valid = total == SIZE if op == OPS["screen"] else 12 < total <= 12 + 384*32
        if (len(p) != 508 or (seq, ms, total) != first or not seq or pos != len(data)
                or not valid or n != min(464, total - pos)):
            raise ValueError("inconsistent USB transfer")
        data.extend(p[44:44+n])
        if len(data) == total:
            return seq, ms, data
    raise TimeoutError("ECM command expired")


def png(data):
    def chunk(name, payload):
        return (struct.pack(">I", len(payload)) + name + payload
                + struct.pack(">I", zlib.crc32(name + payload)))

    rgb = bytearray()
    for row in range(HEIGHT):
        rgb.append(0)
        for (px,) in struct.iter_unpack("<H", data[row*WIDTH*2:(row+1)*WIDTH*2]):
            r, g, b = px >> 11, (px >> 5) & 63, px & 31
            rgb.extend(((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)))
    header = struct.pack(">IIBBBBB", WIDTH, HEIGHT, 8, 2, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
            + chunk(b"IDAT", zlib.compress(rgb)) + chunk(b"IEND", b""))


def calibration(text):
    """Parse the local Android MT6989 TC coefficients, without retaining the log."""
    golden, coefficients = {}, {}
    for line in text.splitlines():
        if "10315000.lvts:" not in line:
            continue
        if "g_golden_temp" in line:
            for tc, v in re.findall(r"(\d+):(\d+)", line.split("g_golden_temp", 1)[1]):
                if int(tc) < 4:
                    golden[int(tc)] = int(v)
        m = re.search(r"mt6989_update_coef_data tc\[([0-3])\]\.coeff\.a\[([0-3])\]=(\d+)", line)
        if m:
            tc, lane, v = map(int, m.groups())
            coefficients[tc, lane] = v
    if (len(golden) != 4 or len(coefficients) != 16 or
            not all(0 < v <= 255 for v in golden.values()) or
            not all(0 < v < 1300000 for v in coefficients.values())):
        raise ValueError("need complete MCU coefficients from the same phone's Android LVTS driver")
    return golden, coefficients


def temperatures(cal, tc, samples):
    golden, coefficients = cal
    result = []
    for lane, value in enumerate(samples):
        raw = value & 65535
        a = coefficients[tc, lane]
        if not value & 65536 or not raw:
            result.append(None)
            continue
        t = (a << 14) // raw + golden[tc] * 500 - a
        result.append(t if -2147483648 <= t <= 2147483647 else None)
    return result


def present(link, first=1):
    """Read completed A/B timing samples without touching scanout memory."""
    end, _, _ = command(link, OPS["status"])
    for seq in range(first, min(end, 48) + 1):
        try:
            _, _, copy = command(link, 50 + (seq-1)*2)
            _, _, tail = command(link, 51 + (seq-1)*2)
        except BlockingIOError:
            return seq
        if tail[3] >> 1 != seq:
            raise ValueError("unexpected presentation sequence")
        label = f"sequence={seq} legacy={tail[3] & 1}"
        print("MCPY", label, "primary_us={} second_us={} ink_us={} submit_us={}".format(*copy))
        print("MTAIL", label, "gap_us={} check_us={} tail_us={}".format(*tail[:3]))
    return max(first, min(end, 48) + 1)


def tur_detail(payload):
    ready, count, first, second = payload
    if not any(payload):
        return " pending"
    if (ready != 1 or count not in (0, 1, 2) or
            any(not 0 <= v <= 0xffff for v in (first, second)) or
            (count == 0 and first) or (count < 2 and second)):
        raise ValueError("invalid TEST UNIT READY sample")
    return f" ready=1 ua_count={count}" + "".join(
        f" ua{i+1}={n >> 8:02x}/{n & 255:02x}" for i, n in enumerate((first, second)[:count]))


def execute(link, name, output=None, cal=None):
    start = time.perf_counter()
    seq, ms, payload = command(link, OPS[name])
    elapsed = (time.perf_counter()-start)*1000
    detail = ""
    if name == "status":
        detail = " pages={} active={} reports={} polls={}".format(*payload)
    if name in ("spring", "backboard", "lsd", "setup"):
        detail = " sample_s={} pid={} threads={} waiting={}".format(
            *("unknown" if i >= 2 and v == 65535 else v for i, v in enumerate(payload)))
    if name == "setupwait":
        detail = " pid={} sample_s={} receive={} error={}".format(*payload)
    if name == "data":
        detail = " vst={} stage={} error={} dirs={}".format(*payload)
    if name == "boot":
        detail = " tries={} ring={} armed={} wdt_ready={}".format(*payload)
    if name == "backlight" or name in LIGHT_PRESETS:
        pending, detail, header, status = payload
        detail = (f" pending={pending} last_level={detail >> 8} result={detail & 255}"
                  f" cmdq0={header:#x} intsta={status:#x}")
    if name == "iconsize":
        present, w, h, reserved = payload
        if (present not in (0, 1) or reserved or (not present and (w or h))
                or any(v > 512 * 256 and v != 0xffffffff for v in (w, h))):
            raise ValueError("invalid icon size sample")
        def points(v):
            return "invalid" if v == 0xffffffff else str(v / 256)
        detail = f" sampled={present}"
        if present:
            detail += f" width_pt={points(w)} height_pt={points(h)}"
    if name == "faults":
        detail = " kstate={} appfault={} apptrap={} vmerr={}".format(*payload)
    if name == "ioerrors":
        detail = " ufserr={} vrerr={} bioerr={} nospace={}".format(*payload)
    if name == "progress":
        detail = " gear={} timed={} mread={} mismatches={}".format(*payload)
    if name == "tur":
        detail = tur_detail(payload)
    if name == "firstio":
        lo, hi, error, meta = payload
        detail = (f" volume={meta >> 24} block={(hi << 32) | lo:#x}"
                  f" stage={meta & 0xffffff} error={error:#x}") if any(payload) else " pending"
    if name.startswith("core"):
        call, meta, timer, sgi = payload
        detail = (f" sample={call} cores={meta >> 24} step={(meta >> 8) & 255}"
                  f" fail={meta & 255} timer={timer} sgi={sgi}") if meta else " pending"
    if name == "csfmcu":
        detail = " phase={} flags={:#x} version={:#x} status={}".format(*payload)
    if name == "csfpower":
        detail = " steps={:#x} gpu_irq={:#x} mmu_irq={:#x} final_status={}".format(*payload)
    if name == "as0trial":
        state, checks, config, faults = payload
        detail = (f" phase={state & 255} pinned={state >> 8} checks={checks:#x}"
                  f" transcfg={config:#x} faults={faults:#x}")
    if name == "csflive":
        detail = " jobs={} successful={} failed={} large={}".format(*payload)
    if name == "csffail":
        detail = " phase={} extract={} group_ack={:#x} stream_ack={:#x}".format(*payload)
    if name == "csftime":
        detail = " max_us={} extended={} recovered={} failure_us={}".format(*payload)
    if name == "csfedge":
        detail = " guarded={} passed={} last_bytes={} last_span={}".format(*payload)
    if name in CONVERSION_OPS:
        detail = " word0={} us0={} word1={} us1={}".format(*payload)
    if name == "rgcounts":
        detail = " attempts={} presented={} replaced={} failed={}".format(*payload)
    if name == "icbounds":
        detail = " prepared={} expanded={} prepared204={} expanded204={}".format(*payload)
    if name == "icclip":
        detail = " draws204={} scissor204={} top608={} bottom672={}".format(*payload)
    if name in FORMAT_FIELDS:
        detail = "".join(f" {k}={v}" for k, v in zip(FORMAT_FIELDS[name].split(), payload, strict=True))
    if name in ORIGIN_FIELDS:
        detail = "".join(f" {k}={v}" for k, v in zip(ORIGIN_FIELDS[name].split(), payload, strict=True))
    if name in GLASS_FIELDS:
        detail = "".join(f" {k}={v}" for k, v in zip(GLASS_FIELDS[name].split(), payload, strict=True))
    if name == "shutdown":
        detail = f" status={payload[0]}"
    if name.startswith("g_"):
        detail = f" gesture={payload[0]}"
    if name in ICON_FIELDS:
        detail = "".join(f" {k}={v}" for k, v in zip(ICON_FIELDS[name].split(), payload, strict=True))
    if name == "csfexcept":
        detail = " fatal={:#x} fault={:#x} failed_bytes={} failed_span={}".format(*payload)
    if name == "csfstage":
        detail = " stage={} allocation={} shared_offset={} shared_bytes={}".format(*payload)
    if name == "gpuas0":
        state, config, fault, valid = payload
        detail = (f" sampled={(valid >> 1) & 1} table_set={valid & 1} as_status={state:#x}"
                  f" transcfg={config:#x} fault={fault:#x}")
    if name == "gpusmmu":
        detail = " idr0={:#x} cr0={:#x} cr0ack={:#x} gbpa={:#x}".format(*payload)
    if name == "gpupresent":
        detail = " shaders={:#x} tilers={:#x} l2={:#x} coherency={:#x}".format(*payload)
    if name == "gpummu":
        mmu, spaces, csf, mcu = payload
        detail = (f" mmu={mmu:#x} va_bits={mmu & 255} pa_bits={(mmu >> 8) & 255}"
                  f" as_mask={spaces:#x} csf_id={csf:#x} mcu={mcu:#x}")
    if name == "gpuactive":
        detail = " enabled={} active_result={:#x} idle_result={:#x} active_count={}".format(*payload)
    if name == "gpupeak":
        detail = " gpu_khz={} stack_khz={} dvfs={:#x} active_count={}".format(*payload)
    if name == "gpupower":
        detail = " state={} on_result={:#x} off_result={:#x} power_count={}".format(*payload)
    if name == "gpustatus":
        detail = " phase={} result_zero={} power_control={} shaders={:#x}".format(*payload)
    if name == "gpuclock":
        detail = " power_count={} gpu_khz={} stack_khz={} dvfs={:#x}".format(*payload)
    if name == "gpueb":
        detail = " gpr13_present={} tx_bit={} rx_bit={} stable={}".format(*payload)
    if name in ("gpupath", "gpuisolation"):
        detail = " mfg1={:#x} sleep_protect={:#x} emi0={} emi1={}".format(*payload)
    if name in ("gpu", "gpuid"):
        detail = " gpu_id={:#x} shader_ready={:#x} tiler_ready={:#x} l2_ready={:#x}".format(*payload)
    if name == "volup":
        detail = " mode={} direction={} level={}".format(*payload[:3])
    if name == "mfg":
        detail = " ack={} on={} iso={} clk_dis={}".format(*payload)
    if name.startswith("cpu"):
        detail = " lut0_mhz={} enable={} request={} state={}".format(*payload)
    if name.startswith("lvts"):
        detail = " msr0={} msr1={} msr2={} msr3={}".format(*payload)
        if cal is not None:
            readings = temperatures(cal, int(name[-1]), payload)
            detail += " mC=" + ",".join("invalid" if t is None else str(t) for t in readings)
    if name == "gpucheck":
        if not payload.startswith(b"GPU1"):
            raise ValueError("expected GPU1 capture")
        with output.open("xb") as f:
            f.write(payload)
        detail = f" bytes={len(payload)}"
    if name == "screen":
        if output.is_dir():
            output = output / f"preview-{time.time_ns()}-frame-{seq}.png"
        output.write_bytes(png(payload))
        detail = f" bytes={len(payload)} png={output.name}"
    print(f"{name} uptime_ms={ms} frame={seq} rtt_ms={elapsed:.1f}{detail}", flush=True)
    return seq


class PreviewSchedule:
    """Include the last new frame when a transition ends between sample targets."""
    def __init__(self, targets, settled=False):
        self.targets = list(targets)
        self.settled = settled
        self.previous = self.saved = 0

    def due(self, seq):
        stable = self.settled and self.previous == seq
        self.previous = seq
        return seq > self.saved and (stable or bool(self.targets and seq >= self.targets[0]))

    def captured(self, frame):
        # The screen reply may be newer than the preceding status sample.
        self.saved = max(frame, self.saved)
        self.targets = [t for t in self.targets if t > self.saved]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=[*OPS, "present", "watch", "ipcheck", "console"])
    parser.add_argument("--wait", type=float, default=0, help="seconds to wait for enumeration")
    parser.add_argument("--output", type=Path, help="GPU1 or PNG file, or existing directory for watch")
    parser.add_argument("--seconds", type=float, default=300, help="watch duration after open")
    parser.add_argument("--lvts-cal", type=Path, help="local Android LVTS messages for this phone")
    parser.add_argument("--processes", action="store_true", help="include F46an boot, Data and process samples in watch")
    parser.add_argument("--health", action="store_true",
                        help="include F46ap UFS gear, window, display and failure counters in watch")
    parser.add_argument("--smp", action="store_true", help="include F46aq per-core timers and SGIs in watch")
    parser.add_argument("--sample", action="append", choices=sorted(OPS.keys() - LIGHT_PRESETS.keys() - {"screen", "gpucheck", "status", "ping"}),
                        help="add a read-only command to each watch cycle, repeatable")
    parser.add_argument("--settled", action="store_true",
                        help="also save a new frame observed unchanged in two watch polls")
    args = parser.parse_args()
    if args.settled and (args.command != "watch" or not args.output):
        parser.error("--settled needs watch and an existing --output directory")
    cal = calibration(args.lvts_cal.read_text(encoding="utf-8-sig", errors="replace")) if args.lvts_cal else None
    if (args.processes or args.health or args.smp or args.sample) and args.command != "watch":
        parser.error("--processes, --health, --smp and --sample require watch")
    if sys.platform != "win32":
        parser.error("WinUSB requires Windows")
    if args.command == "gpucheck" and not args.output:
        parser.error("gpucheck needs --output FILE.gpu")
    if args.command == "screen" and (not args.output or args.output.suffix.lower() != ".png"):
        parser.error("screen needs --output FILE.png")
    if args.command == "watch" and args.output and not args.output.is_dir():
        parser.error("watch needs an existing directory for captures")
    link = connect(args.wait)
    try:
        if args.command == "present":
            present(link)
            return
        if args.command == "ipcheck":
            ipcheck(link)
            return
        if args.command == "console":
            print("Commands:", *OPS, "ipcheck quit (screen FILE.png, gpucheck FILE.gpu)")
            while True:
                try:
                    words = input("k70u> ").strip().split(maxsplit=1)
                except EOFError:
                    return
                if not words:
                    continue
                if words == ["quit"]:
                    return
                if words == ["ipcheck"]:
                    ipcheck(link)
                elif words[0] in OPS and words[0] not in ("screen", "gpucheck") and len(words) == 1:
                    try:
                        execute(link, words[0], cal=cal)
                    except (BlockingIOError, MeterUnavailable) as exc:
                        print(exc)
                elif (len(words) == 2 and words[0] in ("screen", "gpucheck") and
                      words[1].lower().endswith(".png" if words[0] == "screen" else ".gpu")):
                    try:
                        execute(link, words[0], Path(words[1]))
                    except (BlockingIOError, FileExistsError) as exc:
                        print(exc)
                else:
                    print("Commands:", *OPS, "ipcheck quit (screen FILE.png, gpucheck FILE.gpu)")
        if args.command != "watch":
            execute(link, args.command, args.output, cal=cal)
            return
        execute(link, "ping")
        until = time.monotonic() + args.seconds
        previews = PreviewSchedule([1, 4, 20, 36], args.settled)
        snapshots = ["boot", "data"] if args.processes or args.health else []
        if args.health:
            snapshots.extend(("progress", "faults", "ioerrors"))
        if args.smp:
            snapshots.extend(f"core{i}" for i in range(8))
        if args.processes:
            snapshots.extend(("spring", "backboard", "lsd", "setup", "setupwait"))
        snapshots = list(dict.fromkeys(snapshots + (args.sample or [])))
        while time.monotonic() < until:
            seq = execute(link, "status")
            for name in snapshots:
                try:
                    execute(link, name, cal=cal)
                except MeterUnavailable:
                    print(f"{name} unavailable", flush=True)
                except BlockingIOError:
                    continue
            if args.output and previews.due(seq):
                try:
                    frame = execute(link, "screen", args.output)
                    previews.captured(frame)
                except BlockingIOError:
                    pass
            time.sleep(4)
    finally:
        link.close()


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError) as exc:
        sys.exit(f"ECM: {exc}")

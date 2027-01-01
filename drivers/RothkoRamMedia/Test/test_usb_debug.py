# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the real ECM packet builder and host decoder without a USB device."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "scripts/entry"))
import usb_debug as debug
from usb_summary import csf_summary, display_intervals, off_samples, summary

SOURCE = r"""
#define ROTHKO_RESIDENT 1
#define ROTHKO_LAB_GPUEB 1
#define ROTHKO_LAB_GPU_ID 1
#define ROTHKO_LAB_CSF 1
#define ROTHKO_LAB_MALI_LIVE 1
#define ROTHKO_LAB_BACKLIGHT 1
#define ROTHKO_LAB_GPU_RELEASE 1
#include "Mtu3Ecm.h"
#include <initializer_list>
#include <stdio.h>
#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#endif
using namespace Rothko;
static uint8_t image[Ecm::bytes];

int main() {
#ifdef _WIN32
    _setmode(0, _O_BINARY);
    _setmode(1, _O_BINARY);
#endif
    Ecm e{};
    uint8_t p[60];
    for (unsigned i = 0; i < Ecm::bytes; ++i) image[i] = uint8_t(i);
    if (fread(p, 1, 60, stdin) != 60) return 1;
    e.request(p, 60);
    if (!e.command) return 2;
    e.response(0, 1234, 56, e.command == 3 ? Ecm::bytes : e.command == 150 ? 684 : 0);
    if (e.command == 2) Ecm::store(e.reply + 44, 123);
    if (e.command >= 146 && e.command <= 149) {
        Ecm::store(e.reply + 44, e.command);
    } else if (e.command >= 154 && e.command <= 157) {
        Ecm::store(e.reply + 44, e.command);
    } else if (e.command == 153) {
        const unsigned values[4] = {70001, 70000, 1, 65538};
        __builtin_memcpy(e.reply + 44, values, sizeof(values));
    } else if (e.command == 24) {
        const unsigned values[4] = {4, 1, 5, 0};
        __builtin_memcpy(e.reply + 44, values, sizeof(values));
    } else if (e.command >= 4 && e.command != 150) {
        LabSamples stats{};
        for (unsigned role : {1u, 2u, 19u, 20u})
            stats.census((27u << 8) | role, 50 + role, (8ULL << 48) | (7ULL << 32));
        stats.setup((70ULL << 32) | 27, 222, 3ULL << 32);
        stats.error(LabSamples::appFault);
        stats.ufsFailure(0x100000001ULL, (255ULL << 56) | (5ULL << 32) | 0x60102);
        stats.ufsFailure(42, 1);
        for (unsigned i = 0; i < 8; ++i)
            stats.core((15ULL << 32) | (8 << 24) | (i << 16) | (3 << 8), 100+i, 200+i);
        stats.error(LabSamples::noSpace);
        stats.error(LabSamples::noSpace);
        stats.tur.save(1, 2, 0x2900, 0x2a01);
        stats.mode = 2;
        stats.data(8, 0, 197);
        if (stats.points256(0) != 0 || stats.points256(0x4080000000000000ULL) != 131072 ||
            stats.points256(0x3f70000000000000ULL) != 1) return 5;
        for (auto bits : {1ULL, 0xbff0000000000000ULL, 0x7ff8000000000000ULL,
                          0x7ff0000000000000ULL, 0x4080000000000001ULL})
            if (stats.points256(bits) != UINT32_MAX) return 6;
        stats.iconSize(0x403d800000000000ULL, 0x403e000000000000ULL);
        unsigned values[4];
        if (!stats.read(e.command, values)) return 4;
        __builtin_memcpy(e.reply + 44, values, sizeof(values));
    }
    do {
        e.next(image);
        if (fwrite(e.reply, 1, e.len, stdout) != e.len) return 3;
        e.len = 0;
    } while (e.cursor < e.total);
}
"""


class Loopback:
    def __init__(self, exe):
        self.exe = exe

    def send(self, frame):
        self.output = subprocess.check_output([self.exe], input=frame)
        self.width = 508 if frame[18] in (3, 150) else 60
        self.pos = 0

    def receive(self):
        self.pos += self.width
        return self.output[self.pos-self.width:self.pos]


class CaptureStatus(Loopback):
    def __init__(self, exe, status):
        super().__init__(exe)
        self.status = status

    def receive(self):
        frame = bytearray(super().receive()[:60])
        frame[19] = self.status
        return frame


def main():
    acm = ["0.25 K70U WINDOW 0000000000 0000000000 0000000010",
           "120.25 K70U WINDOW 0000000001 0000000000 0000120010"]
    watch = ["status uptime_ms=100 frame=1",
             "core0 uptime_ms=120 sample=4 cores=2 step=7 fail=0 timer=100 sgi=45",
             "core0 uptime_ms=121 sample=5 cores=2 step=7 fail=0 timer=111 sgi=46",
             "core0 uptime_ms=122 sample=5 cores=2 step=7 fail=0 timer=111 sgi=46"]
    job = [(50, 0, 0), (55, 168, 1), (57, 1, 1), (58, 0x43534631, 2),
           (59, 0x4b373055, 2), (60, 1, 3), (61, 6, 3), (41, 1, 4)]
    observed = list(csf_summary(job))
    assert "store_confirmed=True" in observed[0] and "release_confirmed=False" in observed[1]
    assert "incomplete" in next(csf_summary(job[:5]))
    assert "store_confirmed=False" in next(csf_summary(job[:5] + [(60, 0, 3)] + job[6:]))
    gradient = job[:1] + [(55, 2480, 1)] + job[2:7] + [(62, 4095, 3), (63, 4095, 3)]
    assert "gradient_confirmed=True" in list(csf_summary(gradient))[1]
    assert "gradient_confirmed=False" in list(csf_summary(gradient[:-1]))[1]
    after = {
        "gpupower": dict(state=4, on_result=1, off_result=0, power_count=0),
        "gpuactive": dict(enabled=1, active_result=1, idle_result=0, active_count=0),
        "gpuclock": dict(power_count=0, dvfs=0x122),
    }
    readings = {key: [dict(fields, uptime_ms=t+i) for t in (10, 100, 200)]
                for i, (key, fields) in enumerate(after.items())}
    assert off_samples(readings, 30) == 2 and off_samples(readings, 300) == 0
    for key, fields in after.items():
        missing = dict(readings)
        del missing[key]
        assert off_samples(missing, 30) is None
        row = readings[key][-1]
        for field in fields:
            row[field] ^= 2
            assert off_samples(readings, 30) is None
            row[field] ^= 2
        row["uptime_ms"] -= 100
        assert off_samples(readings, 30) is None
        row["uptime_ms"] += 100
    prepare = [(69, 0x2a030186, 1), (74, 2, 1), (70, 17, 2), (71, 2, 3), (72, 0x2a030187, 4),
               (73, 0x100, 5), (75, 2, 5), (17, 0, 6)]
    assert list(csf_summary(prepare)) == ["GPUEB pre_sleep_confirmed=True"]
    for i, (step, value, ms) in enumerate(prepare):
        assert list(csf_summary(prepare[:i] + prepare[i+1:])) == ["GPUEB pre_sleep_confirmed=False"]
        if i < len(prepare) - 1:
            bad = prepare[:i] + [(step, value ^ 2, ms)] + prepare[i+1:]
            assert list(csf_summary(bad)) == ["GPUEB pre_sleep_confirmed=False"]
    steps = [(40, 1, 5), (65, 6, 6), (41, 1, 7), (66, 7, 9),
             (67, 4, 9), (68, 12, 9), (47, 7, 10), (32, 0, 10),
             (33, 0, 510), (34, 0, 511)]
    report = list(csf_summary(steps))
    assert "release_confirmed=True" in report[-1] and "idle_confirmed=True" in report[-1]
    assert "IDLE tx=0 rx=1" in report
    assert "idle_confirmed=True" in list(csf_summary(steps[:-1]))[-1]
    for i in (0, 2, 6, 7, 8, 9):
        step, value, ms = steps[i]
        for sub in ([], [(step, value ^ 1, ms)]):
            bad = list(csf_summary(steps[:i] + sub + steps[i+1:]))
            assert not any("release_confirmed=True" in row for row in bad)
    for size in (224, 9392):
        wide = job[:1] + [(55, size, 1)] + job[2:7] + [(62, 0xffffff, 3), (63, 0xffffff, 3)]
        assert "gradient_confirmed=True" in list(csf_summary(wide))[1]
        assert "gradient_confirmed=False" in list(csf_summary(wide[:-1] + [(63, 4095, 3)]))[1]
    frames = [(i, 1, t) for i, t in ((1, 10), (2, 2000), (3, 2789), (4, 3039),
                                      (16, 9000), (17, 10600), (18, 11500), (24, 14000), (25, 14240))]
    assert list(display_intervals(frames)) == [
        "Display mode=mirror samples=1 median_ms=789",
        "Display mode=direct samples=1 median_ms=250",
        "Display mode=steady samples=1 median_ms=240"]
    extra = ["K70U DSILIGHT 0000001500 0000000005 0000008020",
             "K70U SSHSTART 0000000003 0000000002 0000005080",
             "K70U KEYHID 0000000004 0000000015 0000007010"]
    sample = list(summary(acm + extra, watch))
    assert "DSILIGHT level=1500 result=5 ms=8020" in sample
    assert "SSHSTART step=3 error=2 ms=5080" in sample
    assert "KEYHID step=4 result=15 ms=7010" in sample
    lines = list(summary(acm, watch))
    assert "elapsed_ms=120000" in lines[1]
    assert "samples=2 ready=True timer_delta=11 sgi_delta=1" in lines[-1]
    assert "WINDOW incomplete" in list(summary(acm[:1], watch))
    rows = ["10315000.lvts: [lvts_cal] num_tc:g_golden_temp0:61 1:61 2:60 3:60"]
    for tc in range(4):
        for lane in range(4):
            rows.append(f"10315000.lvts: mt6989_update_coef_data tc[{tc}].coeff.a[{lane}]=219960")
    cal = debug.calibration("\n".join(rows))
    samples = (0x14000, 0x13000, 0x10000, 0x4000)
    assert debug.temperatures(cal, 0, samples) == [30500, 103820, None, None]
    assert debug.temperatures(cal, 3, samples) == [30000, 103320, None, None]
    with tempfile.TemporaryDirectory() as directory:
        src = Path(directory) / "loop.cpp"
        exe = src.with_suffix(".exe")
        src.write_text(SOURCE, encoding="ascii")
        compiler = sys.argv[1:] or ["c++"]
        subprocess.run([*compiler, "-std=c++17", "-I", ROOT / "drivers/RothkoRamMedia/Ufs",
                        src, "-o", exe], check=True)
        link = Loopback(exe)
        for name, op in (("csffail", 154), ("csftime", 155), ("csfedge", 156), ("csfexcept", 157)):
            assert debug.command(link, debug.OPS[name]) == (56, 1234, (op, 0, 0, 0))
        assert debug.command(link, debug.OPS["csflive"]) == (56, 1234, (70001, 70000, 1, 65538))
        assert debug.command(link, debug.OPS["iconsize"]) == (56, 1234, (1, 7552, 7680, 0))
        for status, error in ((3, BlockingIOError), (5, OSError)):
            try:
                debug.command(CaptureStatus(exe, status), debug.OPS["gpucheck"])
            except OSError as exc:
                assert type(exc) is error
                assert ("incomplete" in str(exc)) == (status == 5)
            else:
                raise AssertionError("unsealed capture accepted")
        assert debug.command(link, debug.OPS["gpucheck"]) == (56, 1234, (bytes(range(256))*3)[:684])
        assert link.output[-244:] == bytes(244)
        for op in (1, 2, 3):
            seq, ms, data = debug.command(link, op)
            assert (seq, ms) == (56, 1234)
            assert link.pos == len(link.output)
            if op < 3:
                assert data == (123 if op == 2 else 0, 0, 0, 0)
        assert data == (bytes(range(256)) * (1 + debug.SIZE // 256))[:debug.SIZE]
        encoded = debug.png(data)
        assert struct.unpack(">II", encoded[16:24]) == (610, 1356)
        rgb = zlib.decompress(encoded[41:-16])
        assert len(rgb) == 1356 * (1 + 610 * 3)
        assert rgb[:4] == bytes((0, 0, 32, 0))
        for op, row in enumerate([(27, pid, 8, 7) for pid in (51, 52, 69, 70)] +
                                 [(70, 27, 222, 3), (2, 8, 0, 197)], 4):
            assert debug.command(link, op) == (56, 1234, row)
        for name, row in (("faults", (0, 1, 0, 0)), ("ioerrors", (2, 0, 0, 2)),
                          ("firstio", (1, 1, 0x60102, 0xff000005)),
                          ("tur", (1, 2, 0x2900, 0x2a01)),
                          ("progress", (4, 1, 5, 0))):
            assert debug.command(link, debug.OPS[name]) == (56, 1234, row)
        for i in range(8):
            row = (15, (8 << 24) | (i << 16) | (3 << 8), 100+i, 200+i)
            assert debug.command(link, debug.OPS[f"core{i}"]) == (56, 1234, row)
        assert debug.tur_detail((0,0,0,0)) == " pending"
        assert debug.tur_detail((1,0,0,0)) == " ready=1 ua_count=0"
        assert debug.tur_detail((1,1,0x2900,0)) == " ready=1 ua_count=1 ua1=29/00"
        assert debug.tur_detail((1,2,0x2900,0x2a01)).endswith("ua1=29/00 ua2=2a/01")
        for bad in ((0,1,1,0), (1,0,1,0), (1,1,0,2), (1,3,0,0), (1,1,65536,0)):
            try:
                debug.tur_detail(bad)
            except ValueError:
                continue
            raise AssertionError("bad TUR sample accepted")
        for op in (debug.OPS["backlight"], *debug.LIGHT_PRESETS.values()):
            assert debug.command(link, op) == (56, 1234, (op, 0, 0, 0))
        print("ECM frames, PNG, boot health, first UFS error, eight core snapshots and brightness commands OK")


if __name__ == "__main__":
    main()

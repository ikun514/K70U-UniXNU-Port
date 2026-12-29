"""Replay the driver's UTP deadline path with a simulated one-slot controller."""
from pathlib import Path
import subprocess
import sys
import tempfile

SOURCE = Path(__file__).resolve().parents[1] / "Ufs/RothkoUfsEngine.cpp"
HOST = r"""
#include <stdint.h>
#include <assert.h>
#define ROTHKO_UFS_TRACE 1
enum { kIs, kUtrlDoorbell, kHcs, kUtrlRunStop, kIsFatalMask = 0x800, kTrdSize = 32 };
static unsigned db, invalidations, status, terminal, samples, fatal, fatalAtEnd;
static uint64_t mach_absolute_time() { return 100; }
static void absolutetime_to_nanoseconds(uint64_t t, uint64_t *out) { *out = t; }
static void invalDcache(uint8_t *p, unsigned n) {
    assert(n == 32); ++invalidations; p[8] = status;
}
static unsigned r32(unsigned, unsigned reg) {
    if (reg == kUtrlDoorbell) return db;
    if (reg == kIs) return fatal;
    return 0;
}
static void rothkoTrace35(const char *name, unsigned, unsigned, uint64_t) {
    if (name[3] == 'E') ++samples;
    else ++terminal;
}
static void rothkoHex32(const char *, unsigned) {}
static bool poll(unsigned initial, unsigned atDeadline, unsigned ocs, unsigned err, unsigned later) {
    unsigned ufs = 0, tag = 0;
    alignas(32) uint8_t utrd[32] = {};
    bool ready = true, dmaBad = false;
    uint64_t dl = 100;
    db = initial; status = ocs; fatal = err; fatalAtEnd = later;
    samples = invalidations = terminal = 0;
    auto timer = [&]() { db = atDeadline; fatal = fatalAtEnd; return dl; };
    auto test = [&]() {
%POLL%
        return ocsVal == 0;
    };
    bool passed = test();
    assert(ready != dmaBad);
    assert(bool(terminal) == dmaBad);
    return passed;
}
int main() {
    assert(poll(0,0,0,0,0) && !samples && invalidations == 1);
    assert(poll(1,0,0,0,0) && samples == 1 && invalidations == 1);
    assert(!poll(1,1,0,0,0) && samples == 1 && !invalidations && terminal == 1);
    assert(!poll(1,0,15,0,0) && terminal == 1);
    assert(!poll(1,0,2,0,0) && !terminal);
    assert(!poll(1,0,0,0,kIsFatalMask) && terminal == 1);
    assert(!poll(0,0,0,kIsFatalMask,0) && terminal == 1 && !invalidations);
}
"""


def run(compiler):
    source = SOURCE.read_text()
    poll = source[source.index("        uint32_t fatal = 0, ocsVal"):source.index("        invalDcache(ucd, kUcdDirtyBytes);")]
    poll = poll.replace('mach_absolute_time() >= dl', 'timer() >= dl')
    for op in ("dsb sy", "yield"):
        poll = poll.replace('__asm__ volatile("' + op + '" ::: "memory");', '(void)0;')
    with tempfile.TemporaryDirectory() as d:
        src = Path(d) / "utp.cpp"
        exe = src.with_suffix(".exe")
        src.write_text(HOST.replace("%POLL%", poll))
        subprocess.run([*compiler, "-std=c++17", "-Wall", "-Werror", src, "-o", exe], check=True)
        subprocess.run([exe], check=True)
    print("UTP completion, deadline race, pending slot, sentinel, OCS and fatal errors passed")


if __name__ == "__main__":
    run(sys.argv[1:] or ["clang++"])

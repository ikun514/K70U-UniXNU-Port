# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the low-log timeout helper from 0081 with synthetic backtraces."""
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
PATCH = ROOT / "patches/xnu/ios27/0081-rothko-ticket-timeout.patch"

HEADER = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static uintptr_t vm_kernel_stext = 0x80000000, vm_kernel_etext = 0xa0000000;
static unsigned seen, walks, short_trace;
static unsigned cpu_number(void) { return 3; }
static unsigned backtrace(uintptr_t *dst, unsigned n, void *a, void *b) {
    assert(n == 8 && !a && !b && seen == 1);
    ++walks;
    uintptr_t test[] = {0x80000024, 0x7ffffffc, 0x80000000, 0x80000019,
                        0x90000000, 0xa0000000, 0x8ffffffc, 0x8000000c};
    memcpy(dst, test, sizeof(test));
    return short_trace ? 1 : 8;
}
void rothkoPmsgStage(const char *tag, const char *msg) {
    if (seen == 0) {
        assert(!strcmp(tag,"K70LOCK"));
        assert(!strcmp(msg,short_trace ? "cpu=3 owner=1 ticket8=254" :
                                       "cpu=3 owner=255 ticket8=254"));
    } else {
        assert(seen == 1 && !strcmp(tag,"K70WAIT"));
        if (short_trace) {
            assert(!strcmp(msg,"e=00000020,00000000,00000000,00000000,00000000,00000000,00000000,00000000"));
        } else {
            assert(!strcmp(msg,"e=00000020,00000000,00000000,00000000,00000000,00000000,0ffffff8,00000008"));
        }
    }
    seen++;
}
"""
MAIN = r"""
int main(int argc, char **argv) {
    short_trace = argc > 1 && !strcmp(argv[1], "short");
    int missing = argc > 1 && !short_trace;
    if (missing) vm_kernel_stext = 0;
    rothkoTicketTimeout(short_trace ? 1 : ~0u, 510);
    rothkoTicketTimeout(1, 7);
    assert(seen == (missing ? 1u : 2u));
    assert(walks == (missing ? 0u : 1u));
    return 0;
}
"""


def main():
    added = "\n".join(line[1:] for line in PATCH.read_text().splitlines()
                      if line.startswith("+") and not line.startswith("+++"))
    start = added.index("static unsigned\nrothkoTicketSite")
    helper = added[start:added.index("\n#elif", start)]
    with tempfile.TemporaryDirectory() as work:
        path = Path(work)
        src = path / "timeout.c"
        exe = path / ("timeout.exe" if sys.platform == "win32" else "timeout")
        src.write_text(HEADER + helper + MAIN)
        cc = sys.argv[1:] or ["cc"]
        subprocess.run([*cc, "-std=c11", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
        subprocess.run([exe], check=True)
        subprocess.run([exe, "no-text"], check=True)
        subprocess.run([exe, "short"], check=True)
    print("ticket timeout: owner sentinel, frame bounds, missing text and one-shot logging passed")


if __name__ == "__main__":
    main()

# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run 0070's actual boot policy against mock XNU app/LS operations."""
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[3]
patch = (root / "patches/xnu/ios27/0070-rothko-full-view.patch").read_text()
body = "\n".join(line[1:] for line in patch.split("@@", 2)[2].splitlines()
                 if line.startswith(("+", " ")))
body = body[body.index("/* The upper"):body.index("\t\tint migrate")]
mock = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
static int app_view, err, view_ok, normal, combined, ls, view_calls, copies, moves;
static uint64_t capacity;
static unsigned last_error, native_staged_apps_files;
#define rothkoVarSeed(p,n) capacity
#define rothkoTrace35(name,a,b,c) do { if (strcmp(name, "APPFILES")) last_error = (b); } while (0)
#define rothko_stage_apps(p, s, m, step, full) (*(step) = 2, copies += (full) ? 2 : 1, 0)
#define rothko_ls_rebuild(p, s, m, phase, gen) (*(phase) = 2, moves += (gen), 0)
static bool rothko_app_view_check(void) { ++view_calls; return view_ok; }
static bool PE_parse_boot_argn(const char *key, int *v, int n) {
    assert(n == sizeof(*v));
    if (!strcmp(key,"rothko-full-view")) *v = combined;
    else if (!strcmp(key,"rothko-apps")) *v = normal;
    else { assert(!strcmp(key,"rothko-ls")); *v = ls; }
    return *v != 0;
}
static void run(void) {
    copies = moves = view_calls = 0;
    last_error = 0;
'''
main = r'''
    }
}
int main(void) {
    int sizes[] = {0, 2, 4, 8, 255, 256, 257};
    for (unsigned i = 0; i < sizeof(sizes)/sizeof(sizes[0]); i++) {
        int size = sizes[i];
        capacity = (uint64_t)size << 30;
        for (app_view = 0; app_view <= 1; app_view++)
        for (view_ok = 0; view_ok <= 1; view_ok++)
        for (err = 0; err <= 1; err++)
        for (ls = 0; ls <= 3; ls++)
        for (combined = 0; combined <= 3; combined++)
        for (normal = 0; normal <= 3; normal++) {
            run();
            int which = app_view ? combined : normal;
            int allowed = !err && (!app_view || view_ok);
            int eligible = ((which == 2 && (size == 4 || size == 256)) ||
                            (which == 1 && !app_view && size == 2));
            assert(view_calls == (!err && app_view));
            assert(copies == ((allowed && eligible && !ls) ? which : 0));
            assert(moves == ((allowed && app_view && !combined && ls <= 2) ? ls : 0));
            assert(!moves || !copies);
            if (!err && which && which <= 2 && !copies) assert(last_error == EINVAL);
        }
    }
}
'''
with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp) / "full.c"
    source.write_text(mock + body + main)
    binary = source.with_suffix(".exe")
    subprocess.run([*sys.argv[1:], "-std=c11", "-UNDEBUG", "-fsanitize=undefined",
                    "-fno-sanitize-recover=undefined", str(source), "-o", str(binary)], check=True)
    subprocess.run([binary], check=True)
    print("PASS 0070: view, mount error, capacity, exclusive publication and LS decisions")

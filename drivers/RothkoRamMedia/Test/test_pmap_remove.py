# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the real pmap_remove_options loop on UniXNU's patched ARM64 tree."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
PATCH = ROOT / "patches/xnu/ios27/0080-rothko-pmap-remove-batch.patch"
PMAP = Path("osfmk/arm/pmap/pmap.c")

PREAMBLE = r"""
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
typedef uint64_t vm_map_address_t;
typedef struct test_map { int type; } *pmap_t;
#define PMAP_TYPE_USER 1
#define XNU_TARGET_OS_XR 0
#ifndef __arm64__
#define __arm64__ 1
#endif
#define XNU_MONITOR 0
#define pt_attr_leaf_size(x) (1ULL << ARM_PGSHIFT)
#define pt_attr_twig_size(x) (1ULL << (2 * ARM_PGSHIFT - 3))
#define pt_attr_twig_offmask(x) (pt_attr_twig_size(x) - 1)
static uint64_t cursor, finish, limit, step;
static uint64_t pmap_remove_options_internal(pmap_t p, uint64_t va, uint64_t end, int opts) {
    assert(p && opts == 123 && va == cursor && va < end && end <= finish);
    uint64_t mask = pt_attr_twig_offmask(0);
    uint64_t expected = (va | mask) + 1;
    if (expected > finish) expected = finish;
    if (expected - va > limit) expected = va + limit;
    assert(end == expected);
    cursor = (end - va > step) ? va + step : end;
    return cursor;
}
static void remove_pages(pmap_t pmap, uint64_t start, uint64_t end, int options) {
    uint64_t va;
"""
CHECK = r"""
}
int main(void) {
    const uint64_t leaf = pt_attr_leaf_size(0), twig = pt_attr_twig_size(0);
    const uint64_t lengths[] = {0, 1, 2, 127, 128, 129, 2047, 2048, 2049, 4105};
    for (int user = 0; user <= 1; user++) {
        struct test_map map = {user};
        limit = (EXPECT_CAP && user ? 32 : 128) * leaf;
        for (uint64_t off = 0; off < twig; off += leaf) {
            for (unsigned n = 0; n < sizeof(lengths)/sizeof(*lengths); n++) {
                for (int short_return = 0; short_return <= 1; short_return++) {
                    step = short_return ? 17 * leaf : twig;
                    cursor = 3 * twig + off;
                    finish = cursor + lengths[n] * leaf;
                    remove_pages(&map, cursor, finish, 123);
                    assert(cursor == finish);
                }
            }
        }
    }
    return 0;
}
"""


def run(source, cc, core):
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        p = folder / PMAP
        p.parent.mkdir(parents=True)
        p.write_bytes((source / PMAP).read_bytes())
        if b"XNU_TARGET_OS_XR || defined(__arm64__)" not in p.read_bytes():
            if core is None:
                raise ValueError("supply --core with the UniXNU checkout for pristine XNU")
            common = core / "patches/xnu-12377/arm64-pmap-remove-batch.patch"
            subprocess.run(["git", "apply", "-"], input=common.read_bytes(), cwd=folder, check=True)
        if b"Bound work while preemption is disabled" not in p.read_bytes():
            subprocess.run(["git", "apply", "-"], input=PATCH.read_bytes(), cwd=folder, check=True)
        text = p.read_text(encoding="utf8")
        start = text.index("\n\tva = start;", text.index("\npmap_remove_options(\n"))
        end = text.index("\n\tPMAP_TRACE(2, PMAP_CODE(PMAP__REMOVE) | DBG_FUNC_END", start)
        test = folder / "pmap.c"
        test.write_text(PREAMBLE + text[start:end] + CHECK, encoding="utf8")
        for shift, flags, cap in (
                (14, ["-DROTHKO_24B156"], 1),
                (12, ["-DROTHKO_24B156"], 0),
                (14, ["-DROTHKO_24B156", "-DXNU_FILESET_REFERENCE"], 0),
                (14, [], 0)):
            exe = folder / "check.exe"
            subprocess.run([*cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                            f"-DARM_PGSHIFT={shift}", f"-DEXPECT_CAP={cap}", *flags,
                            str(test), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True, timeout=30)
        print("pmap range, twig boundaries and short returns passed in four configurations")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("cc", nargs="+")
    parser.add_argument("--core", type=Path)
    args = parser.parse_args()
    run(args.source, args.cc, args.core)

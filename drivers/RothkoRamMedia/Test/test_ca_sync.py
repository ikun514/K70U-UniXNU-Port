# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run the 0069 exec block with the XNU argument accounting contract."""
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[3]
patch = (root / "patches/xnu/ios27/0069-rothko-ca-sync.patch").read_text()
policy = "\n".join(line[1:] for line in patch.splitlines() if line.startswith("+") and not line.startswith("+++"))
mock = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
#define DEVELOPMENT 1
#define ROTHKO_BOOT_TRACE 1
#define ROTHKO_24B156 1
#define EXECUTABLE_KEY "executable_path="
#define IMGPF_INTERPRET 1
#define CAST_USER_ADDR_T(x) x
#define UIO_SYSSPACE 1
#define TRUE 1
struct Image {
    const char *ip_strings;
    char *ip_endargv, *ip_strendp;
    int ip_argspace, ip_strspace, ip_envc, ip_flags;
};
static int mode, calls;
static int PE_parse_boot_argn(const char *name, int *value, int size) {
    assert(!strcmp(name,"rothko-ca-sync") && size == sizeof(mode));
    *value = mode;
    return mode >= 0;
}
static int exec_add_user_string(struct Image *p, const char *s, int seg, int count) {
    int n = (int)strlen(s) + 1;
    assert(seg == UIO_SYSSPACE && count);
    if (n > p->ip_argspace || n > p->ip_strspace) return E2BIG;
    memcpy(p->ip_strendp,s,n);
    p->ip_strendp += n; p->ip_strspace -= n; p->ip_argspace -= n;
    return 0;
}
unsigned rothkoTrace35(const char *key, unsigned long long a, unsigned long long b, unsigned long long c) {
    assert(!strcmp(key,"CASYNC") && a == 1 && !b && !c);
    return ++calls;
}
static int run(struct Image *imgp, int new_ptr_size) {
    int error = 0;
'''
main = r'''
bad:
    return error;
}
int main(void) {
    char buf[128] = "X=1";
    const char option[] = "CA_DISABLE_ASYNCHRONOUS=1";
    struct Image p = {EXECUTABLE_KEY "/usr/libexec/backboardd",buf,buf+4,124,124,1,0};
    for (mode=-1; mode<=2; ++mode) if (mode!=1) assert(!run(&p,8));
    mode = 1;
    assert(!run(&p,4));
    p.ip_flags = 1; assert(!run(&p,8)); p.ip_flags = 0;
    const char *path = p.ip_strings;
    p.ip_strings = EXECUTABLE_KEY "/usr/libexec/backboardd-test"; assert(!run(&p,8));
    p.ip_strings = EXECUTABLE_KEY "/Applications/Setup.app/Setup"; assert(!run(&p,8));
    p.ip_strings = path;
    assert(!calls && p.ip_envc == 1 && p.ip_strendp == buf+4);
    struct Image small = p; small.ip_argspace = sizeof(option)+7; assert(run(&small,8)==E2BIG);
    small = p; small.ip_strspace = sizeof(option)-1; assert(run(&small,8)==E2BIG);
    assert(!calls && !run(&p,8) && calls==1 && p.ip_envc==2 && !strcmp(buf+4,option));
    assert(p.ip_argspace == 124-sizeof(option)-8 && p.ip_strspace == 124-sizeof(option));
    assert(!run(&p,8) && calls==1);
    p.ip_strendp[-2]='0';
    assert(!run(&p,8) && calls==1 && p.ip_envc==2 && p.ip_strendp[-2]=='0');
    p.ip_endargv = p.ip_strendp = buf; p.ip_envc = 0;
    assert(!run(&p,8) && calls==2 && p.ip_envc==1 && !strcmp(buf,option));
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    test = Path(tmp) / "ca.c"
    test.write_text(mock + policy + main)
    exe = test.with_suffix(".exe")
    subprocess.run([*sys.argv[1:], "-std=c11", "-UNDEBUG", "-fsanitize=undefined",
                    "-fno-sanitize-recover=undefined", str(test), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    print("PASS 0069 policy selection, env accounting, duplicates and capacity")

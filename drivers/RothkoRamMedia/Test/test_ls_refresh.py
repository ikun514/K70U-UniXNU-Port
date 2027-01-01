# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the actual 0071 LS recovery functions with a mock single Data mount."""
from pathlib import Path
import subprocess
import sys
import tempfile

mock = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int mount_t, proc_t, vnode_t;
typedef uintptr_t user_addr_t;
#define NULLVP 0
#define AT_FDCWD -2
#define VDIR 4
#define VREG 8
#define Z_WAITOK 0
#define kalloc_data(a,b) calloc(1,a)
#define kfree_data(a,b) free(a)
#define VATTR_INIT(a) ((void)0)
#define VATTR_WANTED(a,b) ((void)0)
#define VATTR_IS_SUPPORTED(a,b) 1
#define vnode_put(a) ((void)0)
#define vfs_context_current() 1
#define strlcat(a,b,n) strcat(a,b)
struct vnode_attr { unsigned va_uid, va_gid, va_mode, va_nlink; uint64_t va_data_size; };
struct renameatx_np_args { int fromfd, tofd; user_addr_t from, to; int flags; };
static const char *last="/private/var/db/.rothko-24B156-ls-last";
static const char *prior="/private/var/db/.rothko-24B156-ls-v2";
static const char *leaf="com.apple.LaunchServices-12345678-v2.csstore";
static uint64_t bytes;
static int pilot, marker, backup, old, duplicate, moved, renamed, fail, wrong_node, field;
static const char *destination;
static uint64_t rothkoVarSeed(void *p, unsigned n) { return bytes; }
int rothkoLsPilot(void) {return pilot;}
static int rothko_ls_node(const char *path, mount_t mp, int kind, vnode_t *out) {
    if (kind == VDIR) return 0;
    if (strstr(path,"-apps-full")) return marker ? 0 : ENOENT;
    int id = !strcmp(path,prior) ? 1 : !strcmp(path,last) ? 2 : 3;
    if ((id==1 && !backup) || (id==2 && !old) || strstr(path,"-ls-v1")) return ENOENT;
    if (out) *out=id;
    return 0;
}
static int vnode_getattr(int id, struct vnode_attr *va, int ctx) {
    *va=(struct vnode_attr){501,501,0660,1,10158080};
    if (id==wrong_node) switch (field) {
      case 0: va->va_uid=0; break;
      case 1: va->va_gid=0; break;
      case 2: va->va_mode=0644; break;
      case 3: va->va_nlink=2; break;
      case 4: va->va_data_size=11489280; break;
      default: return EXDEV;
    }
    return 0;
}
static int rothko_ls_list(const char *path, mount_t m, bool dirs, char (*out)[48],
                          unsigned limit, unsigned *n) {
    *n=1;
    strcpy(out[0], dirs ? "one" : leaf);
    if (dirs && duplicate) { *n=2; strcpy(out[1],"two"); }
    return 0;
}
static int copyout(const void *p, uintptr_t q, size_t n) {
    if (fail==1) return EFAULT;
    memcpy((void*)q,p,n); return 0;
}
static int rothko_app_move(int p, uintptr_t s, const char *from, const char *to) {
    assert(strstr(from,leaf) && !strcmp(to,destination));
    ++moved; return fail ? EEXIST : 0;
}
static int renameatx_np(int p, struct renameatx_np_args *r, int32_t *result) {
    assert(!r->flags && strstr((char*)r->from,leaf) && !strcmp((char*)r->to,last));
    ++renamed; return fail ? EIO : 0;
}
'''
main = r'''
static unsigned phase;
static int run(int gen) {
    char buf[0xc00]={0};
    phase=moved=renamed=0;
    return rothko_ls_rebuild(1,(uintptr_t)buf,1,&phase,gen);
}
int main(void) {
    destination=last;
    for (int i=0; i<64; ++i) {
        bytes=(i&1 ? 256ULL : 4ULL)<<30;
        pilot=i&2; marker=i&4; backup=i&8; old=i&16; duplicate=i&32;
        bool ok=(i&15)==15 && !duplicate;
        assert((run(3)==0)==ok);
        assert(moved==(ok && !old) && renamed==(ok && old));
        assert((phase==2)==ok);
    }
    duplicate=0;
    for (wrong_node=1; wrong_node<=3; ++wrong_node)
        for (field=0; field<6; ++field) assert(run(3) && !moved && !renamed);
    wrong_node=0;
    fail=1; assert(run(3)==EFAULT && !renamed);
    fail=2; assert(run(3)==EIO && renamed==1 && phase==6);
    old=0; assert(run(3)==EEXIST && moved==1 && !renamed);
    fail=0; assert(run(2)==0 && phase==3 && !moved && !renamed);
    backup=0; destination=prior; assert(!run(2) && phase==2 && moved==1);
    backup=1; leaf="com.apple.LaunchServices-12345678-v1.csstore";
    assert(run(3)==EINVAL && !moved && !renamed);
    return 0;
}
'''
if __name__ == "__main__":
    # Pass a 0070 XNU tree. Apply 0071 only to a disposable copy of kern_exec.c.
    path = Path("bsd/kern/kern_exec.c")
    patch = Path(__file__).resolve().parents[3] / "patches/xnu/ios27/0071-rothko-ls-refresh.patch"
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        src = root / path
        src.parent.mkdir(parents=True)
        src.write_bytes((Path(sys.argv[1]) / path).read_bytes())
        subprocess.run(["git", "apply", "-"], input=patch.read_bytes().replace(b"\r\n", b"\n"),
                       cwd=root, check=True)
        code = src.read_text()
        start = code.index("static int\nrothko_ls_check_store(")
        end = code.index("static bool\nrothko_app_view_check(", start)
        unit = root / "ls.c"
        unit.write_text(mock + code[start:end] + main)
        binary = root / "ls-test"
        subprocess.run([*sys.argv[2:], "-std=gnu11", "-UNDEBUG", "-fsanitize=undefined",
                        "-fno-sanitize-recover=undefined", str(unit), "-o", str(binary)], check=True)
        subprocess.run([binary], check=True)
        print("PASS 0071: capacity, pilot, marker, prior, rotation, metadata, failures and v2")

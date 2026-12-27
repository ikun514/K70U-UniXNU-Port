#!/usr/bin/env python3
"""Inject F30 512 KiB pmsg-ramoops-0 console/panic/mountroot/exec hooks into stock xnu-work."""
from pathlib import Path
import sys

xnu = Path(sys.argv[1])


def patch_file(rel: str, old_t: str, new_t: str, required: bool = True):
    fp = xnu / rel
    txt = fp.read_text()
    if new_t in txt:
        print(f"F30 hook already applied: {rel}")
        return
    c = txt.count(old_t)
    if c != 1:
        if required:
            raise SystemExit(f"F30 hook anchor mismatch in {rel}: count={c}")
        print(f"F30 optional hook skipped: {rel} count={c}")
        return
    fp.write_text(txt.replace(old_t, new_t, 1))
    print(f"F30 hooked {rel}")


# 1. serial_console.c _cnputc -> mirror every console/panic char to 512 KiB pmsg-ramoops-0
patch_file(
    "osfmk/console/serial_console.c",
    "static inline void\n_cnputc(char c, bool poll)\n{\n\tbool in_debugger = (kernel_debugger_entry_count > 0);",
    "extern void rothkoPmsgPutc(char);\nextern void rothkoPmsgPanicPutc(char);\nstatic inline void\n_cnputc(char c, bool poll)\n{\n\tbool in_debugger = (kernel_debugger_entry_count > 0);\n\tif (in_debugger) rothkoPmsgPanicPutc(c); else rothkoPmsgPutc(c);",
)

# 2. pe_kprintf.c PE_init_kprintf -> override PE_kputc after branch selection
patch_file(
    "pexpert/arm/pe_kprintf.c",
    "\t\tPE_kputc = console_write_unbuffered;\n\t}\n}",
    "\t\tPE_kputc = console_write_unbuffered;\n\t}\n\textern void rothkoPmsgPutc(char);\n\tPE_kputc = rothkoPmsgPutc;\n}",
)

# 3. bsd_init.c vfs_mountroot enter / ok / err
patch_file(
    "bsd/kern/bsd_init.c",
    "\t\tif (0 == (err = vfs_mountroot())) {",
    "\t\t{ extern void rothkoPmsgStage(const char *, const char *); rothkoPmsgStage(\"MOUNT_ENTER\", 0); }\n\t\tif (0 == (err = vfs_mountroot())) {\n\t\t\t{ extern void rothkoPmsgStage(const char *, const char *); rothkoPmsgStage(\"MOUNT_OK\", 0); }",
)
patch_file(
    "bsd/kern/bsd_init.c",
    "\t\trootdevice[0] = '\\0';",
    "\t\t{ extern void rothkoPmsgProc(const char *, int, const char *, int); rothkoPmsgProc(\"MOUNT_ERR\", err, rootdevice, err); }\n\t\trootdevice[0] = '\\0';",
)

# 4. kern_exec.c load_init_program & load_machfile
patch_file(
    "bsd/kern/kern_exec.c",
    "load_init_program(proc_t p)\n{",
    "load_init_program(proc_t p)\n{\n\t{ extern void rothkoPmsgStage(const char *, const char *); rothkoPmsgStage(\"INIT_PROG\", 0); }",
)
patch_file(
    "bsd/kern/kern_exec.c",
    "\tlret = load_machfile(imgp, mach_header, thread, &map, &load_result);",
    "\t{ extern void rothkoPmsgProc(const char *, int, const char *, int); rothkoPmsgProc(\"EXEC_LOAD\", proc_getpid(p), p->p_name, 0); }\n\tlret = load_machfile(imgp, mach_header, thread, &map, &load_result);\n\t{ extern void rothkoPmsgProc(const char *, int, const char *, int); rothkoPmsgProc(\"EXEC_DONE\", proc_getpid(p), p->p_name, lret); }",
)

# 5. kern_exit.c exit reason
patch_file(
    "bsd/kern/kern_exit.c",
    "\tif (p->p_crash_behavior != 0 || p == initproc) {",
    "\t{ extern void rothkoPmsgProc(const char *, int, const char *, int); rothkoPmsgProc(\"EXIT\", proc_getpid(p), p->p_name, rv); }\n\tif (p->p_crash_behavior != 0 || p == initproc) {",
)

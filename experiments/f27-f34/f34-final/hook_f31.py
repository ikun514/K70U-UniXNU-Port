#!/usr/bin/env python3
"""F31 hooks: panic string capture + post-MOUNT_OK trace + strictly-readonly APFS rootauth allow."""
from pathlib import Path
import sys

xnu = Path(sys.argv[1])


def patch(rel: str, old: str, new: str, required: bool = True):
    fp = xnu / rel
    t = fp.read_text()
    if new in t:
        print(f"already hooked {rel}")
        return
    if t.count(old) != 1:
        if required:
            raise SystemExit(f"anchor mismatch in {rel}: count={t.count(old)}")
        print(f"optional hook skipped {rel}: count={t.count(old)}")
        return
    fp.write_text(t.replace(old, new, 1))
    print(f"hooked {rel}")


# 1. panic() formatted string -> pmsg-ramoops-0
patch(
    "osfmk/kern/debug.c",
    "void\npanic(const char *str, ...)\n{\n\tva_list panic_str_args;\n\n\tva_start(panic_str_args, str);",
    "void\npanic(const char *str, ...)\n{\n\tva_list panic_str_args;\n\n\tva_start(panic_str_args, str);\n"
    "\t{\n\t\textern void rothkoPmsgStage(const char *, const char *);\n"
    "\t\tstatic char f31_pbuf[384];\n\t\tva_list f31_va;\n\t\tva_copy(f31_va, panic_str_args);\n"
    "\t\tvsnprintf(f31_pbuf, sizeof(f31_pbuf), str ? str : \"(null)\", f31_va);\n"
    "\t\tva_end(f31_va);\n\t\trothkoPmsgStage(\"PANIC\", f31_pbuf);\n\t}",
)

# 2. panic_with_data() formatted string -> pmsg-ramoops-0
patch(
    "osfmk/kern/debug.c",
    "va_start(panic_str_args, str);\n\tpanic_trap_to_debugger(str, &panic_str_args, 0, NULL, (debugger_options_mask & ~DEBUGGER_INTERNAL_OPTIONS_MASK),",
    "va_start(panic_str_args, str);\n"
    "\t{\n\t\textern void rothkoPmsgStage(const char *, const char *);\n"
    "\t\tstatic char f31_pdbuf[384];\n\t\tva_list f31_va;\n\t\tva_copy(f31_va, panic_str_args);\n"
    "\t\tvsnprintf(f31_pdbuf, sizeof(f31_pdbuf), str ? str : \"(null)\", f31_va);\n"
    "\t\tva_end(f31_va);\n\t\trothkoPmsgStage(\"PANICD\", f31_pdbuf);\n\t}\n"
    "\tpanic_trap_to_debugger(str, &panic_str_args, 0, NULL, (debugger_options_mask & ~DEBUGGER_INTERNAL_OPTIONS_MASK),",
    required=False,
)

# 3. bsd_init.c milestones between MOUNT_OK and bsdinit_task
patch(
    "bsd/kern/bsd_init.c",
    "\tset_rootvnode(init_rootvnode);",
    "\tset_rootvnode(init_rootvnode);\n\t{ extern void rothkoPmsgStage(const char *, const char *); rothkoPmsgStage(\"VFS_ROOT_OK\", 0); }",
)
patch(
    "bsd/kern/bsd_init.c",
    "\t\t\tif (autherr && !owner_authorized) {\n\t\t\t\tpanic(\"rootvp not authenticated after mounting\");\n\t\t\t}",
    "\t\t\t{\n"
    "\t\t\t\textern void rothkoPmsgProc(const char *, int, const char *, int);\n"
    "\t\t\t\textern void rothkoPmsgStage(const char *, const char *);\n"
    "\t\t\t\tmount_t rm = vnode_mount(rootvnode);\n"
    "\t\t\t\tint ro = (vfs_flags(rm) & MNT_RDONLY) != 0;\n"
    "\t\t\t\tconst char *ft = vfs_statfs(rm)->f_fstypename;\n"
    "\t\t\t\trothkoPmsgProc(\"ROOTAUTH\", ro, ft, autherr);\n"
    "\t\t\t\tif (autherr && !owner_authorized && ro && !strcmp(ft, \"apfs\")) {\n"
    "\t\t\t\t\trothkoPmsgStage(\"ROOTAUTH_RO_ALLOW\", 0);\n"
    "\t\t\t\t\towner_authorized = 1;\n"
    "\t\t\t\t}\n"
    "\t\t\t}\n"
    "\t\t\tif (autherr && !owner_authorized) {\n\t\t\t\tpanic(\"rootvp not authenticated after mounting\");\n\t\t\t}",
)
patch(
    "bsd/kern/bsd_init.c",
    "\t\tdevfs_kernel_mount(mounthere);",
    "\t\tdevfs_kernel_mount(mounthere);\n\t\t{ extern void rothkoPmsgStage(const char *, const char *); rothkoPmsgStage(\"DEVFS_OK\", 0); }",
)
patch(
    "bsd/kern/bsd_init.c",
    "\tbsd_utaskbootstrap();",
    "\tbsd_utaskbootstrap();\n\t{ extern void rothkoPmsgStage(const char *, const char *); rothkoPmsgStage(\"UTASK_OK\", 0); }",
)
patch(
    "bsd/kern/bsd_init.c",
    "\tprocess_name(\"init\", p);",
    "\tprocess_name(\"init\", p);\n\t{ extern void rothkoPmsgStage(const char *, const char *); rothkoPmsgStage(\"BSDINIT_TASK\", 0); }",
)

# 4. kern_exec.c: trace init path attempt
patch(
    "bsd/kern/kern_exec.c",
    "load_init_program_at_path(proc_t p, user_addr_t scratch_addr, const char* path)\n{",
    "load_init_program_at_path(proc_t p, user_addr_t scratch_addr, const char* path)\n{\n"
    "\t{ extern void rothkoPmsgStage(const char *, const char *); rothkoPmsgStage(\"INIT_PATH\", path); }",
    required=False,
)

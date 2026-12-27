#!/usr/bin/env python3
"""F32 hooks: panic_with_options + CRIT_EXIT detail + SystemOS MNT_UNION mount + dyld_flags."""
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


# 1. panic_with_options() formatted string -> pmsg-ramoops-0
patch(
    "osfmk/kern/debug.c",
    "panic_with_options(unsigned int reason, void *ctx, uint64_t debugger_options_mask, const char *str, ...)\n{\n\tva_list panic_str_args;",
    "panic_with_options(unsigned int reason, void *ctx, uint64_t debugger_options_mask, const char *str, ...)\n{\n\tva_list panic_str_args;\n"
    "\t{\n\t\textern void rothkoPmsgStage(const char *, const char *);\n"
    "\t\tstatic char f32_pobuf[384];\n\t\tva_list f32_va;\n\t\tva_start(f32_va, str);\n"
    "\t\tvsnprintf(f32_pobuf, sizeof(f32_pobuf), str ? str : \"(null)\", f32_va);\n"
    "\t\tva_end(f32_va);\n\t\trothkoPmsgStage(\"PANICO\", f32_pobuf);\n\t}",
)

# 2. proc_handle_critical_exit(): log full reason BEFORE sync()!
patch(
    "bsd/kern/kern_exit.c",
    "\tproc_crash_coredump(p);",
    "\t{\n"
    "\t\textern void rothkoPmsgStage(const char *, const char *);\n"
    "\t\textern void rothkoPmsgProc(const char *, int, const char *, int);\n"
    "\t\tstatic char f32_ex[384];\n"
    "\t\tif (p->p_exit_reason == OS_REASON_NULL) {\n"
    "\t\t\tsnprintf(f32_ex, sizeof(f32_ex), \"%s sig=%d status=%d cs=%d\", prefix_str, WTERMSIG(rv), WEXITSTATUS(rv), (proc_getcsflags(p) & CS_KILLED) ? 1 : 0);\n"
    "\t\t} else {\n"
    "\t\t\tsnprintf(f32_ex, sizeof(f32_ex), \"%s ns=%d sub=0x%llx cs=%d desc=%s\", prefix_str, p->p_exit_reason->osr_namespace, (unsigned long long)p->p_exit_reason->osr_code, (proc_getcsflags(p) & CS_KILLED) ? 1 : 0, exit_reason_desc ? exit_reason_desc : \"none\");\n"
    "\t\t}\n"
    "\t\trothkoPmsgStage(\"CRIT_EXIT\", f32_ex);\n"
    "\t}\n"
    "\tproc_crash_coredump(p);",
)

# 3. kern_exec.c: trace load_init_program_at_path()
patch(
    "bsd/kern/kern_exec.c",
    "load_init_program_at_path(proc_t p, user_addr_t scratch_addr, const char* path, user_addr_t envp)\n{",
    "load_init_program_at_path(proc_t p, user_addr_t scratch_addr, const char* path, user_addr_t envp)\n{\n"
    "\t{ extern void rothkoPmsgStage(const char *, const char *); rothkoPmsgStage(\"INIT_PATH\", path); }",
)

# 4. kern_exec.c: union-mount SystemOS read-only at "/" + set dyld_flags |= 8!
union_code = r"""	/* F32_SYS_UNION */
	{
		extern const char *rothkoSystemOsDev(void);
		extern void rothkoPmsgStage(const char *, const char *);
		extern void rothkoPmsgProc(const char *, int, const char *, int);
		extern void commpage_update_dyld_flags(uint64_t);
		const char *sysdev = 0;
		for (int w = 0; w < 200; ++w) {
			sysdev = rothkoSystemOsDev();
			if (sysdev && sysdev[0]) break;
			IOSleep(10);
		}
		if (!sysdev || !sysdev[0]) {
			rothkoPmsgStage("SYS_MOUNT_NODEV", 0);
		} else {
			rothkoPmsgStage("SYS_MOUNT_TRY", sysdev);
			user64_addr_t spec = (user_addr_t)scratch_addr + 0x160;
			uint8_t mdata[0x150] = {0};
			uint64_t mflags = MNT_RDONLY;
			uint16_t mmode = 1;
			uint32_t anon = 99;
			memcpy(mdata, &spec, sizeof(spec));
			memcpy(mdata + 8, &mflags, sizeof(mflags));
			memcpy(mdata + 16, &mmode, sizeof(mmode));
			memcpy(mdata + 0x144, &anon, sizeof(anon));
			memcpy(mdata + 0x148, &anon, sizeof(anon));
			struct mount_args req = {
				.type = (user_addr_t)scratch_addr + 0x100,
				.path = (user_addr_t)scratch_addr + 0x120,
				.flags = (int)(MNT_RDONLY | MNT_UNION),
				.data = (user_addr_t)scratch_addr + 0x200,
			};
			int32_t mres = 0;
			int merr = copyout("apfs", req.type, 5);
			if (!merr) merr = copyout("/", req.path, 2);
			if (!merr) merr = copyout(sysdev, spec, strlen(sysdev) + 1);
			if (!merr) merr = copyout(mdata, req.data, sizeof(mdata));
			if (!merr) merr = mount(p, &req, &mres);
			if (merr) {
				rothkoPmsgProc("SYS_MOUNT_ERR", merr, sysdev, mres);
			} else {
				rothkoPmsgStage("SYS_MOUNT_OK", sysdev);
				dyld_flags |= UINT64_C(8);
				commpage_update_dyld_flags(dyld_flags);
				rothkoPmsgStage("DYLD_FLAGS_8", 0);
			}
		}
	}
"""

ke = (xnu / "bsd/kern/kern_exec.c").read_text()
if "/* F32_SYS_UNION */" not in ke:
    anchor = "\tuser_addr_t init_envp = USER_ADDR_NULL;"
    assert ke.count(anchor) == 1, "init_envp anchor mismatch"
    ke = ke.replace(anchor, anchor + "\n" + union_code, 1)
    (xnu / "bsd/kern/kern_exec.c").write_text(ke)
    print("hooked bsd/kern/kern_exec.c (F32_SYS_UNION)")

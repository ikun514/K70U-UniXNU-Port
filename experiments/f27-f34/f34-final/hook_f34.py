#!/usr/bin/env python3
"""F34: trace INIT_RET, EXEC_ENTRY, PROC_SIG, UABORT, UBRK, and EXIT_CALLER."""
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


# 1. EXIT_DET: add caller RA, p_lflag, p_flag, p_csflags, and p_name
patch(
    "bsd/kern/kern_exit.c",
    'snprintf(f33_pe, sizeof(f33_pe), "pid=%d %s rv=0x%x sig=%d st=%d cs=%d ns=%d sub=0x%llx d=%s",',
    'snprintf(f33_pe, sizeof(f33_pe), "ra=0x%lx pid=%d %s rv=0x%x lf=0x%x sig=%d st=%d cs=%d ns=%d sub=0x%llx d=%s", (unsigned long)__builtin_return_address(0),',
)
patch(
    "bsd/kern/kern_exit.c",
    'proc_getpid(p), p->p_name, rv, WTERMSIG(rv), WEXITSTATUS(rv),',
    'proc_getpid(p), p->p_name, rv, p->p_lflag, WTERMSIG(rv), WEXITSTATUS(rv),',
)

# 2. kern_exec.c: log load_init_program_at_path return error, process_signature error, and entry_point
patch(
    "bsd/kern/kern_exec.c",
    "error = load_init_program_at_path(p, (user_addr_t)scratch_addr, init_programs[i], init_envp);",
    "error = load_init_program_at_path(p, (user_addr_t)scratch_addr, init_programs[i], init_envp);\n\t\t{ extern void rothkoPmsgProc(const char *, int, const char *, int); rothkoPmsgProc(\"INIT_RET\", proc_getpid(p), init_programs[i], error); }",
)
patch(
    "bsd/kern/kern_exec.c",
    "\t\terror = proc_process_signature(p, &signature_failure_reason);",
    "\t\terror = proc_process_signature(p, &signature_failure_reason);\n\t\t{ extern void rothkoPmsgProc(const char *, int, const char *, int); rothkoPmsgProc(\"PROC_SIG\", proc_getpid(p), p->p_name, error); }",
    required=False,
)
patch(
    "bsd/kern/kern_exec.c",
    '{ extern void rothkoPmsgProc(const char *, int, const char *, int); rothkoPmsgProc("EXEC_DONE", proc_getpid(p), p->p_name, lret); }',
    '{ extern void rothkoPmsgStage(const char *, const char *); static char f34_e[128]; snprintf(f34_e, sizeof(f34_e), "pid=%d lret=%d entry=0x%llx sp=0x%llx", proc_getpid(p), lret, (unsigned long long)load_result.entry_point, (unsigned long long)load_result.user_stack); rothkoPmsgStage("EXEC_DONE", f34_e); }',
)

# 3. Also print BSD exec_mach_imgact error at exit of exec_mach_imgact? Hook `error = load_return_to_errno`
patch(
    "bsd/kern/kern_exec.c",
    "\t\terror = load_return_to_errno(lret);",
    "\t\terror = load_return_to_errno(lret);\n\t\t{ extern void rothkoPmsgProc(const char *, int, const char *, int); rothkoPmsgProc(\"MACHO_ERR\", lret, p->p_name, error); }",
    required=False,
)

# 4. sleh.c: log first 4 user aborts & breakpoints (PC, ESR, FAR)
patch(
    "osfmk/arm64/sleh.c",
    "handle_user_breakpoint(arm_saved_state_t *state, uint64_t esr __unused)\n{",
    "handle_user_breakpoint(arm_saved_state_t *state, uint64_t esr __unused)\n{\n"
    "\t{ static int f34_ub; if (f34_ub < 4) { ++f34_ub; extern void rothkoPmsgStage(const char *, const char *); static char b[128]; snprintf(b, sizeof(b), \"pc=0x%llx esr=0x%llx\", (unsigned long long)get_saved_state_pc(state), (unsigned long long)esr); rothkoPmsgStage(\"UBRK\", b); } }",
    required=False,
)
sleh = (xnu / "osfmk/arm64/sleh.c").read_text()
if "/* F34_UABORT */" not in sleh:
    a = "handle_user_abort(arm_saved_state_t *state, uint64_t esr, vm_offset_t fault_addr,"
    idx = sleh.find(a)
    if idx >= 0:
        brace = sleh.find("{\n", idx)
        if brace >= 0:
            inj = "\n\t/* F34_UABORT */ { static int f34_ua; if (f34_ua < 4) { ++f34_ua; extern void rothkoPmsgStage(const char *, const char *); static char b[128]; snprintf(b, sizeof(b), \"pc=0x%llx esr=0x%llx far=0x%llx\", (unsigned long long)get_saved_state_pc(state), (unsigned long long)esr, (unsigned long long)fault_addr); rothkoPmsgStage(\"UABORT\", b); } }"
            sleh = sleh[:brace+1] + inj + sleh[brace+1:]
            (xnu / "osfmk/arm64/sleh.c").write_text(sleh)
            print("hooked osfmk/arm64/sleh.c (F34_UABORT)")

# 5. Also log syscall exit() directly from bsd/kern/kern_exit.c exit()!
ke = (xnu / "bsd/kern/kern_exit.c").read_text()
if "/* F34_SYSEXIT */" not in ke:
    a = "exit(proc_t p, struct exit_args *uap, int32_t *retval)\n{"
    if ke.count(a) == 1:
        ke = ke.replace(a, a + '\n\t/* F34_SYSEXIT */ { extern void rothkoPmsgProc(const char *, int, const char *, int); rothkoPmsgProc("SYSEXIT", proc_getpid(p), p->p_name, uap->rval); }', 1)
        (xnu / "bsd/kern/kern_exit.c").write_text(ke)
        print("hooked bsd/kern/kern_exit.c (F34_SYSEXIT)")
    else:
        print("note: exit() anchor count=", ke.count(a))

// SPDX-License-Identifier: BSD-2-Clause-Patent
// DEVELOPMENT only. No pathnames, userspace buffers or syscall arguments.
extern "C" void rothkoPmsgStage(const char *, const char *);

namespace {
using Word = unsigned long long;
static unsigned faults, calls, resumes, failures, events;

static unsigned next(unsigned &counter)
{
    return __atomic_add_fetch(&counter, 1U, __ATOMIC_RELAXED);
}

static bool same(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static char *hex(char *p, Word word)
{
    *p++ = '0';
    *p++ = 'x';
    unsigned shift = 60;
    while (shift && !(word >> shift)) shift -= 4;
    for (;;) {
        *p++ = "0123456789abcdef"[(word >> shift) & 15];
        if (!shift) return p;
        shift -= 4;
    }
}
} // namespace

extern "C" unsigned rothkoTrace35(const char *kind, Word a, Word b, Word c)
{
    unsigned ticket = 0;
    if (same(kind, "FAULT")) {
        ticket = next(faults);
        if (ticket > 32 && ticket != 128 && ticket != 512 && ticket != 2048) return 0;
    } else if (same(kind, "CALL")) {
        ticket = next(calls);
        if (ticket > 128 && ticket != 512 && ticket != 2048) return 0;
    } else if (same(kind, "RESUME")) {
        if (next(resumes) > 32) return 0;
    } else if (same(kind, "FAIL") || same(kind, "BREAK")) {
        if (next(failures) > 16) return 0;
    } else if (!same(kind, "RESULT") && !same(kind, "RETURN")) {
        if (next(events) > 64) return 0;
    }
    // Four hexadecimal fields. Only CALL/FAULT issue tickets. RETURN/RESULT
    // carry the corresponding request ticket in field a, even across sleeps.
    char line[4 * 19];
    char *p = hex(line, ticket);
    const Word values[] = {a, b, c};
    for (Word value : values) {
        *p++ = ' ';
        p = hex(p, value);
    }
    *p = 0;
    rothkoPmsgStage(kind, line);
    return ticket;
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
// Run in Android userspace. Only this thread's CPU affinity is changed.
#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <sys/auxv.h>
#include <time.h>

static unsigned long ticks(void) {
    unsigned long value;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(value) :: "memory");
    return value;
}

int main(void) {
    unsigned long caps = getauxval(AT_HWCAP);
    printf("Android page=%lu PACA=%d PACG=%d\n", getauxval(AT_PAGESZ),
           !!(caps & HWCAP_PACA), !!(caps & HWCAP_PACG));
    unsigned checked = 0;
    for (unsigned i = 0; i < 8; ++i) {
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(i, &set);
        if (sched_setaffinity(0, sizeof(set), &set) || sched_getcpu() != (int)i) {
            printf("cpu%u unavailable\n", i);
            continue;
        }
        unsigned long hz;
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
        struct timespec pause = { .tv_nsec = 20000000 };
        unsigned long before = ticks();
        if (nanosleep(&pause, NULL)) return 2;
        unsigned long after = ticks();
        printf("cpu%u CNTFRQ=%lu ticks=%lu\n", i, hz, after - before);
        if (hz == 13000000 && after > before && sched_getcpu() == (int)i) ++checked;
    }
    printf("13 MHz with advancing counter: %u/8\n", checked);
    return checked != 8;
}

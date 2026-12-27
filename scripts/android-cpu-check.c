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

int main(int argc, char **argv) {
    unsigned first = 0, end = 8;
    if (argc == 2 && argv[1][0] >= '0' && argv[1][0] <= '7' && !argv[1][1]) {
        first = argv[1][0] - '0';
        end = first + 1;
    } else if (argc != 1) {
        fprintf(stderr, "Usage: %s [0-7]\n", argv[0]);
        return 2;
    }
    unsigned long caps = getauxval(AT_HWCAP);
    printf("Android page=%lu PACA=%d PACG=%d\n", getauxval(AT_PAGESZ),
           !!(caps & HWCAP_PACA), !!(caps & HWCAP_PACG));
    unsigned checked = 0;
    for (unsigned i = first; i < end; ++i) {
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(i, &set);
        if (sched_setaffinity(0, sizeof(set), &set)) {
            perror("sched_setaffinity");
            printf("cpu%u affinity request failed\n", i);
            continue;
        }
        cpu_set_t allowed;
        if (sched_getaffinity(0, sizeof(allowed), &allowed)) {
            perror("sched_getaffinity");
            return 2;
        }
        // A successful affinity request does not establish actual placement.
        int initial = sched_getcpu();
        struct timespec settle = { .tv_nsec = 5000000 };
        if (nanosleep(&settle, NULL)) return 2;
        int current = sched_getcpu();
        printf("cpu%u allowed=%d count=%d initial=%d settled=%d\n", i,
               !!CPU_ISSET(i, &allowed), CPU_COUNT(&allowed), initial, current);
        if (current != (int)i || !CPU_ISSET(i, &allowed) || CPU_COUNT(&allowed) != 1) {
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
    printf("13 MHz with advancing counter: %u/%u\n", checked, end - first);
    return checked != end - first;
}

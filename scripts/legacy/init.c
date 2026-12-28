// SPDX-License-Identifier: BSD-2-Clause-Patent
// K70U lab PID 1. No storage mounts, block devices or slot control.
#define AT_FDCWD (-100)
static long call(long n, long a, long b, long c, long d, long e) {
    register long x0 asm("x0") = a, x1 asm("x1") = b, x2 asm("x2") = c;
    register long x3 asm("x3") = d, x4 asm("x4") = e, x8 asm("x8") = n;
    asm volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x4),
                 "r"(x8) : "memory", "cc");
    return x0;
}

static char data[8192];
static char line[] = "<2>K70U-ENTRY " LAB_TAG " missing!\n";

static int read_marker(const char *path) {
    static const char prefix[] = "k70u.xnu=" LAB_TAG ":";
    long fd = call(56, AT_FDCWD, (long)path, 0, 0, 0);
    if (fd < 0) return 0;
    long n = call(63, fd, (long)data, sizeof(data), 0, 0);
    call(57, fd, 0, 0, 0, 0);
    if (n <= 0 || n == sizeof(data)) return 0;
    long found = -1;
    for (long i = 0; i + 24 <= n; i++) {
        if (i && data[i-1] != ' ') continue;
        int j = 0;
        while (j < 16 && data[i+j] == prefix[j]) j++;
        if (j != 16) continue;
        if (found >= 0) return 0;
        if (i+24 < n && data[i+24] > ' ') return 0;
        found = i+16;
    }
    if (found < 0) return 0;
    for (int i = 0; i < 8; i++) {
        char c = data[found+i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '!')) return 0;
    }
    for (int i = 0; i < 8; i++) line[sizeof(line)-10+i] = data[found+i];
    return 1;
}

static void publish(const char *node, long dev) {
    if (call(33, AT_FDCWD, (long)node, 0020600, dev, 0) != 0) return;
    long out = call(56, AT_FDCWD, (long)node, 1, 0, 0);
    if (out >= 0) {
        call(64, out, (long)line, sizeof(line)-1, 0, 0);
        call(57, out, 0, 0, 0, 0);
    }
}

static void pmsg(void) {
    long fd = call(56, AT_FDCWD, (long)"/sys/class/pmsg/pmsg0/dev", 0, 0, 0);
    if (fd < 0) return;
    long bytes = call(63, fd, (long)data, 10, 0, 0);
    call(57, fd, 0, 0, 0, 0);
    if (bytes < 4 || bytes > 7 || data[bytes-3] != ':' ||
        data[bytes-2] != '0' || data[bytes-1] != '\n') return;
    long major = 0;
    for (long i = 0; i < bytes-3; i++) {
        if (data[i] < '0' || data[i] > '9') return;
        major = major * 10 + data[i] - '0';
    }
    if (major > 0 && major < 4096) publish("/lab-pmsg", major << 8);
}

void _start(void) {
    if (call(172, 0, 0, 0, 0, 0) != 1) {
        call(94, 1, 0, 0, 0, 0);
        __builtin_unreachable();
    }
    call(34, AT_FDCWD, (long)"/proc", 0555, 0, 0);
    call(34, AT_FDCWD, (long)"/sys", 0555, 0, 0);
    call(40, (long)"proc", (long)"/proc", (long)"proc", 14, 0);
    call(40, (long)"sysfs", (long)"/sys", (long)"sysfs", 14, 0);
    if (!read_marker("/k70u-entry") &&
        !read_marker("/sys/firmware/devicetree/base/chosen/bootargs"))
        read_marker("/proc/cmdline");
    // Linux major 1 minor 11 is kmsg. The node lives only in the initramfs.
    publish("/lab-kmsg", 0x10b);
    pmsg();
    const long delay[2] = {1, 0};
    for (;;) {
        call(101, (long)delay, 0, 0, 0, 0);
        call(142, 0xfee1dead, 672274793, 0xa1b2c3d4, (long)"bootloader", 0);
    }
}

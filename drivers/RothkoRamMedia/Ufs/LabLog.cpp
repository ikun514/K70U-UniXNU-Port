// SPDX-License-Identifier: BSD-2-Clause-Patent
// Full 512 KiB reserved pmsg-ramoops-0 logger (0x480f0000..0x48170000).
#include <mach/mach_types.h>
#include <stdint.h>
#include "LabLog.h"

extern "C" vm_offset_t ml_io_map(vm_offset_t, vm_size_t);

static constexpr uint32_t kPmsgPhys = 0x480f0000U;
static constexpr uint32_t kPmsgBytes = 0x80000U;       // 512 KiB from kernel cmdline
static constexpr uint32_t kPmsgCap = kPmsgBytes - 12; // sig + start + size
static constexpr uint32_t kConsoleCap = kPmsgCap - 32 * 1024; // reserve 32 KiB for marks/panic

static volatile uint32_t *gHeader;
static unsigned gBusy;
static unsigned gInited;

static inline bool acquireSpin(bool force)
{
    for (unsigned i = 0; i < 65536; ++i) {
        if (!__atomic_exchange_n(&gBusy, 1u, __ATOMIC_ACQUIRE)) return true;
        if (force && i > 4096) return false; // write unlocked on panic deadlock
    }
    return false;
}

static void writeBytes(const char *s, uint32_t len, uint32_t cap, bool force)
{
    if (!gHeader || !s || !len) return;
    const bool locked = acquireSpin(force);
    if (!locked && !force) return;
    if (gHeader[0] == 0x43474244U) {
        uint32_t tail = gHeader[1];
        if (tail == gHeader[2] && tail < cap) {
            uint32_t avail = cap - tail;
            if (len > avail) len = avail;
            volatile uint8_t *out = reinterpret_cast<volatile uint8_t *>(gHeader + 3) + tail;
            for (uint32_t i = 0; i < len; ++i) out[i] = static_cast<uint8_t>(s[i]);
            __asm__ volatile("dsb sy" ::: "memory");
            gHeader[1] = tail + len;
            gHeader[2] = tail + len;
            __asm__ volatile("dsb sy" ::: "memory");
        }
    }
    if (locked) __atomic_store_n(&gBusy, 0u, __ATOMIC_RELEASE);
}

extern "C" void rothkoMapLabLog(void)
{
    if (__atomic_exchange_n(&gInited, 1u, __ATOMIC_ACQUIRE)) return;
    gHeader = reinterpret_cast<volatile uint32_t *>(ml_io_map(kPmsgPhys, kPmsgBytes));
}

extern "C" void rothkoAppendLabRecord(const char *record)
{
    writeBytes(record, 16, kPmsgCap, false);
}

extern "C" void rothkoHex32(const char tag3[3], uint32_t val)
{
    static const char d[] = "0123456789abcdef";
    char buf[16] = {ROTHKO_UFS_HEX_TAG,':',tag3[0],tag3[1],tag3[2],'0','0','0','0','0','0','0','0','\n'};
    for (int i = 7; i >= 0; --i) {
        buf[7 + i] = d[val & 0xFU];
        val >>= 4;
    }
    writeBytes(buf, 16, kPmsgCap, false);
}

extern "C" void rothkoPmsgPutc(char c)
{
    if (!gHeader || c == '\r' || c == '\0') return;
    writeBytes(&c, 1, kConsoleCap, false);
}

extern "C" void rothkoPmsgPanicPutc(char c)
{
    if (!gHeader || c == '\r' || c == '\0') return;
    writeBytes(&c, 1, kPmsgCap, true);
}

extern "C" void rothkoPmsgStr(const char *s)
{
    if (!gHeader || !s) return;
    uint32_t n = 0;
    while (s[n] && n < 512) ++n;
    writeBytes(s, n, kPmsgCap, true);
}

extern "C" void rothkoPmsgStage(const char *tag, const char *detail)
{
    if (!gHeader) return;
    char buf[192];
    uint32_t n = 0;
    auto push = [&](const char *p) {
        if (!p) return;
        while (*p && n < sizeof(buf) - 2) buf[n++] = *p++;
    };
    push("[S]"); push(tag);
    if (detail) { push(": "); push(detail); }
    buf[n++] = '\n';
    writeBytes(buf, n, kPmsgCap, true);
}

extern "C" void rothkoPmsgProc(const char *tag, int pid, const char *name, int code)
{
    if (!gHeader) return;
    char buf[128];
    uint32_t n = 0;
    auto push = [&](const char *p) {
        if (!p) return;
        while (*p && n < sizeof(buf) - 24) buf[n++] = *p++;
    };
    auto pushInt = [&](int v) {
        if (v < 0) { buf[n++] = '-'; v = -v; }
        char tmp[16]; int k = 0;
        if (v == 0) tmp[k++] = '0';
        while (v > 0) { tmp[k++] = char('0' + (v % 10)); v /= 10; }
        while (k--) buf[n++] = tmp[k];
    };
    push("[P]"); push(tag); push(" pid="); pushInt(pid);
    push(" "); push(name ? name : "?"); push(" code="); pushInt(code);
    buf[n++] = '\n';
    writeBytes(buf, n, kPmsgCap, true);
}

#if ROTHKO_UFS_TRACE
#include <kern/clock.h>
static uint64_t rothkoTraceUsec()
{
    uint64_t ns;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000;
}

extern "C" unsigned rothkoTrace35(const char *, unsigned long long, unsigned long long, unsigned long long);

// rothko DT watchdog@1c00b000 (mt6989-wdt, mt6589-wdt). Match the
// shipping mtk_wdt_ping. Never change mode, length or reset configuration.
// PID 1 can service the cache window only on a new numbered header.
// After the last header, permit up to three additional reloads on positive
// kevent_id results or successful PID 1 spawn returns, all within 45 seconds of the final cache reload.
static volatile uint32_t *cacheWdt;
static uint64_t finalHeader;
static unsigned watchdogBusy;
static void serviceCacheWatchdog(unsigned part)
{
    auto &wdt = cacheWdt;
    static unsigned highest;
    static uint64_t start;
    const uint64_t now = rothkoTraceUsec();
    if (!part || part > 81 || part <= highest) return;
    if (!highest) {
        start = now;
#if defined(__aarch64__)
        uint64_t tcr;
        __asm__ volatile("mrs %0, tcr_el1" : "=r"(tcr));
        rothkoTrace35("VMABI", 64 - (tcr & 63), 64 - ((tcr >> 16) & 63), (tcr >> 14) & 3);
#endif
        wdt = reinterpret_cast<volatile uint32_t *>(ml_io_map(0x1c00b000, 0x100));
        rothkoTrace35("WDT", wdt ? wdt[0] : 0, wdt ? wdt[1] : 0, now);
    }
    highest = part;
    if (!wdt || now - start > 120000000) return;
    const uint32_t mode = wdt[0], length = wdt[1];
    if (!(mode & 1) || mode == 0xffffffffU || !(length & 0xffe0) || length == 0xffffffffU) return;
    wdt[2] = 0x1971;
    __asm__ volatile("dsb sy" ::: "memory");
    if (part == 81) finalHeader = now;
    rothkoTrace35("RELOAD", part, mode, now);
}

static void rothkoCacheProgress(unsigned part)
{
    if (__atomic_exchange_n(&watchdogBusy, 1u, __ATOMIC_ACQUIRE)) return;
    serviceCacheWatchdog(part);
    __atomic_store_n(&watchdogBusy, 0u, __ATOMIC_RELEASE);
}

static void rothkoEventProgress(unsigned call)
{
    static unsigned reloads;
    static uint64_t last;
    if (__atomic_exchange_n(&watchdogBusy, 1u, __ATOMIC_ACQUIRE)) return;
    const uint64_t now = rothkoTraceUsec();
    if (cacheWdt && finalHeader && now - finalHeader <= 45000000 && reloads < 3 &&
        now - (last ? last : finalHeader) >= 10000000) {
        const uint32_t mode = cacheWdt[0], length = cacheWdt[1];
        if ((mode & 1) && mode != 0xffffffffU && (length & 0xffe0) && length != 0xffffffffU) {
            cacheWdt[2] = 0x1971;
            __asm__ volatile("dsb sy" ::: "memory");
            last = now;
            rothkoTrace35("ACTIVE", ++reloads, call, now);
        }
    }
    __atomic_store_n(&watchdogBusy, 0u, __ATOMIC_RELEASE);
}

// One fixed-size slot beyond the dense trace. Commit the leading '[' last.
// This records the latest observed transition, not a thread ownership claim.
static void rothkoLastCall(uint32_t ticket, uint32_t code, uint32_t error)
{
    static volatile uint8_t *slot;
    if (!gHeader || !acquireSpin(false)) return;
    char line[] = "[S]LAST: 0x00000000 0x00000000 0x00000000 0x00000000\n";
    constexpr unsigned length = sizeof(line) - 1;
    uint32_t tail = gHeader[1];
    if (gHeader[0] == 0x43474244U && tail == gHeader[2] && tail <= kConsoleCap - length) {
        const uint32_t words[] = {ticket, code, error, static_cast<uint32_t>(rothkoTraceUsec())};
        for (unsigned i = 0; i < 4; ++i)
            for (unsigned j = 0; j < 8; ++j)
                line[11 + 11*i + j] = "0123456789abcdef"[(words[i] >> (28 - 4*j)) & 15];
        if (!slot) {
            slot = reinterpret_cast<volatile uint8_t *>(gHeader + 3) + tail;
            gHeader[1] = tail + length;
            gHeader[2] = tail + length;
        }
        slot[0] = '!';
        for (unsigned i = 1; i < length; ++i) slot[i] = static_cast<uint8_t>(line[i]);
        __asm__ volatile("dsb sy" ::: "memory");
        slot[0] = '[';
        __asm__ volatile("dsb sy" ::: "memory");
    }
    __atomic_store_n(&gBusy, 0u, __ATOMIC_RELEASE);
}
#endif

#include "BootTrace.cpp"

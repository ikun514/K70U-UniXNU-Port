// SPDX-License-Identifier: BSD-2-Clause-Patent
// F28 read-only MT6989 UFS DMA smoke probe.
// - Only EL3 SMC: MTK_SIP_UFS_CONTROL DEVICE_RESET (0xC2000276, bit 1, 0->1)
// - No clock/power/refclk writes
// - No block device publication, no writes/unmap/format
// - Hard-locked to READ(10) of LU2 LBA 0 and LBA 1 (1 block each) only
// - Quarantines DMA buffers until reboot on any incomplete/fatal transfer
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <libkern/libkern.h>
#include <kern/clock.h>
#include <kern/task.h>
#include <stdint.h>

extern "C" vm_offset_t ml_io_map(vm_offset_t, vm_size_t);

namespace {

volatile uint32_t *gPmsgHeader = nullptr;

void mapLabLog()
{
    gPmsgHeader = reinterpret_cast<volatile uint32_t *>(ml_io_map(0x480f0000, 4096));
}

void append16(const char *rec)
{
    if (!gPmsgHeader) return;
    const uint32_t tail = gPmsgHeader[1];
    if (gPmsgHeader[0] == 0x43474244 && tail == gPmsgHeader[2] && tail <= 4096 - 12 - 16) {
        volatile uint8_t *out = reinterpret_cast<volatile uint8_t *>(gPmsgHeader + 3) + tail;
        for (unsigned i = 0; i < 16; ++i) out[i] = static_cast<uint8_t>(rec[i]);
        __asm__ volatile("dsb sy" ::: "memory");
        gPmsgHeader[1] = tail + 16;
        gPmsgHeader[2] = tail + 16;
        __asm__ volatile("dsb sy" ::: "memory");
    }
}

void mark(const char *tag6)
{
    char buf[16] = {'K','7','0','U','-','F','2','7',':',' ',' ',' ',' ',' ',' ','\n'};
    for (unsigned i = 0; i < 6 && tag6[i]; ++i) buf[9 + i] = tag6[i];
    append16(buf);
}

void hex32(const char *tag3, uint32_t val)
{
    static const char d[] = "0123456789abcdef";
    char buf[16] = {'F','2','7',':',tag3[0],tag3[1],tag3[2],'0','0','0','0','0','0','0','0','\n'};
    for (int i = 7; i >= 0; --i) {
        buf[7 + i] = d[val & 0xFU];
        val >>= 4;
    }
    append16(buf);
}

// MT6989 live DT addresses
constexpr uint64_t kSpmBase    = 0x1C001000ULL;
constexpr uint64_t kUfsBase    = 0x112B0000ULL;
constexpr uint64_t kClockBase  = 0x10000000ULL;
constexpr uint64_t kUfsAoBase  = 0x112B8000ULL;
constexpr uint64_t kUfsPdnBase = 0x112BB000ULL;
constexpr IOByteCount kUfsWindow = 0x2A00;
constexpr IOByteCount kRegWindow = 0x1000;

// UFSHCI registers
constexpr unsigned kCap          = 0x00;
constexpr unsigned kVersion      = 0x08;
constexpr unsigned kAhit         = 0x18;
constexpr unsigned kIs           = 0x20;
constexpr unsigned kIe           = 0x24;
constexpr unsigned kHcs          = 0x30;
constexpr unsigned kHce          = 0x34;
constexpr unsigned kUecpa        = 0x38;
constexpr unsigned kUecdl        = 0x3C;
constexpr unsigned kUecn         = 0x40;
constexpr unsigned kUect         = 0x44;
constexpr unsigned kUecdme       = 0x48;
constexpr unsigned kUtrlBaseLo   = 0x50;
constexpr unsigned kUtrlBaseHi   = 0x54;
constexpr unsigned kUtrlDoorbell = 0x58;
constexpr unsigned kUtrlRunStop  = 0x60;
constexpr unsigned kUtmrBaseLo   = 0x70;
constexpr unsigned kUtmrBaseHi   = 0x74;
constexpr unsigned kUtmrDoorbell = 0x78;
constexpr unsigned kUtmrRunStop  = 0x80;
constexpr unsigned kUicCmd       = 0x90;
constexpr unsigned kUicArg1      = 0x94;
constexpr unsigned kUicArg2      = 0x98;
constexpr unsigned kUicArg3      = 0x9C;
constexpr unsigned kXoufsCtrl    = 0x140;
constexpr unsigned kRefClkCtrl   = 0x144;
constexpr unsigned kMemCfg       = 0x300;
constexpr unsigned kMtkHwVer     = 0x2240;

constexpr uint32_t kRothkoCap       = 0x55c7051fU;
constexpr uint32_t kDma64           = 1U << 24;
constexpr uint32_t kNoSingleDb      = 1U << 29;
constexpr uint32_t kMcqSupported    = 1U << 30;
constexpr uint32_t kMcqSelected     = 1U;
constexpr uint32_t kXoufsHcePre     = 1U << 7;
constexpr uint32_t kHcsDevPresent   = 1U << 0;
constexpr uint32_t kHcsListsReady   = (1U << 1) | (1U << 2) | (1U << 3);
constexpr uint32_t kHcsUicReady     = 1U << 3;
constexpr uint32_t kIsUtpComplete   = 1U << 0;
constexpr uint32_t kIsUicError      = 1U << 2;
constexpr uint32_t kIsUicComplete   = 1U << 10;
constexpr uint32_t kIsFatalMask     = (1U << 11) | (1U << 16) | (1U << 17) | (1U << 18);
constexpr uint32_t kIsUicEvents     = kIsUicError | (1U << 4) | (1U << 5) | (1U << 6) | kIsUicComplete;
constexpr uint32_t kUicMask         = 0x470U;

constexpr unsigned kTrdSize         = 32;
constexpr unsigned kUtmrOffset      = 1024;
constexpr unsigned kUcdOffset       = 2048;
constexpr unsigned kUcdPayload      = 1024;
constexpr unsigned kUcdPrdOffset    = 1024;
constexpr unsigned kUcdDirtyBytes   = kUcdPayload + 16;
constexpr unsigned kUcdStride       = 2048;
constexpr unsigned kUpiuRespOff     = 512;
constexpr unsigned kUpiuRespHdr     = 32;
constexpr unsigned kDataBytes       = 4096;  // Only ever 1 block read
constexpr uint8_t  kUserLun         = 2;

inline uint32_t r32(uintptr_t b, unsigned o) { return *reinterpret_cast<volatile uint32_t *>(b + o); }
inline void w32(uintptr_t b, unsigned o, uint32_t v)
{
    *reinterpret_cast<volatile uint32_t *>(b + o) = v;
    __asm__ volatile("dsb sy" ::: "memory");
}

constexpr uint64_t kMtkSipFunction = 0xC2000276ULL;
constexpr uint64_t kSipDeviceReset = 1ULL << 1;

uint64_t mtkSip(uint64_t command, uint64_t arg0, uint64_t arg1)
{
    register uint64_t x0 __asm__("x0") = kMtkSipFunction;
    register uint64_t x1 __asm__("x1") = command;
    register uint64_t x2 __asm__("x2") = arg0;
    register uint64_t x3 __asm__("x3") = arg1;
    register uint64_t x4 __asm__("x4") = 0;
    register uint64_t x5 __asm__("x5") = 0;
    register uint64_t x6 __asm__("x6") = 0;
    register uint64_t x7 __asm__("x7") = 0;
    __asm__ volatile("smc #0"
                     : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5), "r"(x6), "r"(x7)
                     : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15",
                       "x16", "x17", "memory");
    return x0;
}

size_t dcacheLine()
{
    uint64_t ctr = 0;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    return static_cast<size_t>(4U) << ((ctr >> 16) & 0xFU);
}

void cleanDcache(const void *p, size_t n)
{
    const size_t line = dcacheLine();
    uintptr_t a = reinterpret_cast<uintptr_t>(p) & ~(line - 1);
    const uintptr_t end = reinterpret_cast<uintptr_t>(p) + n;
    for (; a < end; a += line) __asm__ volatile("dc cvac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

void invalDcache(const void *p, size_t n)
{
    const size_t line = dcacheLine();
    uintptr_t a = reinterpret_cast<uintptr_t>(p) & ~(line - 1);
    const uintptr_t end = reinterpret_cast<uintptr_t>(p) + n;
    for (; a < end; a += line) __asm__ volatile("dc ivac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

uint64_t deadlineUs(uint32_t us) { uint64_t d = 0; clock_interval_to_deadline(us, kMicrosecondScale, &d); return d; }
uint64_t deadlineMs(uint32_t ms) { uint64_t d = 0; clock_interval_to_deadline(ms, kMillisecondScale, &d); return d; }

uint16_t be16(const uint8_t *p) { return uint16_t(p[0]) << 8 | p[1]; }
uint32_t be32(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint64_t be64(const uint8_t *p) { return uint64_t(be32(p)) << 32 | be32(p + 4); }
uint32_t le32(const uint8_t *p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint64_t le64(const uint8_t *p) { return uint64_t(le32(p)) | uint64_t(le32(p + 4)) << 32; }
void putLe32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
void putBe32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

uint32_t crc32(const uint8_t *data, uint32_t len)
{
    uint32_t c = 0xFFFFFFFFU;
    while (len--) {
        c ^= *data++;
        for (unsigned b = 0; b < 8; ++b) c = (c >> 1) ^ (0xEDB88320U & (0U - (c & 1U)));
    }
    return ~c;
}

IOMemoryMap *mapMmio(uint64_t base, IOByteCount len)
{
    IODeviceMemory *mem = IODeviceMemory::withRange(base, len);
    if (!mem) return nullptr;
    IOMemoryMap *map = mem->map(kIOMapAnywhere | kIOMapInhibitCache);
    mem->release();
    return map;
}

struct Probe {
    IOMemoryMap *mUfs = nullptr, *mClk = nullptr, *mAo = nullptr, *mPdn = nullptr, *mSpm = nullptr;
    uintptr_t ufs = 0, clk = 0, ao = 0, pdn = 0, spm = 0;
    IOBufferMemoryDescriptor *hostDesc = nullptr, *dataDesc = nullptr;
    uint8_t *hostPtr = nullptr, *dataPtr = nullptr;
    uint64_t hostPa = 0, dataPa = 0;
    uint32_t hostLen = 0, nutrs = 0, nutmrs = 0, version = 0, cap = 0;
    bool started = false, dmaBad = false, ready = false;
    uint8_t lastSense = 0xFF;

    bool waitMask(unsigned reg, uint32_t m, uint32_t v, uint32_t timeoutUs, uint32_t stepUs)
    {
        uint64_t dl = deadlineUs(timeoutUs);
        for (;;) {
            if ((r32(ufs, reg) & m) == v) return true;
            if (mach_absolute_time() >= dl) return false;
            IODelay(stepUs);
        }
    }

    bool uic(uint8_t op, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t *res, uint32_t *val)
    {
        if (!waitMask(kHcs, kHcsUicReady, kHcsUicReady, 100000, 10)) {
            hex32("UCN", r32(ufs, kHcs));
            return false;
        }
        w32(ufs, kIs, kIsUicComplete | kIsUicError);
        w32(ufs, kUicArg1, a1);
        w32(ufs, kUicArg2, a2);
        w32(ufs, kUicArg3, a3);
        w32(ufs, kUicCmd, op);
        uint64_t dl = deadlineMs(5000);
        bool done = false;
        uint32_t seen = 0, pa = 0, dlErr = 0, nErr = 0, tErr = 0, dmeErr = 0;
        for (;;) {
            uint32_t st = r32(ufs, kIs);
            seen |= st;
            if (st & kIsUicError) {
                pa = r32(ufs, kUecpa);
                dlErr = r32(ufs, kUecdl);
                nErr = r32(ufs, kUecn);
                tErr = r32(ufs, kUect);
                dmeErr = r32(ufs, kUecdme);
                w32(ufs, kIs, kIsUicError);
            }
            if (st & kIsUicComplete) { done = true; break; }
            if (mach_absolute_time() >= dl) break;
            IODelay(10);
        }
        uint32_t r2 = r32(ufs, kUicArg2);
        uint32_t r3 = r32(ufs, kUicArg3);
        if (done) w32(ufs, kIs, kIsUicComplete);
        uint32_t rem = r32(ufs, kIs) & kIsUicEvents;
        if (rem) w32(ufs, kIs, rem);
        if (res) *res = r2 & 0xFFU;
        if (val) *val = r3;
        if (seen & kIsUicError) {
            hex32("UPA", pa);
            hex32("UDL", dlErr);
            if (nErr) hex32("UN_", nErr);
            if (tErr) hex32("UT_", tErr);
            if (dmeErr) hex32("UDM", dmeErr);
        }
        if (!done) { hex32("UTO", seen); return false; }
        if (r2 & 0xFFU) { hex32("UER", (uint32_t(op) << 16) | (r2 & 0xFFU)); return false; }
        return true;
    }

    bool dmeGet(uint16_t idn, uint32_t *v) { return uic(0x01, uint32_t(idn) << 16, 0, 0, nullptr, v); }
    bool dmeSet(uint16_t idn, uint32_t v) { return uic(0x02, uint32_t(idn) << 16, 0, v, nullptr, nullptr); }

    void hostReset()
    {
        w32(pdn, 0x48, 4); w32(pdn, 0x48, 2); w32(pdn, 0x48, 1);
        IODelay(100);
        w32(pdn, 0x4c, 1); w32(pdn, 0x4c, 2); w32(pdn, 0x4c, 4);
    }

    bool enableHce()
    {
        for (unsigned i = 0; i < 3; ++i) {
            if (r32(ufs, kHce) & 1U) {
                w32(ufs, kHce, 0);
                if (!waitMask(kHce, 1, 0, 100000, 1000)) continue;
            }
            hostReset();
            w32(ufs, kXoufsCtrl, r32(ufs, kXoufsCtrl) | kXoufsHcePre);
            w32(ufs, 0x160, (r32(ufs, 0x160) & ~(0x7fffU << 8)) | 0x453000U);
            w32(ufs, kIs, 0xFFFFFFFFU);
            w32(ufs, kHce, 1);
            IODelay(600);
            if (waitMask(kHce, 1, 1, 50000, 1000)) {
                w32(ufs, kIe, kUicMask);
                return true;
            }
            hex32("HCF", r32(ufs, kHcs));
        }
        return false;
    }

    bool runUtp(unsigned tag, uint32_t cmdType, uint32_t dir, uint32_t prdBytes, uint32_t ms, uint32_t *ocs)
    {
        if (!ready || tag >= nutrs || prdBytes > kDataBytes) return false;
        uint8_t *utrd = hostPtr + tag * kTrdSize;
        uint8_t *ucd  = hostPtr + kUcdOffset + tag * kUcdStride;
        uint64_t ucdPa = hostPa + kUcdOffset + tag * kUcdStride;
        uint32_t *w = reinterpret_cast<uint32_t *>(utrd);
        w[0] = (cmdType << 28) | dir | (1U << 24);
        w[1] = 0;
        w[2] = 0x0FU;
        w[3] = 0;
        w[4] = uint32_t(ucdPa);
        w[5] = uint32_t(ucdPa >> 32);
        w[6] = (kUpiuRespOff / 4) | ((kUpiuRespOff / 4) << 16);
        w[7] = (prdBytes ? 1U : 0U) | ((kUcdPrdOffset / 4) << 16);
        if (prdBytes) {
            uint32_t *prd = reinterpret_cast<uint32_t *>(ucd + kUcdPrdOffset);
            prd[0] = uint32_t(dataPa);
            prd[1] = uint32_t(dataPa >> 32);
            prd[2] = 0;
            prd[3] = prdBytes - 1;
        }
        cleanDcache(utrd, kTrdSize);
        cleanDcache(ucd, kUcdDirtyBytes);
        if (prdBytes) cleanDcache(dataPtr, prdBytes);
        w32(ufs, kIs, kIsUtpComplete);
        w32(ufs, kUtrlDoorbell, 1U << tag);
        uint64_t dl = deadlineMs(ms);
        uint32_t fatal = 0, ocsVal = 0x0FU;
        bool done = false;
        for (;;) {
            fatal = r32(ufs, kIs) & kIsFatalMask;
            if (fatal) break;
            if (!(r32(ufs, kUtrlDoorbell) & (1U << tag))) {
                __asm__ volatile("dsb sy" ::: "memory");
                invalDcache(utrd, kTrdSize);
                ocsVal = *reinterpret_cast<const volatile uint32_t *>(utrd + 8) & 0x0FU;
                if (ocsVal != 0x0FU) { done = true; break; }
            }
            if (mach_absolute_time() >= dl) break;
            __asm__ volatile("yield" ::: "memory");
        }
        fatal |= r32(ufs, kIs) & kIsFatalMask;
        if (!done || fatal) {
            ready = false;
            dmaBad = true;
            hex32("UFT", fatal);
            hex32("UDB", r32(ufs, kUtrlDoorbell));
            hex32("UOC", ocsVal);
            hex32("UHS", r32(ufs, kHcs));
            return false;
        }
        invalDcache(ucd, kUcdDirtyBytes);
        if (prdBytes) invalDcache(dataPtr, prdBytes);
        w32(ufs, kIs, kIsUtpComplete);
        uint32_t rem = r32(ufs, kIs) & kIsUicEvents;
        if (rem) w32(ufs, kIs, rem);
        if (ocs) *ocs = ocsVal;
        return true;
    }

    uint32_t cmdType(bool dm) const { return version > 0x110U ? 1U : (dm ? 2U : 0U); }

    bool sendNop()
    {
        unsigned tag = nutrs - 1;
        uint8_t *ucd = hostPtr + kUcdOffset + tag * kUcdStride;
        bzero(ucd, kUcdPayload);
        ucd[0] = 0x00; ucd[3] = uint8_t(tag);
        uint32_t ocs = 0x0F;
        if (!runUtp(tag, cmdType(true), 0, 0, 50, &ocs)) return false;
        if (ocs != 0) { hex32("NOC", ocs); return false; }
        uint8_t *rsp = ucd + kUpiuRespOff;
        if (rsp[0] != 0x20 || rsp[6] != 0) { hex32("NRP", uint32_t(rsp[0]) << 8 | rsp[6]); return false; }
        return true;
    }

    bool query(bool write, uint8_t op, uint8_t idn, uint8_t idx, uint16_t len, uint32_t *val, uint8_t *out, uint32_t outMax, uint32_t *outLen)
    {
        unsigned tag = nutrs - 1;
        uint8_t *ucd = hostPtr + kUcdOffset + tag * kUcdStride;
        bzero(ucd, kUcdPayload);
        ucd[0] = 0x16; ucd[3] = uint8_t(tag);
        ucd[5] = write ? 0x81 : 0x01;
        ucd[12] = op; ucd[13] = idn; ucd[14] = idx;
        ucd[18] = uint8_t(len >> 8); ucd[19] = uint8_t(len);
        uint32_t ocs = 0x0F;
        if (!runUtp(tag, cmdType(true), 0, 0, 1500, &ocs)) return false;
        uint8_t *rsp = ucd + kUpiuRespOff;
        if (ocs != 0 || rsp[0] != 0x36 || rsp[6] != 0) {
            hex32("QER", (uint32_t(idn) << 16) | (uint32_t(rsp[6]) << 8) | ocs);
            return false;
        }
        if (val) *val = be32(rsp + 20);
        if (out && outLen) {
            uint32_t slen = (uint32_t(rsp[10]) << 8) | rsp[11];
            if (slen > outMax || slen > 512 - kUpiuRespHdr) return false;
            memcpy(out, rsp + kUpiuRespHdr, slen);
            *outLen = slen;
        }
        return true;
    }

    bool readDesc(uint8_t idn, uint8_t idx, uint8_t *out, uint32_t maxLen, uint32_t *outLen)
    {
        *outLen = 0;
        for (unsigned a = 0; a < 3; ++a) {
            if (query(false, 0x01, idn, idx, 0xFF, nullptr, out, maxLen, outLen)) return true;
            if (dmaBad) return false;
        }
        return false;
    }

    bool readLba01(uint64_t lba)
    {
        lastSense = 0xFF;
        // Hard-locked strictly to LBA 0 and LBA 1 (1 block = 4096 bytes).
        if (lba > 1) return false;
        const unsigned tag = 0;
        uint8_t *ucd = hostPtr + kUcdOffset + tag * kUcdStride;
        bzero(ucd, kUcdPayload);
        ucd[0] = 0x01;
        ucd[1] = 0x40;
        ucd[2] = kUserLun;
        ucd[3] = tag;
        putBe32(ucd + 12, 4096);
        uint8_t *cdb = ucd + 16;
        cdb[0] = 0x28; // READ(10) strictly
        cdb[5] = uint8_t(lba);
        cdb[8] = 1;
        uint32_t ocs = 0x0F;
        if (!runUtp(tag, cmdType(false), 0x04000000U, 4096, 5000, &ocs)) return false;
        uint8_t *rsp = ucd + kUpiuRespOff;
        if (ocs != 0 || rsp[0] != 0x21 || rsp[2] != kUserLun || rsp[3] != tag) {
            hex32("RDM", (uint32_t(rsp[0]) << 16) | (uint32_t(rsp[2]) << 8) | ocs);
            return false;
        }
        if (rsp[6] != 0 || rsp[7] != 0) {
            uint32_t slen = be16(rsp + 32);
            uint8_t key = 0xFF, asc = 0xFF, ascq = 0xFF;
            if (slen >= 14 && slen <= 18 && (rsp[34] & 0x7E) == 0x70) {
                key = rsp[36] & 0xFU; asc = rsp[46]; ascq = rsp[47];
            }
            lastSense = key;
            hex32("RSN", (uint32_t(rsp[7]) << 24) | (uint32_t(key) << 16) | (uint32_t(asc) << 8) | ascq);
            return false;
        }
        if ((rsp[1] & 0x60U) || rsp[12] || rsp[13] || rsp[14] || rsp[15]) {
            hex32("RRS", (uint32_t(rsp[1]) << 24) | be32(rsp + 12));
            return false;
        }
        return true;
    }

    void cleanup()
    {
        if (started) {
            ready = false;
            if (!dmaBad && !r32(ufs, kUtrlDoorbell) && !r32(ufs, kUtmrDoorbell)) {
                w32(ufs, kUtrlRunStop, 0);
                w32(ufs, kUtmrRunStop, 0);
                waitMask(kUtrlRunStop, 1, 0, 10000, 10);
                waitMask(kUtmrRunStop, 1, 0, 10000, 10);
                if (!((r32(ufs, kUtrlRunStop) | r32(ufs, kUtmrRunStop)) & 1U) &&
                    !r32(ufs, kUtrlDoorbell) && !r32(ufs, kUtmrDoorbell)) {
                    started = false;
                }
            }
        }
        // Only release DMA buffers if controller lists are confirmed stopped.
        if (!started && !dmaBad) {
            if (hostDesc) { hostDesc->release(); hostDesc = nullptr; }
            if (dataDesc) { dataDesc->release(); dataDesc = nullptr; }
            mark("CLNOK!");
        } else if (dmaBad || started) {
            mark("DMALCK");
        }
        if (mUfs) mUfs->release();
        if (mClk) mClk->release();
        if (mAo)  mAo->release();
        if (mPdn) mPdn->release();
        if (mSpm) mSpm->release();
    }

    void run()
    {
        mark("START!");
        mUfs = mapMmio(kUfsBase, kUfsWindow);
        mClk = mapMmio(kClockBase, kRegWindow);
        mAo  = mapMmio(kUfsAoBase, kRegWindow);
        mPdn = mapMmio(kUfsPdnBase, kRegWindow);
        mSpm = mapMmio(kSpmBase, kRegWindow);
        if (!mUfs || !mClk || !mAo || !mPdn || !mSpm) { mark("MAPFL!"); return; }
        ufs = mUfs->getVirtualAddress();
        clk = mClk->getVirtualAddress();
        ao  = mAo->getVirtualAddress();
        pdn = mPdn->getVirtualAddress();
        spm = mSpm->getVirtualAddress();
        mark("MAPOK!");

        uint32_t top = r32(clk, 0xC0), aoSt = r32(ao, 4);
        uint32_t pwr = r32(spm, 0xE14), phy = r32(spm, 0xE18), pdnSt = r32(pdn, 4);
        hex32("TOP", top); hex32("AO_", aoSt); hex32("PWR", pwr); hex32("PHY", phy); hex32("PDN", pdnSt);
        if ((top & ((1U << 31) | (1U << 23))) || ((top >> 24) & 7) >= 8 || ((top >> 16) & 7) >= 6 ||
            (aoSt & 0x30fU) || ((pwr & (3U << 30)) != (3U << 30)) ||
            ((phy & (3U << 30)) != (3U << 30)) || (pdnSt & 0x2bU)) {
            mark("BADACC"); return;
        }
        cap = r32(ufs, kCap);
        version = r32(ufs, kVersion);
        uint32_t hce = r32(ufs, kHce);
        hex32("CAP", cap); hex32("VER", version); hex32("HCE", hce);
        if (cap != kRothkoCap || version != 0x400 || hce != 0) { mark("BADHOF"); return; }
        uint32_t ref = r32(ufs, kRefClkCtrl), xou = r32(ufs, kXoufsCtrl), ipv = r32(ufs, kMtkHwVer);
        hex32("REF", ref); hex32("XOU", xou); hex32("IPV", ipv);
        if (ref != 3 || xou != 0x102 || ipv != 0x01450000U || (cap & kNoSingleDb)) {
            mark("BADREF"); return;
        }
        mark("HOFOK!");

        nutrs = (cap & 31U) + 1;
        nutmrs = ((cap >> 16) & 7U) + 1;
        hex32("QGM", (nutmrs << 16) | nutrs);
        hostLen = (kUcdOffset + nutrs * kUcdStride + 4095U) & ~4095U;
        hostDesc = IOBufferMemoryDescriptor::inTaskWithOptions(
            kernel_task, static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous), hostLen, 4096);
        dataDesc = IOBufferMemoryDescriptor::inTaskWithOptions(
            kernel_task, static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous), kDataBytes, 4096);
        if (!hostDesc || !dataDesc) { mark("MEMFL!"); return; }
        IOByteCount hl = 0, dl = 0;
        hostPa = hostDesc->getPhysicalSegment(0, &hl);
        dataPa = dataDesc->getPhysicalSegment(0, &dl);
        hostPtr = static_cast<uint8_t *>(hostDesc->getBytesNoCopy());
        dataPtr = static_cast<uint8_t *>(dataDesc->getBytesNoCopy());
        hex32("HHI", uint32_t(hostPa >> 32)); hex32("HLO", uint32_t(hostPa));
        hex32("DHI", uint32_t(dataPa >> 32)); hex32("DLO", uint32_t(dataPa));
        if (!hostPtr || !dataPtr || !hostPa || !dataPa || hl < hostLen || dl < kDataBytes ||
            (hostPa & 4095U) || (dataPa & 4095U)) { mark("BADSEG"); return; }
        const uint64_t limit = (cap & kDma64) ? (1ULL << 36) : (1ULL << 32);
        if (hostPa >= limit || hostLen > limit - hostPa || dataPa >= limit || kDataBytes > limit - dataPa ||
            !(hostPa + hostLen <= dataPa || dataPa + kDataBytes <= hostPa)) {
            mark("BADLIM"); return;
        }
        // Reject dramc-rk0 fixed reservation [0x1bfffe000, 0x1c0000000)
        if ((hostPa < 0x1C0000000ULL && hostPa + hostLen > 0x1BFFFE000ULL) ||
            (dataPa < 0x1C0000000ULL && dataPa + kDataBytes > 0x1BFFFE000ULL)) {
            mark("BADRSV"); return;
        }
        bzero(hostPtr, hostLen);
        bzero(dataPtr, kDataBytes);
        for (unsigned tag = 0; tag < nutrs; ++tag) {
            uint32_t *w = reinterpret_cast<uint32_t *>(hostPtr + tag * kTrdSize);
            uint64_t u = hostPa + kUcdOffset + tag * kUcdStride;
            w[0] = 0; w[1] = 0; w[2] = 0x0FU; w[3] = 0;
            w[4] = uint32_t(u); w[5] = uint32_t(u >> 32);
            w[6] = (kUpiuRespOff / 4) | ((kUpiuRespOff / 4) << 16);
            w[7] = (kUcdPrdOffset / 4) << 16;
        }
        cleanDcache(hostPtr, hostLen);
        cleanDcache(dataPtr, kDataBytes);
        mark("MEMOK!");

        hex32("R16", r32(ufs, 0x160));
        // F28: add single MTK SiP DEVICE_RESET pulse matching NativeMtkUfs stage 5.
        uint64_t rLow = mtkSip(kSipDeviceReset, 0, 0);
        IODelay(10);
        uint64_t rHigh = mtkSip(kSipDeviceReset, 1, 0);
        IOSleep(100);
        hex32("RSL", uint32_t(rLow));
        hex32("RSH", uint32_t(rHigh));
        mark("RSTOK!");
        if (!enableHce()) { mark("HCEFL!"); return; }
        hex32("HCS", r32(ufs, kHcs));
        mark("HCEOK!");

        // Check linkStartup (up to 4 attempts, matching vendor retries)
        bool linked = false;
        for (unsigned a = 0; a < 4; ++a) {
            if (a > 0 && !enableHce()) { mark("HCERF!"); return; }
            uint32_t ver = 0, sp = 0, omc = 0;
            if (!dmeGet(0x15A9, &ver)) { mark("PL1FL!"); continue; }
            hex32("UPV", ver);
            if (!dmeSet(0xD0A8, 0) || !dmeSet(0x155E, 0) ||
                !dmeGet(0xD0A6, &sp) || !dmeSet(0xD0A6, sp & ~(1U << 6)) ||
                !dmeGet(0xD09E, &omc) || !dmeSet(0xD09E, omc | 0x10U)) {
                mark("PL2FL!"); continue;
            }
            mark("PREOK!");
            uint32_t lres = 0xFF;
            bool ok = uic(0x16, 0, 0, 0, &lres, nullptr);
            uint32_t hcs = r32(ufs, kHcs);
            hex32("LRS", (a << 24) | (ok ? 0x10000U : 0U) | (lres & 0xFFU));
            hex32("LHS", hcs);
            if (ok && lres == 0 && (hcs & kHcsDevPresent)) { linked = true; break; }
        }
        if (!linked) { mark("LNKFL!"); return; }
        mark("LNKOK!");

        uint32_t sp = 0, dc = 0;
        if (dmeGet(0xD0A6, &sp)) dmeSet(0xD0A6, sp | 0x0DU);
        if (dmeGet(0xD0A1, &dc)) dmeSet(0xD0A1, dc & ~(1U << 5));
        (void)r32(ufs, kUecpa);

        // Verify queue idle & single-doorbell mode before starting lists
        if ((cap & kMcqSupported) && (r32(ufs, kMemCfg) & kMcqSelected)) { mark("MCQON!"); return; }
        if (((r32(ufs, kUtrlRunStop) | r32(ufs, kUtmrRunStop)) & 1U) ||
            r32(ufs, kUtrlDoorbell) || r32(ufs, kUtmrDoorbell)) { mark("QBUSY!"); return; }
        uint64_t utmrPa = hostPa + kUtmrOffset;
        w32(ufs, kUtrlBaseLo, uint32_t(hostPa));
        w32(ufs, kUtrlBaseHi, uint32_t(hostPa >> 32));
        w32(ufs, kUtmrBaseLo, uint32_t(utmrPa));
        w32(ufs, kUtmrBaseHi, uint32_t(utmrPa >> 32));
        if (!waitMask(kHcs, kHcsListsReady, kHcsListsReady, 100000, 100)) { mark("LRDFL!"); return; }
        started = true;
        w32(ufs, kUtmrRunStop, 1);
        w32(ufs, kUtrlRunStop, 1);
        if (!waitMask(kUtrlRunStop, 1, 1, 10000, 10) ||
            !waitMask(kUtmrRunStop, 1, 1, 10000, 10)) { mark("RUNFL!"); return; }
        ready = true;
        mark("OPROK!");

        // First real DMA roundtrip: NOP OUT / NOP IN
        bool nopOk = false;
        for (unsigned a = 0; a < 10; ++a) {
            if (sendNop()) { nopOk = true; break; }
            if (dmaBad) { mark("NOPDM!"); return; }
            IODelay(1000);
        }
        if (!nopOk) { mark("NOPFL!"); return; }
        mark("NOPOK!");

        // Standard UFS fDeviceInit
        if (!query(true, 0x06, 0x01, 0, 0, nullptr, nullptr, 0, nullptr)) { mark("INISFL"); return; }
        uint64_t initDl = deadlineMs(1500);
        bool initOk = false;
        for (;;) {
            uint32_t fv = 1;
            if (!query(false, 0x05, 0x01, 0, 0, &fv, nullptr, 0, nullptr)) { mark("INIRFL"); return; }
            if ((fv & 0xFFU) == 0) { initOk = true; break; }
            if (mach_absolute_time() >= initDl) break;
            IOSleep(10);
        }
        if (!initOk) { mark("INITO!"); return; }
        mark("INIOK!");

        uint8_t dev[0x100] = {}, unit[0x100] = {};
        uint32_t devLen = 0, unitLen = 0;
        if (!readDesc(0x00, 0, dev, sizeof(dev), &devLen) || devLen < 0x1A) {
            mark("DEVFL!"); return;
        }
        if (!readDesc(0x02, kUserLun, unit, sizeof(unit), &unitLen) || unitLen < 0x13) {
            mark("UNIFL!"); return;
        }
        // Check fix: query signature (write, op, idn, idx, len, val, out, outMax, outLen)
        hex32("DSP", (uint32_t(dev[0x06]) << 16) | be16(dev + 0x10));
        hex32("DMF", be16(dev + 0x18));
        uint64_t blocks = be64(unit + 0x0B);
        uint32_t bsz = 1U << unit[0x0A];
        hex32("BSZ", (uint32_t(unit[0x05]) << 24) | bsz);
        hex32("UBH", uint32_t(blocks >> 32));
        hex32("UBL", uint32_t(blocks));
        if (bsz != 4096 || unit[1] != 2 || unit[2] != kUserLun || !unit[3] || unit[4]) {
            mark("BADLU!"); return;
        }
        w32(ufs, kAhit, 0);
        mark("DSCOK!");

        // Read LBA 0 (Protective MBR)
        bool r0 = false;
        for (unsigned a = 0; a < 3; ++a) {
            if (readLba01(0)) { r0 = true; break; }
            if (dmaBad || lastSense != 0x06) break;
            IOSleep(10);
        }
        if (!r0) { mark("RD0FL!"); return; }
        hex32("MB0", le32(dataPtr));
        hex32("MB1", uint32_t(dataPtr[510]) | (uint32_t(dataPtr[511]) << 8) | (uint32_t(dataPtr[450]) << 16));
        mark("RD0OK!");

        // Read LBA 1 (Primary GPT header)
        if (!readLba01(1)) { mark("RD1FL!"); return; }
        hex32("GP0", le32(dataPtr));
        hex32("GP1", le32(dataPtr + 4));
        uint32_t hsz = le32(dataPtr + 12);
        uint32_t hcrc = le32(dataPtr + 16);
        uint64_t bak = le64(dataPtr + 32);
        bool crcOk = false;
        if (hsz >= 92 && hsz <= 512) {
            putLe32(dataPtr + 16, 0);
            crcOk = (crc32(dataPtr, hsz) == hcrc);
            putLe32(dataPtr + 16, hcrc);
        }
        hex32("GCR", crcOk ? 1U : 0U);
        hex32("GBL", uint32_t(bak));
        if (memcmp(dataPtr, "EFI PART", 8) == 0 && crcOk) mark("GPTOK!");
        else mark("GPTBD!");
    }
};

} // namespace

// Called once from IOFindBSDRoot didRam hook (same single site as F26).
extern "C" void rothkoStartRamMedia(uintptr_t, uintptr_t)
{
    static bool ran;
    if (ran) return;
    ran = true;
    mapLabLog();
    Probe p;
    p.run();
    p.cleanup();
    mark("END!!!");
}

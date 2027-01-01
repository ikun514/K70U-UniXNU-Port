// SPDX-License-Identifier: BSD-2-Clause-Patent
// MT6989 K70U UFS 4.0 transport. OS and policy windows remain read-only.
// - Only EL3 SMC: MTK_SIP_UFS_CONTROL DEVICE_RESET (0xC2000276, bit 1, 0->1)
// - Only the explicit lab varstore can issue WRITE(10) within its preselected GPT extent.
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <libkern/libkern.h>
#include <kern/clock.h>
#include <kern/task.h>
#include "RothkoUfsEngine.h"
#include "LabLog.h"
#if defined(ROTHKO_SMALL_READS)
#include "SmallReadCache.h"
#endif
#if ROTHKO_UFS_TRACE && defined(ROTHKO_CPU_COMPOSITOR)
extern "C" unsigned rothkoTrace35(const char *, unsigned long long, unsigned long long, unsigned long long);
#endif
#if ROTHKO_UFS_G1
#include "LinkG1.h"
#if ROTHKO_UFS_PROBE
#include "MediaProbe.h"
#endif
#endif
#if ROTHKO_UFS_VERIFIED
#include "PolicyWindow.h"
#if defined(ROTHKO_VARSTORE)
#include "VarStore.h"
using Rothko::VarStore;
#if !defined(ROTHKO_DEDICATED_DATA)
static_assert(Rothko::policyOffset + Rothko::policyBlocks <= VarStore::record, "policy bounds");
#endif
static_assert(ROTHKO_VAR_BYTES / 4096 == VarStore::count, "APFS extent");
#endif
Rothko::VerifiedPair rothkoMediaPolicy;
#include "UfsAnchor.h"
#if ROTHKO_UFS_PAGED
static bool fetchPolicyPage(uint32_t page, uint8_t *dst);
#endif
struct PolicyAllocation {
#if ROTHKO_UFS_PAGED
    bool pin(Rothko::VerifiedPair &pair, const uint8_t *bundle) {
        uint8_t *memory = allocate(Rothko::VerifiedPair::resident);
        if (!memory) return false;
        if (pair.pinPages(bundle, memory, Rothko::VerifiedPair::resident, fetchPolicyPage)) return true;
        release(memory, Rothko::VerifiedPair::resident);
        return false;
    }
#endif
    uint8_t *allocate(size_t n) { return static_cast<uint8_t *>(IOMalloc(n)); }
    void release(uint8_t *p, size_t n) { IOFree(p, n); }
};
#endif

namespace {

constexpr uint64_t kSpmBase    = 0x1C001000ULL;
constexpr uint64_t kUfsBase    = 0x112B0000ULL;
constexpr uint64_t kClockBase  = 0x10000000ULL;
constexpr uint64_t kUfsAoBase  = 0x112B8000ULL;
constexpr uint64_t kUfsPdnBase = 0x112BB000ULL;
constexpr IOByteCount kUfsWindow = 0x2A00;
constexpr IOByteCount kRegWindow = 0x1000;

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
constexpr uint32_t kDataBytes       = 128 * 1024; // 32 x 4 KiB blocks per READ(10)
constexpr uint32_t kBlockBytes      = 4096;
constexpr uint8_t  kUserLun         = 2;

constexpr uint64_t kMtkSipFunction  = 0xC2000276ULL;
constexpr uint64_t kSipDeviceReset  = 1ULL << 1;

inline uint32_t r32(uintptr_t b, unsigned o) { return *reinterpret_cast<volatile uint32_t *>(b + o); }
inline void w32(uintptr_t b, unsigned o, uint32_t v)
{
    *reinterpret_cast<volatile uint32_t *>(b + o) = v;
    __asm__ volatile("dsb sy" ::: "memory");
}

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

const uint32_t kSha256K[64] = {
  0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
  0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
  0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
  0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
  0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
  0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
  0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
  0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2,
};
inline uint32_t rotr(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

void sha256Block(uint32_t h[8], const uint8_t *p)
{
    uint32_t w[64];
    for (unsigned i = 0; i < 16; ++i) w[i] = be32(p + 4 * i);
    for (unsigned i = 16; i < 64; ++i) {
        const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
    for (unsigned i = 0; i < 64; ++i) {
        const uint32_t t1 = hh + (rotr(e,6)^rotr(e,11)^rotr(e,25)) + ((e&f)^(~e&g)) + kSha256K[i] + w[i];
        const uint32_t t2 = (rotr(a,2)^rotr(a,13)^rotr(a,22)) + ((a&b)^(a&c)^(b&c));
        hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
}

void sha256(const uint8_t *data, uint32_t len, uint8_t out[32])
{
    uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    uint32_t i = 0;
    for (; i + 64 <= len; i += 64) sha256Block(h, data + i);
    uint8_t tail[128] = {};
    const uint32_t rest = len - i;
    memcpy(tail, data + i, rest);
    tail[rest] = 0x80;
    const uint32_t total = (rest + 9 <= 64) ? 64 : 128;
    const uint64_t bits = uint64_t(len) * 8ULL;
    for (unsigned k = 0; k < 8; ++k) tail[total - 1 - k] = uint8_t(bits >> (8 * k));
    sha256Block(h, tail);
    if (total == 128) sha256Block(h, tail + 64);
    for (unsigned k = 0; k < 8; ++k) putBe32(out + 4 * k, h[k]);
}

bool isUnixnuName(const uint8_t *utf16)
{
    static const char name[] = "unixnu";
    for (unsigned i = 0; i < 36; ++i) {
        if (utf16[2 * i + 1] || utf16[2 * i] != (i < 6 ? name[i] : 0)) return false;
    }
    return true;
}

IOMemoryMap *mapMmio(uint64_t base, IOByteCount len)
{
    IODeviceMemory *mem = IODeviceMemory::withRange(base, len);
    if (!mem) return nullptr;
    IOMemoryMap *map = mem->map(kIOMapAnywhere | kIOMapInhibitCache);
    mem->release();
    return map;
}

#if defined(ROTHKO_SMALL_READS)
Rothko::SmallReadCache<4096> smallReads;
static_assert(kBlockBytes == smallReads.page, "SystemOS block size");
#endif

struct Engine {
    IOLock *lock = nullptr;
    IOMemoryMap *mUfs = nullptr, *mClk = nullptr, *mAo = nullptr, *mPdn = nullptr, *mSpm = nullptr;
    uintptr_t ufs = 0, clk = 0, ao = 0, pdn = 0, spm = 0;
    IOBufferMemoryDescriptor *hostDesc = nullptr, *dataDesc = nullptr;
    uint8_t *hostPtr = nullptr, *dataPtr = nullptr;
    uint64_t hostPa = 0, dataPa = 0;
    uint32_t hostLen = 0, nutrs = 0, nutmrs = 0, version = 0, cap = 0;
    uint64_t capBlocks = 0;
    bool ready = false, dmaBad = false, layoutValid = false;
    uint8_t lastSense = 0xFF;
    RothkoDiskWindow discovery = {};
    RothkoDiskWindow windows[2] = {};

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
        if (!waitMask(kHcs, kHcsUicReady, kHcsUicReady, 100000, 10)) return false;
        w32(ufs, kIs, kIsUicComplete | kIsUicError);
        w32(ufs, kUicArg1, a1);
        w32(ufs, kUicArg2, a2);
        w32(ufs, kUicArg3, a3);
        w32(ufs, kUicCmd, op);
        uint64_t dl = deadlineMs(5000);
        bool done = false;
        for (;;) {
            uint32_t st = r32(ufs, kIs);
            if (st & kIsUicError) {
                (void)r32(ufs, kUecpa); (void)r32(ufs, kUecdl);
                (void)r32(ufs, kUecn); (void)r32(ufs, kUect); (void)r32(ufs, kUecdme);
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
        return done && (r2 & 0xFFU) == 0;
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
        w[1] = 0; w[2] = 0x0FU; w[3] = 0;
        w[4] = uint32_t(ucdPa); w[5] = uint32_t(ucdPa >> 32);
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
        // A scheduling gap can straddle the deadline after a busy DB read.
        // Recheck the same tag exactly once. Never resubmit or trust DB alone.
        if (!done && !fatal) {
            const uint32_t db = r32(ufs, kUtrlDoorbell);
            if (!(db & (1U << tag))) {
                __asm__ volatile("dsb sy" ::: "memory");
                invalDcache(utrd, kTrdSize);
                ocsVal = *reinterpret_cast<const volatile uint32_t *>(utrd + 8) & 0x0FU;
                done = ocsVal != 0x0FU;
            }
#if ROTHKO_UFS_TRACE
            uint64_t ns;
            absolutetime_to_nanoseconds(mach_absolute_time() - dl, &ns);
            rothkoTrace35("UTPEND", db, ocsVal, ns / 1000);
#endif
        }
        fatal |= r32(ufs, kIs) & kIsFatalMask;
        if (!done || fatal) {
#if ROTHKO_UFS_TRACE
            rothkoTrace35("UTPREG", r32(ufs, kIs), r32(ufs, kHcs), r32(ufs, kUtrlRunStop));
#endif
            ready = false;
            dmaBad = true;
            rothkoHex32("UFT", fatal);
            rothkoHex32("UOC", ocsVal);
            rothkoHex32("UDB", r32(ufs, kUtrlDoorbell));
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
        uint8_t *rsp = ucd + kUpiuRespOff;
        return ocs == 0 && rsp[0] == 0x20 && rsp[6] == 0;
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
        if (ocs != 0 || rsp[0] != 0x36 || rsp[6] != 0) return false;
        if (val) *val = be32(rsp + 20);
        if (out && outLen) {
            uint32_t slen = (uint32_t(rsp[10]) << 8) | rsp[11];
            if (slen > outMax || slen > 512 - kUpiuRespHdr) return false;
            memcpy(out, rsp + kUpiuRespHdr, slen);
            *outLen = slen;
        }
        return true;
    }

#if defined(ROTHKO_VARSTORE)
    bool storeIo(bool write, bool meta, uint64_t block, unsigned n, void *buf)
    {
        if (!layoutValid || !ready || dmaBad || !buf || capBlocks <= kApprovedUnixnuLast)
            return false;
        uint8_t *ucd = hostPtr + kUcdOffset;
        bzero(ucd, kUcdPayload);
        if (!VarStore::cdb(ucd+16, write, meta, block, n)) return false;
        unsigned bytes = n * kBlockBytes;
        if (write) memcpy(dataPtr, buf, bytes);
        ucd[0] = 1;
        ucd[1] = write ? 0x20 : 0x40;
        ucd[2] = kUserLun;
        putBe32(ucd+12, bytes);
        uint32_t ocs = 15;
        uint8_t *rsp = ucd + kUpiuRespOff;
        if (!runUtp(0, cmdType(false), write ? 0x02000000U : 0x04000000U, bytes, 5000, &ocs) ||
            ocs || rsp[0] != 0x21 || rsp[2] != kUserLun || rsp[3] || rsp[6] || rsp[7] ||
            (rsp[1] & 0x60U) || be32(rsp+12)) {
            rothkoReadFailure("UFSERR", 4, block, write ? 8 : 7, (ocs << 16) | be16(rsp+6));
            return false;
        }
        if (!write) memcpy(buf, dataPtr, bytes);
        return true;
    }
#endif
    bool readDesc(uint8_t idn, uint8_t idx, uint8_t *out, uint32_t maxLen, uint32_t *outLen)
    {
        *outLen = 0;
        for (unsigned a = 0; a < 3; ++a) {
            if (query(false, 0x01, idn, idx, 0xFF, nullptr, out, maxLen, outLen)) return true;
            if (dmaBad) return false;
        }
        return false;
    }

    static bool inWindow(const RothkoDiskWindow &w, uint64_t lba, uint64_t blocks)
    {
        return blocks && lba >= w.firstLba && lba - w.firstLba < w.blockCount &&
               blocks <= w.blockCount - (lba - w.firstLba);
    }

#if ROTHKO_UFS_PAGED
    bool readRawLocked(uint64_t lba, uint32_t blocks, void *dst, bool policy = false)
#else
    bool readRawLocked(uint64_t lba, uint32_t blocks, void *dst)
#endif
    {
        lastSense = 0xFF;
        auto failed = [&](unsigned stage, unsigned error) {
#if ROTHKO_UFS_TRACE
            unsigned volume = 255;
            uint64_t relative = lba;
            if (inWindow(windows[0], lba, 1)) {
                volume = 0;
                relative -= windows[0].firstLba;
            } else if (inWindow(windows[1], lba, 1)) {
                volume = 1;
                relative -= windows[1].firstLba;
            } else if (lba >= kApprovedUnixnuFirst + Rothko::policyOffset &&
                       lba - kApprovedUnixnuFirst - Rothko::policyOffset < Rothko::policyBlocks) {
                volume = 2;
                relative -= kApprovedUnixnuFirst + Rothko::policyOffset;
            }
            rothkoReadFailure("UFSERR", volume, relative, stage, error);
#else
            (void)stage; (void)error;
#endif
            return false;
        };
#if ROTHKO_UFS_PAGED
        const uint64_t base = kApprovedUnixnuFirst + Rothko::policyOffset;
        const bool allowed = policy
            ? (layoutValid && blocks == 1 && lba >= base && lba - base < Rothko::policyBlocks)
            : layoutValid
#else
        const bool allowed = layoutValid
#endif
            ? (inWindow(windows[0], lba, blocks) || inWindow(windows[1], lba, blocks))
            : inWindow(discovery, lba, blocks);
        if (!allowed || !ready || !blocks || blocks > 32 || lba > 0xFFFFFFFFULL ||
            blocks - 1ULL > 0xFFFFFFFFULL - lba ||
            (capBlocks && (lba >= capBlocks || blocks > capBlocks - lba)))
            return failed(1, !ready ? (dmaBad ? 3 : 2) : 1);
#if defined(ROTHKO_SMALL_READS)
        const bool cacheable = layoutValid && ready && !dmaBad && !policy && dst &&
            blocks <= 4 && inWindow(windows[1], lba, blocks) && smallReads.memory;
        if (cacheable) {
            const bool hit = smallReads.lookup(lba, blocks, static_cast<uint8_t *>(dst));
            if (smallReads.requests == 1 || !(smallReads.requests % 8192))
                rothkoTrace35("SMALLIO", smallReads.requests, smallReads.hits, smallReads.blocks);
            if (hit) return true;
        }
#endif
        const uint32_t bytes = blocks * kBlockBytes;
        const unsigned tag = 0;
        uint8_t *ucd = hostPtr + kUcdOffset + tag * kUcdStride;
        bzero(ucd, kUcdPayload);
        ucd[0] = 0x01;
        ucd[1] = 0x40;
        ucd[2] = kUserLun;
        ucd[3] = tag;
        putBe32(ucd + 12, bytes);
        uint8_t *cdb = ucd + 16;
        cdb[0] = 0x28; // READ(10) strictly
        cdb[2] = uint8_t(lba >> 24);
        cdb[3] = uint8_t(lba >> 16);
        cdb[4] = uint8_t(lba >> 8);
        cdb[5] = uint8_t(lba);
        cdb[7] = uint8_t(blocks >> 8);
        cdb[8] = uint8_t(blocks);
        uint32_t ocs = 0x0F;
        if (!runUtp(tag, cmdType(false), 0x04000000U, bytes, 5000, &ocs)) return failed(2, dmaBad ? 5 : 22);
        uint8_t *rsp = ucd + kUpiuRespOff;
        if (ocs != 0) return failed(3, ocs);
        if (rsp[0] != 0x21 || rsp[2] != kUserLun || rsp[3] != tag)
            return failed(4, be32(rsp));
        if (rsp[6] != 0 || rsp[7] != 0) {
            uint32_t slen = be16(rsp + 32);
            if (slen >= 14 && slen <= 18 && (rsp[34] & 0x7E) == 0x70)
                lastSense = rsp[36] & 0xFU;
            return failed(5, (unsigned(lastSense) << 16) | be16(rsp + 6));
        }
        if ((rsp[1] & 0x60U) || rsp[12] || rsp[13] || rsp[14] || rsp[15])
            return failed(6, (unsigned(rsp[1]) << 24) | (be32(rsp + 12) & 0xffffff));
        if (dst) memmove(dst, dataPtr, bytes);
#if defined(ROTHKO_SMALL_READS)
        if (cacheable) smallReads.fill(lba, blocks, static_cast<uint8_t *>(dst));
#endif
        return true;
    }

#if ROTHKO_UFS_G1
#include "G1Host.h"
#if defined(ROTHKO_TRANSPORT_PROBE)
    bool transportCaps() {
        G1Host link{*this, 0};
        // Already in FAST mode, no outstanding transfers. Never infer peer
        // capability from the host. Stop on UIC timeout or invalid response.
        uint32_t cap = 0;
        const uint16_t attrs[] = {0x1580, 0x1560, 0x1587};
        for (uint16_t attr : attrs) {
            if (!link.idle() || !link.get(attr, cap)) { ROTHKO_MARK("CAPERR"); return false; }
            rothkoHex32(attr == 0x1580 ? "LRX" : attr == 0x1560 ? "LTX" : "HSG", cap);
        }
        if (!link.idle() || !uic(0x03, 0x15870000, 0, 0, nullptr, &cap) || !link.idle()) {
            ROTHKO_MARK("PEERFL"); return false;
        }
        rothkoHex32("PSG", cap);
        return true;
    }
#endif
#endif
    // TEST UNIT READY has no data phase. Consume reset Unit Attention on
    // the actual user LUN before the first GPT READ(10), using tag zero.
    // Keep READ(10)'s own bounded retry for an intervening reset.
    bool userLunReady()
    {
#if ROTHKO_UFS_TRACE && defined(ROTHKO_CPU_COMPOSITOR)
        // At most two UNIT ATTENTION responses can precede a successful TUR.
        unsigned sense[2]{};
#endif
        for (unsigned attempt = 0; attempt < 3; ++attempt) {
            uint8_t *ucd = hostPtr + kUcdOffset;
            bzero(ucd, kUcdPayload);
            ucd[0] = 0x01;
            ucd[2] = kUserLun; // all-zero CDB at byte 16
            uint32_t ocs = 0x0f;
            if (!runUtp(0, cmdType(false), 0, 0, 5000, &ocs) || ocs) {
                rothkoHex32("TUC", ocs);
                return false;
            }
            const uint8_t *rsp = ucd + kUpiuRespOff;
            if (rsp[0] != 0x21 || rsp[2] != kUserLun || rsp[3] ||
                (rsp[1] & 0x60) || be32(rsp+12)) return false;
            if (!rsp[6] && !rsp[7]) {
#if ROTHKO_UFS_TRACE && defined(ROTHKO_CPU_COMPOSITOR)
                rothkoTrace35("TURUA", attempt, sense[0], sense[1]);
#endif
                return true;
            }
            const unsigned len = be16(rsp+32);
            if (rsp[6] > 1 || rsp[7] != 2 || len < 14 || len > 18 ||
                (rsp[34] & 0x7f) != 0x70 || rsp[41] < 6 || (rsp[36] & 15) != 6) {
                rothkoHex32("TUF", be16(rsp+6));
                return false;
            }
            // rothkoHex32 preserves exactly three tag bytes. Keep even a
            // terminal third response distinct from transport/status errors.
            const unsigned ascq = be16(rsp+46);
            rothkoHex32("TUA", (attempt << 16) | ascq);
#if ROTHKO_UFS_TRACE && defined(ROTHKO_CPU_COMPOSITOR)
            if (attempt < 2) sense[attempt] = ascq;
#endif
            if (attempt < 2) IOSleep(10);
        }
        return false;
    }

    bool initLayout()
    {
        if (!userLunReady()) { ROTHKO_MARK("TURERR"); return false; }
        uint8_t gpt[4096];
        discovery = {1, 1};
        bool gOk = false;
        for (unsigned a = 0; a < 3; ++a) {
            if (readRawLocked(1, 1, gpt)) { gOk = true; break; }
            if (dmaBad || lastSense != 0x06) break;
            IOSleep(10);
        }
        if (!gOk || memcmp(gpt, "EFI PART", 8) != 0) { ROTHKO_MARK("GPTFL!"); return false; }
        const uint32_t hsz = le32(gpt + 12), hcrc = le32(gpt + 16);
        const uint64_t cur = le64(gpt + 24), bak = le64(gpt + 32);
        const uint64_t fu = le64(gpt + 40), lu = le64(gpt + 48);
        const uint64_t tLba = le64(gpt + 72);
        const uint32_t cnt = le32(gpt + 80), esz = le32(gpt + 84), tcrc = le32(gpt + 88);
        if (hsz < 92 || hsz > 512 || cur != 1 || bak != capBlocks - 1 ||
            tLba != 2 || cnt != 128 || esz != 128 || fu > lu || lu >= capBlocks) {
            ROTHKO_MARK("GPTGEO"); return false;
        }
        putLe32(gpt + 16, 0);
        bool hcOk = (crc32(gpt, hsz) == hcrc);
        putLe32(gpt + 16, hcrc);
        if (!hcOk) { ROTHKO_MARK("GPTCRC"); return false; }

        static uint8_t ents[16384];
        discovery = {2, 4};
        if (!readRawLocked(2, 4, ents) || crc32(ents, sizeof(ents)) != tcrc) {
            ROTHKO_MARK("ENTCRC"); return false;
        }
        // Accept this phone's real layout (misc starts at LBA 8 < first_usable=34)
        // while strictly verifying no entry overlaps our exact approved unixnu window.
        bool found = false;
        for (uint32_t off = 0; off < sizeof(ents); off += 128) {
            const uint8_t *e = ents + off;
            if (!le64(e) && !le64(e + 8)) continue;
            const uint64_t f = le64(e + 32), l = le64(e + 40);
            if (f < 8 || l > lu || f > l) { ROTHKO_MARK("ENTBND"); return false; }
            if (isUnixnuName(e + 56)) {
                if (found || f != kApprovedUnixnuFirst || l != kApprovedUnixnuLast ||
                    (!le64(e + 16) && !le64(e + 24))) {
                    ROTHKO_MARK("UNXBAD"); return false;
                }
                found = true;
            } else if (l >= kApprovedUnixnuFirst && f <= kApprovedUnixnuLast) {
                ROTHKO_MARK("UNXOVL"); return false;
            }
        }
        if (!found) { ROTHKO_MARK("UNXMIS"); return false; }
#if defined(ROTHKO_DEDICATED_DATA)
        if (!VarStore::layout(gpt, ents, capBlocks)) { ROTHKO_MARK("VDGPT!"); return false; }
        static uint8_t tail[8*4096];
        discovery = {capBlocks-8, 8};
        bool readTail = readRawLocked(capBlocks-8, 8, tail);
        discovery = {};
        if (!readTail) { ROTHKO_MARK("VDEND!"); return false; }
        auto *alt = tail + 7*4096;
        const auto alternateCRC = le32(alt+16);
        putLe32(alt+16, 0);
        bool crcOK = crc32(alt, 92) == alternateCRC;
        putLe32(alt+16, alternateCRC);
        if (!crcOK || !VarStore::mirror(gpt, ents, tail)) {
            ROTHKO_MARK("VDMIR!"); return false;
        }
#endif
        ROTHKO_MARK("GPTOK!");
#if defined(ROTHKO_FAST_RESET)
        // One READ(10) after the primary GPT and entry array pass CRC.
        // Never expose the sector to clients or issue a boot-control command.
        static const uint8_t miscName[72] = {'m',0,'i',0,'s',0,'c'};
        if ((le64(ents) || le64(ents + 8)) && le64(ents + 32) == 8 &&
            le64(ents + 40) == 135 && !memcmp(ents + 56, miscName, sizeof(miscName))) {
            discovery = {8, 1};
            if (readRawLocked(8, 1, gpt)) {
                const uint8_t *control = gpt + 2048;
                if (crc32(control, 28) == le32(control + 28)) rothkoObserveSlot(control);
            }
            discovery = {};
            bzero(gpt, sizeof(gpt));
        }
#endif

        static uint8_t man[4096];
        discovery = {kApprovedUnixnuFirst, 1};
        if (!readRawLocked(kApprovedUnixnuFirst, 1, man)) { ROTHKO_MARK("MANRD!"); return false; }
        if (memcmp(man, "SHNGROOT", 8) != 0 || le32(man + 8) != 1 || le32(man + 12) != 2) {
            ROTHKO_MARK("MANHDR"); return false;
        }
        uint8_t digest[32];
        sha256(man, 4064, digest);
        if (memcmp(digest, man + 4064, 32) != 0) { ROTHKO_MARK("MANSHA"); return false; }
        const uint64_t total = le64(man + 16);
        if ((total % 4096) || total / 4096 > kApprovedUnixnuCount) { ROTHKO_MARK("MANTOT"); return false; }
        RothkoDiskWindow disks[2] = {};
        for (unsigned i = 0; i < 2; ++i) {
            const uint8_t *row = man + 24 + i * 128;
            const unsigned idx = row[0] == 'O' ? 0 : 1;
            const char *want = idx ? "SystemOS" : "OS";
            for (unsigned j = 0; j < 32; ++j) {
                if (row[j] != uint8_t(*want)) { ROTHKO_MARK("MANNAM"); return false; }
                if (*want) ++want;
            }
            const uint64_t start = le64(row + 32), size = le64(row + 40);
            if (disks[idx].blockCount || le32(row + 48) != 512 || le32(row + 52) != 1 ||
                !start || !size || (start % 4096) || (size % 4096) ||
                start > total || size > total - start) {
                ROTHKO_MARK("MANROW"); return false;
            }
            disks[idx] = {kApprovedUnixnuFirst + start / 4096, size / 4096};
        }
        if (inWindow(disks[0], disks[1].firstLba, 1) || inWindow(disks[1], disks[0].firstLba, 1)) {
            ROTHKO_MARK("MANOVL"); return false;
        }
        ROTHKO_MARK("MANOK!");

        uint8_t nxsb[4096];
        for (unsigned i = 0; i < 2; ++i) {
            discovery = {disks[i].firstLba, 1};
            if (!readRawLocked(disks[i].firstLba, 1, nxsb) ||
                le32(nxsb + 0x20) != 0x4253584eU || le32(nxsb + 0x24) != 4096U) {
                ROTHKO_MARK("NXSBFL"); return false;
            }
            const uint64_t blocks = le64(nxsb + 0x28);
            if (!blocks || blocks > disks[i].blockCount) { ROTHKO_MARK("NXSBLN"); return false; }
            windows[i] = {disks[i].firstLba, blocks};
        }
        discovery = {};
#if ROTHKO_UFS_G1
        G1Host link{*this, 0};
#if ROTHKO_UFS_WAKE
        ROTHKO_MARK("PREYLD");
        IOSleep(1);
        ROTHKO_MARK("PREWAK");
#endif
        ROTHKO_MARK("G1REQ!");
        if (!Rothko::fastG1(link)) { ROTHKO_MARK("G1FAIL"); return false; }
        ROTHKO_MARK("G1GOOD");
#if defined(ROTHKO_LAB_ECM)
        rothkoHex32("HGR", 1);
#endif
#if defined(ROTHKO_LAB_G3)
        if (rothkoProbeReady()) {
            rothkoHex32("UCL", r32(clk, 0xc0));
            ROTHKO_MARK("G3REQ!");
            if (!Rothko::tryG3(link)) {
                ROTHKO_MARK("G3FAIL");
                rothkoTransportAbort();
                return false;
            }
            ROTHKO_MARK("G3GOOD");
#if defined(ROTHKO_LAB_ECM)
            rothkoHex32("HGR", 3);
#endif
#if defined(ROTHKO_LAB_G4_X2)
            ROTHKO_MARK("G4REQ!");
            const auto result = Rothko::tryG4x2(link);
            if (result == Rothko::G4Result::failed) {
                ROTHKO_MARK("G4FAIL");
                rothkoTransportAbort();
                return false;
            }
            if (result == Rothko::G4Result::promoted) ROTHKO_MARK("G4GOOD");
            else ROTHKO_MARK("G4SKIP");
#if defined(ROTHKO_LAB_ECM)
            if (result == Rothko::G4Result::promoted) rothkoHex32("HGR", 4);
#endif
#endif
        }
#endif
#if ROTHKO_UFS_WAKE
        ROTHKO_MARK("G1YLD!");
        IOSleep(1);
        ROTHKO_MARK("G1WAKE");
#endif
        policyStart = mach_absolute_time();
#endif
#if ROTHKO_UFS_VERIFIED
        PolicyAllocation memory;
        if (!Rothko::loadPolicy(*this, total, rothkoAnchor, &vr_xnu_crypto, memory, rothkoMediaPolicy))
            return false;
#endif
        layoutValid = true;
        rothkoHex32("OSB", uint32_t(windows[0].blockCount));
        rothkoHex32("SYB", uint32_t(windows[1].blockCount));
        ROTHKO_MARK("CNTOK!");
        return true;
    }

    bool start()
    {
        lock = IOLockAlloc();
        if (!lock) return false;
        mUfs = mapMmio(kUfsBase, kUfsWindow);
        mClk = mapMmio(kClockBase, kRegWindow);
        mAo  = mapMmio(kUfsAoBase, kRegWindow);
        mPdn = mapMmio(kUfsPdnBase, kRegWindow);
        mSpm = mapMmio(kSpmBase, kRegWindow);
        if (!mUfs || !mClk || !mAo || !mPdn || !mSpm) { ROTHKO_MARK("MAPFL!"); return false; }
        ufs = mUfs->getVirtualAddress(); clk = mClk->getVirtualAddress();
        ao  = mAo->getVirtualAddress(); pdn = mPdn->getVirtualAddress(); spm = mSpm->getVirtualAddress();

        uint32_t top = r32(clk, 0xC0), aoSt = r32(ao, 4);
        uint32_t pwr = r32(spm, 0xE14), phy = r32(spm, 0xE18), pdnSt = r32(pdn, 4);
        if ((top & ((1U << 31) | (1U << 23))) || ((top >> 24) & 7) >= 8 || ((top >> 16) & 7) >= 6 ||
            (aoSt & 0x30fU) || ((pwr & (3U << 30)) != (3U << 30)) ||
            ((phy & (3U << 30)) != (3U << 30)) || (pdnSt & 0x2bU)) {
            ROTHKO_MARK("BADACC"); return false;
        }
        cap = r32(ufs, kCap);
        version = r32(ufs, kVersion);
        if (cap != kRothkoCap || version != 0x400 || r32(ufs, kHce) != 0 ||
            r32(ufs, kRefClkCtrl) != 3 || r32(ufs, kXoufsCtrl) != 0x102 ||
            r32(ufs, kMtkHwVer) != 0x01450000U || (cap & kNoSingleDb)) {
            ROTHKO_MARK("BADHOF"); return false;
        }
        ROTHKO_MARK("HOFOK!");

        nutrs = (cap & 31U) + 1;
        nutmrs = ((cap >> 16) & 7U) + 1;
        hostLen = (kUcdOffset + nutrs * kUcdStride + 4095U) & ~4095U;
        hostDesc = IOBufferMemoryDescriptor::inTaskWithOptions(
            kernel_task, static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous), hostLen, 4096);
        dataDesc = IOBufferMemoryDescriptor::inTaskWithOptions(
            kernel_task, static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous), kDataBytes, 4096);
        if (!hostDesc || !dataDesc) { ROTHKO_MARK("MEMFL!"); return false; }
        IOByteCount hl = 0, dl = 0;
        hostPa = hostDesc->getPhysicalSegment(0, &hl);
        dataPa = dataDesc->getPhysicalSegment(0, &dl);
        hostPtr = static_cast<uint8_t *>(hostDesc->getBytesNoCopy());
        dataPtr = static_cast<uint8_t *>(dataDesc->getBytesNoCopy());
        const uint64_t limit = (cap & kDma64) ? (1ULL << 36) : (1ULL << 32);
        if (!hostPtr || !dataPtr || !hostPa || !dataPa || hl < hostLen || dl < kDataBytes ||
            (hostPa & 4095U) || (dataPa & 4095U) ||
            hostPa >= limit || hostLen > limit - hostPa || dataPa >= limit || kDataBytes > limit - dataPa ||
            !(hostPa + hostLen <= dataPa || dataPa + kDataBytes <= hostPa) ||
            (hostPa < 0x1C0000000ULL && hostPa + hostLen > 0x1BFFFE000ULL) ||
            (dataPa < 0x1C0000000ULL && dataPa + kDataBytes > 0x1BFFFE000ULL)) {
            ROTHKO_MARK("BADSEG"); return false;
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

        // Proven F28 reset sequence
        (void)mtkSip(kSipDeviceReset, 0, 0);
        IODelay(10);
        (void)mtkSip(kSipDeviceReset, 1, 0);
        IOSleep(100);
        ROTHKO_MARK("RSTOK!");

        if (!enableHce()) { ROTHKO_MARK("HCEFL!"); return false; }
        bool linked = false;
        for (unsigned a = 0; a < 4; ++a) {
            if (a > 0 && !enableHce()) return false;
            uint32_t ver = 0, sp = 0, omc = 0, lres = 0xFF;
            if (!dmeGet(0x15A9, &ver)) continue;
            if (!dmeSet(0xD0A8, 0) || !dmeSet(0x155E, 0) ||
                !dmeGet(0xD0A6, &sp) || !dmeSet(0xD0A6, sp & ~(1U << 6)) ||
                !dmeGet(0xD09E, &omc) || !dmeSet(0xD09E, omc | 0x10U)) continue;
            if (uic(0x16, 0, 0, 0, &lres, nullptr) && lres == 0 && (r32(ufs, kHcs) & kHcsDevPresent)) {
                linked = true; break;
            }
        }
        if (!linked) { ROTHKO_MARK("LNKFL!"); return false; }
        ROTHKO_MARK("LNKOK!");

        uint32_t sp = 0, dc = 0;
        if (dmeGet(0xD0A6, &sp)) dmeSet(0xD0A6, sp | 0x0DU);
        if (dmeGet(0xD0A1, &dc)) dmeSet(0xD0A1, dc & ~(1U << 5));
        (void)r32(ufs, kUecpa);

        if ((cap & kMcqSupported) && (r32(ufs, kMemCfg) & kMcqSelected)) { ROTHKO_MARK("MCQON!"); return false; }
        if (((r32(ufs, kUtrlRunStop) | r32(ufs, kUtmrRunStop)) & 1U) ||
            r32(ufs, kUtrlDoorbell) || r32(ufs, kUtmrDoorbell)) { ROTHKO_MARK("QBUSY!"); return false; }
        uint64_t utmrPa = hostPa + kUtmrOffset;
        w32(ufs, kUtrlBaseLo, uint32_t(hostPa)); w32(ufs, kUtrlBaseHi, uint32_t(hostPa >> 32));
        w32(ufs, kUtmrBaseLo, uint32_t(utmrPa)); w32(ufs, kUtmrBaseHi, uint32_t(utmrPa >> 32));
        if (!waitMask(kHcs, kHcsListsReady, kHcsListsReady, 100000, 100)) return false;
        w32(ufs, kUtmrRunStop, 1); w32(ufs, kUtrlRunStop, 1);
        if (!waitMask(kUtrlRunStop, 1, 1, 10000, 10) || !waitMask(kUtmrRunStop, 1, 1, 10000, 10)) return false;
        ready = true;

        bool nopOk = false;
        for (unsigned a = 0; a < 10; ++a) {
            if (sendNop()) { nopOk = true; break; }
            if (dmaBad) return false;
            IODelay(1000);
        }
        if (!nopOk) { ROTHKO_MARK("NOPFL!"); return false; }
        if (!query(true, 0x06, 0x01, 0, 0, nullptr, nullptr, 0, nullptr)) return false;
        uint64_t initDl = deadlineMs(1500);
        bool initOk = false;
        for (;;) {
            uint32_t fv = 1;
            if (!query(false, 0x05, 0x01, 0, 0, &fv, nullptr, 0, nullptr)) return false;
            if ((fv & 0xFFU) == 0) { initOk = true; break; }
            if (mach_absolute_time() >= initDl) break;
            IOSleep(10);
        }
        if (!initOk) { ROTHKO_MARK("INITO!"); return false; }
        uint8_t dev[0x100] = {}, unit[0x100] = {};
        uint32_t devLen = 0, unitLen = 0;
        if (!readDesc(0x00, 0, dev, sizeof(dev), &devLen) || devLen < 0x1A) return false;
        if (!readDesc(0x02, kUserLun, unit, sizeof(unit), &unitLen) || unitLen < 0x13) return false;
        if ((1U << unit[0x0A]) != 4096 || unit[1] != 2 || unit[2] != kUserLun || !unit[3] || unit[4]) {
            ROTHKO_MARK("BADLU!"); return false;
        }
        capBlocks = be64(unit + 0x0B);
        w32(ufs, kAhit, 0);
        ROTHKO_MARK("DSCOK!");
        return initLayout();
    }
};

Engine gEngine;

#if ROTHKO_UFS_PAGED && ROTHKO_UFS_TRACE && defined(ROTHKO_CPU_COMPOSITOR)
// Transport-only, valid for this boot of the read-only device. A hit merely
// supplies untrusted scratch bytes. VerifiedPair still checks every digest
// against its resident pin and checks the requested data before copy-out.
struct RawPageCache {
    static constexpr unsigned slots = 4096; // 16 MiB of untrusted transport data
    uint8_t *bytes;
    uint32_t tag[slots]; // page + 1, zero is empty
    unsigned reads, hits;
    void start() {
        if (!bytes) bytes = static_cast<uint8_t *>(IOMalloc(slots * kBlockBytes));
        bzero(tag, sizeof(tag));
        reads = hits = 0;
    }
    bool lookup(uint32_t page, uint8_t *dst) {
        ++reads;
        const unsigned i = page % slots;
        if (!bytes || tag[i] != page + 1) return false;
        memcpy(dst, bytes + i * kBlockBytes, kBlockBytes);
        ++hits;
        return true;
    }
    void fill(uint32_t page, const uint8_t *src) {
        if (!bytes) return;
        const unsigned i = page % slots;
        memcpy(bytes + i * kBlockBytes, src, kBlockBytes);
        tag[i] = page + 1;
    }
};
RawPageCache rawPages;
#endif

} // namespace

bool rothkoUfsInit(RothkoUfsLayout *out)
{
    if (!out) return false;
    *out = {};
    if (!gEngine.start()) return false;
#if ROTHKO_UFS_PROBE
    static uint8_t privatePage[VR_BLOCK_BYTES];
    if (!Rothko::probeMedia(rothkoMediaPolicy, rothkoUfsRead, privatePage)) return false;
#endif
#if ROTHKO_UFS_PAGED && ROTHKO_UFS_TRACE && defined(ROTHKO_CPU_COMPOSITOR)
    // After the initial probes, before publishing either child. Allocation
    // failure leaves all reads on the original physical path.
    rawPages.start();
#if defined(ROTHKO_SMALL_READS)
    smallReads.start(static_cast<uint8_t *>(IOMalloc(smallReads.bytes)));
    rothkoHex32("SCB", smallReads.memory ? smallReads.bytes : 0);
#endif
#endif
#if defined(ROTHKO_TRANSPORT_PROBE)
    if (rothkoProbeReady()) {
        const bool ok = gEngine.transportCaps();
        if (!ok) { rothkoTransportAbort(); return false; }
        rothkoTransportProbe();
    }
#if defined(ROTHKO_LAB_ECM)
    else if (rothkoUsbPilot()) {
        // USB-only fallback. Do not renegotiate UFS or touch a stale ring.
        rothkoTransportProbe();
    }
#endif
#endif
    out->os = gEngine.windows[0];
    out->systemOs = gEngine.windows[1];
    out->valid = gEngine.layoutValid;
    return out->valid;
}

bool rothkoUfsRead(unsigned which, uint64_t relBlock, uint32_t blocks, void *dst)
{
    if (which > 1 || !blocks || !dst || !gEngine.layoutValid || !gEngine.lock) return false;
    const RothkoDiskWindow &win = gEngine.windows[which];
    if (relBlock >= win.blockCount || blocks > win.blockCount - relBlock) return false;
    IOLockLock(gEngine.lock);
    uint8_t *out = static_cast<uint8_t *>(dst);
    uint32_t done = 0;
    bool ok = true;
    while (done < blocks) {
        const uint32_t chunk = (blocks - done > 32U) ? 32U : (blocks - done);
        if (!gEngine.readRawLocked(win.firstLba + relBlock + done, chunk, out + uint64_t(done) * kBlockBytes)) {
            ok = false;
            break;
        }
        done += chunk;
    }
    IOLockUnlock(gEngine.lock);
    return ok;
}
#if ROTHKO_UFS_PAGED

static bool fetchPolicyPage(uint32_t page, uint8_t *dst)
{
    if (page >= Rothko::policyBlocks || !gEngine.lock || !dst) return false;
    IOLockLock(gEngine.lock);
    const uint64_t lba = kApprovedUnixnuFirst + Rothko::policyOffset + page;
#if ROTHKO_UFS_TRACE && defined(ROTHKO_CPU_COMPOSITOR)
    bool ok = gEngine.ready && gEngine.layoutValid && !gEngine.dmaBad &&
              (!gEngine.capBlocks || lba < gEngine.capBlocks) && rawPages.lookup(page, dst);
    if (!ok) {
        ok = gEngine.readRawLocked(lba, 1, dst, true);
        if (ok) rawPages.fill(page, dst);
    }
    const unsigned reads = rawPages.reads, hits = rawPages.hits;
    const bool allocated = rawPages.bytes != nullptr;
#else
    bool ok = gEngine.readRawLocked(lba, 1, dst, true);
#endif
    IOLockUnlock(gEngine.lock);
#if ROTHKO_UFS_TRACE && defined(ROTHKO_CPU_COMPOSITOR)
    if (reads && !(reads % 16384)) {
        rothkoTrace35("RAWIO", reads, hits, allocated);
    }
#endif
    return ok;
}
#endif

#if defined(ROTHKO_VARSTORE)
#if !defined(ROTHKO_DEDICATED_DATA)
#include "RamVar.h"
#endif
static bool storeMounted, storeFailed;
static unsigned storeReads, storeWrites;

static bool transferStore(bool write, bool meta, uint64_t block, unsigned n, void *p)
{
    IOLockLock(gEngine.lock);
    bool ok = !storeFailed && gEngine.storeIo(write, meta, block, n, p);
    if (!ok) storeFailed = true;
    else if (write) __atomic_add_fetch(&storeWrites, n, __ATOMIC_RELAXED);
    else __atomic_add_fetch(&storeReads, n, __ATOMIC_RELAXED);
    IOLockUnlock(gEngine.lock);
    return ok;
}

bool rothkoStoreOpen(unsigned char *scratch)
{
    if (storeMounted || !gEngine.lock || !gEngine.layoutValid || !scratch) return false;
    const auto &signature = VarStore::signature;
    if (!transferStore(false, true, 0, 1, scratch)) return false;
#if defined(ROTHKO_DEDICATED_DATA)
    // Never auto-seed an independent partition or fall back to sdc93.
    if (memcmp(signature, scratch, 4096)) return false;
    if (!transferStore(false, false, 0, 1, scratch) || !VarStore::container(scratch)) return false;
    constexpr bool fresh = false;
#else
    const bool fresh = VarStore::blank(scratch, 4096);
    if (fresh) {
        // Refuse a foreign volume or interrupted provisioning.
        for (uint32_t i = 0; i < VarStore::count; i += VarStore::batch) {
            if (!transferStore(false, false, i, VarStore::batch, scratch) ||
                !VarStore::blank(scratch, VarStore::bytes)) return false;
        }
        for (const auto &page : ramPages) {
            memcpy(scratch, page.data, 4096);
            if (!transferStore(true, false, page.index, 1, scratch) ||
                !transferStore(false, false, page.index, 1, scratch) ||
                memcmp(scratch, page.data, 4096)) return false;
        }
    } else if (memcmp(signature, scratch, 4096)) return false;
    if (!transferStore(false, false, 0, 1, scratch) || !VarStore::container(scratch)) return false;
    if (fresh) {
        memcpy(scratch, signature, 4096);
        if (!transferStore(true, true, 0, 1, scratch) ||
            !transferStore(false, true, 0, 1, scratch) || memcmp(signature, scratch, 4096)) return false;
    }
#endif
    storeMounted = true;
    rothkoHex32("VST", fresh ? 1 : 2);
    return true;
}

bool rothkoStoreIo(bool write, uint64_t block, unsigned n, void *p)
{
    return storeMounted && transferStore(write, false, block, n, p);
}

void rothkoStoreStats()
{
    rothkoHex32("VRD", __atomic_load_n(&storeReads, __ATOMIC_RELAXED));
    rothkoHex32("VWR", __atomic_load_n(&storeWrites, __ATOMIC_RELAXED));
}
#endif

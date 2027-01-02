// SPDX-License-Identifier: BSD-2-Clause-Patent
// Full 512 KiB reserved pmsg-ramoops-0 logger (0x480f0000..0x48170000).
#include <mach/mach_types.h>
#include <stdint.h>
#include "LabLog.h"
#if defined(ROTHKO_LAB_SWIPE) && defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_MALI_METAL)
#include "LabSwipe.h"
static RothkoSwipe::ConversionLog conversionLog{};
static RothkoSwipe::StartupLock startupLock{};
#endif
#if defined(ROTHKO_LAB_MALI_LIVE)
#include "RothkoMaliCsfABI.h"
#include "RothkoMaliCsfSlot.h"
#endif
#if defined(ROTHKO_USB_SERVER)
extern "C" int rothkoOwnerFileCount()
{
    static_assert(ROTHKO_OWNER_FILES == 6 || ROTHKO_OWNER_FILES == 7 || ROTHKO_OWNER_FILES == 8);
    return ROTHKO_OWNER_FILES;
}
extern "C" const char *rothkoMetalSource()
{
#if defined(ROTHKO_LAB_MALI_METAL)
    static_assert(ROTHKO_OWNER_FILES == 8);
    return ROTHKO_METAL_SOURCE;
#else
    return nullptr;
#endif
}
extern "C" int native_ram_block_gpu_addon(const uint8_t **data, uint64_t *size)
{
    // Keep the compressed payload in a non-executable, resident section.
    // Growing __TEXT forces the prelinker to relocate all native rodata.
    static const uint8_t ownerFiles[] __attribute__((section("__DATA,__usb_owner"))) = {
#include "UsbOwner.inc"
    };
    *data = ownerFiles;
    *size = sizeof(ownerFiles);
    return 1;
}
extern "C" int rothkoUsbSshAllowed(unsigned slot, const uint8_t *cdhash)
{
#if defined(ROTHKO_LAB_MALI_METAL)
    static const uint8_t allow[4][20] = {
#include "UsbSshAllow.inc"
    };
    if (!cdhash || slot < 1 || slot > 4) return 0;
#elif defined(ROTHKO_LAB_MALI_LIVE)
    static const uint8_t allow[3][20] = {
#include "UsbSshAllow.inc"
    };
    if (!cdhash || slot < 1 || slot > 3) return 0;
#else
    static const uint8_t allow[2][20] = {
#include "UsbSshAllow.inc"
    };
    if (!cdhash || slot < 1 || slot > 2) return 0;
#endif
    const uint8_t *expected = allow[slot - 1];
    uint8_t diff = 0;
    for (unsigned i = 0; i < 20; ++i)
        diff |= static_cast<uint8_t>(cdhash[i] ^ expected[i]);
    return diff == 0;
}
#endif
#if defined(ROTHKO_LAB_CSF)
#include <IOKit/IOLib.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <kern/task.h>
#include "CsfArena.h"
#if defined(ROTHKO_LAB_AS0)
#include "CsfAs0.h"
#if defined(ROTHKO_LAB_MCU)
#include "CsfInterface.h"
#include "CsfShutdown.h"
extern "C" unsigned rothkoTrace35(const char *, unsigned long long, unsigned long long, unsigned long long);
#if defined(ROTHKO_LAB_GPU_RELEASE)
#include "GpuCapture.h"
static Rothko::GpuCapture gpuCapture{};
#endif
#if defined(ROTHKO_LAB_COMPUTE)
#include "CsfSubmit.h"
#if defined(ROTHKO_LAB_GPU_CLIENT)
#include "metal/OverCommand.h"
RothkoCsf::OverCommand::Work *rothkoClaimOver();
void rothkoStopOver();
bool rothkoRetireOver(bool quiet, bool success);
static RothkoCsf::OverCommand::Work *clientWork;
static bool clientRetired;
#endif
#if defined(ROTHKO_LAB_GPU_STREAM)
#include "CsfStream.h"
static RothkoCsf::FrameStream frameStream{};
#endif
#if defined(ROTHKO_LAB_GPU_TILE)
#include "ScanoutTile.h"
static_assert(RothkoCsf::Compute::width == RothkoTile::width &&
#if defined(ROTHKO_LAB_GPU_OVER)
              RothkoCsf::Compute::dispatchHeight == RothkoTile::height, "two-layer output geometry");
#else
              RothkoCsf::Compute::height == RothkoTile::height, "tile geometry");
#endif
#if !defined(ROTHKO_LAB_GPU_CLIENT)
static unsigned tileReady;
#endif
#if defined(ROTHKO_LAB_GPU_SURFACE)
static bool surfaceBound, surfaceVerified;
void rothkoOfferSurface(const void *, uint64_t, uint64_t, unsigned);
const uint64_t *rothkoTakeSurface(const void *, uint64_t, uint64_t, unsigned, unsigned &, unsigned &);
#endif
#if defined(ROTHKO_LAB_GPU_RELEASE)
#if !defined(ROTHKO_LAB_GPU_STREAM)
static unsigned tileRetired;
#endif
static bool resetAcknowledged;
void rothkoTileRetired(unsigned);
#endif
// The verified pixels live in the static Submit object, never in the
// subsequently freed GPU arena. Publish once after a clean shutdown.
const uint64_t *rothkoTakeTile();
#endif
extern "C" unsigned rothkoTrace35(const char *, unsigned long long, unsigned long long, unsigned long long);
#if defined(ROTHKO_LAB_OFFSCREEN)
constexpr bool withGradient = true;
#else
constexpr bool withGradient = false;
#endif
#endif
#endif
#endif

#if defined(ROTHKO_LAB_SWIPE) && defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_MALI_METAL)
// Advisory per-word counters from the lab bundle. Never used for scheduling.
static_assert(ROTHKO_MALI_ICON_V1_WORDS == 12 * 4 && ROTHKO_MALI_ICON_V2_WORDS == 14 * 4 &&
              ROTHKO_MALI_ICON_V3_WORDS == 18 * 4 && ROTHKO_MALI_ICON_V4_WORDS == 22 * 4 &&
              ROTHKO_MALI_ICON_WORDS == 23 * 4,
              "USB icon report layout");
static uint32_t iconWords[ROTHKO_MALI_ICON_WORDS]{};
extern "C" void rothkoIconCounts(const uint32_t *words) {
    for (unsigned i = 0; i < ROTHKO_MALI_ICON_WORDS; ++i)
        __atomic_store_n(&iconWords[i], words[i], __ATOMIC_RELAXED);
}
static unsigned hostGesturePending;
extern "C" unsigned rothkoHostGestureTake() {
    return __atomic_exchange_n(&hostGesturePending, 0u, __ATOMIC_ACQ_REL);
}
extern "C" unsigned rothkoHostShutdown();
#endif

namespace {
const uint8_t csfBlob[] = {
#include "CsfBytes.inc"
};
static_assert(sizeof(csfBlob) == 303104, "unexpected K70U firmware size");
unsigned csfResult[4]{};
#if defined(ROTHKO_LAB_MALI_LIVE)
RothkoMaliXnu::LiveStats liveStats{};
RothkoMaliXnu::StreamTiming liveTiming{};
RothkoMaliXnu::StreamBoundary liveBoundary{};
#endif
#if defined(ROTHKO_LAB_COMPUTE)
#if !defined(ROTHKO_LAB_GPU_CLIENT)
RothkoCsf::Compute csfJob{};
RothkoCsf::Submit csfSubmit{};
#endif
constexpr bool withJob = true;
#if defined(ROTHKO_LAB_GPU_TILE)
#if defined(ROTHKO_LAB_GPU_OVER)
static_assert(sizeof(RothkoCsf::Submit::pixels) == 2*RothkoTile::pairs*sizeof(uint64_t), "output and retained foreground");
#else
static_assert(sizeof(csfSubmit.pixels) == RothkoTile::pairs * sizeof(uint64_t), "tile extent");
#endif
#endif
#else
constexpr bool withJob = false;
#endif

#if defined(ROTHKO_LAB_AS0)
RothkoCsf::As0 asTrial{};
IOBufferMemoryDescriptor *csfMemory;
uint64_t csfRoot;
void cleanToPoc(void *cpu, unsigned length)
{
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    const unsigned stride = 4u << ((ctr >> 16) & 15);
    for (unsigned i = 0; i < length; i += stride)
        __asm__ volatile("dc cvac, %0" :: "r"(uintptr_t(cpu)+i) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}
#endif

// The worker owns the allocation. Never release pages while AS0 may use them.
#if defined(ROTHKO_LAB_MALI_LIVE)
__attribute__((unused))
#endif
void stageCsf()
{
#if defined(ROTHKO_LAB_GPU_CLIENT)
    if (!clientWork) return;
    auto &csfJob = clientWork->job;
#endif
    RothkoCsf::Arena arena{};
    unsigned offset = 0, length = 0;
    csfResult[0] = 1;
    constexpr unsigned extraPages = RothkoCsf::Arena::resultPages-1;
    if (!arena.plan(csfBlob, sizeof(csfBlob), withJob) || arena.tables() != (withJob ? 11u : 10u) ||
        arena.bytes() != (withJob ? 933888u+extraPages*RothkoCsf::pageSize : 786432u) || !arena.sharedRange(offset, length) || length != 49152) return;
    csfResult[1] = arena.bytes();
    csfResult[2] = offset;
    csfResult[3] = length;
    csfResult[0] = 2;
    auto *mem = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
        static_cast<IOOptionBits>(kIODirectionInOut) |
        static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous), arena.bytes(), 16384);
    if (!mem) return;
    IOByteCount span = 0;
    const uint64_t pa = mem->getPhysicalSegment(0, &span);
    auto *cpu = static_cast<uint8_t *>(mem->getBytesNoCopy());
    csfResult[0] = 3;
#if defined(ROTHKO_LAB_AS0)
    auto attributes = RothkoCsf::As0::attributes;
#else
    auto attributes = [](const RothkoCsf::Segment &) { return 0x14u; };
#endif
    if (arena.stage(cpu, pa, span, attributes)) {
        csfResult[0] = 4;
        RothkoCsf::Tables tables{reinterpret_cast<RothkoCsf::Tables::Page *>(cpu),
            arena.tables(), arena.tables(), pa, withJob ? 214u+extraPages : 180u};
        unsigned verified = 0;
        for (; verified < length; verified += RothkoCsf::pageSize) {
            const auto desc = tables.lookup(0x04000000 + verified);
            if ((desc & RothkoCsf::Tables::pageMask) != pa + offset + verified ||
                !(desc & RothkoCsf::Tables::xn) || (desc & RothkoCsf::Tables::ro)) break;
        }
#if defined(ROTHKO_LAB_COMPUTE)
        if (verified == length && !csfJob.prepare(arena, cpu, withGradient)) verified = 0;
#endif
        if (verified == length) {
            csfResult[0] = 5;
#if defined(ROTHKO_LAB_AS0)
            cleanToPoc(cpu, arena.bytes());
            csfRoot = pa;
            csfMemory = mem;
            return;
#endif
        }
        __builtin_memset(cpu, 0, arena.bytes());
    }
    mem->release();
}
}
#endif

extern "C" vm_offset_t ml_io_map(vm_offset_t, vm_size_t);

static constexpr uint32_t kPmsgPhys = 0x480f0000U;
static constexpr uint32_t kPmsgBytes = 0x80000U;       // 512 KiB from kernel cmdline
static constexpr uint32_t kPmsgCap = kPmsgBytes - 12; // sig + start + size
static constexpr uint32_t kConsoleCap = kPmsgCap - 32 * 1024; // reserve 32 KiB for marks/panic

static volatile uint32_t *gHeader;
static unsigned gBusy;
static unsigned gInited;
#if defined(ROTHKO_FAST_RESET)
static unsigned sealed;
static bool frozen()
{
    return __atomic_load_n(&sealed, __ATOMIC_ACQUIRE) != 0;
}
static void inspectPrevious();
static void finishSample();
#endif

static inline bool acquireSpin(bool force)
{
    for (unsigned i = 0; i < 65536; ++i) {
        if (!__atomic_exchange_n(&gBusy, 1u, __ATOMIC_ACQUIRE)) return true;
        if (force && i > 4096) return false; // write unlocked on panic deadlock
    }
    return false;
}

template<class Committed>
static bool writeRecord(const char *s, uint32_t len, uint32_t cap, bool force, Committed committed,
                        unsigned *reason=nullptr)
{
    // A caller may need to diagnose a failed write without logging inside
    // the append lock. Never retry a partial write.
    auto failed = [&](unsigned code) {
        if (reason) *reason = code;
        return false;
    };
#if defined(ROTHKO_FAST_RESET)
    if (frozen()) return failed(1);
#endif
    if (!gHeader || !s || !len) return failed(2);
    bool written = false;
    const bool locked = acquireSpin(force);
    if (!locked && !force) return failed(3);
#if defined(ROTHKO_FAST_RESET)
    // A panic cannot force its way through a checksum in progress.
    if (frozen()) {
        if (locked) __atomic_store_n(&gBusy, 0u, __ATOMIC_RELEASE);
        return failed(1);
    }
#endif
    unsigned issue = 4;
    if (gHeader[0] == 0x43474244U) {
        uint32_t tail = gHeader[1];
        const bool consistent = tail == gHeader[2];
        if (consistent) issue = 5;
        if (consistent && tail < cap) {
            uint32_t avail = cap - tail;
            written = len <= avail;
            if (len > avail) len = avail;
            volatile uint8_t *out = reinterpret_cast<volatile uint8_t *>(gHeader + 3) + tail;
            for (uint32_t i = 0; i < len; ++i) out[i] = static_cast<uint8_t>(s[i]);
            __asm__ volatile("dsb sy" ::: "memory");
            gHeader[1] = tail + len;
            gHeader[2] = tail + len;
            __asm__ volatile("dsb sy" ::: "memory");
        }
    }
    if (written && locked) committed();
    if (locked) __atomic_store_n(&gBusy, 0u, __ATOMIC_RELEASE);
    if (!written || !locked) return failed(locked ? issue : 3);
    return true;
}

static void writeBytes(const char *s, uint32_t len, uint32_t cap, bool force)
{
    writeRecord(s, len, cap, force, [] {});
}

extern "C" void rothkoMapLabLog(void)
{
    if (__atomic_exchange_n(&gInited, 1u, __ATOMIC_ACQUIRE)) return;
    gHeader = reinterpret_cast<volatile uint32_t *>(ml_io_map(kPmsgPhys, kPmsgBytes));
#if defined(ROTHKO_FAST_RESET)
    inspectPrevious();
#endif
}

extern "C" void rothkoAppendLabRecord(const char *record)
{
    writeBytes(record, 16, kPmsgCap, false);
}

#if defined(ROTHKO_LAB_ECM)
#include "Mtu3Ecm.h"
static Rothko::LabSamples labSamples{};
#if defined(ROTHKO_LAB_METERS)
#include "BoardMeters.h"
#if defined(ROTHKO_LAB_CPU_STEP)
#include "CpuStep.h"
extern "C" uint64_t rothkoLaunchdTime(void);
struct CpuVotes {
    const volatile uint32_t *support;
    volatile uint32_t *votes;
    uint64_t origin;
    uint64_t elapsed() const { return rothkoLaunchdTime() - origin; }
    void pause() const {
        auto start = elapsed();
        for (unsigned i = 0; i < 1024 && elapsed() - start < 10; ++i)
            __asm__ volatile("yield");
    }
    bool ready() const { return votes && support && support[0x474/4] == 0xabcd0001; }
    unsigned read(unsigned i) const { return votes[0x200/4+i]; }
    void write(unsigned i, unsigned value) { votes[0x200/4+i] = value; }
    void fence() { __asm__ volatile("dsb sy" ::: "memory"); }
};
#endif
static Rothko::BoardMeters meters{};
#if defined(ROTHKO_LAB_GPUEB)
namespace {
using G = Rothko::Gpueb;
#if defined(ROTHKO_LAB_MCU)
void mcuMark(unsigned step, unsigned value = 0);
RothkoCsf::Interface mcuTrial{};
volatile uint32_t *mcuDoorbell;
unsigned mcuSteps, mcuIrq, mmuIrq, mcuEnd;
#if defined(ROTHKO_LAB_GPU_TILE)
// Fixed status registers only, under both references, before any IDLE.
// CTL4 is outside the SMMU ID page. Never sample an unpowered MFG37.
const volatile uint32_t *tileTcu;
static void tilePower(unsigned stage)
{
    unsigned path[4];
    if (!meters.gpuPath(path) || !meters.powered(path[0]) || (path[1] & 0xef006fu) ||
        path[2] || path[3]) return;
    const unsigned p37 = meters.rpc[0x62c/4];
    const unsigned dvm = tileTcu && meters.powered(p37) ? tileTcu[0x210/4] & 3 : 4;
    rothkoTrace35("GDVM", stage, p37, dvm);
    rothkoTrace35("GCLK", stage, meters.rpc[0x34/4], meters.sram[0xd60/4]);
}
#endif
struct McuBus {
    volatile uint32_t *gpu;
    uint8_t *base;
    static void barrier() { __asm__ volatile("dsb sy" ::: "memory"); }
    static void delay() { IODelay(10); }
    void write(unsigned off, uint32_t value) {
        gpu[off/4] = value;
        barrier();
    }
    bool wait(unsigned off, uint32_t mask, uint32_t expected) {
        for (unsigned i = 0; i < 2000; ++i) {
            if ((gpu[off/4] & mask) == expected) return true;
            delay();
        }
        return false;
    }
    bool flush() {
        constexpr unsigned bit = 1u << 17;
        if (gpu[0x20/4] & bit) return false;
        write(0x30, 0x3304);
        if (!wait(0x20, bit, bit)) return false;
        write(0x24, bit);
        return true;
    }
    bool fault() {
        mcuIrq |= gpu[0x20/4];
        mmuIrq |= meters.asPage[0];
        return RothkoCsf::Interface::faulted(mcuIrq, mmuIrq);
    }
    static void ready(unsigned version) { mcuMark(9, version); }
    void control(unsigned value) {
        mcuMark(value ? 7 : 12, value);
        write(0x700, value);
        mcuMark(value ? 8 : 13, status());
    }
    unsigned status() const { return gpu[0x704/4]; }
    uint32_t load(unsigned off) const {
        // Only read after discarding the CPU copy. The window was cleaned
        // before AS0 publication and the CPU never writes the output page.
        const auto *src = reinterpret_cast<const volatile uint32_t *>(base + off);
        __asm__ volatile("dc ivac, %0\n dsb sy" :: "r"(src) : "memory");
        return *src;
    }
    void ring() {
        mcuDoorbell[0] = 1;
        barrier();
    }
#if defined(ROTHKO_LAB_COMPUTE)
    void put(unsigned off, uint32_t value) {
        auto *p = reinterpret_cast<volatile uint32_t *>(base + off);
        *p = value;
        __asm__ volatile("dc cvac, %0\n dsb sy" :: "r"(p) : "memory");
    }
    unsigned cores() const { return gpu[0x100/4]; }
    unsigned shaderReady() const { return gpu[0x140/4]; }
#if defined(ROTHKO_LAB_GPU_PAIR)
    bool publish(const RothkoCsf::Compute &job) {
        auto *cpu = base - csfResult[2];
        if (!csfMemory || csfResult[0] != 5 || status() != 1 || fault() ||
            !job.publish(cpu, csfResult[1])) return false;
        using C = RothkoCsf::Compute;
        const unsigned offset = job.ringOff + C::tileStart;
        cleanToPoc(cpu + offset, C::imageBytes);
        for (unsigned i = 0; i < C::imageBytes/8; ++i)
            if (read64(offset + 8*i) != job.tail[i]) return false;
        return status() == 1 && !fault() && !(load(RothkoCsf::Submit::so) >> 30) &&
               read64(job.groupOff+0xf000) == C::basicBytes;
    }
#endif
    void insert(const RothkoCsf::Compute &job, unsigned end) {
        auto *p = reinterpret_cast<volatile uint64_t *>(base - csfResult[2] + job.groupOff + 0xe000);
        *p = end;
        __asm__ volatile("dc cvac, %0\n dsb sy" :: "r"(p) : "memory");
    }
    uint64_t read64(unsigned off) const {
        const auto *p = reinterpret_cast<const volatile uint64_t *>(base - csfResult[2] + off);
        __asm__ volatile("dc ivac, %0\n dsb sy" :: "r"(p) : "memory");
        return *p;
    }
#if defined(ROTHKO_LAB_GPU_STREAM)
    const volatile uint64_t *beginImage(unsigned off, unsigned length) const {
        if (!csfMemory || csfResult[0] != 5 || off >= csfResult[1] ||
            !length || length > csfResult[1]-off) return nullptr;
        auto *start = base - csfResult[2] + off;
        uint64_t ctr;
        __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
        const unsigned line = 4u << ((ctr >> 16) & 15);
        // Never discard a partial line shared with CPU-owned fields.
        if ((uintptr_t(start) | length) & (line-1)) return nullptr;
        for (unsigned i=0; i<length; i+=line)
            __asm__ volatile("dc ivac, %0" :: "r"(start+i) : "memory");
        barrier();
        return reinterpret_cast<const volatile uint64_t *>(start);
    }
    static void pause() { IOSleep(1); }
    static uint64_t now() { return rothkoLaunchdTime(); }
    bool stage(const RothkoCsf::FrameStream &frames, const RothkoCsf::Compute &job, unsigned i) {
        using C = RothkoCsf::Compute;
        auto *cpu = base - csfResult[2];
        if (!csfMemory || csfResult[0] != 5 ||
            !frames.stage(cpu, csfResult[1], job, i)) return false;
        const unsigned offset = job.ringOff + C::tileStart*(i+1);
        cleanToPoc(cpu+job.resultOff+512,RothkoCsf::Arena::resultBytes-512);
        cleanToPoc(cpu+offset,C::imageBytes);
        for (unsigned k=0; k<C::imageBytes/8; ++k)
            if (read64(offset+8*k) != job.tail[k]) return false;
        rothkoTrace35("GSOURCE", job.source(i).frame, job.source(i).visible, 1);
        return read64(job.groupOff+0xf000) == i*C::tileStart + C::imageBytes;
    }
    static void work(unsigned seq, uint64_t untilSync, uint64_t verify) {
        rothkoTrace35("GWORK", seq, untilSync, verify);
    }
    static void confirm(unsigned seq, unsigned extract, unsigned count, unsigned rows, unsigned guards) {
        rothkoTrace35("GSTEP", seq, extract, count);
        rothkoTrace35("GBLEND", seq, rows, guards);
#if defined(ROTHKO_LAB_GPU_OVER)
        // readImage verified both planes. Count actual changed output
        // pixels without logging either source or any pixel values.
        const auto &crop = csfJob.source(count-1);
        const auto *pixels = frameStream.pixels(count-1);
        unsigned changed = 0;
        for (unsigned k=0; k<crop.count; ++k)
            changed += uint32_t(pixels[k/2]>>((k&1)*32)) != crop.input()[k];
        rothkoTrace35("GOVER",seq,crop.input()[crop.count]>>24,changed);
#endif
    }
    bool stream(RothkoCsf::Submit &s, const RothkoCsf::Compute &job) {
        const auto start = now();
        const bool ok = frameStream.run(*this, s, job);
        rothkoTrace35("GSTREAM", frameStream.completed, frameStream.reason, now()-start);
        return ok;
    }
#endif
    void onPing() {
#if defined(ROTHKO_LAB_GPU_CLIENT)
        auto &csfSubmit = clientWork->submit;
        auto &csfJob = clientWork->job;
#endif
        mcuMark(50);
        csfSubmit.run(*this, csfJob);
        mcuMark(51, csfSubmit.phase);
        mcuMark(52, load(0x6000));
        mcuMark(53, load(0x7000));
        mcuMark(54, load(0x7200));
        mcuMark(55, csfSubmit.extract);
        mcuMark(56, csfSubmit.seen);
        mcuMark(57, csfSubmit.terminated);
    }
#else
    void onPing() {}
#endif
    void request(unsigned value) {
        auto *req = reinterpret_cast<volatile uint32_t *>(base + RothkoCsf::Interface::input);
        *req = value;
        __asm__ volatile("dc cvac, %0\n dsb sy" :: "r"(req) : "memory");
        mcuMark(value & 1 ? 11 : 10, value);
        ring();
    }
    bool powerOn() {
        mcuMark(1);
        if (!mcuDoorbell || gpu[0x160/4] || gpu[0x220/4] || fault()) return false;
        mcuSteps |= 1;
        mcuMark(2);
        write(0x1a0, 1);
        mcuMark(3, gpu[0x160/4]);
        if (!wait(0x160, 1, 1)) return false;
        mcuSteps |= 2;
        mcuMark(4);
        return true;
    }
    unsigned reg(unsigned off) const { return gpu[off/4]; }
    unsigned asReg(unsigned off) const { return meters.asPage[off/4]; }
    static void mark(unsigned step, unsigned value) { mcuMark(step, value); }
#if defined(ROTHKO_LAB_GPU_RELEASE)
    static bool beforeL2Off();
#elif defined(ROTHKO_LAB_MALI_LIVE)
    static bool beforeL2Off() { return false; }
#endif
    void powerOff() {
        RothkoCsf::Shutdown drain{};
        drain.run(*this, mcuSteps, asTrial);
        if (!drain.observed) return;
        rothkoTrace35("GRESET", drain.raw, drain.status, drain.mmu);
        rothkoTrace35("GASEND", drain.config, drain.asStatus, drain.mcu);
#if defined(ROTHKO_LAB_GPU_TILE)
#if defined(ROTHKO_LAB_GPU_RELEASE)
        resetAcknowledged = drain.acknowledge(*this);
        mcuMark(64, resetAcknowledged);
#endif
#if defined(ROTHKO_LAB_GPU_CLIENT)
        // Only return the result to its owner. Never publish it to scanout.
        clientRetired = drain.clean() && resetAcknowledged && !asTrial.pinned &&
            asTrial.phase == RothkoCsf::As0::completed;
#else
        if (csfSubmit.phase == RothkoCsf::Submit::completed && csfJob.offscreen && drain.clean())
#if defined(ROTHKO_LAB_GPU_SURFACE)
            surfaceVerified = true;
#else
            __atomic_store_n(&tileReady, 1u, __ATOMIC_RELEASE);
#endif
#endif
#endif
    }
    bool run() {
        mcuMark(5, gpu[0x20/4]);
        if (!flush()) return false;
        mcuMark(6, meters.asPage[0]);
        mcuSteps |= 4;
        const bool stopped = mcuTrial.boot(*this);
        fault();
        mcuEnd = status();
        mcuMark(14, (mcuTrial.phase << 16) | mcuTrial.flags);
        mcuMark(15, mmuIrq);
        mcuMark(21, mcuIrq);
        mcuMark(22, meters.asPage[RothkoCsf::As0::fault/4]);
        if (mcuIrq & 3) mcuMark(23, gpu[0x3c/4]);
        if (!stopped || mcuEnd) return false;
        if (mcuTrial.flags & RothkoCsf::Interface::ready) {
            mcuMark(24, load(0x100c)); // CSG0 suspend size
            mcuMark(25, load(0x1010)); // protected suspend size
            mcuMark(26, load(0x1040)); // CS0 features
        }
        mcuSteps |= 8;
        if (!flush()) return false;
        mcuSteps |= 16;
        mcuMark(16);
#if defined(ROTHKO_LAB_COMPUTE)
#if defined(ROTHKO_LAB_GPU_CLIENT)
        auto &csfSubmit = clientWork->submit;
        auto &csfJob = clientWork->job;
#endif
        csfSubmit.verify(*this, csfJob);
        mcuMark(58, unsigned(csfSubmit.value));
        mcuMark(59, unsigned(csfSubmit.value >> 32));
        mcuMark(60, csfSubmit.count);
        mcuMark(61, csfSubmit.phase);
#if defined(ROTHKO_LAB_OFFSCREEN)
        mcuMark(62, csfSubmit.rows);
        mcuMark(63, csfSubmit.guards);
#if defined(ROTHKO_LAB_GPU_PAIR)
#if defined(ROTHKO_LAB_GPU_BAND)
        rothkoTrace35("GCORES",csfSubmit.computeLimit,csfSubmit.seen,csfSubmit.peakReady);
#endif
        rothkoTrace35("GFENCE", csfSubmit.firstExtract, csfSubmit.fenceSync, csfSubmit.fencePolls);
        rothkoTrace35("GAPPEND", RothkoCsf::Compute::tileStart, csfSubmit.published, csfJob.insert);
        rothkoTrace35("GFIRST", csfSubmit.firstExtract, csfSubmit.firstValue, csfSubmit.firstCount);
#endif
        rothkoTrace35("GQUEUE", csfSubmit.extract, csfSubmit.terminated, csfSubmit.phase);
        rothkoTrace35("GRESULT", csfSubmit.value, csfSubmit.count, csfSubmit.guards);
#if defined(ROTHKO_LAB_GPU_STREAM)
        // Per-dispatch GBLEND was recorded before each release to the display.
#elif defined(ROTHKO_LAB_GPU_CLIENT)
        // Only masks. Neither input nor output pixels belong in PMSG.
        rothkoTrace35("GCLIENT", 3, csfSubmit.rows, csfSubmit.guards);
#elif defined(ROTHKO_LAB_GPU_SURFACE)
        // Never log source pixels, computed colors or coordinates.
        rothkoTrace35("GBLEND", csfJob.surface.frame, csfSubmit.rows, csfSubmit.guards);
#else
        // Record only the fixed, validated target after HALT and cache clean.
        if (csfSubmit.phase == RothkoCsf::Submit::completed) {
            using C = RothkoCsf::Compute;
            for (unsigned i = 0; i < C::height*C::pairs; i += 2)
                rothkoTrace35("GPIXEL", i, csfSubmit.pixels[i], csfSubmit.pixels[i+1]);
        }
#endif
#endif
#endif
        return true;
    }
};
#endif

struct GpuStatusBus {
    volatile uint32_t *ram, *irq, *shared;
    G exchange;
    bool attempted;

    bool ready() const {
        return ram && irq && shared && meters.spm && meters.powered(meters.spm[0xf04/4]);
    }
    uint32_t load(unsigned off) const { return ram[off/4]; }
    uint32_t status(unsigned off) const { return irq[off/4]; }
    void store(unsigned off, uint32_t value) { ram[off/4] = value; }
    void signal(unsigned off, uint32_t bits) { irq[off/4] = bits; barrier(); }
    static void barrier() { __asm__ volatile("dsb sy" ::: "memory"); }

#if defined(ROTHKO_LAB_AS0)
    void roundTrip() {
        if (!csfMemory || !ready() || shared[0x1c/4] != 1 || shared[0x2c/4] != 1) return;
        struct Registers {
            bool idle() const { return !meters.mali[0x700/4] && !meters.mali[0x704/4]; }
            uint32_t read(unsigned offset) const { return meters.asPage[offset/4]; }
            void write(unsigned offset, uint32_t data) {
                const_cast<volatile uint32_t *>(meters.asPage)[offset/4] = data;
            }
            void barrier() { __asm__ volatile("dsb sy" ::: "memory"); }
            void delay() { IODelay(1); }
        } registers;
#if defined(ROTHKO_LAB_MCU)
        auto *base = static_cast<uint8_t *>(csfMemory->getBytesNoCopy());
        McuBus mcu{const_cast<volatile uint32_t *>(meters.mali), base + csfResult[2]};
        mcuMark(0);
#if defined(ROTHKO_LAB_GPU_TILE)
        tilePower(1);
#endif
        if (registers.idle() && mcu.powerOn())
            asTrial.run(registers, csfRoot, [&mcu] { return mcu.run(); });
        mcuMark(19, asTrial.phase);
        mcu.powerOff();
#if defined(ROTHKO_LAB_GPU_TILE)
        if (mcuSteps == 63 && ready() && shared[0x1c/4] == 1 && shared[0x2c/4] == 1)
            tilePower(2);
#endif
        mcuMark(20, mcuSteps);
        rothkoTrace35("GQUIET", mcuSteps, asTrial.phase, asTrial.pinned);
        // Give GPUEB a separate scheduling interval after the last GPU access.
        IOSleep(5);
        mcuMark(46);
#else
        asTrial.run(registers, csfRoot);
#endif
    }
#endif
#if defined(ROTHKO_LAB_GPU_HOLD)
    // An L2 request can time out before the MCU interface is started.
    // Preserve both references even on that partial bring-up path.
    bool usedMcu() const {
        return (mcuSteps & 1) || mcuTrial.phase >= RothkoCsf::Interface::waiting;
    }
#endif
    // Single owner: the lab worker, independently of any USB request.
    void start(uint64_t now) {
        attempted = true;
        unsigned path[4];
        if (!meters.gpuPath(path) || path[0] != 0x3312 || !meters.sram || !meters.mbox) return;
        ram = const_cast<volatile uint32_t *>(meters.sram);
        irq = const_cast<volatile uint32_t *>(meters.mbox);
        const uint32_t value = load(G::gpr13);
        if (!G::present(value) || ((status(G::send) | status(G::recv)) & G::mask)) return;
        shared = reinterpret_cast<volatile uint32_t *>(ml_io_map(G::shared, G::size));
        if (!ready() || load(G::gpr13) != value) return;
        // Only the first MEM_ID_GPUFREQ extent, never MEM_ID_LOG.
        for (unsigned i = 0; i < G::size/4; ++i) shared[i] = 0;
        barrier();
        exchange.begin(*this, now);
    }
    void sample(unsigned op, unsigned *v) const {
        const bool done = exchange.phase == G::Phase::completed && shared;
        if (op == 35) {
            v[0] = attempted ? 1 + unsigned(exchange.phase) : 0;
            v[1] = done && exchange.result == 0;
            v[2] = done ? shared[0xc4/4] : 0;
            v[3] = done ? shared[0xd0/4] : 0;
        } else {
            v[0] = done ? shared[0x1c/4] : 0;
            v[1] = done ? shared[0x44/4] : 0;
            v[2] = done ? shared[0x48/4] : 0;
            v[3] = done ? shared[0xcc/4] : 0;
        }
    }
} gpuBus{};
#if defined(ROTHKO_LAB_GPU_ID)
Rothko::GpuIdTrial gpuTrial{};
#endif
}
#endif
#endif
#endif

extern "C" void rothkoHex32(const char tag3[3], uint32_t val)
{
#if defined(ROTHKO_LAB_ECM)
    if (tag3[0] == 'H' && tag3[1] == 'G' && tag3[2] == 'R')
        labSamples.gear = val;
    if (tag3[0] == 'V' && tag3[1] == 'S' && tag3[2] == 'T')
        __atomic_store_n(&labSamples.mode, val, __ATOMIC_RELEASE);
#endif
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

static unsigned formatStage(char (&buf)[192], const char *tag, const char *detail)
{
    uint32_t n = 0;
    auto push = [&](const char *p) {
        if (!p) return;
        while (*p && n < sizeof(buf) - 2) buf[n++] = *p++;
    };
    push("[S]"); push(tag);
    if (detail) { push(": "); push(detail); }
    buf[n++] = '\n';
    return n;
}

extern "C" void rothkoPmsgStage(const char *tag, const char *detail)
{
    if (!gHeader) return;
    char buf[192];
    const unsigned n = formatStage(buf, tag, detail);
    writeBytes(buf, n, kPmsgCap, true);
#if defined(ROTHKO_FAST_RESET)
    if (!__builtin_strcmp(tag, "K70PAN") || !__builtin_strcmp(tag, "K70DAT")) finishSample();
#endif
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

extern "C" uint64_t rothkoLaunchdTime(void) { return rothkoTraceUsec(); }

extern "C" unsigned rothkoTrace35(const char *, unsigned long long, unsigned long long, unsigned long long);

// rothko DT watchdog@1c00b000 (mt6989-wdt, mt6589-wdt). Match the
// shipping mtk_wdt_ping. Never change mode, length or reset configuration.
// PID 1 can service the cache window only on a new numbered header.
// After the last header, positive kevent_id results or successful PID 1
// spawns allow three reloads by default. Only the first armed display
// attempt can use the extended budget in rothkoEventProgress.
static volatile uint32_t *cacheWdt;
#if defined(ROTHKO_FAST_RESET)
static unsigned priorTries, armedTries;
#if defined(ROTHKO_LAB_ECM) || defined(ROTHKO_TEST_RESET)
// The diagnostic channel does not own the watchdog or the pmsg buffer.
// It must be possible to report an unavailable ring without overwriting it.
static unsigned observedTries, ringState;
#if defined(ROTHKO_DEDICATED_DATA) && defined(ROTHKO_RESIDENT)
static bool wrappedLog;
#endif
#endif
static constexpr unsigned trailerBytes = 16;
static const char digits[] = "0123456789abcdef";

static bool validLog()
{
    return gHeader && gHeader[0] == 0x43474244U && gHeader[1] == gHeader[2] && gHeader[1] <= kPmsgCap;
}

static bool matches(volatile const uint8_t *data, const char *text, unsigned length)
{
    for (unsigned i = 0; i < length; ++i) if (data[i] != text[i]) return false;
    return true;
}

static uint32_t logCrc(volatile const uint32_t *words, unsigned length)
{
    uint32_t crc = ~0u;
    // Aligned accesses to the reserved mapping, one load per four bytes.
    for (unsigned i = 0; i < length / 4; ++i) {
        crc ^= words[i];
        for (unsigned j = 0; j < 32; ++j) crc = (crc >> 1) ^ (0xedb88320U & (0u - (crc & 1)));
    }
    const auto *bytes = reinterpret_cast<volatile const uint8_t *>(words);
    for (unsigned i = length & ~3u; i < length; ++i) {
        crc ^= bytes[i];
        for (unsigned j = 0; j < 8; ++j) crc = (crc >> 1) ^ (0xedb88320U & (0u - (crc & 1)));
    }
    return ~crc;
}

// Read before the first UFSIN write. Never use a scratch word in ramoops.
// A previously started trace, including a partial one, is always left alone.
static void inspectPrevious()
{
#if defined(ROTHKO_LAB_ECM) || defined(ROTHKO_TEST_RESET)
    ringState = !gHeader ? 1 : gHeader[0] != 0x43474244U ? 2 :
        gHeader[1] != gHeader[2] ? 3 : gHeader[1] > kPmsgCap ? 4 : 0;
#endif
#if defined(ROTHKO_DEDICATED_DATA) && defined(ROTHKO_RESIDENT) && \
    (defined(ROTHKO_LAB_ECM) || defined(ROTHKO_TEST_RESET))
    // A full Android circular buffer can have start != size. Never append
    // to it. Do not classify a torn or oversized header as a wrapped log.
    wrappedLog = ringState == 3 && gHeader[1] < kPmsgCap && gHeader[2] == kPmsgCap;
#endif
    if (!validLog()) { gHeader = nullptr; return; }
    const auto *words = gHeader + 3;
    const auto *bytes = reinterpret_cast<volatile const uint8_t *>(words);
    const unsigned n = gHeader[1];
    for (unsigned i = 0; i + 16 <= n; ++i) {
        if (bytes[i] != 'K' || !matches(bytes + i, ROTHKO_UFS_PREFIX "UFSIN!\n", 16)) continue;
#if defined(ROTHKO_LAB_ECM) || defined(ROTHKO_TEST_RESET)
        ringState = 5;
#endif
        gHeader = nullptr;
        const auto *tail = bytes + n - trailerBytes;
        if (!matches(tail, "F44:R", 5) || tail[5] < '4' || tail[5] > '5' ||
            tail[6] != ':' || tail[15] != '\n') return;
        const uint32_t crc = logCrc(words, n - trailerBytes);
        for (unsigned j = 0; j < 8; ++j)
            if (tail[7+j] != digits[(crc >> (28 - 4*j)) & 15]) return;
        priorTries = tail[5] - '0';
#if defined(ROTHKO_LAB_ECM) || defined(ROTHKO_TEST_RESET)
        ringState = 6;
#endif
        return;
    }
}

static bool resetReady()
{
    return cacheWdt && cacheWdt[0] == 125 && cacheWdt[1] == 51200;
}

static void requestReset()
{
    // Rothko FDT: arm,psci-1.0 via SMC. Like ArmDTPlatform::platformStageReset,
    // request SYSTEM_RESET without a reboot target. If it returns, leave the
    // existing watchdog alone. Never write its length, mode or scratch registers.
    __asm__ volatile("dsb sy" ::: "memory");
#if defined(ROTHKO_TEST_RESET)
    rothkoTestReset(0x84000009, 0, 0, 0);
#else
    register uint64_t x0 __asm__("x0") = 0x84000009;
    register uint64_t x1 __asm__("x1") = 0;
    register uint64_t x2 __asm__("x2") = 0;
    register uint64_t x3 __asm__("x3") = 0;
    __asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
                     : : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
                         "x12", "x13", "x14", "x15", "x16", "x17", "cc", "memory");
#endif
}

#if defined(ROTHKO_LAB_ECM) || defined(ROTHKO_TEST_RESET)
static bool firstWithoutLog()
{
    if (observedTries != 5 || gHeader || armedTries || priorTries) return false;
#if defined(ROTHKO_DEDICATED_DATA) && defined(ROTHKO_RESIDENT)
    if (ringState == 3 && wrappedLog) return true;
#endif
    return ringState == 2;
}
#endif

extern "C" void rothkoObserveSlot(const uint8_t *ctl)
{
    // CRC checked by the UFS caller. Require active, unconfirmed B and healthy A.
    static const char header[] = "_b\0\0BCAB\1\2";
    if (!matches(ctl, header, 10) || !(ctl[12] & 128) || !(ctl[12] & 15) ||
        ctl[13] || (ctl[14] & 128) || (ctl[14] & 15) <= (ctl[12] & 15) || ctl[15]) return;
    unsigned tries = (ctl[14] >> 4) & 7;
    if (tries > 5) return;
#if defined(ROTHKO_LAB_ECM) || defined(ROTHKO_TEST_RESET)
    observedTries = tries;
    // A missing DBGC signature disables every retained-log write. Keep
    // the existing bounded pilot available on the first verified B boot.
    if (firstWithoutLog() && !cacheWdt)
        cacheWdt = reinterpret_cast<volatile uint32_t *>(ml_io_map(0x1c00b000, 0x100));
#endif
    // The lab-only retry path runs during GPT discovery, before Data opens.
    // Only the bootloader consumes attempts. Do not modify any slot metadata.
    // Reuse the retained-log reset even if the previous OS unmounted cleanly
    // and there was no reset trailer. Never extend another B attempt.
    bool retry = priorTries && tries < priorTries;
#if defined(ROTHKO_LAB_TIMED_RETURN)
    if (tries < 5) retry = true;
#endif
    if (retry) {
        cacheWdt = reinterpret_cast<volatile uint32_t *>(ml_io_map(0x1c00b000, 0x100));
        if (resetReady()) {
            __atomic_store_n(&sealed, 1u, __ATOMIC_RELEASE);
            requestReset();
        }
        return;
    }
    if (!validLog()) return;
    rothkoTrace35("SLOT", tries, ctl[12] & 15, ctl[14] & 15);
    // Pilot only. Without retained evidence the remaining attempts run normally.
    if (tries >= 4) {
        if (!cacheWdt) cacheWdt = reinterpret_cast<volatile uint32_t *>(ml_io_map(0x1c00b000, 0x100));
        if (resetReady()) armedTries = tries;
    }
}

#if defined(ROTHKO_LAB_ECM) || defined(ROTHKO_TEST_RESET)
extern "C" int rothkoUsbPilot(void)
{
    return !frozen() && observedTries == 5;
}
#endif

static __attribute__((unused)) bool timedPilot()
{
    if (frozen() || !resetReady()) return false;
#if defined(ROTHKO_LAB_ECM) || defined(ROTHKO_TEST_RESET)
    if (firstWithoutLog()) return true;
#endif
    return armedTries == 5;
}

#if defined(ROTHKO_TRANSPORT_PROBE)
#include "Mtu3Probe.h"
#if defined(ROTHKO_LAB_ACM)
#include <IOKit/IOLib.h>
#include "Mtu3Log.h"
struct Mtu3Bus {
    static constexpr unsigned phyBase = 0x4000;
    volatile uint32_t *mac, *phy;
    bool map() {
        mac = reinterpret_cast<volatile uint32_t *>(ml_io_map(0x11201000, 0x3000));
        phy = reinterpret_cast<volatile uint32_t *>(ml_io_map(0x11e40000, 0x400));
        return mac && phy;
    }
    static void note(const char *tag, unsigned value) { rothkoHex32(tag, value); }
    static void delay(unsigned us) { IODelay(us); }
    volatile uint32_t *reg(unsigned off) {
        return off >= phyBase ? phy + (off-phyBase)/4 : mac + off/4;
    }
    unsigned read(unsigned off) { return *reg(off); }
    void put(unsigned off, unsigned value) {
        *reg(off) = value;
        __asm__ volatile("dsb sy" ::: "memory");
    }
    void receive(uint8_t *data, unsigned n) { receiveAt(0x300, data, n); }
    void receiveAt(unsigned off, uint8_t *data, unsigned n) {
        for (unsigned i = 0; i < n; i += 4) {
            const unsigned v = read(off);
            for (unsigned j = 0; j < 4 && i+j < n; ++j) data[i+j] = uint8_t(v >> (8*j));
        }
    }
    void send(unsigned off, const uint8_t *data, unsigned n) {
        auto *fifo = reg(off);
        while (n >= 4) {
            uint32_t v;
            __builtin_memcpy(&v, data, 4);
            *fifo = v;
            n -= 4;
            data += 4;
        }
        if (n >= 2) {
            *reinterpret_cast<volatile uint16_t *>(fifo) = uint16_t(data[0]) | (uint16_t(data[1])<<8);
            n -= 2;
            data += 2;
        }
        if (n) *reinterpret_cast<volatile uint8_t *>(fifo) = *data;
        __asm__ volatile("dsb sy" ::: "memory");
    }
};
#if defined(ROTHKO_LIVE_ACM)
static Rothko::Mtu3Log<Mtu3Bus> liveLog{};
static unsigned liveReady, liveBusy;
#if defined(ROTHKO_LAB_MCU)
namespace {
#if defined(ROTHKO_LAB_GPU_RELEASE)
bool McuBus::beforeL2Off()
{
    auto &channel = gpuTrial.power;
    if (!gpuBus.ready()) return false;
    const auto prior = gpuBus.load(G::footprint);
    mcuMark(69, prior);
    mcuMark(74, gpuBus.shared[11]);
    if (!channel.beforeL2Off(gpuBus, rothkoTraceUsec())) return false;
    mcuMark(70, channel.command);
    while (channel.poll(gpuBus, rothkoTraceUsec(), 100000) == G::Phase::waiting)
        IODelay(5);
    mcuMark(71, unsigned(channel.phase));
    if (channel.phase != G::Phase::completed || !gpuBus.ready()) return false;
    const auto after = gpuBus.load(G::footprint);
    const auto dvfs = gpuBus.shared[0xcc/4];
    rothkoTrace35("GPRE", prior, after, dvfs);
    mcuMark(72, after);
    mcuMark(73, dvfs);
    mcuMark(75, gpuBus.shared[11]);
    return channel.matchesL2(gpuBus, G::L2::prepared);
}
#endif
// Run in the worker, outside liveBusy. Preserve the last completed boundary
// on the host even when the next MMIO stalls before the normal USB reply.
void mcuMark(unsigned step, unsigned value) {
    rothkoHex32("MGS", step);
    rothkoHex32("MGV", value);
    for (unsigned n = 0; n < 20; ++n) {
        if (!__atomic_load_n(&liveReady, __ATOMIC_ACQUIRE) || frozen()) return;
        if (!__atomic_exchange_n(&liveBusy, 1u, __ATOMIC_ACQUIRE)) {
            const bool sent = __atomic_load_n(&liveReady, __ATOMIC_ACQUIRE) &&
                              liveLog.event("MCUSTEP", step, value, unsigned(rothkoTraceUsec()/1000));
            __atomic_store_n(&liveBusy, 0u, __ATOMIC_RELEASE);
            if (sent) { IODelay(250); return; }
        }
        IODelay(25);
    }
}
}
#endif
#if defined(ROTHKO_LAB_ECM)
extern "C" kern_return_t kernel_thread_start(void (*)(void *, wait_result_t), void *, thread_t *);
extern "C" void thread_deallocate(thread_t);
extern "C" thread_t current_thread(void);
extern "C" kern_return_t thread_terminate(thread_t);

using Rothko::Ecm;
#if defined(ROTHKO_LAB_BACKLIGHT)
extern "C" bool rothkoLight(unsigned, unsigned *);
#endif
static unsigned previewBusy, previewSeq, pages, reload;
extern "C" void rothkoTouchCounts(unsigned polls, unsigned reports)
{
    labSamples.touch(polls, reports);
}
static uint16_t *preview;

extern "C" void rothkoPreview(const void *source, uint64_t stride, unsigned seq, const uint8_t *changed)
{
    if (__atomic_exchange_n(&previewBusy, 1u, __ATOMIC_ACQUIRE)) return;
    if (preview) {
        Ecm::sample(preview, source, stride, changed,
                    __atomic_load_n(&previewSeq, __ATOMIC_RELAXED), seq);
#if defined(ROTHKO_LAB_SWIPE) && defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_MALI_METAL)
        if (seq <= 6) startupLock.observe(preview, seq);
#endif
        __atomic_store_n(&previewSeq, seq, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&previewBusy, 0u, __ATOMIC_RELEASE);
}

static void setPreview(uint16_t *buffer)
{
    while (__atomic_exchange_n(&previewBusy, 1u, __ATOMIC_ACQUIRE)) IOSleep(1);
    preview = buffer;
    __atomic_store_n(&previewSeq, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&previewBusy, 0u, __ATOMIC_RELEASE);
}

static void answer(Ecm &e, uint8_t *image)
{
    unsigned seq = __atomic_load_n(&previewSeq, __ATOMIC_ACQUIRE);
    const unsigned ms = unsigned(rothkoTraceUsec()/1000);
#if defined(ROTHKO_LAB_GPU_RELEASE)
    if (e.command == 150) {
        static_assert(sizeof(gpuCapture.data) <= Ecm::bytes, "GPU snapshot capacity");
        const unsigned n = gpuCapture.copy(image);
        e.response(n ? 0 : (gpuCapture.incomplete() ? 5 : 3), ms, seq, n);
        return;
    }
#endif
    if (e.command == 3) {
        if (!image || !seq || __atomic_exchange_n(&previewBusy, 1u, __ATOMIC_ACQUIRE)) {
            e.response(image ? 1 : 2, ms, seq, 0);
            return;
        }
        seq = __atomic_load_n(&previewSeq, __ATOMIC_RELAXED);
        __builtin_memcpy(image, preview, Ecm::bytes);
        __atomic_store_n(&previewBusy, 0u, __ATOMIC_RELEASE);
        ++e.captured;
        e.response(0, ms, seq, Ecm::bytes);
    } else {
        e.response(0, ms, seq, 0);
        if (e.command == 2) {
            Ecm::store(e.reply+44, pages);
            Ecm::store(e.reply+48, reload);
            unsigned polls, touches;
            labSamples.readTouch(polls, touches);
            Ecm::store(e.reply+52, touches);
            Ecm::store(e.reply+56, polls);
#if defined(ROTHKO_LAB_BACKLIGHT)
        } else if (e.command >= 146 && e.command <= 149) {
            unsigned result[4] = {};
            if (!rothkoLight(e.command, result)) e.reply[19] = 3;
            else __builtin_memcpy(e.reply+44, result, sizeof(result));
#endif
        } else if (e.command == 18) {
            Ecm::store(e.reply+44, observedTries);
            Ecm::store(e.reply+48, ringState);
            Ecm::store(e.reply+52, armedTries);
            Ecm::store(e.reply+56, resetReady() ? 1 : 0);
#if defined(ROTHKO_LAB_GPUEB)
#if defined(ROTHKO_LAB_GPU_ID)
#if defined(ROTHKO_LAB_CSF)
#if defined(ROTHKO_LAB_AS0)
#if defined(ROTHKO_LAB_MCU)
        } else if (e.command == 48) {
            Ecm::store(e.reply+44, mcuTrial.phase);
            Ecm::store(e.reply+48, mcuTrial.flags);
            Ecm::store(e.reply+52, mcuTrial.version);
            Ecm::store(e.reply+56, mcuTrial.status);
        } else if (e.command == 49) {
            Ecm::store(e.reply+44, mcuSteps);
            Ecm::store(e.reply+48, mcuIrq);
            Ecm::store(e.reply+52, mmuIrq);
            Ecm::store(e.reply+56, mcuEnd);
#endif
        } else if (e.command == 47) {
            Ecm::store(e.reply+44, asTrial.phase | (asTrial.pinned ? 256u : 0u));
            Ecm::store(e.reply+48, asTrial.checks);
            Ecm::store(e.reply+52, asTrial.observed);
            Ecm::store(e.reply+56, asTrial.faults);
#endif
        } else if (e.command == 46) {
#if defined(ROTHKO_LAB_MALI_LIVE)
            Ecm::store(e.reply+44, liveStats.entered);
            Ecm::store(e.reply+48, liveStats.maximum);
            Ecm::store(e.reply+52, liveStats.packed());
            Ecm::store(e.reply+56, liveStats.last);
        } else if (e.command == 153) {
            Ecm::store(e.reply+44, liveStats.entered);
            Ecm::store(e.reply+48, liveStats.succeeded);
            Ecm::store(e.reply+52, liveStats.failed);
            Ecm::store(e.reply+56, liveStats.large);
        } else if (e.command == 154) {
            Ecm::store(e.reply+44, liveTiming.phase);
            Ecm::store(e.reply+48, liveTiming.extract);
            Ecm::store(e.reply+52, liveTiming.groupAck);
            Ecm::store(e.reply+56, liveTiming.streamAck);
        } else if (e.command == 155) {
            Ecm::store(e.reply+44, liveTiming.slowest);
            Ecm::store(e.reply+48, liveTiming.extended);
            Ecm::store(e.reply+52, liveTiming.recovered);
            Ecm::store(e.reply+56, liveTiming.failureUs);
        } else if (e.command == 156) {
            Ecm::store(e.reply+44, liveBoundary.tested);
            Ecm::store(e.reply+48, liveBoundary.passed);
            Ecm::store(e.reply+52, liveBoundary.lastBytes);
            Ecm::store(e.reply+56, liveBoundary.lastSpan);
        } else if (e.command == 157) {
            Ecm::store(e.reply+44, liveBoundary.fatal);
            Ecm::store(e.reply+48, liveBoundary.fault);
            Ecm::store(e.reply+52, liveBoundary.failureBytes);
            Ecm::store(e.reply+56, liveBoundary.failureSpan);
#if defined(ROTHKO_LAB_SWIPE) && defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_MALI_METAL)
        } else if ((e.command >= 158 && e.command <= 169) || (e.command >= 182 && e.command <= 192)) {
            const unsigned start = e.command < 170 ? (e.command - 158) * 4
                : ROTHKO_MALI_ICON_V1_WORDS + (e.command - 182) * 4;
            for (unsigned i = 0; i < 4; ++i)
                Ecm::store(e.reply+44+4*i, __atomic_load_n(&iconWords[start+i], __ATOMIC_RELAXED));
        } else if (e.command == 199) {
            for (unsigned i = 0; i < 4; ++i)
                Ecm::store(e.reply+44+4*i, conversionLog.total(i));
        } else if (e.command == 193) {
            Ecm::store(e.reply+44, rothkoHostShutdown());
        } else if (e.command >= 194 && e.command <= 198) {
            const unsigned g = e.command - 193;
            __atomic_store_n(&hostGesturePending, g, __ATOMIC_RELEASE);
            Ecm::store(e.reply+44, g);
        } else if (e.command >= 170 && e.command <= 181) {
            for (unsigned i = 0; i < 2; ++i) {
                const auto row = conversionLog.read((e.command - 170) * 2 + i);
                Ecm::store(e.reply+44+8*i, uint32_t(row >> 32));
                Ecm::store(e.reply+48+8*i, uint32_t(row));
            }
#endif
#else
            __builtin_memcpy(e.reply+44, csfResult, 16);
#endif
#endif
        } else if (e.command == 44 || e.command == 45) {
            __builtin_memcpy(e.reply+44, e.command == 44 ? gpuTrial.as0 : gpuTrial.smmu, 16);
        } else if (e.command == 42 || e.command == 43) {
            __builtin_memcpy(e.reply+44, e.command == 42 ? gpuTrial.present : gpuTrial.features, 16);
        } else if (e.command == 40) {
            Ecm::store(e.reply+44, gpuBus.shared ? gpuBus.shared[0xc8/4] : 0);
            Ecm::store(e.reply+48, gpuTrial.activeResult);
            Ecm::store(e.reply+52, gpuTrial.idleResult);
            Ecm::store(e.reply+56, gpuBus.shared ? gpuBus.shared[0x2c/4] : 0);
        } else if (e.command == 41) {
            __builtin_memcpy(e.reply+44, gpuTrial.clocks, 16);
        } else if (e.command == 37) {
            Ecm::store(e.reply+44, unsigned(gpuTrial.state));
            Ecm::store(e.reply+48, gpuTrial.onResult);
            Ecm::store(e.reply+52, gpuTrial.offResult);
            Ecm::store(e.reply+56, gpuBus.shared ? gpuBus.shared[0x1c/4] : 0);
        } else if (e.command == 38 || e.command == 39) {
            __builtin_memcpy(e.reply+44, e.command == 38 ? gpuTrial.id : gpuTrial.path, 16);
#endif
        } else if (e.command == 35 || e.command == 36) {
            unsigned v[4];
            gpuBus.sample(e.command, v);
            __builtin_memcpy(e.reply+44, v, sizeof(v));
#endif
        } else if (e.command == 22 || e.command == 23 || e.command >= 26) {
            unsigned v[4];
            if (!labSamples.read(e.command, v)) e.response(3, ms, seq, 0);
            else __builtin_memcpy(e.reply+44, v, sizeof(v));
        } else if (e.command == 24) {
            Ecm::store(e.reply+44, labSamples.gear);
            Ecm::store(e.reply+48, timedPilot() ? 1 : 0);
            Ecm::store(e.reply+52, __atomic_load_n(&labSamples.readbacks, __ATOMIC_RELAXED));
            Ecm::store(e.reply+56, __atomic_load_n(&labSamples.mismatches, __ATOMIC_RELAXED));
#if defined(ROTHKO_LAB_METERS)
        } else if (e.command >= 10) {
            unsigned v[4];
            if (!meters.read(e.command, v)) e.response(4, ms, seq, 0);
            else __builtin_memcpy(e.reply+44, v, sizeof(v));
#endif
        } else if (e.command >= 4) {
            unsigned v[4];
            if (!labSamples.read(e.command, v)) e.response(3, ms, seq, 0);
            else __builtin_memcpy(e.reply+44, v, sizeof(v));
        }
    }
}

// Service control requests independently of ACM DTR and boot trace frequency.
// Freeze a second copy for the duration of a transfer. Never wait for the host.
#if defined(ROTHKO_LAB_RAM_SWEEP)
extern "C" void rothkoRamSweep(void);
static void sweepWorker(void *, wait_result_t)
{
    rothkoRamSweep();
    thread_terminate(current_thread());
}
#endif

#if defined(ROTHKO_LAB_MALI_LIVE)
extern "C" {
void rothkoMaliLiveLock(void *client);
void rothkoMaliLiveUnlock(void *client);
int rothkoMaliLiveMap(void *client, uint64_t va, uint64_t pa,
                      uint8_t rd, uint8_t wr, uint8_t ex, uint8_t attr_idx);
int rothkoMaliLiveUnmap(void *client, uint64_t va);
int rothkoMaliLiveTranslate(void *client, uint64_t va, uint64_t *pa_out, uint64_t *pte_out);
void rothkoMaliLiveComplete(void *client, uint64_t group_id, uint32_t subq_idx,
                            uint64_t fence, uint32_t fault_flags);
}

namespace {
enum MaliLiveOp : uint32_t {
    kMaliLiveOpSubmit = 1U,
    kMaliLiveOpClose  = 2U,
};

struct MaliLiveWork {
    void *client;
    uint64_t pgd_pa;
    uint64_t group_id;
    uint64_t core_mask;
    uint32_t csg_slot;
    uint32_t subq_idx;
    uint64_t stream_addr;
    uint32_t stream_size;
    uint64_t fence;
    uint32_t op;
    uint64_t postedUs;
    bool render;
};
using LiveSlot = RothkoMaliXnu::LiveSlot;
static LiveSlot gMaliSlot{};
static uint32_t gMaliLatestFlush = 0;
static MaliLiveWork gMaliWork{};
static constexpr unsigned kMaliLiveErrBusy = 7U;
static constexpr uint32_t kMaliFaultFatal = 2U;
static constexpr uint32_t kMaliFaultQuarantine = 4U;

struct LiveAsRegisters {
    bool idle() const { return !meters.mali[0x700/4] && !meters.mali[0x704/4]; }
    uint32_t read(unsigned offset) const { return meters.asPage[offset/4]; }
    void write(unsigned offset, uint32_t data) {
        const_cast<volatile uint32_t *>(meters.asPage)[offset/4] = data;
    }
    void barrier() { __asm__ volatile("dsb sy" ::: "memory"); }
    void delay() { IODelay(1); }
};

struct LiveMcuBus {
    volatile uint32_t *gpu;
    uint8_t *sharedCpu;
    uint8_t *csg0Cpu;
    uint64_t streamAddr = 0;
    uint32_t streamSize = 0;
    uint32_t extract = 0;
    uint32_t lastSo = 0;
    uint32_t lastGo = 0;
    unsigned phase = 1;
    unsigned fatalWord = 0, faultWord = 0;
    bool extended = false;
    bool streamOk = false;
    bool terminated = false;

    static void barrier() { __asm__ volatile("dsb sy" ::: "memory"); }
    static void delay() { IODelay(10); }
    void write(unsigned off, uint32_t value) { gpu[off/4] = value; barrier(); }
    unsigned reg(unsigned off) const { return gpu[off/4]; }
    unsigned asReg(unsigned off) const { return meters.asPage[off/4]; }
    unsigned status() const { return gpu[0x704/4]; }
    static void mark(unsigned step, unsigned value) { mcuMark(step, value); }
    static void ready(unsigned version) { mcuMark(9, version); }

    bool wait(unsigned off, uint32_t mask, uint32_t expected) {
        for (unsigned i = 0; i < 2000; ++i) {
            if ((gpu[off/4] & mask) == expected) return true;
            delay();
        }
        return false;
    }
    bool fault() {
        mcuIrq |= gpu[0x20/4];
        mmuIrq |= meters.asPage[0];
        return RothkoCsf::Interface::faulted(mcuIrq, mmuIrq);
    }
    bool flush() {
        constexpr unsigned bit = 1u << 17;
        if (gpu[0x20/4] & bit) write(0x24, bit);
        write(0x30, 0x3304);
        if (!wait(0x20, bit, bit)) return false;
        write(0x24, bit);
        return true;
    }
    bool flushAs0() {
        auto *as = const_cast<volatile uint32_t *>(meters.asPage);
        as[0x004/4] = (1u << 16);
        as[0x410/4] = 0x2Fu;
        as[0x414/4] = 0u;
        barrier();
        as[0x418/4] = 2u; // MALI_AS_CMD_LOCK
        barrier();
        bool lockOk = false;
        for (unsigned i = 0; i < 2000; ++i) {
            if (!(as[0x428/4] & 1u)) { lockOk = true; break; }
            IODelay(1);
        }
        const bool cacheOk = lockOk && flush();
        as[0x418/4] = 3u; // MALI_AS_CMD_UNLOCK
        barrier();
        bool unlockOk = false;
        for (unsigned i = 0; i < 2000; ++i) {
            if (!(as[0x428/4] & 1u)) { unlockOk = true; break; }
            IODelay(1);
        }
        as[0x004/4] = (1u << 16);
        barrier();
        return lockOk && cacheOk && unlockOk && !fault();
    }
    void control(unsigned value) {
        mcuMark(value ? 7 : 12, value);
        write(0x700, value);
        mcuMark(value ? 8 : 13, status());
    }
    uint32_t load(unsigned off) const {
        const auto *src = reinterpret_cast<const volatile uint32_t *>(sharedCpu + off);
        __asm__ volatile("dc ivac, %0\n dsb sy" :: "r"(src) : "memory");
        return *src;
    }
    void put(unsigned off, uint32_t value) {
        auto *dst = reinterpret_cast<volatile uint32_t *>(sharedCpu + off);
        *dst = value;
        __asm__ volatile("dc cvac, %0\n dsb sy" :: "r"(dst) : "memory");
    }
    uint64_t readCsg64(unsigned off) const {
        const auto *src = reinterpret_cast<const volatile uint64_t *>(csg0Cpu + off);
        __asm__ volatile("dc ivac, %0\n dsb sy" :: "r"(src) : "memory");
        return *src;
    }
    void putCsg64(unsigned off, uint64_t value) {
        auto *dst = reinterpret_cast<volatile uint64_t *>(csg0Cpu + off);
        *dst = value;
        __asm__ volatile("dc cvac, %0\n dsb sy" :: "r"(dst) : "memory");
    }
    void ring() { mcuDoorbell[0] = 1; barrier(); }
    void request(unsigned value) { put(RothkoCsf::Interface::input, value); mcuMark(value & 1 ? 11 : 10, value); ring(); }
    bool waitSh(unsigned off, uint32_t mask, uint32_t want) {
        for (unsigned i = 0; i < 5000; ++i) {
            if (status() != 1 || fault()) return false;
            if ((load(off) & mask) == want) return true;
            delay();
        }
        return false;
    }
    void notify(bool stream) {
        constexpr unsigned in = RothkoCsf::Interface::input, out = RothkoCsf::Interface::output;
        constexpr unsigned gi = 0x3000, go = 0x7000;
        if (stream) put(gi + 8, load(go + 8) ^ 1);
        put(in + 8, load(out + 8) ^ 1);
        ring();
    }
    bool beforeL2Off() {
        auto &channel = gpuTrial.power;
        if (!gpuBus.ready()) return false;
        if (!channel.beforeL2Off(gpuBus, rothkoTraceUsec())) return false;
        while (channel.poll(gpuBus, rothkoTraceUsec(), 100000) == G::Phase::waiting) IODelay(5);
        return channel.phase == G::Phase::completed && gpuBus.ready() &&
               channel.matchesL2(gpuBus, G::L2::prepared);
    }
    bool powerOn() {
        mcuMark(1);
        if (!mcuDoorbell || gpu[0x160/4] || gpu[0x220/4] || fault()) return false;
        mcuSteps |= 1;
        write(0x1a0, 1);
        if (!wait(0x160, 1, 1)) return false;
        mcuSteps |= 2;
        return true;
    }
    bool bootResident() {
        constexpr unsigned va = 0x04000000u;
        constexpr unsigned in = RothkoCsf::Interface::input, out = RothkoCsf::Interface::output;
        constexpr unsigned gi = 0x3000, go = 0x7000, si = 0x3400, so = 0x7200;
        constexpr unsigned present = 0x7700bbu;
        if (!flush()) return false;
        mcuSteps |= 4;
        if (load(0) || load(8) != va + in || load(12) != va + out ||
            load(16) != 8u || load(20) != 0xa0u || load(in) || load(out)) {
            return false;
        }
        control(2);
        unsigned version = 0;
        bool mcuReady = false;
        for (unsigned i = 0; i < 10000; ++i) {
            const unsigned st = status();
            version = load(0);
            if (st == 3 || fault()) return false;
            if (version && st == 1) { mcuReady = true; break; }
            delay();
        }
        if (!mcuReady) return false;
        ready(version);
        mcuTrial.version = version;
        mcuTrial.flags |= RothkoCsf::Interface::ready;
        if ((version >> 24) != 3) return false;

        const unsigned ack0 = load(out);
        const unsigned req0 = load(in);
        if ((req0 ^ ack0) & RothkoCsf::Interface::ping) return false;
        request(req0 ^ RothkoCsf::Interface::ping);
        bool pingOk = false;
        for (unsigned i = 0; i < 2000; ++i) {
            if (status() != 1 || fault()) return false;
            if ((load(out) ^ ack0) & RothkoCsf::Interface::ping) { pingOk = true; break; }
            delay();
        }
        if (!pingOk) return false;
        mcuTrial.phase = RothkoCsf::Interface::replied;
        mcuTrial.flags |= RothkoCsf::Interface::echo;

        const unsigned cores = gpu[0x100/4];
        if (version != 0x03060000u || cores != present ||
            load(0x1004) != va + gi || load(0x1008) != va + go ||
            load(0x100c) != 0x6c00u || load(0x1010) != 0x6c00u ||
            load(0x1040) != 0x7107fu || load(0x1014) != 8u || load(0x1018) != 12u ||
            load(0x1044) != va + si || load(0x1048) != va + so ||
            (load(go) & 7u) || (load(so) & 7u)) {
            rothkoTrace35("MLIVE", 45, version, cores);
            return false;
        }
        constexpr unsigned mask = 0xeu;
        const unsigned req = (load(in) & ~mask) | (~load(out) & mask);
        put(in + 0x10, 10000u);
        put(in + 0x14, 1300000u);
        put(in + 0x18, cores);
        put(in + 0x1c, 0u);
        put(in, req);
        ring();
        return waitSh(out, mask, req & mask) && status() == 1 && !fault();
    }
    bool executeStream(uint64_t allowCores64, bool render) {
        constexpr unsigned gi = 0x3000, go = 0x7000, si = 0x3400, so = 0x7200;
        constexpr unsigned present = 0x7700bbu;
        if (!allowCores64 || (allowCores64 & ~uint64_t(present))) return false;
        if (status() != 1 || fault() || (load(go) & 7u) || (load(so) & 7u)) {
            lastGo = load(go);
            lastSo = load(so);
            rothkoTrace35("MLIVE", 54, lastGo, lastSo);
            return false;
        }
        phase = 2;
        if (!flushAs0()) return false;

        __builtin_memset(csg0Cpu, 0, 16u * RothkoCsf::pageSize);
        cleanToPoc(csg0Cpu, 16u * RothkoCsf::pageSize);

        const uint32_t allowCores = static_cast<uint32_t>(allowCores64);
        const uint32_t coreLimit = static_cast<uint32_t>(__builtin_popcount(allowCores));

        auto addr = [&](unsigned off, uint64_t a) {
            put(off, static_cast<uint32_t>(a));
            put(off + 4, static_cast<uint32_t>(a >> 32));
        };
        addr(si + 0x10, streamAddr);
        put(si + 0x18, rothko_mali_stream_span(streamSize));
        addr(si + 0x30, 0x0401e000ULL);
        addr(si + 0x38, 0x0401f000ULL);
        put(si + 4, 1u << 8);
        const uint32_t csAckPrev = load(so);
        put(si, (csAckPrev & ~0x1507u) | 0x1501u);

        const auto ep = RothkoMaliXnu::Endpoints::select(allowCores, render);
        addr(gi + 0x20, ep.compute);
        addr(gi + 0x28, ep.fragment);
        put(gi + 0x30, ep.other);
        put(gi + 0x34, ep.request);
        addr(gi + 0x40, 0x04010000ULL);
        addr(gi + 0x48, 0x04017000ULL);
        put(gi + 0x50, 0u);
        put(gi + 0x54, 1u);
        const uint32_t csgAckPrev = load(go);
        const uint32_t groupReq = (csgAckPrev & ~0x17u) | ((~csgAckPrev) & 0x10u) | 1u;
        put(gi, groupReq);
        notify(true);

        unsigned peakCores = 0u;
        phase = 3;
        const bool groupReady = waitSh(go, 0x17u, groupReq & 0x17u);
        if (groupReady) phase = 4;
        if (groupReady && waitSh(so, 7u, 1u)) {
            putCsg64(0xe000u, streamSize);
            notify(true);
            phase = 5;
            // Restore the bounded pre-F46eu drain. Count crossings of the
            // shorter pilot limit separately, never replay a submitted job.
            for (unsigned i = 0; i < 250000u; ++i) {
                if (i == 50000u) extended = true;
                lastSo = load(so);
                lastGo = load(go);
                if (status() != 1 || fault() || (lastSo >> 30)) {
                    // CSF 3.6 CS output, see panthor_fw_cs_output_iface.
                    // Only the exception words are needed. Never export
                    // pointers, *_INFO words, or command-buffer contents.
                    if (lastSo & (1u << 30)) fatalWord = load(so + 0x84);
                    if (lastSo & (1u << 31)) faultWord = load(so + 0x80);
                    phase = 6;
                    break;
                }
                const unsigned rdy = reg(0x140) & present;
                if (rdy != peakCores && __builtin_popcount(rdy) > __builtin_popcount(peakCores)) {
                    peakCores = rdy;
                }
                const uint64_t pos = readCsg64(0xf000u);
                if (pos < extract || pos > streamSize) { phase = 7; break; }
                extract = static_cast<uint32_t>(pos);
                if (extract == streamSize) { streamOk = true; phase = 8; break; }
                IODelay(2);
            }
            rothkoTrace35("MLIVE", 6, extract | (uint64_t(coreLimit) << 16), peakCores);
            if (status() == 1 && !fault()) {
                put(si, load(si) & ~7u);
                notify(true);
                const bool csStopped = waitSh(so, 7u, 0u);
                put(gi, load(gi) & ~7u);
                notify(false);
                if (streamOk && csStopped) phase = 9;
                terminated = csStopped && waitSh(go, 7u, 0u);
                // Preserve the failing CS ACK before STOP changes it.
                if (streamOk) {
                    lastGo = load(go);
                    lastSo = load(so);
                }
            }
        } else {
            lastSo = load(so);
            lastGo = load(go);
            rothkoTrace35("MLIVE", 55, lastGo, lastSo);
        }
        if (!streamOk || !terminated) return false;
        phase = 10;
        if (!flush()) return false;
        phase = 11;
        return !fault();
    }
    bool haltResident() {
        constexpr unsigned in = RothkoCsf::Interface::input;
        if (status() == 1 && !fault()) {
            const uint32_t req = load(in);
            request(req | RothkoCsf::Interface::halt);
            for (unsigned i = 0; i < 2000; ++i) {
                if (status() == 2) { mcuTrial.flags |= RothkoCsf::Interface::halted; break; }
                delay();
            }
        }
        control(0);
        bool stopped = false;
        for (unsigned i = 0; i < 10000; ++i) {
            if (!status()) { mcuTrial.flags |= RothkoCsf::Interface::disabled; stopped = true; break; }
            delay();
        }
        fault();
        mcuEnd = status();
        if (!stopped || mcuEnd) return false;
        mcuSteps |= 8;
        if (!flush()) return false;
        mcuSteps |= 16;
        return true;
    }
};

static bool waitGpuebPower(bool on, bool active, uint32_t expectRes, uint32_t expectPwr, uint32_t expectAct) {
    uint64_t now = rothkoTraceUsec();
    if (!gpuTrial.power.power(gpuBus, now, on, active)) return false;
    while (gpuTrial.power.poll(gpuBus, rothkoTraceUsec(), 100000) == G::Phase::waiting)
        IODelay(5);
    return gpuTrial.power.phase == G::Phase::completed &&
           gpuTrial.power.result == expectRes &&
           gpuBus.ready() &&
           gpuBus.shared[0x1c/4] == expectPwr &&
           gpuBus.shared[0x2c/4] == expectAct;
}

struct MaliLiveSession {
    bool active = false;
    bool gpuebOn = false;
    bool gpuebActive = false;
    bool lpaePinned = false;
    bool mcuBooted = false;
    void *client = nullptr;
    uint64_t pgd_pa = 0ULL;
    uint64_t savedAs0Attr = 0ULL;
    IOBufferMemoryDescriptor *mem = nullptr;
    uint8_t *cpu = nullptr;
    uint8_t *sharedCpu = nullptr;
    uint8_t *csg0Cpu = nullptr;
    unsigned totalPages = 0U;
    unsigned totalBytes = 0U;
    uint64_t *mappedVas = nullptr;
    unsigned mappedCount = 0U;
    uint32_t submitCount = 0U;
};
static MaliLiveSession gMaliSession{};

static uint32_t closeMaliLiveSession() {
    auto &s = gMaliSession;
    if (!s.active && !s.gpuebOn && !s.gpuebActive && !s.lpaePinned && !s.mem && !s.mappedVas) {
        return 0U;
    }
    LiveAsRegisters registers{};
    LiveMcuBus mcu{const_cast<volatile uint32_t *>(meters.mali), s.sharedCpu, s.csg0Cpu};
    bool mcuHalted = !s.mcuBooted;
    bool ackOk = false;
    bool pwrOffOk = false;

    if (s.mcuBooted && s.sharedCpu) {
        mcuHalted = mcu.haltResident();
        s.mcuBooted = false;
    }
    if (s.lpaePinned) {
        asTrial.phase = RothkoCsf::As0::restoring;
        if (mcuHalted && !mcu.fault() && registers.idle() &&
            RothkoCsf::As0::update(registers, 0ULL, s.savedAs0Attr, 1ULL) &&
            !RothkoCsf::As0::get(registers, RothkoCsf::As0::table) &&
            RothkoCsf::As0::get(registers, RothkoCsf::As0::attr) == s.savedAs0Attr &&
            RothkoCsf::As0::get(registers, RothkoCsf::As0::cfg) == 1ULL &&
            registers.idle()) {
            const_cast<volatile uint32_t *>(meters.asPage)[0x004/4] = (1u << 16);
            registers.barrier();
            asTrial.faults |= registers.read(RothkoCsf::As0::fault);
            asTrial.checks |= 8u;
            asTrial.pinned = false;
            s.lpaePinned = false;
            asTrial.phase = asTrial.faults ? RothkoCsf::As0::faulted
                                           : (asTrial.checks == 15u ? RothkoCsf::As0::completed
                                                                    : RothkoCsf::As0::mismatch);
        } else {
            asTrial.phase = RothkoCsf::As0::restoreFailed;
        }
        rothkoTrace35("GQUIET", mcuSteps, asTrial.phase, asTrial.pinned);
    }

    if (s.gpuebActive && !s.lpaePinned && mcuHalted) {
        RothkoCsf::Shutdown drain{};
        drain.run(mcu, mcuSteps, asTrial);
        if (drain.observed) {
            rothkoTrace35("GRESET", drain.raw, drain.status, drain.mmu);
            rothkoTrace35("GASEND", drain.config, drain.asStatus, drain.mcu);
            ackOk = drain.acknowledge(mcu);
        }
        rothkoTrace35("MLIVE", 7, ackOk ? 1u : 0u, asTrial.phase);
        if (drain.clean() && ackOk && asTrial.phase == RothkoCsf::As0::completed) {
            IOSleep(50);
        } else {
            rothkoTrace35("MLIVE", 77, drain.raw, s.lpaePinned ? 1u : 0u);
        }
    }

    if (!s.lpaePinned && s.gpuebActive && LiveSlot::canIdle(mcuSteps, ackOk)) {
        if (gpuBus.ready() && gpuBus.shared[0x1c/4] == 1 && gpuBus.shared[0x2c/4] == 1) {
            if (waitGpuebPower(false, true, 0u, 1u, 0u)) {
                s.gpuebActive = false;
                rothkoTrace35("GREF", 41, gpuBus.shared[0x1c/4], gpuBus.shared[0x2c/4]);
            }
        }
    }
    if (!s.lpaePinned && s.gpuebOn && !s.gpuebActive) {
        if (gpuBus.ready() && gpuBus.shared[0x1c/4] == 1 && !gpuBus.shared[0x2c/4]) {
            if (waitGpuebPower(false, false, 0u, 0u, 0u)) {
                s.gpuebOn = false;
                pwrOffOk = true;
                rothkoTrace35("GREF", 42, gpuBus.shared[0x1c/4], gpuBus.shared[0x2c/4]);
            }
        }
    }
    rothkoTrace35("MLIVE", 8, pwrOffOk ? 1u : 0u, s.submitCount);

    s.active = false;
    uint32_t closeFaults = kMaliFaultFatal;
    if (mcuHalted && !s.lpaePinned && !s.gpuebOn && !s.gpuebActive && !asTrial.faults) {
        closeFaults = 0U;
    } else if (s.lpaePinned || s.gpuebActive || s.gpuebOn) {
        closeFaults = kMaliFaultFatal | kMaliFaultQuarantine;
    }

    if (!(closeFaults & kMaliFaultQuarantine)) {
        if (s.mappedCount > 0 && s.client) {
            rothkoMaliLiveLock(s.client);
            for (unsigned i = 0; i < s.mappedCount; ++i) {
                (void)rothkoMaliLiveUnmap(s.client, s.mappedVas[i]);
            }
            rothkoMaliLiveUnlock(s.client);
        }
        if (s.mem) {
            if (s.cpu && s.totalBytes) __builtin_memset(s.cpu, 0, s.totalBytes);
            s.mem->release();
        }
        if (s.mappedVas) IOFree(s.mappedVas, sizeof(uint64_t) * s.totalPages);
        s = {};
    }
    rothkoTrace35("MLIVE", 9, closeFaults, asTrial.checks);
    return closeFaults;
}

static bool openMaliLiveSession(void *client, uint64_t pgd_pa) {
    auto &s = gMaliSession;
    if (s.active || s.lpaePinned || !client || !pgd_pa ||
        (pgd_pa & 4095ULL) || pgd_pa >= (1ULL << 40) ||
        !gpuBus.ready() || gpuBus.exchange.phase != G::Phase::completed ||
        gpuBus.shared[0x1c/4] || gpuBus.shared[0x2c/4]) {
        rothkoTrace35("MLIVE", 11, gpuBus.shared ? gpuBus.shared[0x1c/4] : 99,
                      s.lpaePinned ? 1u : 0u);
        return false;
    }

    RothkoCsf::Layout layout{};
    if (!layout.parse(csfBlob, sizeof(csfBlob))) {
        rothkoTrace35("MLIVE", 20, 0, 0);
        return false;
    }
    constexpr unsigned csgPages = 16U;
    s = {};
    s.client = client;
    s.pgd_pa = pgd_pa;
    s.totalPages = layout.pages + csgPages;
    s.totalBytes = ((s.totalPages * RothkoCsf::pageSize) + 16383U) & ~16383U;
    s.mappedVas = static_cast<uint64_t *>(IOMalloc(sizeof(uint64_t) * s.totalPages));
    s.mem = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task,
        static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
        s.totalBytes, 16384);
    IOByteCount span = 0;
    uint64_t paBase = s.mem ? s.mem->getPhysicalSegment(0, &span) : 0;
    s.cpu = s.mem ? static_cast<uint8_t *>(s.mem->getBytesNoCopy()) : nullptr;
    if (!s.mappedVas || !s.mem || !s.cpu || span < s.totalBytes || !paBase || (paBase & 4095ULL)) {
        rothkoTrace35("MLIVE", 21, s.totalBytes, static_cast<unsigned>(span));
        (void)closeMaliLiveSession();
        return false;
    }
    __builtin_memset(s.cpu, 0, s.totalBytes);

    unsigned pageIdx = 0;
    uint8_t scratch[RothkoCsf::pageSize];
    for (unsigned i = 0; i < layout.count; ++i) {
        const auto &seg = layout.segments[i];
        if (seg.secure()) continue;
        if (seg.start == 0x04000000U) s.sharedCpu = s.cpu + pageIdx * RothkoCsf::pageSize;
        for (unsigned j = 0; j < seg.pages(); ++j) {
            if (!layout.stage(csfBlob, sizeof(csfBlob), i, j, scratch)) {
                rothkoTrace35("MLIVE", 22, i, j);
                (void)closeMaliLiveSession();
                return false;
            }
            __builtin_memcpy(s.cpu + (pageIdx + j) * RothkoCsf::pageSize, scratch, RothkoCsf::pageSize);
        }
        pageIdx += seg.pages();
    }
    s.csg0Cpu = s.cpu + pageIdx * RothkoCsf::pageSize;
    if (!s.sharedCpu || pageIdx + csgPages != s.totalPages) {
        rothkoTrace35("MLIVE", 23, pageIdx, s.totalPages);
        (void)closeMaliLiveSession();
        return false;
    }
    cleanToPoc(s.cpu, s.totalBytes);

    rothkoMaliLiveLock(client);
    pageIdx = 0;
    bool mapOk = true;
    for (unsigned i = 0; i < layout.count && mapOk; ++i) {
        const auto &seg = layout.segments[i];
        if (seg.secure()) continue;
        const uint8_t attrIdx = (seg.cacheMode() == RothkoCsf::CacheMode::cached) ? 0U : 1U;
        const uint8_t rd = (seg.flags & 1U) ? 1U : 0U;
        const uint8_t wr = (seg.flags & 2U) ? 1U : 0U;
        const uint8_t ex = (seg.flags & 4U) ? 1U : 0U;
        for (unsigned j = 0; j < seg.pages(); ++j) {
            const uint64_t va = uint64_t(seg.start) + uint64_t(j) * RothkoCsf::pageSize;
            const uint64_t pa = paBase + uint64_t(pageIdx + j) * RothkoCsf::pageSize;
            if (rothkoMaliLiveMap(client, va, pa, rd, wr, ex, attrIdx) != 0) {
                mapOk = false;
                break;
            }
            s.mappedVas[s.mappedCount++] = va;
        }
        pageIdx += seg.pages();
    }
    for (unsigned j = 0; j < csgPages && mapOk; ++j) {
        const uint64_t va = 0x04010000ULL + uint64_t(j) * RothkoCsf::pageSize;
        const uint64_t pa = paBase + uint64_t(pageIdx + j) * RothkoCsf::pageSize;
        if (rothkoMaliLiveMap(client, va, pa, 1U, 1U, 0U, 1U) != 0) {
            mapOk = false;
            break;
        }
        s.mappedVas[s.mappedCount++] = va;
    }
    rothkoMaliLiveUnlock(client);
    if (!mapOk) {
        rothkoTrace35("MLIVE", 30, s.mappedCount, s.totalPages);
        (void)closeMaliLiveSession();
        return false;
    }
    rothkoTrace35("MLIVE", 3, s.mappedCount, static_cast<unsigned>(pgd_pa >> 12));

    asTrial = {};
    mcuTrial = {};
    mcuSteps = 0; mcuIrq = 0; mmuIrq = 0; mcuEnd = 0;
    gpuTrial.power = gpuBus.exchange;
    unsigned path[4]{};
    if (!meters.gpuPath(path) || path[0] != 0x3312 ||
        gpuBus.shared[0xc4/4] != 1 || gpuBus.shared[0xd0/4] != 0x7700bb) {
        rothkoTrace35("MLIVE", 40, path[0], gpuBus.shared[0xc4/4]);
        (void)closeMaliLiveSession();
        return false;
    }
    if (!waitGpuebPower(true, false, 1u, 1u, 0u)) {
        rothkoTrace35("MLIVE", 41, gpuTrial.power.result, gpuBus.shared[0x1c/4]);
        (void)closeMaliLiveSession();
        return false;
    }
    s.gpuebOn = true;
    if (!waitGpuebPower(true, true, 1u, 1u, 1u)) {
        rothkoTrace35("MLIVE", 42, gpuTrial.power.result, gpuBus.shared[0x2c/4]);
        (void)closeMaliLiveSession();
        return false;
    }
    s.gpuebActive = true;
    rothkoTrace35("GREF", 40, gpuBus.shared[0x1c/4], gpuBus.shared[0x2c/4]);
    IOSleep(5);

    unsigned id[4]{}, present[4]{}, features[4]{}, as0[4]{}, smmu[4]{};
    if (!meters.gpuPath(path) || !meters.read(20, id) || id[0] != 0xc8700008u) {
        rothkoTrace35("MLIVE", 43, id[0], path[0]);
        (void)closeMaliLiveSession();
        return false;
    }
    meters.capabilities(present, features);
    meters.translation(as0, smmu);
    if (as0[3] != 2 || as0[0] || as0[1] != 1 || smmu[0] != 0x080f363fu) {
        rothkoTrace35("MLIVE", 44, as0[3], smmu[0]);
        (void)closeMaliLiveSession();
        return false;
    }

    LiveAsRegisters registers{};
    LiveMcuBus mcu{const_cast<volatile uint32_t *>(meters.mali), s.sharedCpu, s.csg0Cpu};
    if (!registers.idle() || !mcu.powerOn()) {
        rothkoTrace35("MLIVE", 46, mcuSteps, mcu.status());
        (void)closeMaliLiveSession();
        return false;
    }
    if (registers.read(RothkoCsf::As0::status) || registers.read(RothkoCsf::As0::fault) ||
        RothkoCsf::As0::get(registers, RothkoCsf::As0::table) ||
        RothkoCsf::As0::get(registers, RothkoCsf::As0::cfg) != 1ULL) {
        rothkoTrace35("MLIVE", 47, registers.read(RothkoCsf::As0::status), registers.read(RothkoCsf::As0::fault));
        (void)closeMaliLiveSession();
        return false;
    }
    s.savedAs0Attr = RothkoCsf::As0::get(registers, RothkoCsf::As0::attr);
    s.lpaePinned = true;
    asTrial.pinned = true;
    asTrial.phase = RothkoCsf::As0::updating;
    if (!RothkoCsf::As0::update(registers, pgd_pa, RothkoCsf::As0::memattr, RothkoCsf::As0::config)) {
        asTrial.phase = RothkoCsf::As0::timeout;
        rothkoTrace35("MLIVE", 48, 0, 0);
        (void)closeMaliLiveSession();
        return false;
    }
    const_cast<volatile uint32_t *>(meters.asPage)[0x004/4] = (1u << 16);
    registers.barrier();
    asTrial.observed = registers.read(RothkoCsf::As0::cfg);
    asTrial.checks = (RothkoCsf::As0::get(registers, RothkoCsf::As0::table) == pgd_pa) ? 1u : 0u;
    if (RothkoCsf::As0::get(registers, RothkoCsf::As0::attr) == RothkoCsf::As0::memattr) asTrial.checks |= 2u;
    if (RothkoCsf::As0::get(registers, RothkoCsf::As0::cfg) == RothkoCsf::As0::config) asTrial.checks |= 4u;
    asTrial.faults = registers.read(RothkoCsf::As0::fault);
    if (asTrial.checks != 7u || asTrial.faults || !mcu.bootResident()) {
        rothkoTrace35("MLIVE", 49, asTrial.checks, asTrial.faults | (mcu.status() << 16));
        (void)closeMaliLiveSession();
        return false;
    }
    s.mcuBooted = true;
    s.active = true;
    rothkoTrace35("MLIVE", 4, mcuTrial.version, 0x7700bbu);
    return true;
}

static uint32_t runMaliLiveJob(const MaliLiveWork &work) {
    const uint64_t pickedUs = rothkoTraceUsec();
    rothkoTrace35("MLIVE", 1, work.group_id | (uint64_t(work.subq_idx) << 16), work.stream_size);
    const uint32_t ringSize = rothko_mali_stream_span(work.stream_size);
    const auto record = [&](unsigned code) { liveStats.record(work.stream_size, code); };
    uint64_t streamPa = 0, streamPte = 0;
    int trc = 0;
    rothkoMaliLiveLock(work.client);
    for (uint32_t off = 0u; off < ringSize && trc == 0; off += ROTHKO_MALI_PAGE_SIZE) {
        trc = rothkoMaliLiveTranslate(work.client, work.stream_addr + off, &streamPa, &streamPte);
    }
    rothkoMaliLiveUnlock(work.client);
    if (trc != 0 || !work.pgd_pa || (work.pgd_pa & 4095ULL) || work.pgd_pa >= (1ULL << 40) ||
        work.stream_addr < 0x10000000ULL || (work.stream_addr & 4095ULL) ||
        !ringSize ||
        !gpuBus.ready() || gpuBus.exchange.phase != G::Phase::completed) {
        record(4U);
        rothkoTrace35("MLIVE", 10, static_cast<unsigned>(trc < 0 ? -trc : 0),
                      gpuBus.shared ? gpuBus.shared[0x1c/4] : 99);
        return kMaliFaultFatal;
    }

    if (gMaliSession.active &&
        (gMaliSession.client != work.client || gMaliSession.pgd_pa != work.pgd_pa)) {
        const uint32_t crc = closeMaliLiveSession();
        if (crc != 0U) {
            record(6U);
            return crc;
        }
    }

    const bool wasCold = !gMaliSession.active;
    if (wasCold && !openMaliLiveSession(work.client, work.pgd_pa)) {
        record(5U);
        const auto &s = gMaliSession;
        return kMaliFaultFatal | ((s.lpaePinned || s.gpuebActive || s.gpuebOn)
                                  ? kMaliFaultQuarantine : 0U);
    }

    const uint64_t tHw0 = rothkoTraceUsec();
    LiveMcuBus mcu{const_cast<volatile uint32_t *>(meters.mali),
                   gMaliSession.sharedCpu, gMaliSession.csg0Cpu,
                   work.stream_addr, work.stream_size};
    const bool ok = mcu.executeStream(work.core_mask, work.render);
    const uint64_t hwEnd = rothkoTraceUsec();
    const uint64_t hwExecUs = hwEnd - tHw0;
    liveBoundary.record(work.stream_size, ringSize, ok, mcu.fatalWord, mcu.faultWord);
    liveTiming.record(ok, mcu.extended, hwExecUs > 0xffffffffULL ? 0xffffffffU : unsigned(hwExecUs),
                      mcu.phase, mcu.extract, mcu.lastGo, mcu.lastSo);
    // Log after execution so diagnostic writes do not inflate dispatch time.
    if (work.fence <= 8) {
        rothkoTrace35("MPOST", work.fence, work.postedUs, pickedUs);
        rothkoTrace35("MRUN", work.fence, tHw0, hwEnd);
    }
    rothkoTrace35("MLIVE", 5,
                  (wasCold ? 8u : 0u) | (mcu.terminated ? 4u : 0u) | (mcu.streamOk ? 2u : 0u) | (ok ? 1u : 0u),
                  hwExecUs);
    if (!ok) {
        record(3U);
        const uint32_t crc = closeMaliLiveSession();
        return kMaliFaultFatal | (crc & kMaliFaultQuarantine);
    }
    record(1U);
    gMaliSession.submitCount++;
    __atomic_add_fetch(&gMaliLatestFlush, 1U, __ATOMIC_RELEASE);
    return 0U;
}
} // namespace

extern "C" uint32_t rothkoMaliLiveLatestFlush(void) {
    return 0U;
}

extern "C" int rothkoMaliLivePost(void *client, uint64_t pgd_pa, uint64_t group_id,
                                  uint64_t core_mask, uint32_t csg_slot, uint32_t subq_idx,
                                  uint64_t stream_addr, uint32_t stream_size, uint64_t fence, bool render) {
    if (!__atomic_load_n(&liveReady, __ATOMIC_ACQUIRE) || frozen()) return -11;
    if (!gMaliSlot.reserve()) return -static_cast<int>(kMaliLiveErrBusy);
    gMaliWork = { client, pgd_pa, group_id, core_mask, csg_slot, subq_idx,
                  stream_addr, stream_size, fence, kMaliLiveOpSubmit, rothkoTraceUsec(), render };
    return gMaliSlot.publish() ? 0 : -11;
}

extern "C" int rothkoMaliLiveClose(void *client) {
    if (!client) return 0;
    bool posted = false;
    for (unsigned w = 0; w < 10000U; ++w) {
        const auto state = gMaliSlot.load();
        if (state == LiveSlot::held) return -12;
        if (state == LiveSlot::stopped) return 0;
        if (posted && gMaliSlot.consumeClose()) return 0;
        if (!posted && state == LiveSlot::empty && gMaliSlot.reserve()) {
            gMaliWork = { client, 0ULL, 0ULL, 0ULL, 0U, 0U, 0ULL, 0U, 0ULL, kMaliLiveOpClose, 0ULL, false };
            posted = gMaliSlot.publish();
        }
        // A frozen logger does not imply that the worker released AS0.
        IOSleep(1);
    }
    return -9;
}
#endif

static void ecmWorker(void *, wait_result_t)
{
#if defined(ROTHKO_LAB_METERS)
#if defined(ROTHKO_LAB_MCU)
    mcuDoorbell = reinterpret_cast<volatile uint32_t *>(ml_io_map(0x13080000, 4096));
#if defined(ROTHKO_LAB_GPU_TILE)
    tileTcu = reinterpret_cast<const volatile uint32_t *>(ml_io_map(0x13bff000, 4096));
#endif
#endif
    meters.map([](uintptr_t address) {
        return reinterpret_cast<const volatile uint32_t *>(ml_io_map(address, 4096));
    });
#endif
#if defined(ROTHKO_LAB_CPU_STEP)
    Rothko::CpuStep trial{};
    CpuVotes bus{reinterpret_cast<const volatile uint32_t *>(ml_io_map(0x0c0de000, 4096)),
                 reinterpret_cast<volatile uint32_t *>(ml_io_map(0x0c068000, 4096)), 0};
    unsigned lastPhase = ~0u;
#if defined(ROTHKO_LAB_GPU_TILE) || defined(ROTHKO_LAB_CPU_ALL)
    const auto snapshotVotes = [&](const char *tag) {
        if (!meters.cpu || !bus.ready()) return;
        for (unsigned i = 0; i < 8; ++i)
            rothkoTrace35(tag, i, bus.read(i), Rothko::CpuStep::domain(meters.cpu, i)[0x88/4]);
    };
    snapshotVotes("FDVOTE");
#endif
#endif
    auto *image = static_cast<uint8_t *>(IOMalloc(2 * Ecm::bytes));
    if (image) setPreview(reinterpret_cast<uint16_t *>(image + Ecm::bytes));
    const auto begin = rothkoTraceUsec();
#if defined(ROTHKO_LAB_GPU_CLIENT)
    bool clientStopped = false;
#endif
#if defined(ROTHKO_LAB_GPU_STREAM)
    frameStream.arm(begin);
#endif
#if defined(ROTHKO_LAB_GPU_RELEASE)
    bool lossReported = false;
#endif
    bool hello = false;
#if defined(ROTHKO_LAB_RAM_SWEEP)
    bool sweepStarted = false;
#endif
#if defined(ROTHKO_LAB_IP)
    rothkoHex32("NIP", rothkoNetStart());
#endif
    while (__atomic_load_n(&liveReady, __ATOMIC_ACQUIRE) && !frozen()) {
        const auto start = rothkoTraceUsec();
#if defined(ROTHKO_LAB_GPU_RELEASE)
        if (!lossReported) {
            const unsigned loss = gpuCapture.firstLoss();
            if (loss) {
                lossReported = true;
                rothkoTrace35("GLOSS",loss>>8,loss&255,start);
            }
        }
#endif
#if defined(ROTHKO_LAB_RAM_SWEEP)
        if (!sweepStarted && start-begin >= 10000000 && start-begin < 15000000 && timedPilot()) {
            sweepStarted = true;
            thread_t worker;
            if (kernel_thread_start(sweepWorker, nullptr, &worker) == KERN_SUCCESS) {
                thread_deallocate(worker);
            } else {
                rothkoTrace35("RAMEND", 8, 0, 0);
            }
        }
#endif
#if defined(ROTHKO_LAB_CPU_STEP)
        if (!trial.done && start-begin >= 3000000 && start-begin >= trial.next) {
            bus.origin = begin;
#if defined(ROTHKO_LAB_CPU_ALL)
            const bool wasActive = trial.active;
#endif
            trial.tick(bus, meters.cpu, meters.mcu, start-begin, timedPilot());
            if (trial.phase != lastPhase) {
                const bool scaling = meters.cpu && meters.cpu[0x81c/4];
                const auto mode = unsigned(scaling) | (unsigned(bus.ready()) << 1);
                const unsigned v = bus.ready() ? bus.read(4) : 0;
                rothkoTrace35("CPUVOTE", trial.phase, mode, v <= 132 ? v : 255);
                rothkoTrace35("VOTELVT", (start-begin)/1000, trial.retries, trial.fault);
                rothkoTrace35("VOTERAW", trial.low, trial.high, trial.grace);
                lastPhase = trial.phase;
#if defined(ROTHKO_LAB_CPU_ALL)
                trial.observeChange(wasActive, start);
#endif
            }
        }
#if defined(ROTHKO_LAB_CPU_ALL)
        if (const auto *tag = trial.sampleDue(start)) snapshotVotes(tag);
#endif
#endif
#if defined(ROTHKO_LAB_GPUEB)
        if (!gpuBus.attempted) {
            bool submitted = false;
#if defined(ROTHKO_LAB_MALI_LIVE)
            // The sole consumer may inspect the operation after the acquire
            // load of ready. Leave it in place until the handshake completes.
            submitted = gMaliSlot.load() == LiveSlot::ready && gMaliWork.op == kMaliLiveOpSubmit;
#endif
            if (G::initDue(start - begin, submitted) && timedPilot()) {
#if defined(ROTHKO_LAB_MALI_LIVE)
                rothkoPmsgStage("K70GPU", submitted ? "submit" : "timer");
#endif
                gpuBus.start(start);
            }
        }
        if (gpuBus.exchange.phase == G::Phase::waiting)
            gpuBus.exchange.poll(gpuBus, start, 100000);
#if defined(ROTHKO_LAB_MALI_LIVE)
        if (gpuBus.exchange.phase == G::Phase::completed &&
            gMaliSlot.take()) {
            const MaliLiveWork job = gMaliWork;
            gMaliWork = {};
            if (job.op == kMaliLiveOpClose) {
                uint32_t closeFaults = 0U;
                if (gMaliSession.client == job.client) {
                    closeFaults = closeMaliLiveSession();
                }
                const bool q = (closeFaults & kMaliFaultQuarantine) != 0U;
                gMaliSlot.complete(true, q);
            } else {
                const uint32_t maliFaults = runMaliLiveJob(job);
                /* Release slot before waking userspace so immediate back-to-back submits cannot race BUSY;
                 * latch state 4 on quarantine so pinned pages are never overwritten. */
                gMaliSlot.complete(false, (maliFaults & kMaliFaultQuarantine) != 0U);
                rothkoMaliLiveComplete(job.client, job.group_id, job.subq_idx, job.fence, maliFaults);
            }
        }
#elif defined(ROTHKO_LAB_GPU_ID)
#if defined(ROTHKO_LAB_GPU_SURFACE)
        // Bind once, before powering the GPU. The display never maps this arena.
        if (!surfaceBound && csfMemory && csfResult[0] == 5 && csfJob.surface.published() &&
            gpuTrial.state == Rothko::GpuIdTrial::idle && timedPilot() &&
#if defined(ROTHKO_LAB_GPU_STREAM)
            frameStream.accepts(start)) {
#else
            start-begin >= 60000000 && start-begin < 140000000) {
#endif
            auto *cpu = static_cast<uint8_t *>(csfMemory->getBytesNoCopy());
            surfaceBound = csfJob.bindSurface(cpu, csfResult[1]);
            if (surfaceBound) cleanToPoc(cpu + csfJob.resultOff, RothkoCsf::Arena::resultBytes);
            rothkoTrace35("GSOURCE", csfJob.surface.frame, csfJob.surface.visible, surfaceBound);
            if (!surfaceBound) gpuTrial.state = Rothko::GpuIdTrial::refused;
        }
        if (surfaceBound && gpuBus.attempted) {
#elif defined(ROTHKO_LAB_GPU_CLIENT)
        // Share the display experiment's existing power admission window.
        // Only a successfully staged request can initiate a power transition.
        if (gpuTrial.state == Rothko::GpuIdTrial::idle && !clientWork &&
            gpuBus.exchange.phase == G::Phase::completed && timedPilot() &&
            start-begin >= 60000000 && start-begin < 140000000) {
            clientWork = rothkoClaimOver();
            if (clientWork) {
                stageCsf();
                rothkoTrace35("GCLIENT", 2, csfResult[0], 0);
                if (!csfMemory || csfResult[0] != 5) {
                    rothkoRetireOver(true,false);
                    clientWork = nullptr;
                }
            }
        }
        if (!clientStopped && start-begin >= 140000000) {
            rothkoStopOver();
            clientStopped = true;
            rothkoTrace35("GCLIENT", 5, csfResult[0], clientRetired);
        }
        if ((clientWork && csfMemory) || gpuTrial.state != Rothko::GpuIdTrial::idle) {
#else
        if (start-begin >= 60000000 && gpuBus.attempted) {
#endif
#if defined(ROTHKO_LAB_MCU)
            const auto prev = gpuTrial.state;
#endif
#if defined(ROTHKO_LAB_GPU_RELEASE)
            // Keep servicing USB and wait for the display and CPU trial to settle.
            // Only this worker can request firmware power transitions.
            if (prev == Rothko::GpuIdTrial::deactivate) {
                using Drain = RothkoCsf::Shutdown;
#if defined(ROTHKO_LAB_GPU_STREAM)
                const bool retired = surfaceVerified && frameStream.allRetired();
#elif defined(ROTHKO_LAB_GPU_CLIENT)
                const bool retired = clientRetired;
#else
                const bool retired = __atomic_load_n(&tileRetired, __ATOMIC_ACQUIRE) != 0;
#endif
                const auto decision = Drain::admission(start-begin, timedPilot(), resetAcknowledged, retired);
                if (decision != Drain::defer) {
                    if (decision != Drain::release || !gpuBus.ready() ||
                        !gpuTrial.power.matchesL2(gpuBus, G::L2::off)) {
                        gpuTrial.state = Rothko::GpuIdTrial::held;
                    } else {
                        // Capture only the SPM semaphore bit and MFG0 power ACKs.
                        mcuMark(65, ((meters.spm[0x6a8/4] >> 3) & 1) |
                                    ((meters.spm[0xf04/4] >> 30) << 1));
                        gpuTrial.step(gpuBus, meters, start);
                    }
                }
            } else
#endif
            {
                gpuTrial.step(gpuBus, meters, start);
            }
#if defined(ROTHKO_LAB_MCU)
            if (prev != gpuTrial.state) {
                // 42 is already the pre-reset snapshot.
                const unsigned step = gpuTrial.state == Rothko::GpuIdTrial::held ?
                                      48 : 30 + unsigned(gpuTrial.state);
                // The config reply union is not a reference count.
                mcuMark(step, step == 40 || step == 41 ? gpuTrial.activeResult : gpuTrial.power.result);
#if defined(ROTHKO_LAB_GPU_RELEASE)
                if (gpuTrial.state == Rothko::GpuIdTrial::waitIdle) {
                    // No GPU, TCU or RPC reads after IDLE. SPM is always on.
                    IODelay(2000);
                    const unsigned spm = ((meters.spm[0x6a8/4] >> 3) & 1) |
                                         ((meters.spm[0xf04/4] >> 30) << 1);
                    mcuMark(66, spm);
                    if (gpuBus.ready()) {
                        const unsigned mb = (gpuBus.status(G::send) & G::mask) |
                                            ((gpuBus.status(G::recv) & G::mask) << 1);
                        mcuMark(67, mb);
                        mcuMark(68, gpuBus.load(0xd60));
                    }
                }
#endif
                if (gpuBus.shared)
                    rothkoTrace35("GREF", step, gpuBus.shared[0x1c/4], gpuBus.shared[0x2c/4]);
#if defined(ROTHKO_LAB_GPU_SURFACE) && !defined(ROTHKO_LAB_GPU_STREAM)
                if (step == 40 && surfaceVerified && resetAcknowledged)
                    __atomic_store_n(&tileReady, 1u, __ATOMIC_RELEASE);
#endif
                if (gpuTrial.state == Rothko::GpuIdTrial::waitIdle) {
                    // Sample the mailbox from the always-on GPUEB side only.
                    // Never dereference the GPU after the idle request.
                    for (unsigned n = 0; n < 200 && gpuBus.ready(); ++n) {
                        if (gpuBus.status(G::recv) & G::mask) {
                            mcuMark(47, gpuBus.load(G::rx+4));
                            break;
                        }
                        IODelay(5);
                    }
                }
            }
#endif
        }
#if defined(ROTHKO_LAB_AS0)
#if defined(ROTHKO_LAB_GPU_CLIENT)
        if (clientWork && clientRetired) {
            const bool delivered = rothkoRetireOver(true,true);
            clientWork = nullptr;
            rothkoTrace35("GCLIENT", 4, delivered, 0);
        }
#else
        if (!csfResult[0] && gpuBus.exchange.phase == G::Phase::completed &&
            gpuTrial.state == Rothko::GpuIdTrial::idle) stageCsf();
#endif
        const bool done = gpuTrial.state >= Rothko::GpuIdTrial::finished &&
                          gpuTrial.state <= Rothko::GpuIdTrial::badReply;
        if (csfMemory && !asTrial.pinned && (done || gpuTrial.state == Rothko::GpuIdTrial::held)) {
            __builtin_memset(csfMemory->getBytesNoCopy(), 0, csfResult[1]);
            csfMemory->release();
            csfMemory = nullptr;
            csfRoot = 0;
        }
#elif defined(ROTHKO_LAB_CSF)
        if (!csfResult[0] && gpuTrial.state == Rothko::GpuIdTrial::finished && gpuTrial.as0[3] == 2)
            stageCsf();
#endif
#endif
#endif
        for (unsigned i = 0; i < 160 && rothkoTraceUsec()-start < 1500; ++i) {
            if (__atomic_exchange_n(&liveBusy, 1u, __ATOMIC_ACQUIRE)) break;
            bool more = false;
            if (__atomic_load_n(&liveReady, __ATOMIC_ACQUIRE) && !frozen()) {
                liveLog.poll();
                if (!liveLog.acm.ready()) hello = false;
                else if (!hello) hello = liveLog.progress(unsigned((start-begin)/1000));
                auto &e = liveLog.ecm;
                if (e.pump(liveLog, image)) answer(e, image);
                more = e.command != 0;
#if defined(ROTHKO_LAB_IP)
                more |= e.incoming || e.outgoing;
#endif
            }
            __atomic_store_n(&liveBusy, 0u, __ATOMIC_RELEASE);
            if (!more) break;
            IODelay(5);
        }
#if defined(ROTHKO_LAB_MALI_LIVE)
        if (gMaliSlot.load() != LiveSlot::ready) IOSleep(1);
#else
        IOSleep(1);
#endif
    }
#if defined(ROTHKO_LAB_CPU_STEP)
    if (trial.active) trial.stop(bus, 9);
#endif
#if defined(ROTHKO_LAB_MALI_LIVE)
    const auto last = gMaliSlot.drain();
    if (last == LiveSlot::ready) {
        const MaliLiveWork job = gMaliWork;
        gMaliWork = {};
        if (job.op == kMaliLiveOpSubmit)
            rothkoMaliLiveComplete(job.client, job.group_id, job.subq_idx, job.fence, kMaliFaultFatal);
    }
    // Never retry a quarantined hardware shutdown. Only publish stopped
    // after the last use of the client and page table by this worker.
    const bool held = last == LiveSlot::held ||
        (closeMaliLiveSession() & kMaliFaultQuarantine) != 0U;
    gMaliSlot.finish(held);
#endif
#if defined(ROTHKO_LAB_GPU_CLIENT)
    if (!clientStopped) {
        rothkoStopOver();
        rothkoTrace35("GCLIENT", 5, csfResult[0], clientRetired);
    }
    if (clientWork) {
        // Keep the reference when hardware quiescence cannot be established.
        rothkoRetireOver(false,false);
    }
#endif
    setPreview(nullptr);
    if (image) IOFree(image, 2 * Ecm::bytes);
    thread_terminate(current_thread());
}
#endif
static void liveEvent(const char *name, unsigned a, unsigned b)
{
    if (!__atomic_load_n(&liveReady, __ATOMIC_ACQUIRE) ||
        __atomic_exchange_n(&liveBusy, 1u, __ATOMIC_ACQUIRE)) return;
    if (__atomic_load_n(&liveReady, __ATOMIC_ACQUIRE) && !frozen()) {
        liveLog.poll();
#if defined(ROTHKO_LAB_ECM)
        if (!__builtin_strcmp(name, "VARPAGES")) pages = b;
        if (!__builtin_strcmp(name, "ACTIVE")) reload = a;
#endif
        liveLog.event(name, a, b, unsigned(rothkoTraceUsec()/1000));
    }
    __atomic_store_n(&liveBusy, 0u, __ATOMIC_RELEASE);
}
static void stopLive()
{
    if (!__atomic_exchange_n(&liveReady, 0u, __ATOMIC_ACQ_REL)) return;
    for (unsigned i = 0; __atomic_exchange_n(&liveBusy, 1u, __ATOMIC_ACQUIRE); ++i) {
        if (i == 10) return;
        IOSleep(1);
    }
    // Timed thread-call only. A host that received the last line drops DTR.
    // Never let a missing host hold up the CRC or require a command channel.
    const uint64_t begin = rothkoTraceUsec();
    bool sent = false;
    for (unsigned i = 0; i < 120 && rothkoTraceUsec()-begin < 120000; ++i) {
        liveLog.poll();
        if (!liveLog.acm.ready() || frozen()) break;
        if (!sent) sent = liveLog.event("WINDOW", 1, 0, unsigned(begin/1000));
        IOSleep(1);
    }
    rothkoHex32("UEN", (sent ? 1u : 0u) | (liveLog.acm.dtr ? 2u : 0u));
    rothkoHex32("UET", unsigned(rothkoTraceUsec()-begin));
#if defined(ROTHKO_LAB_IP)
    rothkoNetStop();
#endif
    liveLog.close();
    __atomic_store_n(&liveBusy, 0u, __ATOMIC_RELEASE);
}
static void testAcm()
{
    if (liveLog.attach()) {
#if defined(ROTHKO_LAB_ECM)
        thread_t worker;
        __atomic_store_n(&liveReady, 1u, __ATOMIC_RELEASE);
        if (kernel_thread_start(ecmWorker, nullptr, &worker) == KERN_SUCCESS) {
            thread_deallocate(worker);
            return;
        }
        __atomic_store_n(&liveReady, 0u, __ATOMIC_RELEASE);
#else
        const uint64_t begin = rothkoTraceUsec();
        for (unsigned i = 0; i < 3000 && rothkoTraceUsec()-begin < 3000000 && !frozen(); ++i) {
            liveLog.poll();
            if (liveLog.progress(unsigned((rothkoTraceUsec()-begin)/1000))) {
                __atomic_store_n(&liveReady, 1u, __ATOMIC_RELEASE);
                return;
            }
            IOSleep(1);
        }
#endif
    }
    liveLog.close();
}
#else
static void testAcm()
{
    Rothko::Mtu3Log<Mtu3Bus> log{};
    if (log.attach()) {
        unsigned next = 0;
        const uint64_t start = rothkoTraceUsec();
        for (unsigned i = 0; i < 12000 && !frozen(); ++i) {
            const uint64_t ms = (rothkoTraceUsec() - start) / 1000;
            if (ms >= 12000) break;
            log.poll();
            if (ms >= next && log.progress(unsigned(ms))) next = unsigned(ms) + 250;
            IOSleep(1);
        }
    }
    log.close();
}
#endif
#endif
extern "C" int rothkoProbeReady(void)
{
    return timedPilot() && (!armedTries || validLog());
}

extern "C" void rothkoTransportAbort(void) { finishSample(); }

extern "C" void rothkoTransportProbe(void)
{
#if defined(ROTHKO_LAB_ECM)
    if (!rothkoUsbPilot()) return;
#else
    if (!rothkoProbeReady()) return;
#endif
    struct Registers {
        volatile const uint32_t *page;
        bool map(uintptr_t address) {
            page = reinterpret_cast<volatile const uint32_t *>(ml_io_map(address, 4096));
            return page != nullptr;
        }
        unsigned sample(const char *tag, unsigned offset) {
            const uint32_t value = page[offset / 4];
            rothkoHex32(tag, value);
            return value;
        }
    } io{};
#if defined(ROTHKO_LAB_ACM)
    if (Rothko::probeMtu3(io)) testAcm();
#else
    Rothko::probeMtu3(io);
#endif
    ROTHKO_MARK("TRDONE");
#if !defined(ROTHKO_LIVE_ACM)
    finishSample();
#endif
}
#endif

static void finishSample()
{
    if (frozen() || !armedTries || !resetReady() || !validLog() || !acquireSpin(false)) return;
    const unsigned n = gHeader[1];
    if (n > kPmsgCap - trailerBytes || !n) {
        __atomic_store_n(&gBusy, 0u, __ATOMIC_RELEASE);
        return;
    }
    // Freeze ordinary, panic and rolling writers before any slow MMIO reads.
    __atomic_store_n(&sealed, 1u, __ATOMIC_RELEASE);
    auto *bytes = reinterpret_cast<volatile uint8_t *>(gHeader + 3);
    const uint32_t crc = logCrc(gHeader + 3, n);
    char tail[] = "F44:R0:00000000\n";
    static_assert(sizeof(tail) == trailerBytes + 1, "reset log length");
    tail[5] = '0' + armedTries;
    for (unsigned j = 0; j < 8; ++j) tail[7+j] = digits[(crc >> (28 - 4*j)) & 15];
    for (unsigned i = 0; i < trailerBytes; ++i) bytes[n+i] = tail[i];
    __asm__ volatile("dsb sy" ::: "memory");
    gHeader[1] = n + trailerBytes;
    gHeader[2] = n + trailerBytes;
    __asm__ volatile("dsb sy" ::: "memory");
    const bool committed = logCrc(gHeader + 3, n) == crc && validLog() &&
        gHeader[1] == n + trailerBytes && matches(bytes + n, tail, trailerBytes);
    armedTries = 0;
    __atomic_store_n(&gBusy, 0u, __ATOMIC_RELEASE);
    if (committed && resetReady()) requestReset();
}
#endif
static uint64_t finalHeader;
static unsigned watchdogBusy;
#if defined(ROTHKO_RESIDENT)
// Boot admission is one-way. Keep the timer and hardware recovery path
// unchanged until the last census proves both UI services are still alive.
enum ResidentEvidence : unsigned {
    windowStarted = 1, dataMounted = 2, framePresented = 4, touchBound = 8,
    springBoardLive = 16, backboardLive = 32, startupError = 64,
    readyMask = windowStarted | dataMounted | framePresented | touchBound | springBoardLive | backboardLive
};
static unsigned residentMode, residentEvidence;
static uint64_t lastLaunchdReload;
static bool residentActive()
{
    return __atomic_load_n(&residentMode, __ATOMIC_ACQUIRE) != 0;
}

// The watchdog policy is independent of pmsg output only for the
// explicitly selected dedicated-data ECM image. Never synthesize a trailer
// or extend a subsequent bootloader retry.
static bool residentPilot()
{
    if (observedTries != 5 || !timedPilot()) return false;
#if defined(ROTHKO_DEDICATED_DATA) && (defined(ROTHKO_LAB_ECM) || defined(ROTHKO_TEST_RESET))
    if (firstWithoutLog()) return true;
#endif
    return armedTries == 5;
}

static bool enterResident()
{
    if (__atomic_exchange_n(&watchdogBusy, 1u, __ATOMIC_ACQUIRE)) return false;
    const uint64_t now = rothkoTraceUsec();
    const bool ok = residentPilot() &&
        __atomic_load_n(&residentEvidence, __ATOMIC_ACQUIRE) == readyMask &&
        lastLaunchdReload && now - lastLaunchdReload <= 20000000ULL;
    if (ok) __atomic_store_n(&residentMode, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&watchdogBusy, 0u, __ATOMIC_RELEASE);
    return ok;
}
#endif
static void serviceCacheWatchdog(unsigned part)
{
#if defined(ROTHKO_FAST_RESET)
    if (frozen()) return;
#endif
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
        uint64_t mair;
        __asm__ volatile("mrs %0, mair_el1" : "=r"(mair));
        rothkoTrace35("MAIR", mair, 0, 0);
        rothkoTrace35("VMABI", 64 - (tcr & 63), 64 - ((tcr >> 16) & 63), (tcr >> 14) & 3);
#endif
        if (!wdt) wdt = reinterpret_cast<volatile uint32_t *>(ml_io_map(0x1c00b000, 0x100));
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

static void rothkoEventProgress(unsigned call, unsigned sysRequests = 0)
{
#if defined(ROTHKO_FAST_RESET)
    if (frozen()) return;
#endif
    static unsigned reloads;
    static uint64_t last;
    if (__atomic_exchange_n(&watchdogBusy, 1u, __ATOMIC_ACQUIRE)) return;
    const uint64_t now = rothkoTraceUsec();
    // PID 1 can wait for the logging service while SystemOS is still
    // being read. Share the launchd budget with completed reads during
    // initial startup only. Keep the hardware timeout and final deadline.
#if defined(ROTHKO_FAST_RESET) && defined(ROTHKO_MOBILE_DISPLAY) && ROTHKO_GRAPHICS_SECONDS > 30
#if defined(ROTHKO_CPU_COMPOSITOR) && ROTHKO_GRAPHICS_SECONDS > 55
    constexpr unsigned budget = ROTHKO_GRAPHICS_SECONDS > 300 ? (ROTHKO_GRAPHICS_SECONDS + 9) / 10 :
                                ROTHKO_GRAPHICS_SECONDS > 210 ? 30 :
                                ROTHKO_GRAPHICS_SECONDS > 110 ? 20 : 10;
    static_assert(budget <= 42, "CPU display sample exceeds 420 seconds");
    const unsigned cap = timedPilot() ? budget : 3;
#else
    const unsigned cap = timedPilot() ? 7 : 3;
#endif
#else
    const unsigned cap = 3;
#endif
    const bool progress = !sysRequests || (cap > 3 && now - finalHeader <= 60000000ULL);
    bool eligible = progress && now - finalHeader <= (cap * 10000000ULL + 15000000ULL) && reloads < cap;
#if defined(ROTHKO_RESIDENT)
    const bool resident = residentActive();
    if (resident) eligible = !sysRequests && call && residentPilot();
#endif
    if (eligible && cacheWdt && finalHeader && now - (last ? last : finalHeader) >= 10000000) {
        const uint32_t mode = cacheWdt[0], length = cacheWdt[1];
        if ((mode & 1) && mode != 0xffffffffU && (length & 0xffe0) && length != 0xffffffffU) {
            cacheWdt[2] = 0x1971;
            __asm__ volatile("dsb sy" ::: "memory");
            last = now;
#if defined(ROTHKO_RESIDENT)
            if (!sysRequests && call) lastLaunchdReload = now;
            if (!resident)
#endif
            {
                rothkoTrace35("ACTIVE", ++reloads, call, now);
                if (sysRequests) rothkoTrace35("IOFEED", reloads, sysRequests, now);
            }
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
#if defined(ROTHKO_FAST_RESET)
    if (frozen()) {
        __atomic_store_n(&gBusy, 0u, __ATOMIC_RELEASE);
        return;
    }
#endif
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

#if defined(ROTHKO_LAB_GPU_SURFACE)
void rothkoOfferSurface(const void *p, uint64_t bytes, uint64_t stride, unsigned seq)
{
#if defined(ROTHKO_LAB_GPU_STREAM)
    frameStream.offer(csfJob,p,bytes,stride,seq,rothkoTraceUsec());
#else
    csfJob.surface.offer(p, bytes, stride, seq);
#endif
}

const uint64_t *rothkoTakeSurface(const void *p, uint64_t bytes, uint64_t stride,
                                  unsigned seq, unsigned &x, unsigned &y)
{
#if defined(ROTHKO_LAB_GPU_STREAM)
    const unsigned i = frameStream.index(csfJob,seq);
    if (i >= frameStream.limit) return nullptr;
    const auto &crop = csfJob.source(i);
    const auto *done = &frameStream.frames[i].available;
#else
    const auto &crop = csfJob.surface;
    const auto *done = &tileReady;
#endif
    if (!crop.published() || crop.frame != seq) return nullptr;
    // The lab worker is independent of the display work loop. Yield only
    // on the single swap that published the source. Never spin on a GPU.
    struct WaitClock {
        uint64_t now() const { return rothkoTraceUsec(); }
        void pause() const { IOSleep(1); }
    } clock;
    unsigned elapsed;
    const bool ready = crop.awaitResult(clock, done, seq, elapsed);
    const bool stillCurrent = ready && crop.matches(p, bytes, stride);
    rothkoTrace35("GWAIT", seq, elapsed, unsigned(ready) | (unsigned(stillCurrent) << 1));
    if (!stillCurrent) return nullptr;
    x = crop.left;
    y = crop.top;
#if defined(ROTHKO_LAB_GPU_STREAM)
    return frameStream.pixels(i);
#else
    return rothkoTakeTile();
#endif
}
#endif

#if defined(ROTHKO_LAB_GPU_TILE)
const uint64_t *rothkoTakeTile()
{
#if defined(ROTHKO_LAB_GPU_CLIENT)
    return nullptr;
#else
    return __atomic_exchange_n(&tileReady, 0u, __ATOMIC_ACQUIRE) ? csfSubmit.pixels : nullptr;
#endif
}
#endif

#if defined(ROTHKO_LAB_GPU_RELEASE)
void rothkoTileRetired(unsigned seq)
{
#if defined(ROTHKO_LAB_GPU_STREAM)
    frameStream.retire(csfJob,seq);
#else
    (void)seq;
    __atomic_store_n(&tileRetired, 1u, __ATOMIC_RELEASE);
#endif
}
#endif

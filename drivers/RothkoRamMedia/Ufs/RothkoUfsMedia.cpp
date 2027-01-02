// SPDX-License-Identifier: BSD-2-Clause-Patent
// 24B156 read-only UFS (OS + SystemOS) and RAM (AppOS) IOBlockStorageDevices.
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/storage/IOBlockStorageDevice.h>
#include <libkern/c++/OSString.h>
#include "LabLog.h"
#if ROTHKO_UFS_TRACE
#include <kern/clock.h>
#include <sys/errno.h>
extern "C" unsigned rothkoTrace35(const char *, unsigned long long, unsigned long long, unsigned long long);
#endif
#if ROTHKO_UFS_SAMPLE
#include "MatchWindow.h"
#endif
#if ROTHKO_UFS_VERIFIED
#include "PolicyWindow.h"
#endif
#include "RothkoUfsEngine.h"
#if defined(ROTHKO_VARSTORE)
#include "VarStore.h"
bool rothkoStoreOpen(unsigned char *);
bool rothkoStoreIo(bool, uint64_t, unsigned, void *);
void rothkoStoreStats();
#endif

static_assert(sizeof(IOBlockStorageDevice) == 144, "24B156 storage class size");
static constexpr UInt64 kBlockBytes = 4096;
#if ROTHKO_UFS_TRACE
extern "C" uint64_t rothkoVarSeed(void *, unsigned);
#ifdef ROTHKO_VAR_BYTES
static constexpr UInt64 kVarBytes = ROTHKO_VAR_BYTES;
static_assert(kVarBytes % kBlockBytes == 0, "Data must contain whole blocks");
#if !defined(ROTHKO_VARSTORE) && !defined(ROTHKO_SPARSE_VAR)
static_assert(kVarBytes <= 0xffffffffULL, "RAM seed has a 32-bit allocation size");
#endif
#if defined(ROTHKO_SPARSE_VAR) && !defined(ROTHKO_VARSTORE)
// Only the pointer table is a single allocation. Check before narrowing.
static_assert(kVarBytes / kBlockBytes <= 0xffffffffULL / sizeof(unsigned char *), "RAM table size");
static constexpr unsigned kVarBlocks = kVarBytes / kBlockBytes;
static constexpr unsigned kTableBytes = kVarBlocks * sizeof(unsigned char *);
static unsigned gVarPages;
#endif
#else
static constexpr UInt64 kVarBytes = 0;
#endif
#endif
static unsigned gOsReads, gSysReads, gAppReads;
static unsigned gOsErrLogged, gSysErrLogged;

class RothkoRamMedia final : public IOBlockStorageDevice {
    OSDeclareDefaultStructors(RothkoRamMedia)
    const unsigned char *ramBytes = nullptr;
    UInt64 blocks = 0;
    int ufsIndex = -1; // -1 = RAM AppOS, 0 = UFS OS, 1 = UFS SystemOS
    const char *product = "ReadOnly";
    // Per-device scratch page bounce for direct copy-out (no huge stack frame)
    unsigned char *bounce = nullptr;
    IOLock *ioLock = nullptr;

public:
#if ROTHKO_UFS_TRACE
private:
#if defined(ROTHKO_VARSTORE)
    unsigned char *storeBuffer = nullptr;
#elif defined(ROTHKO_SPARSE_VAR)
    unsigned char **varPages = nullptr;
    // Reserve every missing page before copying any part of this write.
    // Allocate outside the device lock. Installed pages live until free().
    bool prepareWrite(unsigned first, unsigned count) {
        IOLockLock(ioLock);
        for (unsigned i = first; i < first + count; ++i) {
            if (varPages[i]) continue;
            IOLockUnlock(ioLock);
            auto *fresh = static_cast<unsigned char *>(IOMalloc(kBlockBytes));
            if (!fresh) return false;
            bzero(fresh, kBlockBytes);
            IOLockLock(ioLock);
            if (varPages[i]) {
                IOLockUnlock(ioLock);
                IOFree(fresh, kBlockBytes);
                IOLockLock(ioLock);
                continue;
            }
            varPages[i] = fresh;
            __atomic_add_fetch(&gVarPages, 1u, __ATOMIC_RELAXED);
        }
        IOLockUnlock(ioLock);
        return true;
    }
#else
    unsigned char *varBytes = nullptr;
#endif
public:
    bool configureVar() {
        if (!kVarBytes || ramBytes || blocks || ioLock || rothkoVarSeed(nullptr, 0) != kVarBytes) return false;
        ioLock = IOLockAlloc();
        if (!ioLock) return false;
#if defined(ROTHKO_VARSTORE)
        storeBuffer = static_cast<unsigned char *>(IOMalloc(Rothko::VarStore::bytes));
        if (!storeBuffer || !rothkoStoreOpen(storeBuffer)) {
            rothkoHex32("VFL", 1);
            return false;
        }
#elif defined(ROTHKO_SPARSE_VAR)
        varPages = static_cast<unsigned char **>(IOMalloc(kTableBytes));
        if (!varPages) return false;
        bzero(varPages, kTableBytes);
        const UInt64 seeded = rothkoVarSeed(varPages, kTableBytes);
        unsigned used = 0;
        for (unsigned i = 0; i < kVarBlocks; ++i) used += varPages[i] != nullptr;
        __atomic_add_fetch(&gVarPages, used, __ATOMIC_RELAXED);
        if (seeded != kVarBytes) return false;
#if ROTHKO_VAR_BYTES == 4294967296ULL
        ROTHKO_MARK("RAM4G!");
#endif
#else
        varBytes = static_cast<unsigned char *>(IOMalloc(kVarBytes));
        if (!varBytes) return false;
        bzero(varBytes, kVarBytes);
        if (rothkoVarSeed(varBytes, kVarBytes) != kVarBytes) return false;
#endif
        ufsIndex = -2;
        blocks = kVarBytes / kBlockBytes;
#if defined(ROTHKO_VARSTORE)
        product = "Persistent Data";
#else
        product = "Volatile Data";
#endif
        return setProperty(kIOBlockStorageDeviceTypeKey, kIOBlockStorageDeviceTypeGeneric);
    }
    bool isVar() const {
        return ufsIndex == -2 && ioLock && !ramBytes && !bounce &&
               blocks == kVarBytes / kBlockBytes;
    }
#else
    bool isVar() const { return false; }
#endif
    bool configureRam(const unsigned char *data, UInt64 count) {
        ramBytes = data; blocks = count; ufsIndex = -1; product = "AppOS RAM";
        return setProperty(kIOBlockStorageDeviceTypeKey, kIOBlockStorageDeviceTypeGeneric);
    }
    bool configureUfs(int idx, UInt64 count, const char *name) {
        ufsIndex = idx; blocks = count; product = name;
        ioLock = IOLockAlloc();
        bounce = static_cast<unsigned char *>(IOMalloc(128 * 1024));
        if (!ioLock || !bounce) return false;
        return setProperty(kIOBlockStorageDeviceTypeKey, kIOBlockStorageDeviceTypeGeneric);
    }
    void free() override {
#if ROTHKO_UFS_TRACE
#if defined(ROTHKO_VARSTORE)
        if (storeBuffer) IOFree(storeBuffer, Rothko::VarStore::bytes);
#elif defined(ROTHKO_SPARSE_VAR)
        if (varPages) {
            for (unsigned i = 0; i < kVarBlocks; ++i) {
                if (!varPages[i]) continue;
                IOFree(varPages[i], kBlockBytes);
                __atomic_sub_fetch(&gVarPages, 1u, __ATOMIC_RELAXED);
            }
            IOFree(varPages, kTableBytes);
            varPages = nullptr;
        }
#else
        if (varBytes) { IOFree(varBytes, kVarBytes); varBytes = nullptr; }
#endif
#endif
        if (bounce) { IOFree(bounce, 128 * 1024); bounce = nullptr; }
        if (ioLock) { IOLockFree(ioLock); ioLock = nullptr; }
        IOBlockStorageDevice::free();
    }
    char *getVendorString() override { return const_cast<char *>("Rothko"); }
    char *getProductString() override { return const_cast<char *>(product); }
    char *getRevisionString() override { return const_cast<char *>("1"); }
    char *getAdditionalDeviceInfoString() override { return const_cast<char *>(isVar() ? product : "Read-only"); }
    IOReturn doEjectMedia() override { return kIOReturnUnsupported; }
    IOReturn doFormatMedia(UInt64) override { return kIOReturnNotWritable; }
    UInt32 doGetFormatCapacities(UInt64 *, UInt32) const override { return 0; }
    IOReturn reportBlockSize(UInt64 *size) override { *size = kBlockBytes; return kIOReturnSuccess; }
    IOReturn reportMaxValidBlock(UInt64 *last) override {
        if (!blocks) return kIOReturnNotReady;
        *last = blocks - 1;
        return kIOReturnSuccess;
    }
    IOReturn reportEjectability(bool *value) override { *value = false; return kIOReturnSuccess; }
    IOReturn reportRemovability(bool *value) override { *value = false; return kIOReturnSuccess; }
    IOReturn reportWriteProtection(bool *value) override { *value = !isVar(); return kIOReturnSuccess; }
    IOReturn reportMediaState(bool *present, bool *changed) override {
#if ROTHKO_UFS_PROBE
        static unsigned seenState;
        if (!__atomic_exchange_n(&seenState, 1u, __ATOMIC_RELAXED)) ROTHKO_MARK("MSTATE");
#endif
        *present = (ufsIndex >= 0 || ramBytes != nullptr || isVar()) && blocks > 0;
        if (changed) *changed = false;
        return kIOReturnSuccess;
    }
    IOReturn doSynchronize(UInt64, UInt64, IOStorageSynchronizeOptions) override { return kIOReturnSuccess; }
    IOReturn doUnmap(IOBlockStorageDeviceExtent *, UInt32, IOStorageUnmapOptions) override { return kIOReturnNotWritable; }
    IOReturn doAsyncReadWrite(IOMemoryDescriptor *, UInt64, UInt64, IOStorageAttributes *,
                              IOStorageCompletion *) override;
};
OSDefineMetaClassAndStructors(RothkoRamMedia, IOBlockStorageDevice)

IOReturn RothkoRamMedia::doAsyncReadWrite(IOMemoryDescriptor *buffer, UInt64 block, UInt64 count,
                                          IOStorageAttributes *, IOStorageCompletion *completion)
{
#if ROTHKO_UFS_PROBE
    static unsigned entered[4];
    const unsigned slot = ufsIndex == 0 ? 0 : ufsIndex == 1 ? 1 : isVar() ? 3 : 2;
    const bool first = !__atomic_exchange_n(&entered[slot], 1u, __ATOMIC_RELAXED);
    if (first) {
        if (slot == 0) ROTHKO_MARK("OSCALL");
        else if (slot == 1) ROTHKO_MARK("SYCALL");
        else if (slot == 2) ROTHKO_MARK("APCALL");
        else ROTHKO_MARK("VRCALL");
    }
#endif
    auto failed = [&](unsigned stage, IOReturn error, UInt64 at) {
#if ROTHKO_UFS_TRACE
        rothkoReadFailure("BIOERR", isVar() ? 4 : ufsIndex < 0 ? 3 : unsigned(ufsIndex),
                          at, stage, static_cast<unsigned>(error));
#else
        (void)stage; (void)at;
#endif
        return error;
    };
    if (!buffer || !completion || !completion->action || !count ||
        block >= blocks || count > blocks - block ||
        count > 0xFFFFFFFFULL / kBlockBytes ||
        buffer->getLength() < count * kBlockBytes)
        return failed(1, kIOReturnBadArgument, block);
#if ROTHKO_UFS_TRACE
    // Only Data can submit writes. The store transport accepts relative blocks only.
    if (isVar()) {
        const auto direction = buffer->getDirection();
        if (direction != kIODirectionIn && direction != kIODirectionOut) return kIOReturnBadArgument;
#if defined(ROTHKO_VARSTORE)
        const bool write = direction == kIODirectionOut;
        const UInt64 size = count * kBlockBytes;
        UInt64 copied = 0;
        IOLockLock(ioLock);
        while (copied < size) {
            const auto left = (size - copied) / kBlockBytes;
            const unsigned n = left > Rothko::VarStore::batch ? Rothko::VarStore::batch : unsigned(left);
            const unsigned bytes = n * kBlockBytes;
            if (write && buffer->readBytes(copied, storeBuffer, bytes) != bytes) break;
            if (!rothkoStoreIo(write, block + copied / kBlockBytes, n, storeBuffer)) break;
            if (!write && buffer->writeBytes(copied, storeBuffer, bytes) != bytes) break;
            copied += bytes;
        }
        IOLockUnlock(ioLock);
#elif defined(ROTHKO_SPARSE_VAR)
        if (direction == kIODirectionOut &&
            !prepareWrite(static_cast<unsigned>(block), static_cast<unsigned>(count)))
            return failed(5, kIOReturnNoMemory, block);
        static const unsigned char zero[kBlockBytes] = {};
        const UInt64 size = count * kBlockBytes;
        UInt64 copied = 0;
        IOLockLock(ioLock);
        for (UInt64 i = 0; i < count; ++i) {
            unsigned char *at = varPages[block + i];
            const UInt64 n = direction == kIODirectionOut
                ? buffer->readBytes(copied, at, kBlockBytes)
                : buffer->writeBytes(copied, at ? at : zero, kBlockBytes);
            copied += n;
            if (n != kBlockBytes) break;
        }
        IOLockUnlock(ioLock);
#else
        unsigned char *at = varBytes + block * kBlockBytes;
        const UInt64 size = count * kBlockBytes;
        IOLockLock(ioLock);
        const UInt64 copied = direction == kIODirectionOut
            ? buffer->readBytes(0, at, size) : buffer->writeBytes(0, at, size);
        IOLockUnlock(ioLock);
#endif
        const auto status = copied == size ? kIOReturnSuccess : kIOReturnIOError;
        if (status != kIOReturnSuccess && direction == kIODirectionIn)
            failed(3, status, block + copied / kBlockBytes);
        if (direction == kIODirectionOut && copied == size) {
            static unsigned wrote;
            if (!__atomic_exchange_n(&wrote, 1u, __ATOMIC_RELAXED)) ROTHKO_MARK("VRWR01");
        }
        completion->action(completion->target, completion->parameter, status, copied);
        return kIOReturnSuccess;
    }
#endif
    if (buffer->getDirection() != kIODirectionIn) return kIOReturnNotWritable;

#if ROTHKO_UFS_PROBE
    if (first) ROTHKO_MARK("ARGOK!");
#endif
    const UInt64 length = count * kBlockBytes;
    IOReturn status = kIOReturnSuccess;
    UInt64 done = 0;

    if (ufsIndex < 0) {
        if (!ramBytes) return failed(2, kIOReturnNotReady, block);
        done = buffer->writeBytes(0, ramBytes + block * kBlockBytes, length);
        status = (done == length) ? kIOReturnSuccess : kIOReturnIOError;
        if (status != kIOReturnSuccess) failed(3, status, block + done / kBlockBytes);
        if (status == kIOReturnSuccess && !__atomic_exchange_n(&gAppReads, 1u, __ATOMIC_RELAXED))
            ROTHKO_MARK("APPR01");
    } else {
        if (!ioLock || !bounce) return failed(2, kIOReturnNotReady, block);
        IOLockLock(ioLock);
#if ROTHKO_UFS_TRACE
        const uint64_t began = mach_absolute_time();
#endif
#if ROTHKO_UFS_PROBE
        if (first) ROTHKO_MARK("LOCKIN");
#endif
        while (done < length) {
            const uint32_t remBlocks = static_cast<uint32_t>((length - done) / kBlockBytes);
            const uint32_t chunkBlocks = (remBlocks > 32U) ? 32U : remBlocks;
            const uint32_t chunkBytes = chunkBlocks * static_cast<uint32_t>(kBlockBytes);
            const uint64_t rel = block + done / kBlockBytes;
#if ROTHKO_UFS_VERIFIED
            if (!rothkoMediaPolicy.transfer(static_cast<unsigned>(ufsIndex), rel, chunkBlocks,
                    bounce, 128 * 1024, rothkoUfsRead, buffer, done)) {
#else
            if (!rothkoUfsRead(static_cast<unsigned>(ufsIndex), rel, chunkBlocks, bounce) ||
                buffer->writeBytes(done, bounce, chunkBytes) != chunkBytes) {
#endif
                status = failed(4, kIOReturnIOError, rel);
                if (ufsIndex == 0 && !__atomic_exchange_n(&gOsErrLogged, 1u, __ATOMIC_RELAXED)) {
                    ROTHKO_MARK("OSERR!");
                    rothkoHex32("OEL", static_cast<uint32_t>(rel));
                } else if (ufsIndex == 1 && !__atomic_exchange_n(&gSysErrLogged, 1u, __ATOMIC_RELAXED)) {
                    ROTHKO_MARK("SYSERR");
                    rothkoHex32("SEL", static_cast<uint32_t>(rel));
                }
                break;
            }
            done += chunkBytes;
        }
#if ROTHKO_UFS_TRACE
        if (ufsIndex == 1 && status == kIOReturnSuccess) {
            // Serialized by the SystemOS device lock, excluding lock wait.
            static uint64_t blocksRead, ioTime;
            static unsigned requests;
            blocksRead += count;
            ioTime += mach_absolute_time() - began;
            ++requests;
            if (requests <= 16384 ? !(requests % 256) : !(requests % 16384)) {
                uint64_t ns;
                absolutetime_to_nanoseconds(ioTime, &ns);
                rothkoTrace35("SYSIO", requests, blocksRead, ns / 1000);
            }
        }
#endif
        IOLockUnlock(ioLock);
        if (status == kIOReturnSuccess) {
            if (ufsIndex == 0) {
                const unsigned n = __atomic_add_fetch(&gOsReads, 1u, __ATOMIC_RELAXED);
                if (n == 1) ROTHKO_MARK("OSR001");
                else if (n == 16) ROTHKO_MARK("OSR016");
                else if (n == 64) ROTHKO_MARK("OSR064");
                else if (n == 128) ROTHKO_MARK("OSR128");
                else if (n == 256) ROTHKO_MARK("OSR256");
                else if (n == 512) ROTHKO_MARK("OSR512");
                else if (n == 2048) ROTHKO_MARK("OSR02K");
                else if (n == 8192) ROTHKO_MARK("OSR08K");
            } else {
                const unsigned n = __atomic_add_fetch(&gSysReads, 1u, __ATOMIC_RELAXED);
                if (n == 1) ROTHKO_MARK("SYSR01");
                else if (n == 8) ROTHKO_MARK("SYSR08");
                else if (n == 32) ROTHKO_MARK("SYSR32");
                else if (n == 64) ROTHKO_MARK("SYSR64");
                else if (n == 512) ROTHKO_MARK("SYS512");
                else if (n == 2048) ROTHKO_MARK("SYS02K");
#if ROTHKO_UFS_TRACE
                else if (n == 4096) ROTHKO_MARK("SYS04K");
                else if (n == 8192) ROTHKO_MARK("SYS08K");
                else if (n == 16384) ROTHKO_MARK("SYS16K");
                else if (n == 32768) ROTHKO_MARK("SYS32K");
                else if (n == 65536) ROTHKO_MARK("SYS64K");
                if (n >= 512 && !(n & (n - 1))) rothkoProgress(n);
#endif
            }
        }
    }
#if ROTHKO_UFS_PROBE
    if (first) ROTHKO_MARK("IODONE");
#endif
    completion->action(completion->target, completion->parameter, status, done);
    return kIOReturnSuccess;
}

#if ROTHKO_UFS_PAGED
#include "MediaAudit.h"
#endif
#if ROTHKO_UFS_TRACE
extern "C" {
extern volatile uint32_t armcpu_smp_step[8], armcpu_smp_fail[8], armcpu_smp_seen_mpidr[8];
extern volatile uint32_t armcpu_core_sgi[8], armcpu_smp_conduit;
#if defined(ROTHKO_LAB_METERS)
extern volatile uint64_t armcpu_core_tick[8];
extern volatile uint32_t armcpu_sample_tick;
#if defined(ROTHKO_LAB_CORE_SAMPLE)
extern volatile uint64_t armcpu_core_check[8], armcpu_core_delta[8];
#endif
#endif
#if defined(ROTHKO_BOOT_FRAME)
extern volatile uint32_t armcpu_smp_call[8], rothkoSecondaryHandoff[8][32];
#endif
extern volatile int32_t armcpu_smp_psci_rc[8];
extern volatile uint32_t armcpu_granules[8];
extern volatile uint32_t armcpu_smp_requested, armcpu_smp_running, armcpu_core_timer[8];
}

// Snapshot already-published providers, without loading drivers or opening clients.
// Bit positions are decoded by boot_trace.py. Unknown is distinct from absent.
#if defined(ROTHKO_BOOT_FRAME)
extern "C" void rothkoBootFrame(unsigned phase);
#endif
#if defined(ROTHKO_FOCAL_PROBE)
#include "FocalTechSPI.h"
#if defined(ROTHKO_FOCAL_HID)
void rothkoStartTouch(volatile uint32_t *, volatile uint32_t *);
#endif
extern "C" vm_offset_t ml_io_map(vm_offset_t, vm_size_t);
namespace {
struct FTPage {
    volatile uint32_t *p;
    explicit FTPage(uintptr_t a) : p(reinterpret_cast<volatile uint32_t *>(ml_io_map(a, 4096))) {}
    uint32_t read(unsigned off) const { return p[off / 4]; }
    void write(unsigned off, uint32_t v) {
        p[off / 4] = v;
        __asm__ volatile("dsb sy" ::: "memory");
    }
    void delay(unsigned us) { IODelay(us); }
};
void touchIdentity()
{
    using namespace RothkoFT;
    static unsigned once;
    if (__atomic_exchange_n(&once, 1u, __ATOMIC_ACQUIRE)) return;
    FTPage gpio(0x10005000), pmif(0x1c014000), top(0x10000000), peri(0x11036000);
    if (!gpio.p || !pmif.p || !top.p || !peri.p) { rothkoTrace35("FTBUS", 1, 0, 0); return; }
    unsigned pins = ((gpio.read(0x4c0) >> 28) & 15) | ((gpio.read(0x4d0) & 0xfff) << 4);
    unsigned mode = (gpio.read(0x300) >> 12) & 255;
    unsigned levels = (gpio.read(0x200) >> 3) & 3;
    unsigned select = top.read(0x80) >> 24;
    unsigned gated = (peri.read(0x10) & RothkoFT::gate) != 0;
    rothkoTrace35("FTPINS", pins, mode, levels);
    rothkoTrace35("FTBUS", 2, select, gated);
    unsigned io = rail(pmif, 0x1c87);
    unsigned analog = io == 2 ? 2 : rail(pmif, 0x1c23);
    rothkoTrace35("FTPOWER", io, analog, (gpio.read(0) >> 3) & 3);
#if defined(ROTHKO_FOCAL_START)
    // The F46h handoff holds GPIO3 low as an output and GPIO232 (CS) in GPIO mode.
    // Keep reset asserted throughout power-up. Do not reprogram the clock tree.
    if (io || analog || mode || pins != 0x2202 || select != 7 || gated ||
        ((gpio.read(0) >> 3) & 3) != 1 || (gpio.read(0x100) & 8) || (levels & 1)) {
        rothkoTrace35("FTSTART", 1, 0, 0);
        return;
    }
    FTPage pads(0x11f90000);
    if (!pads.p) { rothkoTrace35("FTSTART", 2, 0, 0); return; }
    unsigned vio, va;
    unsigned rc = startRails(pmif, vio, va);
    rothkoTrace35("FTVOLT", rc, vio, va);
    if (rc) return;
    pads.write(0x54, (1u << 3) | (15u << 9)); // GPIO4 and SPI6 input enable
    pads.write(0x88, 1u << 3);
    pads.write(0x98, 1u << 3);
    gpio.write(0x4d4, 2); // GPIO232 mode 0 -> 2, other pins untouched
    pins = ((gpio.read(0x4c0) >> 28) & 15) | ((gpio.read(0x4d0) & 0xfff) << 4);
    io = rail(pmif, 0x1c87);
    analog = io == 2 ? 2 : rail(pmif, 0x1c23);
    rothkoTrace35("FTSTART", 3, pins, (io << 4) | analog);
    if (pins != 0x2222 || io != 1 || analog != 1) return;
    IOSleep(15);
    gpio.write(0x104, 1u << 3);
    IOSleep(150);
    levels = (gpio.read(0x200) >> 3) & 3;
    rothkoTrace35("FTSTART", 4, levels, (gpio.read(0x100) >> 3) & 1);
    if (!(gpio.read(0x100) & 8)) return;
#else
    // Passive F46h observation never changes PMIC, reset or pinmux.
    if (io != 1 || analog != 1 || mode || !(levels & 1) || pins != 0x2222 ||
        (select & 0x80)) return;
#endif
    FTPage spi(0x11016000);
    if (!spi.p) return;
    if (gated) peri.write(0x28, RothkoFT::gate);
    if (wait(peri, 0x10, RothkoFT::gate, 0)) {
        unsigned high = 0, low = 0;
        unsigned status = identify(spi, 0xa3, high);
        if (!status) status = identify(spi, 0x9f, low) << 4;
        rothkoTrace35("FTID", status, high, low);
#if defined(ROTHKO_FOCAL_HID)
        if (!status && high == 0x36 && low == 0x83 && !gated) rothkoStartTouch(spi.p, gpio.p);
#endif
    } else {
        rothkoTrace35("FTBUS", 3, select, 1);
    }
    if (gated) peri.write(0x24, RothkoFT::gate);
}
}
#endif
extern "C" void rothkoServiceSnapshot(unsigned call)
{
#if defined(ROTHKO_BOOT_FRAME)
    rothkoBootFrame(2);
#if defined(ROTHKO_FOCAL_PROBE)
    if (call >= 4096) touchIdentity();
#endif
#endif
    static const char *const classes[] = {
        "IOAESAccelerator", "AppleKeyStore", "AppleSEPManager", "AppleEffaceableStorage",
        "IOFramebuffer", "IOMobileFramebuffer", "IOGPU", "IOSurfaceRoot",
        "IOHIDSystem", "IOHIDEventService", "IOHIDDevice", "AppleMultitouchDevice",
        "AppleARMWatchdogTimer", "IOCPU", "IOMedia", "IOTimeSyncClockManager",
        "AGXAccelerator", "AGXDevice", "IOAccelerator", "IOGPUDevice",
        "AppleMobileFramebuffer", "IODisplay", "IOHIDEventSystem", "IOHIDUserDevice",
        "AppleMultitouchSPI", "IOHIDInterface", "AppleCredentialManager", "IOCryptoAccelerator",
        "AppleSEPKeyStore", "AppleBiometricSensor", "AppleKeyStoreUserClient", "AppleDisplay",
    };
    // A per-class query returns null both on an empty set and on failure.
    // Inspect one complete matched-service set and independently report which
    // metaclasses exist. Only a valid nonempty enumeration establishes absence.
    constexpr unsigned count = sizeof(classes) / sizeof(classes[0]);
    static_assert(count <= 32, "class bitset");
    unsigned checked = 0, present = 0, timers = 0, loaded = 0, total = 0;
    const OSMetaClass *meta[count] = {};
    for (unsigned i = 0; i < count; ++i) {
        const OSSymbol *symbol = OSSymbol::existingSymbolForCString(classes[i]);
        if (!symbol) continue;
        meta[i] = OSMetaClass::getMetaClassWithName(symbol);
        symbol->release();
        if (meta[i]) loaded |= 1U << i;
    }
    auto *query = IOService::serviceMatching("IOService");
    if (query) {
        auto *it = IOService::getMatchingServices(query);
        query->release();
        if (it) {
            while (auto *obj = it->getNextObject()) {
                auto *service = OSDynamicCast(IOService, obj);
                if (!service || service->isInactive()) continue;
                ++total;
                for (unsigned i = 0; i < count; ++i)
                    if (meta[i] && service->metaCast(meta[i])) present |= 1U << i;
            }
            if (it->isValid() && total) checked = static_cast<unsigned>((1ULL << count) - 1);
            it->release();
        }
    }
    rothkoTrace35("REGISTRY", call, total, loaded);
    for (unsigned i = 0; i < 8; ++i)
        if (__atomic_load_n(&armcpu_core_timer[i], __ATOMIC_RELAXED)) timers |= 1U << i;
    rothkoTrace35("SERVICES", call, checked, present);
    rothkoTrace35("CPUS", armcpu_smp_requested,
                  __atomic_load_n(&armcpu_smp_running, __ATOMIC_RELAXED), timers);
#if defined(ROTHKO_VARSTORE)
    rothkoStoreStats();
#elif defined(ROTHKO_SPARSE_VAR)
    rothkoTrace35("VARPAGES", call, __atomic_load_n(&gVarPages, __ATOMIC_RELAXED), kVarBlocks);
#endif
    const unsigned wanted = armcpu_smp_requested;
    if (!wanted || wanted >= 8) return;
#if defined(ROTHKO_LAB_METERS)
#if defined(ROTHKO_LAB_CORE_SAMPLE)
    static unsigned published;
    __atomic_store_n(&armcpu_sample_tick, 2u, __ATOMIC_RELAXED);
#else
    __atomic_store_n(&armcpu_sample_tick, 1u, __ATOMIC_RELAXED);
#endif
#endif
    for (unsigned i = 0; i <= wanted; ++i) {
        const uint64_t meta = (uint64_t(call) << 32) | (uint64_t(wanted + 1) << 24) |
            (i << 16) | ((armcpu_smp_step[i] & 255) << 8) | (armcpu_smp_fail[i] & 255);
        static uint32_t reportedPages;
        const uint32_t geom = __atomic_load_n(&armcpu_granules[i], __ATOMIC_ACQUIRE);
        if (geom && !(__atomic_fetch_or(&reportedPages, 1u << i, __ATOMIC_RELAXED) & (1u << i)))
            rothkoTrace35("CPUPAGE", i, (geom >> 4) & 15, geom & 15);
        rothkoTrace35("SMPCORE", meta,
                      __atomic_load_n(&armcpu_core_timer[i], __ATOMIC_RELAXED),
                      __atomic_load_n(&armcpu_core_sgi[i], __ATOMIC_RELAXED));
#if defined(ROTHKO_LAB_METERS)
#if defined(ROTHKO_LAB_CORE_SAMPLE)
        const auto check = __atomic_load_n(&armcpu_core_check[i], __ATOMIC_ACQUIRE);
        if (check && !(__atomic_fetch_or(&published, 1u << i, __ATOMIC_RELAXED) & (1u << i)))
            rothkoTrace35("CORECHECK", i, check, armcpu_core_delta[i]);
#endif
        const auto tick = __atomic_load_n(&armcpu_core_tick[i], __ATOMIC_RELAXED);
        if (tick >> 35) rothkoTrace35("SMPTICK", meta, tick, 0);
#endif
#if defined(ROTHKO_BOOT_FRAME)
        if (!i) continue;
        const unsigned issued = __atomic_load_n(&armcpu_smp_call[i], __ATOMIC_ACQUIRE);
        const unsigned phase = __atomic_load_n(&rothkoSecondaryHandoff[i][0], __ATOMIC_ACQUIRE);
        const uint32_t state = (i << 16) | ((issued & 255) << 8) | (phase & 255);
        static uint32_t previous[8];
        if (__atomic_exchange_n(&previous[i], state, __ATOMIC_RELAXED) == state) continue;
        rothkoTrace35("SMPHAND", state,
                      (uint64_t(armcpu_smp_seen_mpidr[i]) << 32) | rothkoSecondaryHandoff[i][1],
                      (uint64_t(armcpu_smp_conduit) << 32) | uint32_t(armcpu_smp_psci_rc[i]));
#endif
    }
}

// Called only after the verified read-only union has been checked.
// Resolve an APFS volume descended from our retained RAM provider.
extern "C" int rothkoVarDevice(char *path, size_t size, dev_t *device)
{
    static RothkoRamMedia *disk;
    if (!path || !device || disk) return EINVAL;
    auto *parent = IOService::getResourceService();
    if (!parent) return ENXIO;
    auto *ram = new RothkoRamMedia;
    if (!ram) return ENOMEM;
    if (!ram->init(nullptr) || !ram->configureVar() || !ram->attach(parent)) {
        ram->release();
        return ENOMEM;
    }
    if (!ram->start(parent)) {
        ram->detach(parent);
        ram->release();
        return EIO;
    }
    disk = ram;
    ram->registerService(kIOServiceSynchronous);
    unsigned observations = 0;
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        auto *query = IOService::serviceMatching("IOMedia");
        if (!query) return ENOMEM;
        auto *it = IOService::getMatchingServices(query);
        query->release();
        if (!it) return EIO;
        unsigned matches = 0;
        dev_t found = static_cast<dev_t>(-1);
        while (auto *obj = it->getNextObject()) {
            auto *m = OSDynamicCast(IOService, obj);
            if (!m) continue;
            auto *uuid = OSDynamicCast(OSString, m->getProperty("UUID"));
            if (!uuid || !uuid->isEqualTo("11D026AE-D2CE-41FB-BDC3-61AD7A156E55")) continue;
            observations |= 1;
            ++matches;
            if (!fromProvider(m, ram)) continue;
            observations |= 2;
            if (m->getProperty("Writable") != kOSBooleanTrue) continue;
            observations |= 4;
            auto *maj = OSDynamicCast(OSNumber, m->getProperty("BSD Major"));
            auto *min = OSDynamicCast(OSNumber, m->getProperty("BSD Minor"));
            auto *name = OSDynamicCast(OSString, m->getProperty("BSD Name"));
            if (!maj || !min || !name || maj->unsigned64BitValue() > 255 ||
                min->unsigned64BitValue() > 0xffffff) continue;
            const char *s = name->getCStringNoCopy();
            if (!s || strncmp(s, "disk", 4) || strlen(s) + 6 > size) continue;
            unsigned i = 4;
            while (s[i] >= '0' && s[i] <= '9') ++i;
            if (i == 4 || strcmp(s + i, "s1")) continue;
            memcpy(path, "/dev/", 5);
            memcpy(path + 5, s, strlen(s) + 1);
            found = static_cast<dev_t>((maj->unsigned32BitValue() << 24) | min->unsigned32BitValue());
            observations |= 8;
        }
        bool valid = it->isValid();
        it->release();
        if (valid && matches > 1) return EEXIST;
        if (valid && matches == 1 && found && found != static_cast<dev_t>(-1)) {
            *device = found;
            rothkoTrace35("VARVOL", attempt, observations, matches);
            return 0;
        }
        IOSleep(10);
    }
    rothkoTrace35("VARVOL", 100, observations, 0);
    return ETIMEDOUT;
}
#endif
static char gSysDevPath[64];
static unsigned gSysDevReady;
extern "C" const char *rothkoSystemOsDev(void)
{
    if (__atomic_load_n(&gSysDevReady, __ATOMIC_ACQUIRE)) return gSysDevPath;
    // Live IORegistry lookup for SystemOS IOMedia once IOMediaBSDClient has set BSD Name.
    OSString *target = OSString::withCString("C78313FC-73C7-461D-A8A7-D3273E1B2B7B");
    OSDictionary *match = target ? IOService::propertyMatching(OSSymbol::withCString("UUID"), target) : nullptr;
    if (target) target->release();
    if (match) {
        OSIterator *it = IOService::getMatchingServices(match);
        match->release();
        if (it) {
            OSObject *obj = nullptr;
            while ((obj = it->getNextObject())) {
                auto *svc = OSDynamicCast(IOService, obj);
                if (!svc) continue;
                auto *bn = OSDynamicCast(OSString, svc->getProperty("BSD Name"));
                if (bn && bn->getCStringNoCopy() && bn->getCStringNoCopy()[0]) {
                    const char *s = bn->getCStringNoCopy();
                    char full[64] = "/dev/";
                    unsigned i = 5;
                    while (*s && i < sizeof(full) - 1) full[i++] = *s++;
                    full[i] = 0;
                    memcpy(gSysDevPath, full, i + 1);
                    __atomic_store_n(&gSysDevReady, 1u, __ATOMIC_RELEASE);
                    rothkoPmsgStage("SYS_DEV_LIVE", gSysDevPath);
                    break;
                }
            }
            it->release();
        }
    }
    return __atomic_load_n(&gSysDevReady, __ATOMIC_ACQUIRE) ? gSysDevPath : nullptr;
}

static bool bsdClientPublished(void *, void *, IOService *service, IONotifier *)
{
    IOService *media = service ? service->getProvider() : nullptr;
    if (!media) return true;
    auto *uuid = OSDynamicCast(OSString, media->getProperty("UUID"));
    if (!uuid) return true;
    if (uuid->isEqualTo("C78313FC-73C7-461D-A8A7-D3273E1B2B7B")) {
        auto *bn = OSDynamicCast(OSString, media->getProperty("BSD Name"));
        if (!bn) bn = OSDynamicCast(OSString, service->getProperty("BSD Name"));
        if (bn && bn->getCStringNoCopy() && bn->getCStringNoCopy()[0] && !__atomic_load_n(&gSysDevReady, __ATOMIC_ACQUIRE)) {
            const char *s = bn->getCStringNoCopy();
            char full[64] = "/dev/";
            unsigned i = 5;
            while (*s && i < sizeof(full) - 1) full[i++] = *s++;
            full[i] = 0;
            memcpy(gSysDevPath, full, i + 1);
            __atomic_store_n(&gSysDevReady, 1u, __ATOMIC_RELEASE);
            rothkoPmsgStage("SYS_BSD_CB", gSysDevPath);
        }
    }
    return true;
}

static void recordBsd(const char *tag, IOService *service, bool saveSys)
{
    auto *bn = OSDynamicCast(OSString, service->getProperty("BSD Name"));
    if (!bn) { rothkoPmsgStage(tag, "(no-bsd)"); return; }
    const char *s = bn->getCStringNoCopy();
    if (!s || !s[0]) return;
    char full[64] = "/dev/";
    unsigned i = 5;
    while (*s && i < sizeof(full) - 1) full[i++] = *s++;
    full[i] = 0;
    rothkoPmsgStage(tag, full);
    if (saveSys && !__atomic_load_n(&gSysDevReady, __ATOMIC_ACQUIRE)) {
        memcpy(gSysDevPath, full, i + 1);
        __atomic_store_n(&gSysDevReady, 1u, __ATOMIC_RELEASE);
    }
}

#if ROTHKO_UFS_MATCH
static bool osPublished(void *target, void *, IOService *service, IONotifier *)
{
    if (target == service) ROTHKO_MARK("OSPUB!");
    return true;
}

static bool osMatched(void *target, void *, IOService *service, IONotifier *)
{
    if (target == service) ROTHKO_MARK("OSMAT!");
    return true;
}

#endif
static bool mediaPublished(void *, void *, IOService *service, IONotifier *)
{
#if ROTHKO_UFS_PROBE
    static unsigned observed;
    if (!__atomic_exchange_n(&observed, 1u, __ATOMIC_RELAXED)) ROTHKO_MARK("MEDPUB");
#endif
    auto *uuid = OSDynamicCast(OSString, service->getProperty("UUID"));
    if (uuid) {
        if (uuid->isEqualTo("2913A3C9-CACD-44DB-A47E-90F19C3610A5")) {
            ROTHKO_MARK("OSUUID");
            recordBsd("OS_DEV", service, false);
        } else if (uuid->isEqualTo("C78313FC-73C7-461D-A8A7-D3273E1B2B7B")) {
            ROTHKO_MARK("SYSUUI");
            recordBsd("SYS_DEV", service, true);
        } else if (uuid->isEqualTo("3A8063C9-676F-44A3-B140-FE3C61DD90AE")) {
            ROTHKO_MARK("APPUUI");
            recordBsd("APP_DEV", service, false);
        }
    }
    return true;
}

bool rothkoPublishUfsAndApp(const unsigned char *appBytes, const RothkoUfsLayout &layout)
{
    auto *parent = IOService::getResourceService();
    if (!parent || !layout.valid) return false;
#if defined(ROTHKO_BOOT_FRAME)
    // After retry selection and storage verification, before publishing volumes.
    rothkoBootFrame(1);
#if defined(ROTHKO_MOBILE_DISPLAY)
    extern void rothkoStartDisplay();
    rothkoStartDisplay();
#endif
#endif

    OSDictionary *match = IOService::serviceMatching("IOMedia");
    if (match) IOService::addMatchingNotification(gIOPublishNotification, match, mediaPublished, nullptr);
    OSDictionary *bmatch = IOService::serviceMatching("IOMediaBSDClient");
    if (bmatch) IOService::addMatchingNotification(gIOPublishNotification, bmatch, bsdClientPublished, nullptr);

    auto *sysDev = new RothkoRamMedia;
    auto *osDev  = new RothkoRamMedia;
    if (!sysDev || !osDev) {
        if (sysDev) sysDev->release();
        if (osDev) osDev->release();
        return false;
    }
    bool okSys = sysDev->init(nullptr) && sysDev->configureUfs(1, layout.systemOs.blockCount, "UFS SystemOS RO") &&
                 sysDev->attach(parent) && sysDev->start(parent);
    if (!okSys) {
        sysDev->detach(parent); sysDev->release(); osDev->release();
        ROTHKO_MARK("SYSFL!"); return false;
    }
    bool okOs = osDev->init(nullptr) && osDev->configureUfs(0, layout.os.blockCount, "UFS OS RO") &&
                osDev->attach(parent) && osDev->start(parent);
    if (!okOs) {
        osDev->detach(parent); osDev->release();
        sysDev->detach(parent); sysDev->release();
        ROTHKO_MARK("OSFL!!"); return false;
    }

    // Optional AppOS RAM disk (already validated by Runtime.cpp)
    if (appBytes) {
        auto *appDev = new RothkoRamMedia;
        if (appDev && appDev->init(nullptr) && appDev->configureRam(appBytes, 4096) &&
            appDev->attach(parent) && appDev->start(parent)) {
            appDev->registerService();
            ROTHKO_MARK("APPSUB");
        }
        if (appDev) appDev->release();
    }

    // Publish SystemOS before OS root candidate.
#if ROTHKO_UFS_PAGED
    osDev->retain();
    sysDev->retain();
    rothkoDisks[0] = osDev;
    rothkoDisks[1] = sysDev;
#endif
    sysDev->registerService();
    ROTHKO_MARK("SYSSUB");
    sysDev->release();
#if ROTHKO_UFS_MATCH
    auto *pub = IOService::serviceMatching("RothkoRamMedia");
    auto *matched = IOService::serviceMatching("RothkoRamMedia");
    // The target is used only for identity comparisons while osDev is retained.
    auto *pn = pub ? IOService::addMatchingNotification(gIOPublishNotification, pub, osPublished, osDev) : nullptr;
    auto *mn = matched ? IOService::addMatchingNotification(gIOMatchedNotification, matched, osMatched, osDev) : nullptr;
    if (pn && mn) ROTHKO_MARK("NOTIFY");
    else ROTHKO_MARK("NONOT!");
#if ROTHKO_UFS_SAMPLE
    ROTHKO_MARK("OASYNC");
    osDev->registerService(kIOServiceAsynchronous);
#else
    ROTHKO_MARK("OSSYNC");
    osDev->registerService(kIOServiceSynchronous);
#endif
    ROTHKO_MARK("OSBACK");
#if ROTHKO_UFS_SAMPLE
    sampleOsMatch(osDev);
#else
    rothkoHex32("STA", osDev->getState());
    rothkoHex32("BSY", osDev->getBusyState());
    if (osDev->getClient()) ROTHKO_MARK("CLIENT");
    else ROTHKO_MARK("NOCLNT");
#endif
    if (mn) mn->remove();
    if (pn) pn->remove();
    if (matched) matched->release();
    if (pub) pub->release();
#else
    osDev->registerService();
#endif
    ROTHKO_MARK("OSSUB!");
    osDev->release();
    return true;
}

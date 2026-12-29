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

static_assert(sizeof(IOBlockStorageDevice) == 144, "24B156 storage class size");
static constexpr UInt64 kBlockBytes = 4096;
#if ROTHKO_UFS_TRACE
extern "C" unsigned rothkoVarSeed(void *, unsigned);
static constexpr unsigned kVarBytes = 32U << 20;
static constexpr unsigned kVarBlocks = kVarBytes / kBlockBytes;
static constexpr unsigned kTableBytes = kVarBlocks * sizeof(unsigned char *);
static unsigned gVarPages;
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
public:
    bool configureVar() {
        if (ramBytes || blocks || ioLock || varPages || rothkoVarSeed(nullptr, 0) != kVarBytes) return false;
        ioLock = IOLockAlloc();
        if (!ioLock) return false;
        varPages = static_cast<unsigned char **>(IOMalloc(kTableBytes));
        if (!varPages) return false;
        bzero(varPages, kTableBytes);
        const unsigned seeded = rothkoVarSeed(varPages, kTableBytes);
        unsigned used = 0;
        for (unsigned i = 0; i < kVarBlocks; ++i) used += varPages[i] != nullptr;
        __atomic_add_fetch(&gVarPages, used, __ATOMIC_RELAXED);
        if (seeded != kVarBytes) return false;
        ufsIndex = -2;
        blocks = kVarBytes / kBlockBytes;
        product = "Volatile Data";
        return setProperty(kIOBlockStorageDeviceTypeKey, kIOBlockStorageDeviceTypeGeneric);
    }
    bool isVar() const {
        return ufsIndex == -2 && varPages && ioLock && !ramBytes && !bounce &&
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
        if (varPages) {
            for (unsigned i = 0; i < kVarBlocks; ++i) {
                if (!varPages[i]) continue;
                IOFree(varPages[i], kBlockBytes);
                __atomic_sub_fetch(&gVarPages, 1u, __ATOMIC_RELAXED);
            }
            IOFree(varPages, kTableBytes);
            varPages = nullptr;
        }
#endif
        if (bounce) { IOFree(bounce, 128 * 1024); bounce = nullptr; }
        if (ioLock) { IOLockFree(ioLock); ioLock = nullptr; }
        IOBlockStorageDevice::free();
    }
    char *getVendorString() override { return const_cast<char *>("Rothko"); }
    char *getProductString() override { return const_cast<char *>(product); }
    char *getRevisionString() override { return const_cast<char *>("1"); }
    char *getAdditionalDeviceInfoString() override { return const_cast<char *>(isVar() ? "Volatile" : "Read-only"); }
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
    if (!buffer || !completion || !completion->action || !count ||
        block >= blocks || count > blocks - block ||
        count > 0xFFFFFFFFULL / kBlockBytes ||
        buffer->getLength() < count * kBlockBytes)
        return kIOReturnBadArgument;
#if ROTHKO_UFS_TRACE
    // Only the dedicated, privately allocated Data buffer accepts writes.
    // Never pass it to the UFS transport or to the read-only AppOS path.
    if (isVar()) {
        const auto direction = buffer->getDirection();
        if (direction != kIODirectionIn && direction != kIODirectionOut) return kIOReturnBadArgument;
        if (direction == kIODirectionOut &&
            !prepareWrite(static_cast<unsigned>(block), static_cast<unsigned>(count)))
            return kIOReturnNoMemory;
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
        const auto status = copied == size ? kIOReturnSuccess : kIOReturnIOError;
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
        if (!ramBytes) return kIOReturnNotReady;
        done = buffer->writeBytes(0, ramBytes + block * kBlockBytes, length);
        status = (done == length) ? kIOReturnSuccess : kIOReturnIOError;
        if (status == kIOReturnSuccess && !__atomic_exchange_n(&gAppReads, 1u, __ATOMIC_RELAXED))
            ROTHKO_MARK("APPR01");
    } else {
        if (!ioLock || !bounce) return kIOReturnNotReady;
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
                status = kIOReturnIOError;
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
extern volatile uint32_t armcpu_smp_requested, armcpu_smp_running, armcpu_core_timer[8];
}

// Snapshot already-published providers, without loading drivers or opening clients.
// Bit positions are decoded by boot_trace.py. Unknown is distinct from absent.
#if defined(ROTHKO_BOOT_FRAME)
extern "C" void rothkoBootFrame(unsigned phase);
#endif
extern "C" void rothkoServiceSnapshot(unsigned call)
{
    rothkoTrace35("VARPAGES", call, __atomic_load_n(&gVarPages, __ATOMIC_RELAXED), kVarBlocks);
#if defined(ROTHKO_BOOT_FRAME)
    rothkoBootFrame(2);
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

// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <IOKit/IOLib.h>
#include <IOKit/storage/IOBlockStorageDevice.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include "LabLog.h"
#include "RothkoUfsEngine.h"

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
void initBase(void) __asm__("__GLOBAL__sub_I_IOBlockStorageDevice.cpp");
void initMedia(void) __asm__("__GLOBAL__sub_I_RothkoUfsMedia.cpp");
}
bool rothkoPublishUfsAndApp(const unsigned char *appBytes, const RothkoUfsLayout &layout);
static const OSMetaClass *storageParent;
extern "C" const OSMetaClass *rothkoStorageParent(void) { return storageParent; }

static const OSMetaClass *lookupClass(const char *text)
{
    const OSSymbol *name = OSSymbol::withCString(text);
    if (!name) return nullptr;
    const OSMetaClass *meta = OSMetaClass::getMetaClassWithName(name);
    name->release();
    return meta;
}

extern "C" void rothkoStartRamMedia(uintptr_t base, uintptr_t size)
{
    static bool attempted;
    if (attempted) return;
    attempted = true;
    rothkoMapLabLog();
    ROTHKO_MARK("UFSIN!");

    const unsigned char *appData = nullptr;
    if (base && !(base & 4095) && size == 16 * 1024 * 1024 && base <= UINTPTR_MAX - size) {
        const auto *d = reinterpret_cast<const unsigned char *>(base);
        static const unsigned char geometry[16] = {'N','X','S','B',0,16,0,0,0,16,0,0,0,0,0,0};
        static const unsigned char container[16] = {
            0x9c,0x36,0x69,0xb5,0x6d,0xe7,0x43,0xac,0x8b,0x4a,0x03,0x49,0x66,0xb4,0xe5,0x57
        };
        if (!memcmp(d + 32, geometry, sizeof(geometry)) &&
            !memcmp(d + 72, container, sizeof(container))) {
            appData = d;
            ROTHKO_MARK("APPHDR");
        }
    }

    if (OSKextLoadKextWithIdentifier("com.apple.iokit.IOStorageFamily") != kOSReturnSuccess)
        return;
    storageParent = lookupClass("IOBlockStorageDevice");
    if (!storageParent || storageParent->getClassSize() != sizeof(IOBlockStorageDevice)) return;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return;
    initBase();
    initMedia();
    if (OSMetaClass::postModLoad(handle) != kOSReturnSuccess) return;
    const auto *registered = lookupClass("RothkoRamMedia");
    const auto *bridge = lookupClass("RothkoBlockBase");
    if (!registered || !bridge || registered->getSuperClass() != bridge ||
        bridge->getSuperClass() != storageParent) return;
    ROTHKO_MARK("CLASOK");

    RothkoUfsLayout layout = {};
    if (!rothkoUfsInit(&layout)) { ROTHKO_MARK("UFSFL!"); return; }
    if (rothkoPublishUfsAndApp(appData, layout)) ROTHKO_MARK("SUBMIT");
    else ROTHKO_MARK("PUBFL!");
}

#if ROTHKO_UFS_TRACE
#if __has_include("RamVar.h") && !defined(ROTHKO_VARSTORE)
#include "RamVar.h"
#endif

// The caller owns the zeroed buffer or sparse table, including any pages
// installed before a failed allocation. A null query returns logical capacity.
extern "C" uint64_t rothkoVarSeed(void *base, unsigned size)
{
#if defined(ROTHKO_VARSTORE)
    return (!base && !size) ? ROTHKO_VAR_BYTES : 0;
#elif __has_include("RamVar.h")
    if (base) {
#if defined(ROTHKO_SPARSE_VAR)
        constexpr unsigned blocks = ROTHKO_VAR_BYTES / 4096;
        auto **table = static_cast<unsigned char **>(base);
        if (size != blocks * sizeof(*table)) return 0;
        for (const auto &page : ramPages) {
            if (page.index >= blocks || table[page.index]) return 0;
            auto *copy = static_cast<unsigned char *>(IOMalloc(4096));
            if (!copy) return 0;
            memcpy(copy, page.data, 4096);
            table[page.index] = copy;
        }
#else
        if (size != ROTHKO_VAR_BYTES) return 0;
        for (const auto &page : ramPages) {
            if (page.index >= size / 4096) return 0;
            memcpy(static_cast<unsigned char *>(base) + page.index * 4096, page.data, 4096);
        }
#endif
    }
    return ROTHKO_VAR_BYTES;
#else
    (void)base;
    (void)size;
    return 0;
#endif
}
#endif

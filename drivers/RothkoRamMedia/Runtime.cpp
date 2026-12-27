// SPDX-License-Identifier: BSD-2-Clause-Patent
// Deferred parent lookup follows the diting iOS 27 source-storage sequence.
#include <IOKit/IOLib.h>
#include <IOKit/storage/IOBlockStorageDevice.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
void initBase(void) __asm__("__GLOBAL__sub_I_IOBlockStorageDevice.cpp");
void initMedia(void) __asm__("__GLOBAL__sub_I_RothkoRamMedia.cpp");
}
bool rothkoPublishMedia(const unsigned char *);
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

// Called once from IOFindBSDRoot on its didRam path. Never alias the
// read-only transport through the normal, writable mdevadd path.
void rothkoStartRamMedia(uintptr_t base, uintptr_t size)
{
    static bool attempted;
    if (attempted) return;
    attempted = true;
    if (!base || (base & 4095) || size != 16 * 1024 * 1024 || base > UINTPTR_MAX - size)
        return;
    const auto *data = reinterpret_cast<const unsigned char *>(base);
    static const unsigned char geometry[16] = {'N','X','S','B',0,16,0,0,0,16,0,0,0,0,0,0};
    // APFS container UUID, distinct from the AppCryptex volume UUID.
    static const unsigned char container[16] = {
        0x9c,0x36,0x69,0xb5,0x6d,0xe7,0x43,0xac,0x8b,0x4a,0x03,0x49,0x66,0xb4,0xe5,0x57
    };
    if (memcmp(data + 32, geometry, sizeof(geometry)) ||
        memcmp(data + 72, container, sizeof(container))) return;
    if (OSKextLoadKextWithIdentifier("com.apple.iokit.IOStorageFamily") != kOSReturnSuccess)
        return;
    storageParent = lookupClass("IOBlockStorageDevice");
    if (!storageParent || storageParent->getClassSize() != sizeof(IOBlockStorageDevice)) return;
    IOLog("RothkoRamMedia storage parent ready\n");
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return;
    initBase();
    initMedia();
    if (OSMetaClass::postModLoad(handle) != kOSReturnSuccess) return;
    const auto *registered = lookupClass("RothkoRamMedia");
    const auto *bridge = lookupClass("RothkoBlockBase");
    if (!registered || !bridge || registered->getSuperClass() != bridge ||
        bridge->getSuperClass() != storageParent) return;
    IOLog("RothkoRamMedia classes ready\n");
    if (rothkoPublishMedia(data)) IOLog("RothkoRamMedia submitted\n");
}

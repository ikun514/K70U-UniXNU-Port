// SPDX-License-Identifier: BSD-2-Clause-Patent
// 24B156 AppOS transport. There is deliberately no backing device or DMA.
#include <IOKit/IOLib.h>
#include <libkern/c++/OSString.h>
#include "LabLog.h"
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/storage/IOBlockStorageDevice.h>

static_assert(sizeof(IOBlockStorageDevice) == 144, "24B156 storage class size");
static constexpr UInt64 blockBytes = 4096;
static constexpr UInt64 blocks = 4096;
static unsigned firstRead;

class RothkoRamMedia final : public IOBlockStorageDevice {
    OSDeclareDefaultStructors(RothkoRamMedia)
    const unsigned char *bytes = nullptr;
public:
    bool configure(const unsigned char *data) {
        bytes = data;
        return setProperty(kIOBlockStorageDeviceTypeKey, kIOBlockStorageDeviceTypeGeneric);
    }
    char *getVendorString() override { return const_cast<char *>("Rothko"); }
    char *getProductString() override { return const_cast<char *>("AppOS RAM"); }
    char *getRevisionString() override { return const_cast<char *>("1"); }
    char *getAdditionalDeviceInfoString() override { return const_cast<char *>("Read-only"); }
    IOReturn doEjectMedia() override { return kIOReturnUnsupported; }
    IOReturn doFormatMedia(UInt64) override { return kIOReturnNotWritable; }
    UInt32 doGetFormatCapacities(UInt64 *, UInt32) const override { return 0; }
    IOReturn reportBlockSize(UInt64 *size) override { *size = blockBytes; return kIOReturnSuccess; }
    IOReturn reportMaxValidBlock(UInt64 *last) override { *last = blocks - 1; return kIOReturnSuccess; }
    IOReturn reportEjectability(bool *value) override { *value = false; return kIOReturnSuccess; }
    IOReturn reportRemovability(bool *value) override { *value = false; return kIOReturnSuccess; }
    IOReturn reportWriteProtection(bool *value) override { *value = true; return kIOReturnSuccess; }
    IOReturn reportMediaState(bool *present, bool *changed) override {
        *present = bytes != nullptr;
        if (changed) *changed = false;
        return kIOReturnSuccess;
    }
    IOReturn doSynchronize(UInt64, UInt64, IOStorageSynchronizeOptions) override {
        return kIOReturnSuccess;
    }
    IOReturn doUnmap(IOBlockStorageDeviceExtent *, UInt32, IOStorageUnmapOptions) override {
        return kIOReturnNotWritable;
    }
    IOReturn doAsyncReadWrite(IOMemoryDescriptor *, UInt64, UInt64, IOStorageAttributes *,
                              IOStorageCompletion *) override;
};
OSDefineMetaClassAndStructors(RothkoRamMedia, IOBlockStorageDevice)

IOReturn RothkoRamMedia::doAsyncReadWrite(IOMemoryDescriptor *buffer, UInt64 block, UInt64 count,
                                         IOStorageAttributes *, IOStorageCompletion *completion)
{
    if (!bytes || !buffer || !completion || !completion->action || !count ||
        block >= blocks || count > blocks - block || buffer->getLength() < count * blockBytes)
        return kIOReturnBadArgument;
    if (buffer->getDirection() != kIODirectionIn) return kIOReturnNotWritable;
    const UInt64 length = count * blockBytes;
    const UInt64 done = buffer->writeBytes(0, bytes + block * blockBytes, length);
    const IOReturn status = done == length ? kIOReturnSuccess : kIOReturnIOError;
    if (status == kIOReturnSuccess && !__atomic_exchange_n(&firstRead, 1u, __ATOMIC_RELAXED))
        ROTHKO_MARK("READOK");
    completion->action(completion->target, completion->parameter, status, done);
    return kIOReturnSuccess;
}

// Only report media descending from the RAM transport, never other disks.
static bool mediaPublished(void *target, void *, IOService *service, IONotifier *)
{
    IOService *node = service;
    for (unsigned depth = 0; node && depth < 12; ++depth) {
        node = node->getProvider();
        if (node != target) continue;
        if (service->getProperty("Whole") == kOSBooleanTrue &&
            service->getProperty("Writable") == kOSBooleanFalse)
            ROTHKO_MARK("WHOLER");
        auto *uuid = OSDynamicCast(OSString, service->getProperty("UUID"));
        if (uuid && uuid->isEqualTo("3A8063C9-676F-44A3-B140-FE3C61DD90AE"))
            ROTHKO_MARK("APPUUI");
        break;
    }
    return true;
}

bool rothkoPublishMedia(const unsigned char *bytes)
{
    auto *parent = IOService::getResourceService();
    if (!parent) return false;
    auto *disk = new RothkoRamMedia;
    if (!disk) return false;
    bool ok = disk->init(nullptr) && disk->configure(bytes) && disk->attach(parent);
    if (ok) {
        ok = disk->start(parent);
        if (ok) {
            OSDictionary *match = IOService::serviceMatching("IOMedia");
            if (match && IOService::addMatchingNotification(gIOPublishNotification, match,
                                                           mediaPublished, disk))
                ROTHKO_MARK("LISTEN");
            disk->registerService();
        } else disk->detach(parent);
    }
    disk->release();
    return ok;
}

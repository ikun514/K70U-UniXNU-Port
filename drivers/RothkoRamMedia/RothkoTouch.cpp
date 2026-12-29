// SPDX-License-Identifier: BSD-2-Clause-Patent
// N12 36, single physical contact. The pinned UniXNU-diting builder checks
// the NativeHidInput vtable against all 207 IOHIDDevice slots on 24B156.
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOLib.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>
#include <libkern/OSKextLib.h>
#include <mach/kmod.h>
#include "FocalTechStream.h"

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
unsigned rothkoTrace35(const char *, unsigned long long, unsigned long long, unsigned long long);
void initRothkoTouch() __asm__("__GLOBAL__sub_I_RothkoTouch.cpp");
}
unsigned rothkoPresentationCount();
static_assert(sizeof(IOHIDDevice) == 0xd0, "24B156 HID base size");

namespace {
// Touch screen, report 3. One finger, flags, contact id, two absolute
// 15-bit coordinates in 16-bit fields, contact count. No output reports.
constexpr uint8_t digitizer[] = {
    0x05, 0x0d, 0x09, 0x04, 0xa1, 1, 0x85, 3,
    0x09, 0x22, 0xa1, 2,
    0x15, 0, 0x25, 1, 0x75, 1, 0x95, 2, 0x09, 0x42, 0x09, 0x47, 0x81, 2,
    0x95, 1, 0x75, 6, 0x81, 3,
    0x09, 0x51, 0x25, 9, 0x75, 8, 0x81, 2,
    0x05, 1, 0x26, 0xff, 0x7f, 0x75, 16, 0x95, 2, 0x09, 0x30, 0x09, 0x31, 0x81, 2,
    0xc0, 0x05, 0x0d, 0x09, 0x54, 0x25, 1, 0x75, 8, 0x95, 1, 0x81, 2, 0xc0
};
struct Bus {
    volatile uint32_t *regs;
    uint32_t read(unsigned off) const { return regs[off / 4]; }
    void write(unsigned off, unsigned value) {
        regs[off / 4] = value;
        __asm__ volatile("dsb sy" ::: "memory");
    }
    void delay(unsigned us) { IODelay(us); }
};
unsigned children(IORegistryEntry *parent, unsigned depth)
{
    if (!depth) return 0;
    OSIterator *it = parent->getChildIterator(gIOServicePlane);
    if (!it) return 0;
    unsigned flags = 0;
    while (auto *obj = it->getNextObject()) {
        auto *child = OSDynamicCast(IORegistryEntry, obj);
        if (!child) continue;
        if (child->metaCast("IOHIDInterface")) flags |= 1;
        if (child->metaCast("IOHIDEventDriver")) flags |= 2;
        if (child->metaCast("IOHIDEventService")) flags |= 4;
        // A client in this subtree is stronger evidence than driver binding.
        // It does not identify the receiving process or prove dispatch.
        if (child->metaCast("IOHIDEventServiceUserClient")) flags |= 8;
        flags |= children(child, depth - 1);
    }
    it->release();
    return flags;
}
}

class NativeHidInput : public IOHIDDevice {
    OSDeclareDefaultStructors(NativeHidInput)
    IOWorkLoop *loop = nullptr;
    IOTimerEventSource *source = nullptr;
    RothkoFT::Packet packet = {};
    RothkoFT::Finger finger = {};
    unsigned polls = 0, reads = 0, reports = 0, errors = 0;
    unsigned bindings = 0, samples = 0;
    static uint64_t octets(const uint8_t *p)
    {
        uint64_t value = 0;
        for (unsigned i = 0; i < 8; ++i) value = (value << 8) | p[i];
        return value;
    }
    void poll()
    {
        if (!(polls % 500)) {
            unsigned found = children(this, 4);
            if (!polls || found != bindings) rothkoTrace35("FTHID", 4, found, polls);
            bindings = found;
            if (polls <= 10000) rothkoTrace35("FTSCAN", polls, reads, reports);
        }
        ++polls;
        if (gpio.read(0x200) & 16) return;
        ++reads;
        RothkoTouch::Frame frame = {};
        bool complete = RothkoFT::readReport(spi, packet);
        auto status = complete ? RothkoTouch::decode(packet.bytes, sizeof(packet.bytes), frame) :
            RothkoTouch::Result::length;
        bool grid = status == RothkoTouch::Result::matrix;
        bool sample = reads <= 12 || !(reads & (reads - 1));
        if (sample) {
            bool checked = grid || status == RothkoTouch::Result::ok || status == RothkoTouch::Result::variant ||
                status == RothkoTouch::Result::invalid;
            rothkoTrace35("FTRX", reads, complete ? unsigned(status) : 255, checked ? packet.bytes[8] : 256);
        }
        if (!complete || status == RothkoTouch::Result::checksum || status == RothkoTouch::Result::status) {
            ++errors;
            return;
        }
        errors = 0;
        auto next = finger;
        RothkoTouch::Matrix m;
        bool send = grid ? next.updateGrid(packet, m) :
            status == RothkoTouch::Result::ok && next.update(frame);
        bool edge = send && (next.active < 0 || finger.active < 0);
        if (samples < 20 && (edge || (sample && (reads <= 3 || reads >= 16))) &&
            (grid || status == RothkoTouch::Result::variant || status == RothkoTouch::Result::invalid)) {
            ++samples;
            rothkoTrace35("FTHEAD", reads, octets(packet.bytes + 7), octets(packet.bytes + 15));
            if (grid) rothkoTrace35("FTGRID", reads, m.peak, m.index);
        }
        if (!send || !(bindings & 6)) return;
        auto *buf = IOBufferMemoryDescriptor::withBytes(next.report, sizeof(next.report), kIODirectionNone);
        IOReturn rc = buf ? handleReport(buf, kIOHIDReportTypeInput, 0) : kIOReturnNoMemory;
        if (buf) buf->release();
        unsigned event = next.active < 0 ? 1 : finger.active < 0 ? 0 : 2;
        if (reports < 8 || event != 2 || rc) rothkoTrace35("FTSEND", event, rc, rothkoPresentationCount());
        if (rc == kIOReturnSuccess) { finger = next; ++reports; }
    }
    static void tick(OSObject *owner, IOTimerEventSource *timer)
    {
        auto *self = OSDynamicCast(NativeHidInput, owner);
        if (!self || self->isInactive()) return;
        if (!rothkoPresentationCount()) { timer->setTimeoutMS(250); return; }
        self->poll();
        if (self->errors >= 8) { rothkoTrace35("FTHID", 5, self->errors, self->reads); return; }
        timer->setTimeoutMS(8);
    }
public:
    Bus spi = {}, gpio = {};
    IOWorkLoop *getWorkLoop() const override { return loop; }
    OSString *newTransportString() const override { return OSString::withCString("SPI"); }
    OSString *newProductString() const override { return OSString::withCString("Rothko FT3683"); }
    IOReturn newReportDescriptor(IOMemoryDescriptor **out) const override
    {
        if (!out) return kIOReturnBadArgument;
        *out = IOBufferMemoryDescriptor::withBytes(digitizer, sizeof(digitizer), kIODirectionNone);
        return *out ? kIOReturnSuccess : kIOReturnNoMemory;
    }
    bool start(IOService *provider) override
    {
        loop = IOWorkLoop::workLoop();
        if (!loop || !setProperty("HIDDefaultBehavior", true) || !setProperty("Built-In", true) ||
            !setProperty("DisplayIntegrated", true) || !setProperty("DigitizerCollectionDispatch", true) ||
            !IOHIDDevice::start(provider)) return false;
        source = IOTimerEventSource::timerEventSource(this, tick);
        if (!source || loop->addEventSource(source) != kIOReturnSuccess) {
            OSSafeReleaseNULL(source);
            IOHIDDevice::stop(provider);
            return false;
        }
        source->setTimeoutMS(250);
        return true;
    }
    void stop(IOService *provider) override
    {
        if (source) {
            source->cancelTimeout();
            loop->removeEventSource(source);
            OSSafeReleaseNULL(source);
        }
        IOHIDDevice::stop(provider);
    }
    void free() override
    {
        OSSafeReleaseNULL(loop);
        IOHIDDevice::free();
    }
};
OSDefineMetaClassAndStructors(NativeHidInput, IOHIDDevice)

void rothkoStartTouch(volatile uint32_t *spi, volatile uint32_t *gpio)
{
    auto *parent = IOService::getResourceService();
    const auto *name = OSSymbol::existingSymbolForCString("IOHIDDevice");
    auto *meta = name ? OSMetaClass::getMetaClassWithName(name) : nullptr;
    if (name) name->release();
    rothkoTrace35("FTHID", 1, meta ? meta->getClassSize() : 0, parent != nullptr);
    if (!parent || !meta || meta->getClassSize() != sizeof(IOHIDDevice)) return;
    void *token = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!token) return;
    initRothkoTouch();
    auto rc = OSMetaClass::postModLoad(token);
    rothkoTrace35("FTHID", 2, rc, 0);
    if (rc != kOSReturnSuccess) return;
    auto *dev = new NativeHidInput;
    if (!dev) return;
    dev->spi.regs = spi;
    dev->gpio.regs = gpio;
    bool attached = dev->init() && dev->attach(parent);
    bool ready = attached && dev->start(parent);
    rothkoTrace35("FTHID", 3, ready, attached);
    if (!ready) {
        if (attached) dev->detach(parent);
        dev->release();
    }
}

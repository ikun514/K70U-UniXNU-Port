// SPDX-License-Identifier: BSD-2-Clause-Patent
// N12 36, single physical contact. The pinned UniXNU-diting builder checks
// the NativeHidInput vtable against all 207 IOHIDDevice slots on 24B156.
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>
#include <libkern/OSKextLib.h>
#include <mach/kmod.h>
#include "FocalTechStream.h"
#include "UfsConfig.h"
#if defined(ROTHKO_LAB_SWIPE)
#include "LabSwipe.h"
extern "C" unsigned rothkoSwipeRequest();
extern "C" unsigned rothkoHostGestureTake();
extern "C" void rothkoSwipeEvent(unsigned, unsigned);
extern "C" void rothkoSwipeGap(unsigned, unsigned);
#endif
#if defined(ROTHKO_LAB_KEYS)
#include "BoardKeys.h"
extern "C" vm_offset_t ml_io_map(vm_offset_t, vm_size_t);
#endif

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
#if defined(ROTHKO_LAB_ECM)
void rothkoTouchCounts(unsigned polls, unsigned reports);
#endif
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
#if defined(ROTHKO_LAB_KEYS)
// Keyboard application for BackBoard matching. Only report 2 is sent.
// Bit 0 is padding. There is no Home button on N12.
constexpr uint8_t keyboard[] = {
    0x05,1,0x09,6,0xa1,1,0x85,1,
    0x05,7,0x19,0xe0,0x29,0xe7,0x15,0,0x25,1,0x75,1,0x95,8,0x81,2,
    0x75,8,0x95,1,0x81,3,0x19,0,0x29,0x65,0x25,0x65,0x95,6,0x81,0,
    0x85,2,0x05,0x0c,0x15,0,0x25,1,0x75,1,0x95,1,0x81,3,
    0x09,0x30,0x09,0xe9,0x09,0xea,0x95,3,0x81,2,
    0x75,4,0x95,1,0x81,3,0xc0
};
#endif
struct Bus {
    volatile uint32_t *regs;
    uint16_t read16(unsigned off) const { return reinterpret_cast<volatile uint16_t *>(regs)[off / 2]; }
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
    unsigned polls = 0, reads = 0, reports = 0;
    RothkoFT::ScanClock scan{};
    uint64_t period = 0;
    unsigned bindings = 0, samples = 0;
#if defined(ROTHKO_LAB_SWIPE)
    RothkoSwipe::Player player{};
    RothkoFT::Finger testFinger{};
    unsigned hostGesture = 0;
    unsigned hostSample = 0;
    bool hostTick(bool physical)
    {
        if (physical) {
            if (hostGesture) {
                auto next = testFinger;
                next.report[1] = 2;
                next.active = -1;
                auto *buf = IOBufferMemoryDescriptor::withBytes(next.report, sizeof(next.report), kIODirectionNone);
                if (buf) { (void)handleReport(buf, kIOHIDReportTypeInput, 0); buf->release(); }
                testFinger = next;
                hostGesture = 0;
                hostSample = 0;
            }
            return false;
        }
        if (!hostGesture) {
            const unsigned g = rothkoHostGestureTake();
            if (g >= 1 && g <= 5) {
                hostGesture = g;
                hostSample = 0;
            } else {
                return false;
            }
        }
        constexpr unsigned steps = 26;
        const unsigned t = hostSample < steps ? hostSample : steps;
        unsigned x = 610, y = 1350;
        switch (hostGesture) {
        case 1: x = 610; y = 2690 - t * 1690 / steps; break; // unlock
        case 2: x = 1080; y = 40 + t * 1060 / steps; break;  // cc_open
        case 3: x = 610; y = 1700 - t * 1000 / steps; break; // cc_next
        case 4: x = 1060 - t * 900 / steps; y = 1350; break; // swipe_left
        case 5: x = 160 + t * 900 / steps; y = 1350; break;  // swipe_right
        default: hostGesture = 0; return false;
        }
        const unsigned event = !hostSample ? 0 : hostSample > steps ? 1 : 2;
        auto next = testFinger;
        if (event == 1) {
            next.report[1] = 2;
            next.active = -1;
        } else {
            RothkoTouch::Frame frame{};
            frame.count = 1;
            using Matrix = RothkoTouch::Matrix;
            frame.points[0] = {Matrix::edge(x * 16, 1220, Matrix::nx),
                               Matrix::edge(y * 16, 2712, Matrix::ny), 0, uint8_t(event)};
            if (!next.update(frame)) { hostGesture = 0; hostSample = 0; return true; }
        }
        auto *buf = IOBufferMemoryDescriptor::withBytes(next.report, sizeof(next.report), kIODirectionNone);
        if (!buf) { hostGesture = 0; hostSample = 0; return true; }
        const IOReturn rc = handleReport(buf, kIOHIDReportTypeInput, 0);
        buf->release();
        if (rc != kIOReturnSuccess) { hostGesture = 0; hostSample = 0; return true; }
        testFinger = next;
        if (!hostSample) rothkoSwipeEvent(100 + hostGesture, 1);
        if (event == 1) {
            rothkoSwipeEvent(100 + hostGesture, 2);
            hostGesture = 0;
            hostSample = 0;
        } else {
            ++hostSample;
        }
        return true;
    }
    void swipe(bool physical, RothkoSwipe::Player::Input input)
    {
        if (hostGesture || (!player.sample && (bindings & 6))) {
            if (hostTick(physical)) return;
        }
        if (player.stopped || player.next == 5) return;
        const unsigned request = (bindings & 6) ? rothkoSwipeRequest() : 0;
        player.tick(request, physical, [this](unsigned x, unsigned y, unsigned event) {
            auto next = testFinger;
            if (event == 1) {
                next.report[1] = 2;
                next.active = -1;
            } else {
                RothkoTouch::Frame frame{};
                frame.count = 1;
                using Matrix = RothkoTouch::Matrix;
                frame.points[0] = {Matrix::edge(x * 16, 1220, Matrix::nx),
                                   Matrix::edge(y * 16, 2712, Matrix::ny), 0, uint8_t(event)};
                if (!next.update(frame)) return false;
            }
            auto *buf = IOBufferMemoryDescriptor::withBytes(next.report, sizeof(next.report), kIODirectionNone);
            if (!buf) return false;
            IOReturn rc = handleReport(buf, kIOHIDReportTypeInput, 0);
            buf->release();
            if (rc != kIOReturnSuccess) return false;
            testFinger = next;
            return true;
        }, rothkoSwipeEvent, input);
    }
#endif
#if defined(ROTHKO_LAB_KEYS)
    Bus pmic = {}, keypad = {};
    RothkoKeys::State buttons = {};
    bool keysReady = false;
    unsigned keyFailures = 0;
    uint8_t delivered = 0;
    void sendKeys(uint8_t mask)
    {
        if (mask == delivered || !(bindings & 6)) return;
        uint8_t report[2] = {2, mask};
        auto *buf = IOBufferMemoryDescriptor::withBytes(report, sizeof(report), kIODirectionNone);
        IOReturn rc = buf ? handleReport(buf, kIOHIDReportTypeInput, 0) : kIOReturnNoMemory;
        if (buf) buf->release();
        rothkoTrace35("KEYSEND", mask, rc, polls);
        if (!rc) { delivered = mask; ++reports; }
    }
    void pollKeys()
    {
        if (!(polls % 500)) {
            unsigned found = children(this, 4);
            if (!polls || found != bindings) rothkoTrace35("KEYHID", 4, found, polls);
            bindings = found;
        }
        ++polls;
        if (!keysReady && keyFailures < 8) {
            uint8_t old = 0, actual = 0, stale = 0;
            keysReady = RothkoKeys::read(pmic, RothkoKeys::enable, old) &&
                ((old & RothkoKeys::owned) == RothkoKeys::owned || RothkoKeys::write(pmic, RothkoKeys::enable, old | RothkoKeys::owned)) &&
                RothkoKeys::read(pmic, RothkoKeys::enable, actual) && (actual & RothkoKeys::owned) == RothkoKeys::owned &&
                RothkoKeys::read(pmic, RothkoKeys::status, stale) && RothkoKeys::write(pmic, RothkoKeys::status, stale);
            rothkoTrace35("KEYHID", 5, keysReady, (old << 8) | actual);
            if (!keysReady) ++keyFailures;
        }
        uint8_t edges = 0;
        if (keysReady) {
            if (!RothkoKeys::read(pmic, RothkoKeys::status, edges) || !RothkoKeys::write(pmic, RothkoKeys::status, edges)) {
                edges = 0;
                if (++keyFailures == 8) {
                    keysReady = false;
                    edges = 0x18; // Release held PMIC keys if sampling stops.
                    rothkoTrace35("KEYHID", 6, keyFailures, polls);
                }
            } else keyFailures = 0;
        }
        const int volume = RothkoKeys::volumeUp(gpio, keypad);
        if (polls == 1 || !(polls % 1000))
            rothkoTrace35("KEYSCAN", polls, (gpio.read(0x480) >> 16) & 15, volume + 1);
        buttons.sample(edges, volume, [this](uint8_t mask) { sendKeys(mask); });
        sendKeys(buttons.held);
    }
#endif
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
        if (gpio.read(0x200) & 16) {
#if defined(ROTHKO_LAB_SWIPE)
            swipe(finger.active >= 0, RothkoSwipe::Player::Idle);
#endif
            return;
        }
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
            // Preserve the startup fault signal, but leave a bounded retry
            // path for an already resident system after a transport glitch.
#if defined(ROTHKO_LAB_SWIPE)
            if (player.sample) {
                rothkoSwipeGap(player.sample, complete ? unsigned(status) : 255);
                swipe(finger.active >= 0, RothkoSwipe::Player::Uncertain);
            }
#endif
            if (scan.failed()) rothkoTrace35("FTHID", 5, scan.failures, reads);
            return;
        }
        scan.received();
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
#if defined(ROTHKO_LAB_SWIPE)
        // Release the test contact before passing through a physical one.
        const bool valid = grid || status == RothkoTouch::Result::ok;
        if (!valid && player.sample) rothkoSwipeGap(player.sample, unsigned(status));
        swipe(send || finger.active >= 0, valid ? RothkoSwipe::Player::Valid : RothkoSwipe::Player::Uncertain);
#endif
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
#if defined(ROTHKO_LAB_KEYS)
        if (self->isKeyboard) {
            self->pollKeys();
            timer->setTimeoutMS(8);
            return;
        }
#endif
        const auto started = mach_absolute_time();
        const unsigned before = self->reads;
        self->poll();
#if defined(ROTHKO_LAB_ECM)
        rothkoTouchCounts(self->polls, self->reports);
#endif
        if (self->scan.recovering() && self->reads != before) {
            timer->setTimeoutMS(RothkoFT::ScanClock::retryMs);
            return;
        }
        const auto due = self->scan.deadline(started, mach_absolute_time(), self->period);
        if (!due || timer->wakeAtTime(due) != kIOReturnSuccess)
            timer->setTimeoutMS(RothkoFT::ScanClock::periodMs);
    }
public:
    Bus spi = {}, gpio = {};
    bool isKeyboard = false;
    IOWorkLoop *getWorkLoop() const override { return loop; }
    OSString *newTransportString() const override { return OSString::withCString(isKeyboard ? "Built-In" : "SPI"); }
    OSString *newProductString() const override { return OSString::withCString(isKeyboard ? "Rothko Buttons" : "Rothko FT3683"); }
    IOReturn newReportDescriptor(IOMemoryDescriptor **out) const override
    {
        if (!out) return kIOReturnBadArgument;
#if defined(ROTHKO_LAB_KEYS)
        if (isKeyboard) {
            *out = IOBufferMemoryDescriptor::withBytes(keyboard, sizeof(keyboard), kIODirectionNone);
            return *out ? kIOReturnSuccess : kIOReturnNoMemory;
        }
#endif
        *out = IOBufferMemoryDescriptor::withBytes(digitizer, sizeof(digitizer), kIODirectionNone);
        return *out ? kIOReturnSuccess : kIOReturnNoMemory;
    }
    bool start(IOService *provider) override
    {
#if defined(ROTHKO_LAB_KEYS)
        if (isKeyboard) {
            pmic.regs = reinterpret_cast<volatile uint32_t *>(ml_io_map(0x1cc04000, 4096));
            keypad.regs = reinterpret_cast<volatile uint32_t *>(ml_io_map(0x1c00e000, 4096));
            if (!pmic.regs || !keypad.regs) return false;
        }
#endif
        loop = IOWorkLoop::workLoop();
        if (!loop || !setProperty("HIDDefaultBehavior", true) || !setProperty("Built-In", true) ||
            (!isKeyboard && (!setProperty("DisplayIntegrated", true) ||
                             !setProperty("DigitizerCollectionDispatch", true))) ||
            !IOHIDDevice::start(provider)) return false;
        source = IOTimerEventSource::timerEventSource(this, tick);
        if (!source || loop->addEventSource(source) != kIOReturnSuccess) {
            OSSafeReleaseNULL(source);
            IOHIDDevice::stop(provider);
            return false;
        }
        nanoseconds_to_absolutetime(RothkoFT::ScanClock::periodMs * 1000000ULL, &period);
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
    auto publish = [&](bool keys) {
        auto *dev = new NativeHidInput;
        if (!dev) return;
        dev->isKeyboard = keys;
        dev->spi.regs = spi;
        dev->gpio.regs = gpio;
        bool attached = dev->init() && dev->attach(parent);
        bool ready = attached && dev->start(parent);
        rothkoTrace35(keys ? "KEYHID" : "FTHID", 3, ready, attached);
        if (!ready) {
            if (attached) dev->detach(parent);
            dev->release();
        }
    };
    publish(false);
#if defined(ROTHKO_LAB_KEYS)
    publish(true);
#endif
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSBoolean.h>
#include "AuditOnly.h"

// Keep the two providers alive for this one-shot boot. Registry names alone
// cannot identify a verified device. Reject duplicate UUIDs, stale nodes,
// virtual devices on an unrelated transport and missing BSD attributes.
static IOService *rothkoDisks[2];
static bool fromProvider(IOService *media, IOService *disk)
{
    if (!disk || disk->isInactive() || media->isInactive()) return false;
    IORegistryEntry *p = media->copyParentEntry(gIOServicePlane);
    for (unsigned depth = 0; p && depth < 32; ++depth) {
        if (p == disk) { p->release(); return true; }
        IORegistryEntry *next = p->copyParentEntry(gIOServicePlane);
        p->release();
        p = next;
    }
    if (p) p->release();
    return false;
}

static RothkoAuditEvidence mediaEvidence(unsigned index, char *path, size_t size)
{
    RothkoAuditEvidence e = {};
    if (index > 1 || !rothkoMediaPolicy.ready()) return e;
    auto *query = IOService::serviceMatching("IOMedia");
    if (!query) return e;
    OSIterator *it = IOService::getMatchingServices(query);
    query->release();
    if (!it) return e;
    unsigned matches = 0;
    const char *id = index ? "C78313FC-73C7-461D-A8A7-D3273E1B2B7B" : "2913A3C9-CACD-44DB-A47E-90F19C3610A5";
    while (auto *obj = it->getNextObject()) {
        auto *m = OSDynamicCast(IOService, obj);
        if (!m) continue;
        auto *uuid = OSDynamicCast(OSString, m->getProperty("UUID"));
        if (!uuid || !uuid->isEqualTo(id)) continue;
        ++matches;
        if (!fromProvider(m, rothkoDisks[index])) continue;
        auto *maj = OSDynamicCast(OSNumber, m->getProperty("BSD Major"));
        auto *min = OSDynamicCast(OSNumber, m->getProperty("BSD Minor"));
        if (!maj || !min || maj->unsigned64BitValue() > 255 || min->unsigned64BitValue() > 0xffffff) continue;
        e.bsdMajor = maj->unsigned32BitValue();
        e.bsdMinor = min->unsigned32BitValue();
        e.readOnly = m->getProperty("Writable") == kOSBooleanFalse;
        e.readCompleted = __atomic_load_n(index ? &gSysReads : &gOsReads, __ATOMIC_ACQUIRE) != 0;
        if (path) {
            auto *name = OSDynamicCast(OSString, m->getProperty("BSD Name"));
            const char *s = name ? name->getCStringNoCopy() : nullptr;
            if (!s || strncmp(s, "disk", 4) || !s[4] || strlen(s) + 6 > size) continue;
            for (unsigned i = 4; s[i]; ++i)
                if ((s[i] < '0' || s[i] > '9') && s[i] != 's') { s = nullptr; break; }
            if (!s) continue;
            memcpy(path, "/dev/", 5);
            memcpy(path + 5, s, strlen(s) + 1);
        }
        e.verified = true;
    }
    e.unique = matches == 1 && it->isValid();
    it->release();
    return e;
}

static RothkoAuditEvidence rothkoOsEvidence() { return mediaEvidence(0, nullptr, 0); }

extern "C" int rothkoSystemOsEvidence(char *path, size_t size, dev_t *device)
{
    if (!path || !device) return 0;
    const auto sys = mediaEvidence(1, path, size);
    if (!sys.verified || !sys.unique || !sys.readCompleted || !sys.readOnly) return 0;
    *device = static_cast<dev_t>((sys.bsdMajor << 24) | sys.bsdMinor);
    return *device && *device != (dev_t)-1;
}

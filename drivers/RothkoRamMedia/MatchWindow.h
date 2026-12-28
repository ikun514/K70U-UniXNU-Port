// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <kern/clock.h>
#include "LabLog.h"

// Inspect the first direct client under a retained registry reference.
// The caller retains the provider until the last sample. No waitForQuiet.
static void sampleOsMatch(IOService *device)
{
    const unsigned delays[] = {0, 1, 9, 40, 150};
    const uint64_t start = mach_absolute_time();
    for (unsigned ms : delays) {
        if (ms) {
            ROTHKO_MARK("YIELD!");
            IOSleep(ms);
            ROTHKO_MARK("AWAKE!");
        }
        uint64_t ns = 0;
        absolutetime_to_nanoseconds(mach_absolute_time() - start, &ns);
        rothkoHex32("TUS", static_cast<uint32_t>(ns / 1000));
        rothkoHex32("STA", device->getState());
        rothkoHex32("BSY", device->getBusyState());
        auto *child = device->copyChildEntry(gIOServicePlane);
        if (!child) {
            ROTHKO_MARK("NOCLNT");
            continue;
        }
        if (auto *client = OSDynamicCast(IOService, child)) {
            ROTHKO_MARK("CLIENT");
            rothkoHex32("CST", client->getState());
            rothkoHex32("CBS", client->getBusyState());
            if (client->getClient()) ROTHKO_MARK("GRAND!");
        } else {
            ROTHKO_MARK("NONIOS");
        }
        child->release();
    }
    ROTHKO_MARK("SMPEND");
}

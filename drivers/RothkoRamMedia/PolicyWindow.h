// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "RothkoUfsEngine.h"
#include "VerifiedPair.h"
#include "LabLog.h"

extern "C" const vr_crypto vr_xnu_crypto;
extern Rothko::VerifiedPair rothkoMediaPolicy;

namespace Rothko {
constexpr uint64_t policyOffset = 16128ULL * 256;
constexpr uint32_t policyBlocks = (VerifiedPair::bundleSize + 4095) / 4096;
static_assert(policyOffset + policyBlocks <= kApprovedUnixnuCount, "outside unixnu");

// Called only at discovery, after GPT, SHNGROOT and NXSB checks. Once open,
// paged builds retain the page index and release the original bundle.
// The normal IO path cannot address this region.
template<class Engine, class Allocator>
bool loadPolicy(Engine &engine, uint64_t imageBytes, const uint8_t (&anchor)[VR_KEY_BYTES],
                const vr_crypto *provider, Allocator &memory, VerifiedPair &pair)
{
    if (engine.layoutValid || imageBytes > policyOffset * 4096 ||
        engine.windows[0].firstLba != kApprovedUnixnuFirst + 256 ||
        engine.windows[1].firstLba != kApprovedUnixnuFirst + 10091ULL * 256 ||
        engine.windows[0].blockCount != 2583040 || engine.windows[1].blockCount != 1543680) {
        ROTHKO_MARK("VRRNG!");
        return false;
    }
    constexpr size_t allocation = policyBlocks * 4096;
    uint8_t *data = memory.allocate(allocation);
    if (!data) { ROTHKO_MARK("VRMEM!"); return false; }
    ROTHKO_MARK("VRLOAD");
#if ROTHKO_UFS_WAKE
    ROTHKO_MARK("MEMYLD");
    IOSleep(1);
    ROTHKO_MARK("MEMWAK");
#endif
    const uint64_t base = kApprovedUnixnuFirst + policyOffset;
    for (uint32_t done = 0; done < policyBlocks;) {
        const uint32_t n = policyBlocks - done > 32 ? 32 : policyBlocks - done;
        engine.discovery = {base + done, n};
        bool ok = engine.readRawLocked(base + done, n, data + done * 4096);
        engine.discovery = {};
        if (!ok) {
            ROTHKO_MARK("VRIO!!");
            memory.release(data, allocation);
            return false;
        }
        done += n;
#if ROTHKO_UFS_SAMPLE
        if (!(done % 256) && done < policyBlocks) {
            if (done == 256) ROTHKO_MARK("VRYLD!");
            IOSleep(1);
            if (done == 256) ROTHKO_MARK("VRWAKE");
        }
#endif
#if ROTHKO_UFS_G1
        if (done <= 128 || !(done % 1024) || done == policyBlocks)
            engine.policyProgress(done);
#endif
        if (done == 32) ROTHKO_MARK("VRHEAD");
        if (done == 16384) ROTHKO_MARK("VRHALF");
    }
    ROTHKO_MARK("VRREAD");
    if (!pair.open(data, VerifiedPair::bundleSize, anchor, sizeof(anchor), 1, provider,
                   engine.windows[0].blockCount, engine.windows[1].blockCount)) {
        memory.release(data, allocation);
        ROTHKO_MARK("VRFAIL");
        return false;
    }
#if ROTHKO_UFS_PROBE
    engine.policyProgress(policyBlocks);
#if ROTHKO_UFS_PAGED
    const bool ready = memory.pin(pair, data);
    memory.release(data, allocation);
    if (!ready) { ROTHKO_MARK("PINERR"); return false; }
    ROTHKO_MARK("VRFREE");
#endif
#endif
    ROTHKO_MARK("VROK!!");
    return true;
}
} // namespace Rothko

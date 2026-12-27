// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "VerifiedPair.h"
#include "LabLog.h"

// Exercise the same transfer path as IOBlockStorageDevice before either
// service can match. Never expose scratch bytes or publish a failed probe.
namespace Rothko {
struct SuperblockSink {
    size_t getLength() const { return VR_BLOCK_BYTES; }
    size_t writeBytes(uint64_t position, const uint8_t *data, size_t n) {
        if (position || n != VR_BLOCK_BYTES) return 0;
        const uint8_t expected[] = {'N','X','S','B',0,16,0,0};
        for (unsigned i = 0; i < sizeof(expected); ++i)
            if (data[32 + i] != expected[i]) return 0;
        return n;
    }
};

template<class Reader>
bool probeMedia(const VerifiedPair &pair, Reader read, uint8_t *scratch) {
    SuperblockSink sink;
    for (unsigned i = 0; i < 2; ++i) {
        if (i == 0) ROTHKO_MARK("OSPROB");
        else ROTHKO_MARK("SYPROB");
        bool received = false;
        auto observed = [&](unsigned which, uint64_t first, uint32_t count, uint8_t *out) {
            received = read(which, first, count, out);
            if (received) ROTHKO_MARK("PRDATA");
            return received;
        };
        if (!pair.transfer(i, 0, 1, scratch, VR_BLOCK_BYTES, observed, &sink, 0)) {
            if (!received) ROTHKO_MARK("PRIO!!");
            else ROTHKO_MARK("PRBAD!");
            return false;
        }
        if (i == 0) ROTHKO_MARK("OSPASS");
        else ROTHKO_MARK("SYPASS");
    }
    return true;
}
} // namespace Rothko

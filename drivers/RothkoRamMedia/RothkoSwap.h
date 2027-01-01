// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
#include "NativeLegacyRequest.h"

// The family supplies a kernel-owned, packed request. Only single-layer,
// untransformed, full-frame CPU surfaces can be consumed by this backend.
namespace RothkoSwap {
inline uint32_t word(const unsigned char *data, unsigned off)
{
    uint32_t value;
    __builtin_memcpy(&value, data + off, sizeof(value));
    return value;
}

inline bool fullFrame(const unsigned char *data, uint32_t width, uint32_t height)
{
    if (!data || !width || !height ||
        !native_legacy_single_layer_state(word(data, kRequestMasks), word(data, kRequestMasks + 4),
                                          word(data, kRequestMasks + 8))) return false;
    const unsigned rects[] = {kRequestRect0, kRequestRect1};
    for (unsigned start : rects) {
        if (word(data, start) || word(data, start + 4) ||
            word(data, start + 8) != width || word(data, start + 12) != height) return false;
    }
    return !word(data, kRequestOptions) && !word(data, kRequestOptions + 4) &&
           !word(data, kRequestOptions + 8) && word(data, kRequestDims) == width &&
           word(data, kRequestDims + 4) == height;
}

// Validation precedes the family's enqueue work. It can update the
// masks before kickSwapQueue. Match both identities on the *live* head.
// Slots hold no references and are never a source of pointers to dereference.
struct Validated {
    struct Entry { const void *request, *surface; };
    Entry entries[8];
    bool record(const void *request, const void *surface) {
        if (!request) return false;
        Entry *empty = nullptr;
        for (auto &e : entries) {
            if (e.request == request) { e = {}; empty = &e; break; }
            if (!e.request && !empty) empty = &e;
        }
        if (!surface || !empty) return false;
        *empty = {request, surface};
        return true;
    }
    bool matches(const void *request, const void *surface) const {
        if (!request || !surface) return false;
        for (const auto &e : entries)
            if (e.request == request) return e.surface == surface;
        return false;
    }
};

inline bool format(uint32_t code, uint32_t planes)
{
    // Accept linear BGRA8888 and extended linear RGBA16F ('RGhA'), converted
    // to BGRA8888 via an integer LUT in RothkoPanel.h (zero kernel FP ops).
    return (code == 0x42475241 || code == 0x52476841) && !planes;
}
}

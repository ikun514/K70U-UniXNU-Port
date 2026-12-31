// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// Shared by an arm64 client and the worker. Fixed little-endian BGRA8,
// tightly packed premultiplied rows. No pointers, padding or GPU addresses.
#define ROTHKO_OVER_SERVICE "RothkoOverService"
enum { RothkoOverSubmit = 0, RothkoOverStatus = 1, RothkoOverTake = 2 };
enum { RothkoOverPending = 0, RothkoOverReady = 1, RothkoOverFailed = 2 };
enum { RothkoOverVersion = 1, RothkoOverWidth = 32, RothkoOverHeight = 12,
       RothkoOverPixels = RothkoOverWidth * RothkoOverHeight };

typedef struct {
    uint32_t version, tag, width, height;
    uint32_t background[RothkoOverPixels];
    uint32_t foreground[RothkoOverPixels];
} RothkoOverInput;

typedef struct {
    uint32_t version, tag, width, height;
    uint32_t pixels[RothkoOverPixels];
} RothkoOverOutput;

#if defined(__cplusplus)
static_assert(sizeof(RothkoOverInput)==3088 && sizeof(RothkoOverOutput)==1552);
#else
_Static_assert(sizeof(RothkoOverInput)==3088 && sizeof(RothkoOverOutput)==1552, "over wire size");
#endif

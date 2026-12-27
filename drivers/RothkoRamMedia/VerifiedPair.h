// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "verified_root.h"

// Read-only 24B156 media. The caller owns the immutable VROOTB01 allocation
// and the trusted crypto provider until the last I/O completes. Initialize
// once, before publishing either provider. No APFS trust decisions here.
namespace Rothko {
class VerifiedPair {
    vr_view views[2] = {};
    const vr_crypto *provider = nullptr;

    static uint64_t little(const uint8_t *p) {
        uint64_t value = 0;
        for (unsigned i = 0; i < 8; ++i) value |= uint64_t(p[i]) << (8 * i);
        return value;
    }
    static bool equal(const uint8_t *a, const uint8_t *b, size_t n) {
        for (size_t i = 0; i < n; ++i) if (a[i] != b[i]) return false;
        return true;
    }

public:
    static constexpr size_t bundleSize = 132056192;
    bool open(const uint8_t *data, size_t length, const uint8_t *anchor, size_t anchorBytes,
              uint64_t generation, const vr_crypto *crypto, uint64_t osBlocks, uint64_t sysBlocks) {
        static const uint8_t magic[] = {'V','R','O','O','T','B','0','1'};
        static const uint8_t uuid[2][16] = {
            {0x29,0x13,0xa3,0xc9,0xca,0xcd,0x44,0xdb,0xa4,0x7e,0x90,0xf1,0x9c,0x36,0x10,0xa5},
            {0xc7,0x83,0x13,0xfc,0x73,0xc7,0x46,0x1d,0xa8,0xa7,0xd3,0x27,0x3e,0x1b,0x2b,0x7b}
        };
        if (provider || !data || !anchor || !crypto || !generation || anchorBytes != VR_KEY_BYTES ||
            length != bundleSize || !equal(data, magic, 8) || little(data + 8) != 1 ||
            little(data + 16) != 2 || little(data + 24) != length ||
            osBlocks != 2583040 || sysBlocks != 1543680) return false;
        const uint64_t counts[] = {osBlocks, sysBlocks};
        size_t cursor = 64;
        vr_view staged[2] = {};
        for (unsigned i = 0; i != 2; ++i) {
            const size_t bytes = VR_HEADER_BYTES + VR_SIGNATURE_BYTES + counts[i] * 32;
            if (little(data + 32 + 16*i) != cursor || little(data + 40 + 16*i) != bytes ||
                bytes > length - cursor ||
                vr_open(data + cursor, bytes, anchor, generation, crypto, &staged[i]) != VR_OK ||
                staged[i].generation != generation || staged[i].block_count != counts[i] ||
                staged[i].image_bytes != counts[i] * VR_BLOCK_BYTES ||
                !equal(staged[i].volume_uuid, uuid[i], 16)) return false;
            cursor += bytes;
        }
        if (cursor != length) return false;
        views[0] = staged[0];
        views[1] = staged[1];
        provider = crypto;
        return true;
    }

    // The transport reads into private scratch, never into the caller's buffer.
    // The entire UFS transfer must pass before any bytes from it become visible.
    template<class Reader, class Destination>
    bool transfer(unsigned which, uint64_t first, uint32_t count, uint8_t *scratch,
                  size_t capacity, Reader read, Destination *dest, uint64_t offset) const {
        if (!provider || which >= 2 || !count || count > 32 || !scratch || !dest ||
            first >= views[which].block_count || count > views[which].block_count - first)
            return false;
        const size_t bytes = count * VR_BLOCK_BYTES;
        if (capacity < bytes || offset > dest->getLength() || bytes > dest->getLength() - offset ||
            !read(which, first, count, scratch)) return false;
        for (uint32_t i = 0; i < count; ++i) {
            if (vr_verify_block(&views[which], first + i, scratch + i * VR_BLOCK_BYTES,
                                VR_BLOCK_BYTES, provider) != VR_OK) return false;
        }
        return dest->writeBytes(offset, scratch, bytes) == bytes;
    }
};
} // namespace Rothko

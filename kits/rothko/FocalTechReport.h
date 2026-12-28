// SPDX-License-Identifier: BSD-2-Clause-Patent
// K70U N12 36. Decode only the FocalTech event type 2 variant.
// Input is an entire SPI read response. No controller or power operations.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace RothkoTouch {
struct Contact {
    uint16_t x, y; // 1/16 pixel
    uint8_t slot, event;
};
struct Frame {
    Contact points[10];
    unsigned count;
};
enum class Result { ok, length, status, checksum, variant, invalid };

inline Result decode(const uint8_t *rx, size_t size, Frame &out)
{
    // Seven bytes precede the report. Two little-endian CRC bytes follow it.
    if (!rx || size < 9 + 4 || size > 9 + 4096) return Result::length;
    if (rx[3] & 0xa0) return Result::status;
    const uint8_t *report = rx + 7;
    size_t bytes = size - 9;
    uint16_t crc = 0xffff;
    for (size_t i = 0; i < bytes; ++i) {
        crc ^= report[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0x8408 : 0);
    }
    if (crc != (report[bytes] | report[bytes + 1] << 8)) return Result::checksum;
    if ((report[1] >> 4) != 2) return Result::variant;

    Frame frame = {};
    frame.count = report[1] & 15;
    if (!frame.count || frame.count > 10) return Result::invalid;
    if (bytes < 4 + 8 * frame.count) return Result::length;
    unsigned used = 0;
    for (unsigned i = 0; i < frame.count; ++i) {
        auto &point = frame.points[i];
        const uint8_t *p = report + 4 + 8 * i;
        point.event = p[0] >> 6;
        point.slot = p[2] >> 4;
        if (point.event == 3 || point.slot >= 10 || (used & (1U << point.slot)))
            return Result::invalid;
        used |= 1U << point.slot;
        point.x = ((p[0] & 15) << 12) | (p[1] << 4) | (p[4] >> 4);
        point.y = ((p[2] & 15) << 12) | (p[3] << 4) | (p[4] & 15);
        if (point.x >= 1220 * 16 || point.y >= 2712 * 16) return Result::invalid;
    }
    out = frame;
    return Result::ok;
}
} // namespace RothkoTouch

// SPDX-License-Identifier: BSD-2-Clause-Patent
// K70U N12 36. Type 2 contacts and the FT3683 host-processed difference grid.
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
enum class Result { ok, length, status, checksum, variant, invalid, matrix };

// N12 36 Android A uses A5 5F even at rest. The two dimensions are
// stored Y first, and consecutive signed big-endian nodes run along Y.
struct Matrix {
    static constexpr unsigned nx = 17, ny = 37;
    unsigned peak = 0, index = 0;
    uint16_t x = 0, y = 0;

    static int node(const uint8_t *r, unsigned i)
    {
        unsigned v = (unsigned(r[64 + 2*i]) << 8) | r[65 + 2*i];
        return v >= 32768 ? int(v) - 65536 : int(v);
    }

    // Node centers omit half a cell at either end. Expand only the outer
    // tenth of a cell inward of each end center. Keep the interior at unity
    // gain and use the actual 15-bit HID mapping endpoints (in 1/16 px).
    static uint16_t edge(unsigned position, unsigned pixels, unsigned nodes)
    {
        const unsigned last = 16 * pixels - 1;
        const unsigned half = 8 * pixels / nodes;
        const unsigned distance = position <= last / 2 ? position : last - position;
        const unsigned projected = distance <= half ? 0 : 6 * (distance - half);
        const unsigned corrected = projected < distance ? projected : distance;
        return uint16_t(position <= last / 2 ? corrected : last - corrected);
    }

    // Only called after transport, header and geometry checks. Keep one
    // compact positive cluster, rejecting isolated spikes and broad palms.
    bool locate(const uint8_t *r, bool held)
    {
        peak = index = 0;
        unsigned strong = 0;
        for (unsigned i = 0; i < nx * ny; ++i) {
            int v = node(r, i);
            if (v > 100) ++strong;
            if (v > int(peak)) { peak = unsigned(v); index = i; }
        }
        if (peak < (held ? 220u : 300u) || strong < 2 || strong >= 35) return false;
        unsigned cx = index / ny, cy = index % ny;
        unsigned sum = 0, sx = 0, sy = 0, neighbors = 0;
        for (unsigned i = cx ? cx - 1 : 0; i < nx && i <= cx + 1; ++i)
            for (unsigned j = cy ? cy - 1 : 0; j < ny && j <= cy + 1; ++j) {
                int v = node(r, i * ny + j);
                if (v <= 80) continue;
                if (v > 100) ++neighbors;
                sum += v;
                sx += (2*i + 1) * v;
                sy += (2*j + 1) * v;
            }
        if (neighbors < 2) return false;
        // Interpolate between node centers in 1/16 pixel units. Widen
        // before scaling so even a saturated neighborhood cannot wrap.
        x = edge(unsigned(uint64_t(sx) * (1220 * 8) / (nx * sum)), 1220, nx);
        y = edge(unsigned(uint64_t(sy) * (2712 * 8) / (ny * sum)), 2712, ny);
        return true;
    }
};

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
    if (report[0] == 0xa5 && report[1] == 0x5f) {
        if (bytes != 2176) return Result::length;
        if (report[48] != Matrix::ny || report[49] != Matrix::nx) return Result::invalid;
        for (unsigned i = 4; i < 12; ++i)
            if ((report[i] ^ report[i + 8]) != 255) return Result::invalid;
        return Result::matrix;
    }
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

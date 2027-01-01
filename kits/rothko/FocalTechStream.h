// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "FocalTechSPI.h"
#include "FocalTechReport.h"

namespace RothkoFT {
// Android spi6.0 on N12 36 reads register 1 with a 2176-byte payload.
// Use one read request and hold software CS across all 69 FIFO loads.
constexpr unsigned payloadBytes = 2176;
struct Packet { uint8_t bytes[7 + payloadBytes + 2]; };
template<class IO> bool readReport(IO &spi, Packet &packet)
{
    spi.write(0x18, cmd | 4);
    spi.write(0x18, cmd);
    spi.write(0x18, cmd | 0x80);
    unsigned remaining = 5000;
    bool paused = false;
    unsigned at = 0;
    while (at < sizeof(packet.bytes)) {
        unsigned n = sizeof(packet.bytes) - at;
        if (n > 32) n = 32;
        spi.write(4, ((n - 1) << 16) | 207);
        spi.write(0x68, 0);
        for (unsigned pos = 0; pos < n; pos += 4)
            spi.write(0x10, (at + pos == 0) ? 0x8008a001 : 0);
        spi.write(0x18, cmd | 0x80 | (paused ? 2 : 1));
        unsigned status = 0;
        while (remaining && !(status = (spi.read(0x1c) & 3))) {
            --remaining;
            spi.delay(1);
        }
        if (!status) break;
        paused = status & 2;
        for (unsigned pos = 0; pos < n; pos += 4) {
            uint32_t word = spi.read(0x14);
            for (unsigned j = 0; j < 4 && pos + j < n; ++j)
                packet.bytes[at + pos + j] = uint8_t(word >> (8 * j));
        }
        at += n;
    }
    spi.write(0x18, cmd);
    spi.write(0x18, cmd | 4);
    spi.write(0x18, cmd);
    spi.delay(200);
    return at == sizeof(packet.bytes);
}

// The IRQ pin is level sampled. Keep the 8 ms start-to-start budget
// independent of FIFO, decode and HID costs. Never catch up missed polls.
struct ScanClock {
    static constexpr unsigned periodMs = 8, retryMs = 250, failureLimit = 8;
    unsigned failures = 0;
    bool failed() {
        if (failures == failureLimit) return false;
        return ++failures == failureLimit;
    }
    void received() { failures = 0; }
    bool recovering() const { return failures == failureLimit; }
    uint64_t deadline(uint64_t start, uint64_t now, uint64_t period) const {
        if (!period || now < start || start > UINT64_MAX - period) return 0;
        const auto due = start + period;
        return now < due ? due : 0;
    }
};

// Report ID 3, single direct contact. Keep a contact until its matching
// lift. A move for an unknown slot cannot start a gesture.
struct Finger {
    int active = -1;
    uint8_t report[8] = {};
    // A grid has no slot or explicit UP. Only a validated grid may
    // release the previous position. The caller commits on HID success.
    bool updateGrid(const Packet &p, RothkoTouch::Matrix &m)
    {
        if (!m.locate(p.bytes + 7, active >= 0)) {
            if (active < 0) return false;
            active = -1;
            report[1] = 2;
            return true;
        }
        RothkoTouch::Frame f = {};
        f.count = 1;
        f.points[0] = {m.x, m.y, 0, uint8_t(active < 0 ? 0 : 2)};
        return update(f);
    }
    bool update(const RothkoTouch::Frame &f)
    {
        if (!f.count || f.count > 10) return false;
        for (unsigned i = 0; i < f.count; ++i) {
            const auto &p = f.points[i];
            if (active >= 0 ? active != p.slot : p.event != 0) continue;
            bool up = p.event == 1;
            active = up ? -1 : p.slot;
            unsigned x = unsigned(p.x) * 32767 / (1220 * 16 - 1);
            unsigned y = unsigned(p.y) * 32767 / (2712 * 16 - 1);
            report[0] = 3;
            report[1] = up ? 2 : 3;
            report[2] = p.slot;
            report[3] = uint8_t(x);
            report[4] = uint8_t(x >> 8);
            report[5] = uint8_t(y);
            report[6] = uint8_t(y >> 8);
            report[7] = 1;
            return true;
        }
        return false;
    }
};
}

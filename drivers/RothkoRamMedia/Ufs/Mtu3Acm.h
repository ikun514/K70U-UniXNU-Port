// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace Rothko {
// USB2, single ACM function. Caller owns the device ID and the physical link.
// Only fixed control requests are accepted. Bulk OUT has no command handler.
struct Acm {
    enum class Action { stall, status, address, configure, clearHalt, send, receiveCoding };
    uint8_t data[67]{}, coding[7]{0, 0xc2, 1, 0, 0, 0, 8};
    unsigned size = 0, sent = 0, config = 0;
    bool dtr = false, receiving = false;

    void reset() { *this = Acm{}; }
    bool ready() const { return config == 1 && dtr; }
    unsigned packet() const { return size - sent > 64 ? 64 : size - sent; }
    bool line(const uint8_t *p, unsigned n) {
        if (!receiving) return false;
        receiving = false;
        if (n != sizeof(coding)) return false;
        __builtin_memcpy(coding, p, sizeof(coding));
        return true;
    }
    Action setup(const uint8_t (&s)[8], bool hs, uint16_t vid, uint16_t pid) {
        size = sent = 0;
        receiving = false;
        const unsigned value = s[2] | (s[3] << 8), index = s[4] | (s[5] << 8);
        const unsigned length = s[6] | (s[7] << 8);
        auto reply = [&](const uint8_t *p, unsigned n) {
            if (!length || n > sizeof(data)) return Action::stall;
            size = n < length ? n : length;
            __builtin_memcpy(data, p, size);
            return Action::send;
        };
        const bool endpoint = index == 1 || index == 0x81 || index == 0x82;
        const uint8_t zero[2]{};
        switch ((s[0] << 8) | s[1]) {
        case 0x8006:
            if (index) break;
            if (value == 0x100 && vid && pid) {
                const uint8_t dev[] = {18,1,0,2,2,2,0,64,uint8_t(vid),uint8_t(vid>>8),
                                       uint8_t(pid),uint8_t(pid>>8),0,1,0,0,0,1};
                return reply(dev, sizeof(dev));
            }
            if (value == 0x600) {
                const uint8_t qual[] = {10,6,0,2,2,2,0,64,1,0};
                return reply(qual, sizeof(qual));
            }
            if (value == 0x200 || value == 0x700) {
                const bool high = hs != (value == 0x700);
                const uint8_t lo = high ? 0 : 64, hi = high ? 2 : 0;
                const uint8_t cfg[] = {
                    9,s[3],67,0,2,1,0,0x80,50,
                    9,4,0,0,1,2,2,0,0,
                    5,0x24,0,0x10,1, 5,0x24,1,0,1, 4,0x24,2,2, 5,0x24,6,0,1,
                    7,5,0x82,3,16,0,9,
                    9,4,1,0,2,10,0,0,0,
                    7,5,1,2,lo,hi,0, 7,5,0x81,2,lo,hi,0};
                static_assert(sizeof(cfg) == 67, "USB configuration length");
                return reply(cfg, sizeof(cfg));
            }
            break;
        case 0x0005:
            if (!config && value <= 127 && !index && !length) return Action::address;
            break;
        case 0x0009:
            if (value <= 1 && !index && !length) {
                config = value;
                dtr = false;
                return Action::configure;
            }
            break;
        case 0x8008: {
            const uint8_t current = uint8_t(config);
            if (!value && !index && length == 1) return reply(&current, 1);
            break;
        }
        case 0x8000: case 0x8100: case 0x8200:
            if (!value && length == 2 && ((s[0] == 0x80 && !index) ||
                (s[0] == 0x81 && config && index < 2) ||
                (s[0] == 0x82 && ((!index || index == 0x80) || (config && endpoint)))))
                return reply(zero, 2);
            break;
        case 0x0201:
            if (config && endpoint && !value && !length) return Action::clearHalt;
            break;
        case 0x810a:
            if (config && !value && index < 2 && length == 1) return reply(zero, 1);
            break;
        case 0x010b:
            if (config && !value && index < 2 && !length) return Action::status;
            break;
        case 0x2120:
            if (config && !index && !value && length == sizeof(coding)) {
                receiving = true;
                return Action::receiveCoding;
            }
            break;
        case 0xa121:
            if (config && !index && !value && length == sizeof(coding)) return reply(coding, sizeof(coding));
            break;
        case 0x2122:
            if (config && !index && value <= 3 && !length) {
                dtr = value & 1;
                return Action::status;
            }
            break;
        }
        return Action::stall;
    }
};
} // namespace Rothko

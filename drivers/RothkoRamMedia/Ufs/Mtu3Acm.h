// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace Rothko {
// USB2 ACM, optionally paired with a separate ECM function. Caller owns the device ID and the physical link.
// Only fixed control requests are accepted. Bulk OUT has no command handler.
struct Acm {
    enum class Action { stall, status, address, configure, clearHalt, send, receiveCoding };
#if defined(ROTHKO_LAB_ECM)
    static constexpr unsigned interfaces = 4;
    unsigned alt = 0, filter = 0, change = 0;
    uint8_t data[160]{};
#else
    static constexpr unsigned interfaces = 2;
    uint8_t data[67]{};
#endif
    uint8_t coding[7]{0, 0xc2, 1, 0, 0, 0, 8};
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
        bool endpoint = index == 1 || index == 0x81 || index == 0x82;
#if defined(ROTHKO_LAB_ECM)
        endpoint |= index == 0x83 || (alt && (index == 4 || index == 0x84));
        // Windows OS 1.0 descriptors apply only to the ECM IAD, never to ACM.
        if (s[0] == 0xc0 && s[1] == 0x21 && index == 4 && !value) {
            const uint8_t compat[40] = {40,0,0,0,0,1,4,0,1,0,0,0,0,0,0,0,
                2,1,'W','I','N','U','S','B'};
            return reply(compat, sizeof(compat));
        }
        if (s[0] == 0xc1 && s[1] == 0x21 && index == 5 && value == 2) {
            uint8_t prop[146] = {146,0,0,0,0,1,5,0,1,0,136,0,0,0,7,0,0,0,42,0};
            const char key[] = "DeviceInterfaceGUIDs";
            const char guid[] = "{B41730DB-1940-4906-91B9-3BCC0CD94EB7}";
            for (unsigned i = 0; i < sizeof(key); ++i) prop[20+2*i] = key[i];
            prop[62] = 80;
            for (unsigned i = 0; i < sizeof(guid); ++i) prop[66+2*i] = guid[i];
            return reply(prop, sizeof(prop));
        }
        if (s[0] == 0x80 && s[1] == 6 && value == 0x3ee && !index) {
            const uint8_t os[] = {18,3,'M',0,'S',0,'F',0,'T',0,'1',0,'0',0,'0',0,0x21,0};
            return reply(os, sizeof(os));
        }
        if (s[0] == 0x80 && s[1] == 6 && value == 0x300 && !index) {
            const uint8_t langs[] = {4,3,9,4};
            return reply(langs, sizeof(langs));
        }
        if (s[0] == 0x80 && s[1] == 6 && value == 0x301 && (!index || index == 0x409)) {
            const char mac[] = "024B37305501";
            uint8_t text[26] = {26,3};
            for (unsigned i = 0; i < 12; ++i) text[2+2*i] = mac[i];
            return reply(text, sizeof(text));
        }
#endif
        const uint8_t zero[2]{};
        switch ((s[0] << 8) | s[1]) {
        case 0x8006:
            if (index) break;
            if (value == 0x100 && vid && pid) {
#if defined(ROTHKO_LAB_ECM)
                const uint8_t dev[] = {18,1,0,2,0xef,2,1,64,uint8_t(vid),uint8_t(vid>>8),
                                       uint8_t(pid),uint8_t(pid>>8),1,1,0,0,0,1};
#else
                const uint8_t dev[] = {18,1,0,2,2,2,0,64,uint8_t(vid),uint8_t(vid>>8),
                                       uint8_t(pid),uint8_t(pid>>8),0,1,0,0,0,1};
#endif
                return reply(dev, sizeof(dev));
            }
            if (value == 0x600) {
                const uint8_t qual[] = {10,6,0,2,uint8_t(interfaces == 4 ? 0xef : 2),2,
                                        uint8_t(interfaces == 4),64,1,0};
                return reply(qual, sizeof(qual));
            }
            if (value == 0x200 || value == 0x700) {
                const bool high = hs != (value == 0x700);
                const uint8_t lo = high ? 0 : 64, hi = high ? 2 : 0;
                const uint8_t cfg[] = {
#if defined(ROTHKO_LAB_ECM)
                    9,s[3],154,0,4,1,0,0x80,50,
                    8,11,0,2,2,2,0,0,
#else
                    9,s[3],67,0,2,1,0,0x80,50,
#endif
                    9,4,0,0,1,2,2,0,0,
                    5,0x24,0,0x10,1, 5,0x24,1,0,1, 4,0x24,2,2, 5,0x24,6,0,1,
                    7,5,0x82,3,16,0,9,
                    9,4,1,0,2,10,0,0,0,
                    7,5,1,2,lo,hi,0, 7,5,0x81,2,lo,hi,0,
#if defined(ROTHKO_LAB_ECM)
                    8,11,2,2,2,6,0,0,
                    9,4,2,0,1,2,6,0,0,
                    5,0x24,0,0x20,1, 5,0x24,6,2,3,
                    13,0x24,15,1,0,0,0,0,0xea,5,0,0,0,
                    7,5,0x83,3,16,0,9,
                    9,4,3,0,0,10,0,0,0,
                    9,4,3,1,2,10,0,0,0,
                    7,5,4,2,lo,hi,0, 7,5,0x84,2,lo,hi,0,
#endif
                };
                static_assert(sizeof(cfg) == (interfaces == 4 ? 154 : 67), "USB configuration length");
                return reply(cfg, sizeof(cfg));
            }
            break;
        case 0x0005:
            if (!config && value <= 127 && !index && !length) return Action::address;
            break;
        case 0x0009:
            if (value <= 1 && !index && !length) {
#if defined(ROTHKO_LAB_ECM)
                alt = filter = 0;
                ++change;
#endif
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
                (s[0] == 0x81 && config && index < interfaces) ||
                (s[0] == 0x82 && ((!index || index == 0x80) || (config && endpoint)))))
                return reply(zero, 2);
            break;
        case 0x0201:
            if (config && endpoint && !value && !length) return Action::clearHalt;
            break;
#if defined(ROTHKO_LAB_ECM)
        case 0x2143:
            if (config && index == 2 && !length && !(value & ~31u)) {
                filter = value;
                return Action::status;
            }
            break;
#endif
        case 0x810a:
#if defined(ROTHKO_LAB_ECM)
            if (config && !value && index >= 2 && index < 4 && length == 1) {
                uint8_t cur = index == 3 ? uint8_t(alt) : 0;
                return reply(&cur, 1);
            }
#endif
            if (config && !value && index < 2 && length == 1) return reply(zero, 1);
            break;
        case 0x010b:
#if defined(ROTHKO_LAB_ECM)
            if (config && index == 3 && value <= 1 && !length) {
                alt = value;
                ++change;
                return Action::status;
            }
            if (config && index == 2 && !value && !length) return Action::status;
#endif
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

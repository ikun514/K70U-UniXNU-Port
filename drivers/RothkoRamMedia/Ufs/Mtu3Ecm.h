// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
#if defined(ROTHKO_LAB_IP)
extern "C" int rothkoNetStart(void);
extern "C" void rothkoNetInput(const uint8_t *, unsigned);
extern "C" unsigned rothkoNetOutput(uint8_t *);
extern "C" void rothkoNetStop(void);
#endif
namespace Rothko {
// Snapshots are independent of pmsg budgets and USB enumeration. Only
// fixed role IDs and counters are exported. No user pointers or buffers.
struct LabSamples {
    struct Row {
        unsigned busy, values[4];
        bool access(unsigned *v, bool publish) {
            if (__atomic_exchange_n(&busy, 1u, __ATOMIC_ACQUIRE)) return false;
            if (publish) __builtin_memcpy(values, v, sizeof(values));
            else __builtin_memcpy(v, values, sizeof(values));
            __atomic_store_n(&busy, 0u, __ATOMIC_RELEASE);
            return true;
        }
        void save(unsigned a, unsigned b, unsigned c, unsigned d) {
            unsigned v[] = {a,b,c,d};
            access(v, true);
        }
    };
    Row rows[6], cores[8], tur;
#if defined(ROTHKO_DISPLAY_AB)
    // Two immutable packets per successful commit. Publish the key last.
    struct Timing { unsigned copy[4], tail[3], key; };
    Timing timings[48];
    void present(uint64_t key, bool tail, uint64_t pair, uint64_t extra) {
        const auto seq = key >> 1;
        if (!seq || seq > 48) return;
        auto &t = timings[seq-1];
        if (__atomic_load_n(&t.key, __ATOMIC_ACQUIRE)) return;
        if (!tail) {
            t.copy[0] = unsigned(pair >> 32);
            t.copy[1] = unsigned(pair);
            t.copy[2] = unsigned(extra >> 32);
            t.copy[3] = unsigned(extra);
        } else {
            t.tail[0] = unsigned(pair >> 32);
            t.tail[1] = unsigned(pair);
            t.tail[2] = unsigned(extra);
            __atomic_store_n(&t.key, unsigned(key), __ATOMIC_RELEASE);
        }
    }
#endif
    // One coherent pair for status, independent of the capped FTSCAN trace.
    uint64_t touchCounts;
    void touch(unsigned polls, unsigned reports) {
        __atomic_store_n(&touchCounts, (uint64_t(polls) << 32) | reports, __ATOMIC_RELAXED);
    }
    void readTouch(unsigned &polls, unsigned &reports) const {
        uint64_t counts = __atomic_load_n(&touchCounts, __ATOMIC_RELAXED);
        polls = unsigned(counts >> 32);
        reports = unsigned(counts);
    }
#if defined(ROTHKO_RESIDENT)
    // Latest matching draw request only. Convert binary64 to unsigned 1/256
    // points using integer operations. Reserve UINT32_MAX for invalid input.
    Row icon;
    static unsigned points256(uint64_t bits) {
        if (!bits) return 0;
        if (bits > 0x4080000000000000ULL) return UINT32_MAX; // 512 pt, signed or non-finite
        const unsigned exponent = unsigned(bits >> 52);
        if (exponent < 1015) return UINT32_MAX; // below 1/256 pt
        return unsigned(((bits & ((1ULL << 52) - 1)) | (1ULL << 52)) >> (1067-exponent));
    }
    void iconSize(uint64_t width, uint64_t height) {
        icon.save(1, points256(width), points256(height), 0);
    }
#endif
    unsigned firstIo[4], ioReady;
    void ufsFailure(uint64_t block, uint64_t code) {
        if (__atomic_add_fetch(&errors[ufsError], 1u, __ATOMIC_RELAXED) != 1) return;
        firstIo[0] = unsigned(block);
        firstIo[1] = unsigned(block >> 32);
        firstIo[2] = unsigned(code);
        firstIo[3] = unsigned(code >> 32);
        __atomic_store_n(&ioReady, 1u, __ATOMIC_RELEASE);
    }
    void core(uint64_t stamp, unsigned timer, unsigned sgi) {
        unsigned id = (stamp >> 16) & 255;
        if (id < 8) cores[id].save(stamp >> 32, unsigned(stamp), timer, sgi);
    }
    unsigned mode, gear, errors[8], readbacks, mismatches;
    enum Error { kstate, appFault, appTrap, vmError, ufsError, verifyError, bioError, noSpace };
    void error(Error index) {
        __atomic_add_fetch(&errors[index], 1u, __ATOMIC_RELAXED);
    }
    void readback(bool mismatch) {
        __atomic_add_fetch(&readbacks, 1u, __ATOMIC_RELAXED);
        if (mismatch) __atomic_add_fetch(&mismatches, 1u, __ATOMIC_RELAXED);
    }
    void census(uint64_t stamp, unsigned pid, uint64_t counts) {
        const unsigned role = stamp & 255;
        unsigned index;
        switch (role) {
        case 1: index = 0; break;
        case 2: index = 1; break;
        case 19: index = 2; break;
        case 20: index = 3; break;
        default: return;
        }
        rows[index].save(stamp >> 8, pid, counts >> 48, (counts >> 32) & 65535);
    }
    void setup(uint64_t stamp, unsigned sequence, uint64_t meta) {
        rows[4].save(stamp >> 32, unsigned(stamp), sequence, meta >> 32);
    }
    void data(unsigned stage, unsigned error, unsigned dirs) {
        rows[5].save(__atomic_load_n(&mode, __ATOMIC_ACQUIRE), stage, error, dirs);
    }
    bool read(unsigned op, unsigned *values) {
#if defined(ROTHKO_DISPLAY_AB)
        if (op >= 50 && op < 146) {
            const auto &t = timings[(op-50)/2];
            const unsigned key = __atomic_load_n(&t.key, __ATOMIC_ACQUIRE);
            if (!key) return false;
            if (op & 1) {
                __builtin_memcpy(values, t.tail, sizeof(t.tail));
                values[3] = key;
            } else __builtin_memcpy(values, t.copy, sizeof(t.copy));
            return true;
        }
#endif
#if defined(ROTHKO_RESIDENT)
        if (op == 151) return icon.access(values, false);
#endif
        if (op == 152) return tur.access(values, false);
        if (op == 26) {
            if (__atomic_load_n(&ioReady, __ATOMIC_ACQUIRE))
                __builtin_memcpy(values, firstIo, sizeof(firstIo));
            else __builtin_memset(values, 0, sizeof(firstIo));
            return true;
        }
        if (op >= 27 && op <= 34) return cores[op-27].access(values, false);
        if (op == 22 || op == 23) {
            for (unsigned i = 0; i < 4; ++i)
                values[i] = __atomic_load_n(&errors[4*(op-22)+i], __ATOMIC_RELAXED);
            return true;
        }
        return op >= 4 && op <= 9 && rows[op-4].access(values, false);
    }
};

// Private EtherType 0x88b5. One request per short OUT transfer. The host
// supplies a cookie, never a pointer, size, filename or register address.
struct Ecm {
    static bool supported(unsigned op) {
        if (op == 152) return true;
#if defined(ROTHKO_RESIDENT)
        if (op == 151) return true;
#endif
#if defined(ROTHKO_LAB_GPU_RELEASE)
        if (op == 150) return true;
#endif
#if defined(ROTHKO_LAB_BACKLIGHT)
        if (op >= 146 && op <= 149) return true;
#endif
#if defined(ROTHKO_DISPLAY_AB)
        if (op >= 50 && op < 146) return true;
#endif
#if defined(ROTHKO_LAB_GPUEB)
        if (op == 35 || op == 36) return true;
#if defined(ROTHKO_LAB_GPU_ID)
        if (op >= 37 && op <= 45) return true;
#if defined(ROTHKO_LAB_CSF)
        if (op == 46) return true;
#if defined(ROTHKO_LAB_MALI_LIVE)
        if (op >= 153 && op <= 157) return true;
#if defined(ROTHKO_LAB_SWIPE) && defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_MALI_METAL)
        if (op >= 158 && op <= 187) return true;
#endif
#endif
#if defined(ROTHKO_LAB_AS0)
        if (op == 47) return true;
#if defined(ROTHKO_LAB_MCU)
        if (op == 48 || op == 49) return true;
#endif
#endif
#endif
#endif
#endif
        if (!op || op > 34) return false;
#if !defined(ROTHKO_LAB_METERS)
        if ((op >= 10 && op <= 21 && op != 18) || op == 25) return false;
#endif
        return true;
    }
    static constexpr unsigned width = 610, height = 1356;
    static constexpr unsigned bytes = width * height * 2, header = 44, chunk = 464;
    unsigned epoch = 0, notify = 0, rx = 0, tx = 0, bad = 0, captured = 0;
    unsigned command = 0, token = 0, frame = 0, cursor = 0, total = 0;
    unsigned len = 0, sent = 0;
    bool drop = false;
#if defined(ROTHKO_LAB_IP)
    unsigned incoming = 0, outgoing = 0, done = 0;
    uint8_t input[1516]{}, output[1516]{};
#endif
    uint8_t mac[6]{}, reply[header+chunk]{};
    static unsigned word(const uint8_t *p) {
        uint32_t v; __builtin_memcpy(&v, p, 4); return v;
    }
    static void store(uint8_t *p, unsigned v) { __builtin_memcpy(p, &v, 4); }
    static void sample(uint16_t *dst, const void *source, uint64_t stride,
                       const uint8_t *changed = nullptr, unsigned previous = 0, unsigned seq = 0) {
        // A skipped frame (e.g. USB copying a snapshot) breaks continuity.
        if (!previous || !seq || seq != previous + 1) changed = nullptr;
        auto *src = static_cast<const uint8_t *>(source);
        for (unsigned y = 0; y < height; ++y) {
            if (changed && !changed[y]) {
                dst += width;
                continue;
            }
            const auto *row = src + y * 2 * stride;
            for (unsigned x = 0; x < width; ++x) {
                unsigned p = word(row + 8 * x);
                *dst++ = uint16_t(((p >> 8) & 0xf800) | ((p >> 5) & 0x7e0) | ((p >> 3) & 31));
            }
        }
    }
    void cancel() { len = sent = total = cursor = command = 0; }
    void reset() {
        cancel();
        epoch = notify = 0;
        drop = false;
#if defined(ROTHKO_LAB_IP)
        incoming = outgoing = done = 0;
#endif
    }
    void request(const uint8_t *p, unsigned size) {
        if (size != 60 || __builtin_memcmp(p, "\x02\x4b\x37\x30\x55\x02", 6) ||
            (p[6] & 1) || __builtin_memcmp(p+12, "\x88\xb5K70D", 6) ||
            !supported(p[18]) || p[19]) { ++bad; return; }
        ++rx;
        cancel();
        command = p[18];
        token = word(p+20);
        __builtin_memcpy(mac, p+6, sizeof(mac));
    }
    void response(unsigned status, unsigned now, unsigned seq, unsigned size) {
        frame = seq;
        total = size;
        __builtin_memset(reply, 0, sizeof(reply));
        __builtin_memcpy(reply, mac, 6);
        __builtin_memcpy(reply+6, "\x02\x4b\x37\x30\x55\x02\x88\xb5K70D", 12);
        reply[18] = uint8_t(command);
        reply[19] = uint8_t(status);
        store(reply+20, token);
        store(reply+24, frame);
        store(reply+36, total);
        store(reply+40, now);
        if (!size) len = 60;
    }
    void next(const uint8_t *image) {
        if (!total || cursor >= total || len) return;
        const unsigned n = total - cursor < chunk ? total - cursor : chunk;
        store(reply+28, cursor);
        store(reply+32, n);
        if (n < chunk) __builtin_memset(reply+header+n, 0, chunk-n);
        __builtin_memcpy(reply+header, image+cursor, n);
        cursor += n;
        len = header + chunk;
    }
    template<class Controller>
    bool pump(Controller &c, const uint8_t *image) {
        if (!c.acm.config || !c.acm.alt) { reset(); return false; }
        if (epoch != c.acm.change) {
            reset();
            epoch = c.acm.change;
            notify = 2;
        }
        const unsigned mps = (c.read(0x800)&7) == 3 ? 512 : 64;
        if (notify && !(c.read(0x130) & 0x2010000)) {
            uint8_t msg[16] = {0xa1,0x2a,0,0,2,0,8,0};
            if (notify == 2) {
                store(msg+8, mps == 512 ? 480000000 : 12000000);
                store(msg+12, word(msg+8));
            } else { msg[1] = 0; msg[2] = 1; msg[6] = 0; }
            c.bus.send(0x330, msg, notify == 2 ? 16 : 8);
            c.update(0x130, 1u<<22, 1u<<16);
            --notify;
        }
        const unsigned csr = c.read(0x240);
        if (csr & (1u<<16)) {
            const unsigned n = (c.read(0x24c)>>16)&0x7ff;
#if defined(ROTHKO_LAB_IP)
            if (!drop && n <= mps && n <= 1514 - incoming) {
                c.bus.receiveAt(0x340, input + incoming, n);
                incoming += n;
                if (n < mps) {
                    if (incoming >= 14 && input[12] == 8 && (!input[13] || input[13] == 6))
                        rothkoNetInput(input, incoming);
                    else if (incoming) request(input, incoming);
                    incoming = 0;
                }
            } else {
                for (unsigned i = 0; i < n && i < mps; i += 4) (void)c.read(0x340);
                if (!drop) ++bad;
                drop = n >= mps;
                incoming = 0;
            }
#else
            uint8_t packet[60];
            if (n == sizeof(packet) && !drop) {
                c.bus.receiveAt(0x340, packet, n);
                request(packet, n);
            } else {
                for (unsigned i = 0; i < n && i < mps; i += 4) (void)c.read(0x340);
                ++bad;
            }
            drop = n >= mps;
#endif
            c.put(0x240, (csr & ~(1u<<22)) | (1u<<16));
        }
#if defined(ROTHKO_LAB_IP)
        // Terminate a transfer with a short packet, including a ZLP at integral MPS.
        if (!outgoing && !command) outgoing = rothkoNetOutput(output);
        if (outgoing) {
            if (c.read(0x140) & 0x2010000) return false;
            unsigned n = outgoing - done < mps ? outgoing - done : mps;
            if (n) c.bus.send(0x340, output + done, n);
            c.update(0x140, 1u<<22, 1u<<16);
            done += n;
            if (n < mps) done = outgoing = 0;
            return false;
        }
#endif
        if (!command) return false;
        if (!total && !len) return true; // worker prepares the response
        if (c.read(0x140) & 0x2010000) return false;
        next(image);
        const unsigned n = len - sent > mps ? mps : len - sent;
        c.bus.send(0x340, reply+sent, n);
        c.update(0x140, 1u<<22, 1u<<16);
        sent += n;
        if (sent == len) {
            ++tx;
            len = sent = 0;
            if (cursor == total) cancel();
        }
        return false;
    }
};
} // namespace Rothko

// SPDX-License-Identifier: BSD-2-Clause-Patent
// Fixed N12 gestures for an opt-in timed display test. No host input.
#pragma once
#include <stdint.h>

namespace RothkoSwipe {
constexpr unsigned width = 610, height = 1356;
inline unsigned stage(unsigned seconds)
{
    // F46fx first displayed the clock 86 s after WINDOW. Schedule::offer
    // suppresses the later slots once a lock frame has been accepted.
    if (seconds == 87 || seconds == 92 || seconds == 97) return 1;
    if (seconds == 117 || seconds == 122 || seconds == 127) return 1;
    if (seconds == 132) return 4; // One shorter flick on a still unchanged lock frame.
    return seconds == 137 ? 2 : seconds == 152 ? 3 : 0;
}

// Only accept the two live UI roles collected during this very census.
inline bool current(unsigned seconds, const unsigned *spring, const unsigned *backboard)
{
    return stage(seconds) && spring[0] == seconds && backboard[0] == seconds &&
        spring[1] > 1 && backboard[1] > 1 && spring[1] != backboard[1];
}

inline bool scene(const uint16_t *rgb, unsigned step)
{
    if (!rgb || step < 1 || step > 3) return false;
    // Use the existing RGB565 preview. Only inspect small fixed regions.
    // The lock screen has a large light clock and a white bottom bar.
    unsigned clock = 0, bar = 0, dock = 0;
    for (unsigned y = 116; y < 208; y += 4)
        for (unsigned x = 146; x < 464; x += 4)
            clock += (rgb[y * width + x] & 0xc618) == 0xc618;
    for (unsigned x = 208; x < 402; x += 4)
        bar += (rgb[1345 * width + x] & 0xc618) == 0xc618;
    for (unsigned i = 0; i < 4; ++i) {
        unsigned visible = 0;
        for (unsigned y = 1256; y < 1308; y += 4)
            for (unsigned x = 52 + 153 * i; x < 100 + 153 * i; x += 4)
                visible += (rgb[y * width + x] & 0xc618) != 0;
        dock += visible > 80;
    }
    return step == 1 ? clock >= 360 && bar >= 40 && !dock : bar < 8 && dock >= 3;
}

// Restrict a missing-clock retry to a short, uninterrupted startup sequence.
// One genuine clock frame must precede it. Any other scene ends this path.
struct StartupLock {
    unsigned confirmed = 0, last = 0;
    // 80 x 23 sample points in the clock region. Store only a bit per
    // bright point and discard the match on gaps or other screen content.
    uint32_t clockMask[(80 * 23 + 31) / 32]{};
    unsigned bright = 0;
    bool lockTransition = false;
    void observe(const uint16_t *rgb, unsigned seq) {
        lockTransition = false;
        if (!rgb || !seq || seq > 5 || seq != last + 1) {
            confirmed = 0;
            last = seq;
            return;
        }
        last = seq;
        if (scene(rgb, 1)) {
            confirmed = seq;
            bright = 0;
            for (auto &word : clockMask) word = 0;
            unsigned i = 0;
            for (unsigned y = 116; y < 208; y += 4) {
                for (unsigned x = 146; x < 464; x += 4, ++i) {
                    if ((rgb[y * width + x] & 0xc618) != 0xc618) continue;
                    clockMask[i / 32] |= 1u << (i % 32);
                    ++bright;
                }
            }
            return;
        }
        if (!confirmed || seq - confirmed > 3) return;
        // Before disappearing the same clock may remain dim indefinitely.
        // Accept only a dim gray subset of a non-solid confirmed clock.
        unsigned fading = 0, i = 0;
        bool same = bright <= 80 * 23 * 3 / 4;
        for (unsigned y = 116; y < 208; y += 4) {
            for (unsigned x = 146; x < 464; x += 4, ++i) {
                const unsigned v = rgb[y * width + x];
                if (!v) continue;
                ++fading;
                const unsigned r = v >> 11, g = (v >> 6) & 31, b = v & 31;
                if (!(clockMask[i / 32] & (1u << (i % 32))) ||
                    r > 16 || g > 16 || b > 16 || r > g + 1 || g > r + 1 ||
                    b > g + 1 || g > b + 1) same = false;
            }
        }
        for (unsigned y = 0; y < height; ++y) {
            for (unsigned x = 0; x < width; ++x) {
                const auto v = rgb[y * width + x];
                if (y >= 1338 && y < 1353 && x >= 192 && x < 418) {
                    if (y != 1345 || x < 208 || x >= 402 || (v & 0xc618) == 0xc618) continue;
                } else if (!v || (fading >= 360 && y >= 80 && y < 216 && x >= 140 && x < 470)) continue;
                confirmed = 0;
                return;
            }
        }
        lockTransition = !fading || (same && fading >= 360 && fading * 10 >= bright * 9);
    }
    bool allow(unsigned step, unsigned seq, unsigned presented) const {
        return (step == 1 || step == 4) && lockTransition && confirmed && seq == last && seq == presented;
    }
};

// Journal the first 8 offers, their results and first 8 panel commits of the timed
// trial. Append before attempting the lossy ACM write. A reader gets either
// an empty row or one complete event. Rows are never recycled within a boot.
struct ConversionLog {
    static constexpr unsigned count = 24;
    uint64_t rows[count]{};
    unsigned used = 0;
    void append(unsigned event, uint64_t us) {
        if (!event || !us || us > UINT32_MAX) return;
        if (__atomic_load_n(&used, __ATOMIC_RELAXED) >= count) return;
        const unsigned i = __atomic_fetch_add(&used, 1u, __ATOMIC_RELAXED);
        if (i < count) __atomic_store_n(&rows[i], (uint64_t(event) << 32) | us, __ATOMIC_RELEASE);
    }
    // The old 24 rows remain a startup-only trace. Later trials use
    // counters, never addresses. A replacement retires the older offer.
    unsigned totals[4]{};
    unsigned total(unsigned i) const {
        return i < 4 ? __atomic_load_n(&totals[i], __ATOMIC_RELAXED) : 0;
    }
    void frame(unsigned step, unsigned value, uint64_t us) {
        if (!step || (step > 14 && step < 20) || step > 22 ||
            value > 0xffffff || !us || us > UINT32_MAX) return;
        const bool offer = step <= 14;
        const unsigned n = offer ? __atomic_add_fetch(&totals[0], 1u, __ATOMIC_RELAXED) : total(0);
        if (step != 1) {
            const unsigned i = step == 20 ? 1 : step == 14 ? 2 : 3;
            __atomic_fetch_add(&totals[i], 1u, __ATOMIC_RELAXED);
        }
        if (n <= 8) append((step << 24) | value, us);
    }
    void commit(uint64_t seq, uint64_t ink, uint64_t pulse, uint64_t us) {
        if (seq && seq <= 8 && ink <= 1220 * 2712 && pulse <= 3)
            append(0x80000000u | (unsigned(seq - 1) << 24) | (unsigned(pulse) << 22) | unsigned(ink), us);
    }
    uint64_t read(unsigned i) const {
        return i < count ? __atomic_load_n(&rows[i], __ATOMIC_ACQUIRE) : 0;
    }
};

// A label is meaningful only while RecentScanouts holds the same map.
// Mirror its three-entry move-to-front order without storing any addresses.
struct MapLabels {
    unsigned ids[3]{}, next = 1;
    unsigned update(unsigned index) {
        unsigned id = index < 3 ? ids[index] : (next <= 4095 ? next++ : 0);
        if (index >= 3) index = 2;
        while (index) {
            ids[index] = ids[index - 1];
            --index;
        }
        return ids[0] = id;
    }
};

// Sample pairs of adjacent swaps. Match the USB sampler's even source
// coordinates. Only the occupancy mask and comparison flags leave the device.
struct Scan {
    static constexpr unsigned green = 1u << 14, historyDiff = 1u << 15,
        previewDiff = 1u << 16, unavailable = 1u << 17, rgha = 1u << 18;
    static constexpr unsigned count = 14 * 9 + 16;
    // A bit means at least one point exhibited that pattern. Early and
    // late are reads of the held source before and after presentation.
    static constexpr unsigned earlyOnly = 1, historyOnly = 2, lateOnly = 4,
        allDifferent = 8, previewHistory = 16, noEarly = 32, noPreview = 64;
    // Reuse the early RGB888 buffer for two RGB565 values after capture.
    uint32_t pixels[count];
    unsigned flags, differences;

    static bool due(unsigned seq) { return seq && seq < 4096 && (seq <= 8 || seq % 16 < 2); }
    // Use one ACM packet. A second immediate event can be lost while
    // the first transfer occupies the endpoint. Legacy frames use 1..4095.
    static unsigned wire(unsigned seq, unsigned split) {
        return (1u << 19) | (split << 12) | seq;
    }
    static unsigned position(unsigned i) {
        if (i >= 14 * 9) {
            i -= 14 * 9;
            return (1204 + 4 * (i / 4)) * width + 96 + 6 * (i % 4);
        }
        constexpr unsigned xs[] = {69, 227, 384, 541}, ys[] = {128, 317, 506, 694};
        return (ys[i / 36] - 16 + 16 * ((i / 3) % 3)) * width +
               xs[(i / 9) % 4] - 16 + 16 * (i % 3);
    }
    static uint16_t rgb565(unsigned p) {
        return uint16_t(((p >> 8) & 0xf800) | ((p >> 5) & 0x7e0) | ((p >> 3) & 31));
    }
    static bool safe(uintptr_t base, uint64_t bytes, uint64_t stride, bool half) {
        return base && bytes <= UINTPTR_MAX - base && stride >= 2 * width * (half ? 8u : 4u)
            && stride <= bytes / (2 * height);
    }
    template<class Read>
    void before(Read read) {
        for (unsigned i = 0; i < count; ++i) {
            const unsigned pos = position(i);
            pixels[i] = read(2 * (pos % width), 2 * (pos / width)) & 0xffffff;
        }
    }
    // Called after a successful full-size copy, while both buffers are held.
    template<class Read>
    void capture(Read read, const void *history, unsigned label, bool half, bool paired) {
        flags = (label << 19) | (half ? rgha : 0);
        differences = paired ? 0 : noEarly;
        unsigned streak = 0;
        for (unsigned i = 0; i < count; ++i) {
            const unsigned pos = position(i), x = 2 * (pos % width), y = 2 * (pos / width);
            const unsigned p = read(x, y) & 0xffffff;
            unsigned old;
            __builtin_memcpy(&old, static_cast<const uint8_t *>(history) + 4 * (y * 2 * width + x), 4);
            old &= 0xffffff;
            if (p != old) flags |= historyDiff;
            if (paired) {
                const unsigned first = pixels[i];
                if (first == old) {
                    if (p != old) differences |= lateOnly;
                } else if (p == old) differences |= earlyOnly;
                else differences |= first == p ? historyOnly : allDifferent;
            }
            pixels[i] = rgb565(p) | (uint32_t(rgb565(old)) << 16);
            if (i < 14 * 9) {
                if (uint16_t(pixels[i])) flags |= 1u << (i / 9);
            } else {
                const unsigned g = (p >> 8) & 255;
                streak += g >= 144 && g > (p >> 16) + 48 && g > (p & 255) + 48;
            }
        }
        if (streak >= 12) flags |= green;
    }
    unsigned compare(const uint16_t *preview, unsigned &split) const {
        split = differences;
        if (!preview) {
            split |= noPreview;
            return flags | unavailable;
        }
        unsigned result = flags;
        for (unsigned i = 0; i < count; ++i) {
            const unsigned thumb = preview[position(i)];
            if (uint16_t(pixels[i]) != thumb) result |= previewDiff;
            if ((pixels[i] >> 16) != thumb) split |= previewHistory;
        }
        return result;
    }
};

// Only consider a second flick on the exact lock frame used for the
// first gesture. A new frame, missing preview or physical input cancels it.
struct Schedule {
    unsigned lockFrame = 0;
    bool tried = false;
    unsigned offer(unsigned seconds) const {
        const unsigned step = stage(seconds);
        if (step == 4) return lockFrame && !tried ? 4 : 0;
        return step == 1 && lockFrame ? 0 : step;
    }
    bool matches(unsigned step, unsigned seq, unsigned presented) const {
        return seq && (step != 4 || (seq == lockFrame && seq == presented));
    }
    bool finish(unsigned seconds, unsigned seq) {
        const unsigned step = offer(seconds);
        if (!step) return false;
        if (step == 4) { tried = true; return false; }
        if (step == 1 && seq) lockFrame = seq;
        return !seq && (step != 1 || seconds == 127);
    }
};

struct Player {
    enum Input { Valid, Idle, Uncertain };
    unsigned next = 1, sample = 0, gap = 0;
    bool stopped = false, retried = false;
    static constexpr unsigned moves = 34;
    // send takes a position in physical pixels and a FocalTech contact event.
    // Each tick emits at most one report. Never catch up by bursting reports.
    template <class Send, class Log>
    void tick(unsigned request, bool physical, Send send, Log log, Input input = Valid)
    {
        if (stopped || next == 5) return;
        if (next == 2 && request == 4 && !retried && !sample && !physical) {
            next = 4;
            retried = true;
        }
        if (physical || (sample && request != next)) {
            stop(send, log, physical ? 4 : 7);
            return;
        }
        // A missing SPI reply is not a physical finger. Hold the synthetic
        // position until a good packet confirms there is no contact. A second
        // bad packet or two empty polls after the error end the gesture.
        if (input == Uncertain || (gap && input == Idle)) {
            if (!sample) return;
            if ((gap && input == Uncertain) || ++gap > 2) stop(send, log, 8);
            return;
        }
        gap = 0;
        if (!request || request != next) return;
        const unsigned length = next == 4 ? 18 : moves;
        unsigned t = sample < length ? sample : length;
        unsigned x = next == 1 ? 610 : next == 4 ? 754 :
            next == 2 ? 1060 - t * 900 / moves : 160 + t * 900 / moves;
        // Start with short movements while the contact leaves the bottom
        // sensor row. Use the same edge calibration as a real matrix report.
        unsigned y = next == 1 ? 2692 - t * (t + 1) * 1820 / (moves * (moves + 1)) : 2040;
        if (next == 4) y = 2675 - t * 920 / length;
        const unsigned event = !sample ? 0 : sample > length ? 1 : 2;
        if (!send(x, y, event)) {
            stop(send, log, 5);
            return;
        }
        if (!sample) log(next, 1);
        if (event == 1) {
            log(next, 2);
            next = next == 4 ? 2 : next == 3 ? 5 : next + 1;
            sample = 0;
        } else {
            ++sample;
        }
    }
private:
    template <class Send, class Log>
    void stop(Send send, Log log, unsigned reason)
    {
        // A lift reuses the last successful position in the HID adapter.
        if (sample && !send(0, 0, 1)) reason = 6;
        sample = 0;
        stopped = true;
        log(next, reason);
    }
};
}

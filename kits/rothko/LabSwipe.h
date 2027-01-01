// SPDX-License-Identifier: BSD-2-Clause-Patent
// Three fixed N12 gestures for an opt-in timed display test. No host input.
#pragma once
#include <stdint.h>

namespace RothkoSwipe {
constexpr unsigned width = 610, height = 1356;
inline unsigned stage(unsigned seconds)
{
    if (seconds == 117 || seconds == 122 || seconds == 127) return 1;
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

// Wait for the bright clock across at most three censuses. The first
// accepted lock gesture consumes all later lock opportunities.
struct Schedule {
    bool requested = false;
    unsigned offer(unsigned seconds) const {
        const unsigned step = stage(seconds);
        return step == 1 && requested ? 0 : step;
    }
    bool finish(unsigned seconds, bool ready) {
        const unsigned step = offer(seconds);
        if (!step) return false;
        if (ready && step == 1) requested = true;
        return !ready && (step != 1 || seconds == 127);
    }
};

struct Player {
    unsigned next = 1, sample = 0;
    bool stopped = false;
    static constexpr unsigned moves = 34;
    // send takes a position in physical pixels and a FocalTech contact event.
    // Each tick emits at most one report. Never catch up by bursting reports.
    template <class Send, class Log>
    void tick(unsigned request, bool physical, Send send, Log log)
    {
        if (stopped || next > 3) return;
        if (physical || (sample && request != next)) {
            stop(send, log, 4);
            return;
        }
        if (!request || request != next) return;
        unsigned t = sample < moves ? sample : moves;
        unsigned x = next == 1 ? 610 : next == 2 ? 1060 - t * 900 / moves : 160 + t * 900 / moves;
        unsigned y = next == 1 ? 2692 - t * 1820 / moves : 2040;
        const unsigned event = !sample ? 0 : sample > moves ? 1 : 2;
        if (!send(x, y, event)) {
            stop(send, log, 5);
            return;
        }
        if (!sample) log(next, 1);
        if (event == 1) {
            log(next, 2);
            ++next;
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

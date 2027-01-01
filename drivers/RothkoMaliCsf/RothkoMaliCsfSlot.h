// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

namespace RothkoMaliXnu {
// Only the firmware worker mutates these counters and serves USB snapshots.
// Keep command 46 compatible without aliasing the MCU staging allocation.
struct LiveStats {
    unsigned entered = 0, succeeded = 0, failed = 0, large = 0;
    unsigned maximum = 0, last = 0;
    static unsigned clamp16(unsigned n) { return n > 65535u ? 65535u : n; }
    void record(unsigned bytes, unsigned rc) {
        if (entered == ~0u) return;
        ++entered;
        if (rc == 1u) ++succeeded;
        else ++failed;
        if (bytes > 4096u) ++large;
        if (bytes > maximum) maximum = bytes;
        last = (bytes & 0xffffffu) | (rc << 24);
    }
    unsigned packed() const { return (clamp16(failed) << 16) | clamp16(large); }
};

// Worker-only first-failure snapshot. Captured before reset and teardown.
struct StreamBoundary {
    unsigned tested = 0, passed = 0, lastBytes = 0, lastSpan = 0;
    unsigned fatal = 0, fault = 0, failureBytes = 0, failureSpan = 0;
    void record(unsigned bytes, unsigned span, bool ok, unsigned fatalWord, unsigned faultWord) {
        if (span > 4096 && bytes <= span / 2 && tested != ~0u) {
            ++tested;
            if (ok) ++passed;
            lastBytes = bytes;
            lastSpan = span;
        }
        if (!ok && !failureBytes) {
            failureBytes = bytes;
            failureSpan = span;
            fatal = fatalWord;
            fault = faultWord;
        }
    }
};

struct StreamTiming {
    unsigned phase = 0, extract = 0, groupAck = 0, streamAck = 0;
    unsigned slowest = 0, extended = 0, recovered = 0, failureUs = 0;
    void record(bool ok, bool overPilot, unsigned us, unsigned step,
                unsigned pos, unsigned group, unsigned stream) {
        if (us > slowest) slowest = us;
        if (overPilot && extended != ~0u) {
            ++extended;
            if (ok) ++recovered;
        }
        if (!ok && !phase) {
            phase = step;
            extract = pos;
            groupAck = group;
            streamAck = stream;
            failureUs = us;
        }
    }
};

// CSF 3.6 group input. ALLOW_OTHER bit zero selects the single tiler.
// The 32-bit EP_REQ fields are compute[7:0], fragment[15:8], tiler[19:16].
// Keep the firmware request for every existing compute client unchanged.
struct Endpoints {
    unsigned compute, fragment, other, request;
    static constexpr Endpoints select(unsigned mask, bool render) {
        const unsigned n = static_cast<unsigned>(__builtin_popcount(mask));
        return {mask, render ? mask : 0u, render ? 1u : 0u,
                render ? n | (n << 8) | (1u << 16) : n};
    }
};

// Many producers, one firmware worker. A close acknowledgement stays in
// the slot until its own producer consumes it or final shutdown takes over.
class LiveSlot {
public:
    enum State : unsigned { empty, posting, ready, running, held, acknowledged, draining, stopped };
    // No L2 request, or a complete drain and acknowledged reset.
    static bool canIdle(unsigned steps, bool ack) {
        return steps == 0 || (steps == 63 && ack);
    }
    State load() const {
        return static_cast<State>(__atomic_load_n(&state, __ATOMIC_ACQUIRE));
    }
    bool reserve() { return move(empty, posting); }
    bool publish() { return move(posting, ready); }
    bool take() { return move(ready, running); }
    bool consumeClose() { return move(acknowledged, empty); }
    void complete(bool close, bool quarantine) {
        __atomic_store_n(&state, quarantine ? held : close ? acknowledged : empty, __ATOMIC_RELEASE);
    }
    // Worker only, after the last synchronous completion. A publisher
    // racing shutdown either handed off a complete job or must cancel.
    State drain() {
        return static_cast<State>(__atomic_exchange_n(&state, draining, __ATOMIC_ACQ_REL));
    }
    void finish(bool quarantine) {
        __atomic_store_n(&state, quarantine ? held : stopped, __ATOMIC_RELEASE);
    }
private:
    unsigned state = empty;
    bool move(unsigned from, unsigned to) {
        return __atomic_compare_exchange_n(&state, &from, to, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    }
};
}

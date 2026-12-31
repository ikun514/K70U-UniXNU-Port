// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

namespace RothkoMaliXnu {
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

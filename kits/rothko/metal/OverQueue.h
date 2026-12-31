// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "OverExternal.h"

namespace RothkoCsf {
// One non-wrapping command group per power cycle. Only the GPU worker
// claims or retires a job. A client retains no GPU allocation or address.
template<class Client>
class OverQueue {
    enum : unsigned { idle, posting, pending, active, retiring, draining, ended };
    unsigned phase=idle;
    Client *owner=nullptr;
    bool move(unsigned from, unsigned to) {
        return __atomic_compare_exchange_n(&phase,&from,to,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    }
public:
    OverQueue() = default;
    OverQueue(const OverQueue &)=delete;
    OverQueue &operator=(const OverQueue &)=delete;

    // The connection is retained across publication, dispatch, verification
    // and shutdown even if the sending task exits before the worker runs.
    bool post(Client &client) {
        if (client.command.state()!=OverCommand::queued || !move(idle,posting)) return false;
        client.retain();
        owner=&client;
        if (move(posting,pending)) return true;
        owner=nullptr;
        client.release();
        return false;
    }
    // Worker only. No read of owner until observing release publication.
    OverCommand::Work *claim() {
        if (!move(pending,active)) return nullptr;
        auto *result=owner->command.claim();
        if (!result) retire(true,false); // client closed before dispatch
        return result;
    }
    // Stop accepting submissions before worker exit or a missed deadline.
    // A concurrent publisher handles its own release if shutdown wins.
    void stop() {
        if (move(idle,ended) || move(posting,ended)) return;
        if (!move(pending,ended)) return;
        auto *held=owner;
        owner=nullptr;
        held->command.close();
        held->release();
    }
    // A timeout can report failure to the client immediately. Keep the
    // worker reference until reset or a later proven quiescent shutdown.
    bool retire(bool quiescent, bool success) {
        const bool first=move(active,retiring);
        if (!first && !(quiescent && move(draining,retiring))) return false;
        auto *held=owner;
        const bool delivered=first && held->command.complete(quiescent && success);
        if (!quiescent) {
            __atomic_store_n(&phase,unsigned(draining),__ATOMIC_RELEASE);
            return false;
        }
        owner=nullptr;
        __atomic_store_n(&phase,unsigned(ended),__ATOMIC_RELEASE);
        held->release();
        return delivered;
    }
};
}

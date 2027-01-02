// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "RothkoMaliCsfKmd.h"

namespace RothkoMaliXnu {
// The caller holds the client lock. sleep() drops it, waits against one
// absolute deadline, then reacquires it. Another submit may win the lock
// after completion, so busy is only a hint that progress is possible.
template<class Sleep>
int waitSubmittedFence(RothkoMaliClient *client, const bool &ready, const bool &busy,
                       uint64_t group, uint32_t queue, uint64_t target, Sleep sleep) {
    if (!target) return ROTHKO_MALI_ERR_TIMEOUT;
    bool maySleep = true;
    for (;;) {
        if (!ready || !client) return ROTHKO_MALI_ERR_TIMEOUT;
        RothkoMaliGroup *g = rothko_mali_group_acquire(client, group);
        if (!g) return ROTHKO_MALI_ERR_NOT_FOUND;
        if (queue >= g->subqueue_count) {
            rothko_mali_group_release(client, g);
            return ROTHKO_MALI_ERR_NOT_FOUND;
        }
        const bool done = g->subq[queue].completed_fence >= target;
        const bool fatal = g->state & ROTHKO_MALI_GROUP_STATE_FATAL_FAULT;
        rothko_mali_group_release(client, g);
        if (fatal) return ROTHKO_MALI_ERR_FAULT;
        if (done) return ROTHKO_MALI_OK;
        if (!busy || !maySleep) return ROTHKO_MALI_ERR_TIMEOUT;
        // No group pointer crosses the unlock. Even a timeout or interruption
        // can race retirement, so check the fence once more before returning.
        maySleep = sleep();
    }
}
}

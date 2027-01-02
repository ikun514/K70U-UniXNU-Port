// SPDX-License-Identifier: BSD-2-Clause-Patent
// Link with the C11 KMD and LPAE objects, then run with assertions enabled.
#include "RothkoMaliCsfFence.h"
#include <cassert>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>

using RothkoMaliXnu::waitSubmittedFence;

struct Client {
    RothkoMaliClient kmd{};
    bool ready = true;
    bool busy = false;
    uint64_t group;

    Client() {
        RothkoMaliAbiGroupCreate create{};
        create.subqueue_count = 2;
        RothkoMaliAbiGroupCreateReply out{};
        assert(rothko_mali_group_create(&kmd, &create, &out) == ROTHKO_MALI_OK);
        group = out.group_id;
    }

    uint64_t submit(uint32_t q) {
        assert(!busy);
        RothkoMaliAbiGroupSubmit req{};
        req.group_id = group;
        req.subqueue_idx = q;
        req.flags = ROTHKO_MALI_SUBMIT_FLAG_WAIT_SYNC;
        RothkoMaliAbiGroupSubmitReply out{};
        assert(rothko_mali_group_submit(&kmd, &req, nullptr, 0, &out) == ROTHKO_MALI_OK);
        busy = true;
        return out.fence;
    }

    void retire(uint32_t q, uint64_t fence, uint32_t faults = 0) {
        assert(busy);
        const auto extract = kmd.groups[0].subq[q].insert_off;
        uint32_t rb = 0, rv = 0;
        assert(rothko_mali_complete_and_retire(&kmd, group, q, fence, extract, faults,
                                                &rb, &rv) == ROTHKO_MALI_OK);
        busy = false;
    }
};

static void reacquireAfterSubmit(uint32_t nextQueue, bool awakened) {
    Client c;
    std::mutex mutex;
    std::condition_variable changed;
    bool waiting = false, completed = false;
    unsigned sleeps = 0;
    uint64_t second = 0;
    std::thread first([&] {
        std::unique_lock<std::mutex> lock(mutex);
        const auto target = c.submit(0);
        int rc = waitSubmittedFence(&c.kmd, c.ready, c.busy, c.group, 0, target, [&] {
            assert(++sleeps == 1);
            assert(c.kmd.groups[0].refcount == 1);
            waiting = true;
            changed.notify_all();
            changed.wait(lock, [&] { return completed; });
            return awakened;
        });
        assert(rc == ROTHKO_MALI_OK && c.busy && second > target && sleeps == 1);
    });
    {
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait(lock, [&] { return waiting; });
        c.retire(0, c.kmd.groups[0].subq[0].submitted_fence);
        completed = true;
        changed.notify_all();
        // Model B winning the mutex immediately after the completion callback.
        // A cannot reacquire until the next submission is already in flight.
        second = c.submit(nextQueue);
    }
    first.join();
    c.retire(nextQueue, second);
    assert(c.kmd.groups[0].refcount == 1);
}

int main() {
    for (unsigned i = 0; i < 256; ++i) reacquireAfterSubmit(i & 1, i & 2);
    Client c;
    const auto a = c.submit(0);
    unsigned sleeps = 0;
    auto never = [] { assert(false); return false; };
    assert(waitSubmittedFence(&c.kmd, c.ready, c.busy, c.group, 0, a, [&] {
        return ++sleeps < 3;  // two unrelated wakes, then the original deadline
    }) == ROTHKO_MALI_ERR_TIMEOUT && sleeps == 3);
    c.retire(0, a);
    const auto b = c.submit(1);
    assert(waitSubmittedFence(&c.kmd, c.ready, c.busy, c.group, 1, b, [] {
        return false;
    }) == ROTHKO_MALI_ERR_TIMEOUT);
    c.retire(1, b);
    const auto d = c.submit(0);
    assert(waitSubmittedFence(&c.kmd, c.ready, c.busy, c.group, 0, d, [&] {
        c.retire(0, d);
        return true;
    }) == ROTHKO_MALI_OK);
    assert(waitSubmittedFence(&c.kmd, c.ready, c.busy, c.group, 0, a, never) == ROTHKO_MALI_OK);
    assert(waitSubmittedFence(&c.kmd, c.ready, c.busy, c.group, 1, d, never) == ROTHKO_MALI_ERR_TIMEOUT);
    assert(waitSubmittedFence(&c.kmd, c.ready, c.busy, c.group, 0, 0, never) == ROTHKO_MALI_ERR_TIMEOUT);
    assert(waitSubmittedFence(&c.kmd, c.ready, c.busy, c.group, 2, a, never) == ROTHKO_MALI_ERR_NOT_FOUND);
    assert(waitSubmittedFence(&c.kmd, c.ready, c.busy, c.group + 1, 0, a, never) == ROTHKO_MALI_ERR_NOT_FOUND);
    const auto f = c.submit(0);
    assert(waitSubmittedFence(&c.kmd, c.ready, c.busy, c.group, 0, f, [&] {
        c.retire(0, f, ROTHKO_MALI_GROUP_STATE_FATAL_FAULT);
        return false;
    }) == ROTHKO_MALI_ERR_FAULT);
    c.ready = false;
    assert(waitSubmittedFence(&c.kmd, c.ready, c.busy, c.group, 0, f, never) == ROTHKO_MALI_ERR_TIMEOUT);
    assert(c.kmd.groups[0].refcount == 1);
    std::puts("PASS 256 submit races, deadline recheck, queue identity, faults and references");
}

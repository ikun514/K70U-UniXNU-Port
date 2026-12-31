// SPDX-License-Identifier: BSD-2-Clause-Patent
#define ROTHKO_LAB_GPU_TILE 1
#define ROTHKO_LAB_GPU_AIR 1
#define ROTHKO_LAB_GPU_PAIR 1
#define ROTHKO_LAB_GPU_BLEND 1
#define ROTHKO_LAB_GPU_OVER 1
#include "OverQueue.h"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <thread>

using namespace RothkoCsf;

struct Client {
    OverCommand command{};
    std::atomic<unsigned> refs{1};
    void retain() { assert(refs.fetch_add(1)==1); }
    void release() { assert(refs.fetch_sub(1)==2); }
};

int main() {
    const RothkoOverInput input{1,1,32,12,{},{}};
    unsigned claims=0;
    for (unsigned trial=0;trial<256;++trial) {
        Client client{};
        OverQueue<Client> queue{};
        std::atomic<bool> go{false};
        std::thread sender([&] {
            while (!go.load()) std::this_thread::yield();
            if (client.command.enqueue(&input,sizeof(input))) queue.post(client);
        });
        std::thread closer([&] {
            while (!go.load()) std::this_thread::yield();
            if (trial%3==0) client.command.close();
        });
        go.store(true);
        if (trial%3==1) sender.join();
        if (trial%3==2) queue.stop();
        if (queue.claim()) {
            ++claims;
            assert(!queue.retire(false,false) && client.refs.load()==2);
            assert(!queue.retire(true,false));
        }
        queue.stop();
        if (sender.joinable()) sender.join();
        closer.join();
        queue.stop();
        assert(client.refs.load()==1 && !queue.claim() && !queue.post(client));
        assert(!queue.retire(true,true));
        client.command.close();
        assert(client.command.state()==OverCommand::closed);
    }
    assert(claims>=85);
    puts("256 publish/close/stop interleavings completed without stranded references");
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "OverWire.h"
#include "../CsfSubmit.h"

#if !defined(ROTHKO_LAB_GPU_OVER) || defined(ROTHKO_LAB_GPU_SURFACE)
#error "Standalone offscreen source-over only"
#endif

namespace RothkoCsf {
// One command per connection. The worker must retain this object until
// the GPU is quiescent, including on timeout. Closing a connection revokes
// delivery but never authorizes reuse of its arena.
class OverCommand {
public:
    enum State : unsigned { empty, copying, queued, running, ready, consumed, failed, closed };
    struct Work {
        Compute job{};
        Submit submit{};
    };
    OverCommand() = default;
    OverCommand(const OverCommand &) = delete;
    OverCommand &operator=(const OverCommand &) = delete;
    State state() const {
        return State(__atomic_load_n(&phase, __ATOMIC_ACQUIRE));
    }
    // Call only after rejecting scalars, descriptors, async references and
    // oversized transport lengths. All storage is inline and kernel-owned.
    bool method(unsigned selector, const void *input, unsigned inputBytes,
                void *output, unsigned &outputBytes) {
        const unsigned capacity=outputBytes;
        outputBytes=0;
        if (selector==RothkoOverSubmit)
            return !capacity && enqueue(input,inputBytes);
        if (inputBytes || !output) return false;
        if (selector==RothkoOverStatus && capacity==sizeof(uint32_t)) {
            const State stage=state();
            const uint32_t result=stage==ready ? RothkoOverReady :
                (stage==queued || stage==running) ? RothkoOverPending : RothkoOverFailed;
            __builtin_memcpy(output,&result,sizeof(result));
            outputBytes=sizeof(result);
            return true;
        }
        if (selector!=RothkoOverTake || !take(output,capacity)) return false;
        outputBytes=sizeof(RothkoOverOutput);
        return true;
    }

    // Input is an immutable transport-owned snapshot, never a user address.
    bool enqueue(const void *input, unsigned bytes) {
        if (!input || bytes != sizeof(RothkoOverInput) || !move(empty,copying)) return false;
        const auto *data = static_cast<const uint8_t *>(input);
        uint32_t header[4];
        __builtin_memcpy(header,data,sizeof(header));
        constexpr unsigned pitch = RothkoOverWidth*4, plane = pitch*RothkoOverHeight;
        static_assert(RothkoOverWidth == OverTile::width && RothkoOverHeight == OverTile::height);
        static_assert(__builtin_offsetof(RothkoOverInput,background)==sizeof(header));
        static_assert(__builtin_offsetof(RothkoOverInput,foreground)==sizeof(header)+plane);
        if (header[0]!=RothkoOverVersion || !header[1] ||
            header[2]!=RothkoOverWidth || header[3]!=RothkoOverHeight ||
            !work.job.layers.bind({data+sizeof(header),plane,pitch},
                                  {data+sizeof(header)+plane,plane,pitch})) {
            move(copying,empty);
            return false;
        }
        tag=header[1];
        return move(copying,queued);
    }

    // Only the worker obtains the command builder and result buffer.
    Work *claim() { return move(queued,running) ? &work : nullptr; }
    bool complete(bool quiescent) {
        const auto &s=work.submit;
        constexpr unsigned all = (1u<<Compute::height)-1;
        if (state()!=running) return false;
        if (!quiescent || !work.job.offscreen || s.phase!=Submit::completed ||
            !s.terminated || s.extract!=work.job.end() || s.count!=1 ||
            s.guards!=all || s.rows!=all || s.value!=Compute::expected) {
            move(running,failed);
            return false;
        }
        return move(running,ready);
    }

    // The caller owns an inline output buffer. A short read does not consume
    // the completion. Expose only the checked destination, never the source.
    bool take(void *output, unsigned bytes) {
        if (!output || bytes!=sizeof(RothkoOverOutput) || !move(ready,consumed)) return false;
        const uint32_t header[] = {RothkoOverVersion,tag,RothkoOverWidth,RothkoOverHeight};
        static_assert(__builtin_offsetof(RothkoOverOutput,pixels)==sizeof(header));
        static_assert(sizeof(work.submit.pixels)==2*RothkoOverPixels*sizeof(uint32_t));
        auto *out=static_cast<uint8_t *>(output);
        __builtin_memcpy(out,header,sizeof(header));
        __builtin_memcpy(out+sizeof(header),work.submit.pixels,RothkoOverPixels*4);
        return true;
    }
    void close() { __atomic_exchange_n(&phase,unsigned(closed),__ATOMIC_ACQ_REL); }

private:
    Work work{};
    unsigned phase=empty;
    uint32_t tag=0;
    bool move(unsigned from, unsigned to) {
        return __atomic_compare_exchange_n(&phase,&from,to,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    }
};
}

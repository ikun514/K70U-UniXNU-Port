// SPDX-License-Identifier: MIT
#pragma once

#include <unordered_set>

// Shared Metal buffers can be written through a retained -contents pointer.
// A didModifyRange callback is not required. The K70U CPU mapping is WB and
// the G720 data mapping is NC, even for buffers called WC by the runtime.
// The command buffer owns these objects until the synchronous submit retires.
template<class Buffer>
class RothkoShared {
    std::unordered_set<const Buffer *> ranges_;

public:
    template<class Pass>
    void collect(const Pass &pass) {
        auto keep = [this](const auto &b) {
            if (b && b->rothko_exposed() && !b->is_wc_staged() &&
                !b->is_host_imported() && b->length()) ranges_.insert(b.get());
        };
        for (const auto &b : pass.keep_bufs) keep(b);
        for (const auto &t : pass.keep_texs)
            if (t && t->is_zero_copy_alias()) keep(t->backing_buffer());
    }

    bool empty() const { return ranges_.empty(); }
    bool upload() const {
        for (const auto *b : ranges_)
            if (!b->sync_cpu_to_gpu(0, b->length())) return false;
        return true;
    }
    bool readback() const {
        for (const auto *b : ranges_)
            if (!b->sync_gpu_to_cpu(0, b->length())) return false;
        return true;
    }
};

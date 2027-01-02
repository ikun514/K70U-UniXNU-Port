// SPDX-License-Identifier: MIT
// Compile against the staged v12 nm_mali_csf.h, not a duplicate wire layout.
#include "RothkoRenderBatch.hpp"
#include <cassert>
#include <array>

int main() {
    using namespace RothkoRender;
    std::array<NmMaliCsfBatchOp, 9> ops{};
    NmMaliCsfRenderPass pass{};
    for (auto &op : ops) {
        op.kind = NM_MALI_CSF_BATCH_RENDER_PASS;
        op.u.render_pass = &pass;
    }
    ops[3].signal_fence_gpu_va = ops[4].wait_fence_gpu_va = 4096;
    ops[3].signal_fence_value = ops[4].wait_fence_value = 2;
    NmMaliCsfBatchParams bp{ops.data(), uint32_t(ops.size()), 4096, true};
    const NmMaliGpuArena mark{nullptr, 4096, 1048576, 200, 16, 200};
    auto arena = mark;
    unsigned emitted = 0;
    int fail = -1;
    auto emit = [&](auto &a, const auto &params, auto &out) -> int32_t {
        assert(params.emit_scoreboard_init && params.tiler_heap_ctx_gpu_va == 4096);
        assert(params.ops >= ops.data() && params.ops + params.op_count <= ops.data() + ops.size());
        if (int(emitted++) == fail) return -1;
        out.cs_gpu_va = a.gpu_va_base + a.used;
        out.cs_bytes = params.op_count * 16384u;
        out.render_pass_count = params.op_count;
        a.used += out.cs_bytes;
        a.dirty_end = a.used;
        return NM_MALI_CSF_OK;
    };
    NmMaliCsfBatchOut whole{};
    assert(!emit(arena, bp, whole));
    const auto full = arena;
    Plan plan;
    auto first = whole;
    first.cs_bytes = limit;
    auto ready = [&]() { return plan.prepare(arena, mark, bp, first, emit); };
    assert(ready() && plan.pieces.empty() && plan.largest == limit && emitted == 1);
    first = whole;
    unsigned n = 0;
    assert(ready() && plan.pieces.size() == 4 && plan.largest == 49152);
    uint64_t address = mark.gpu_va_base + mark.used;
    assert(plan.submit([&](const auto &p) {
        assert(p.cs_gpu_va == address && p.cs_bytes <= limit);
        n += p.render_pass_count;
        address += p.cs_bytes;
        return true;
    }));
    assert(n == 9 && address == full.gpu_va_base + full.used);
    assert(!plan.submit([&](const auto &) { return ++n != 11; }) && n == 11);
    // Failure while preparing the right subtree cannot submit the left.
    arena = full;
    fail = int(emitted) + 4;
    assert(!ready() && plan.pieces.empty() && arena.used == mark.used &&
           arena.dirty_start == mark.dirty_start && arena.dirty_end == mark.dirty_end);
    assert(!plan.submit([](const auto &) { assert(false); return true; }));
    fail = -1;
    arena = full;
    ops[1].kind = NM_MALI_CSF_BATCH_COMPUTE;
    assert(!ready());
    ops[1].kind = NM_MALI_CSF_BATCH_RENDER_PASS;
    bp.op_count = first.render_pass_count = 1;
    first.cs_bytes = 65536;
    assert(!ready());
    first.cs_bytes = limit + 8;
    assert(!ready());
    first.cs_bytes = 8;
    first.cs_gpu_va -= 8;
    assert(!ready());
    first = whole;
    bp.op_count = 9;
    auto invalid = [&](auto &a, const auto &range, auto &out) {
        const auto rc = emit(a, range, out);
        out.cs_gpu_va = a.gpu_va_base;
        return rc;
    };
    assert(!plan.prepare(arena, mark, bp, first, invalid));
    arena = full;
    auto over = [&](auto &a, const auto &range, auto &out) {
        const auto rc = emit(a, range, out);
        out.cs_bytes = 65536;
        a.used += 65536;
        return rc;
    };
    assert(!plan.prepare(arena, mark, bp, first, over) && plan.pieces.empty());
}

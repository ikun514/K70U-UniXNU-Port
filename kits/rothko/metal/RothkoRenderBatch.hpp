// SPDX-License-Identifier: MIT
#pragma once

#include "RothkoMaliCsfABI.h"
#include "nm_mali_csf.h"
#include <vector>

// The 64 KiB G720 queue needs one unused cache line at the insert point.
// Never splice the instructions of a Mali command stream. Re-emit complete
// render passes, each with a new scoreboard, heap setup and final flush.
namespace RothkoRender {
constexpr uint32_t limit = ROTHKO_MALI_DEFAULT_RING - 64u;

struct Plan {
    std::vector<NmMaliCsfBatchOut> pieces;
    uint32_t largest = 0;

    static bool valid(const NmMaliGpuArena &arena, const NmMaliCsfBatchOut &out,
                      uint64_t start) {
        if (!out.cs_bytes || (out.cs_bytes & 7u) || (out.cs_gpu_va & 7u) ||
            arena.used > arena.capacity || arena.capacity > UINT64_MAX - arena.gpu_va_base ||
            out.cs_gpu_va < arena.gpu_va_base) return false;
        const uint64_t off = out.cs_gpu_va - arena.gpu_va_base;
        return off >= start && off <= arena.used && out.cs_bytes <= arena.used - off;
    }

    template<class Emit>
    bool divide(NmMaliGpuArena &arena, NmMaliCsfBatchParams range, Emit &emit) {
        if (range.op_count < 2) return false;
        const uint32_t left = range.op_count / 2;
        for (unsigned i = 0; i < 2; ++i) {
            auto half = range;
            if (i) {
                half.ops += left;
                half.op_count -= left;
            } else half.op_count = left;
            const auto before = arena;
            NmMaliCsfBatchOut child{};
            if (emit(arena, half, child) != NM_MALI_CSF_OK ||
                !valid(arena, child, before.used) ||
                child.render_pass_count != half.op_count || child.compute_op_count) return false;
            if (child.cs_bytes > limit) {
                arena = before;
                if (!divide(arena, half, emit)) return false;
            } else {
                pieces.push_back(child);
                if (largest < child.cs_bytes) largest = child.cs_bytes;
            }
        }
        return true;
    }

    // Before is the cursor immediately after preparation of draw inputs.
    // Rewind only the unsubmitted emitter suffix. Do not publish any prefix
    // until every re-encoded piece and its storage have been checked.
    template<class Emit>
    bool prepare(NmMaliGpuArena &arena, const NmMaliGpuArena &before,
                 const NmMaliCsfBatchParams &bp, const NmMaliCsfBatchOut &whole, Emit emit) {
        pieces.clear();
        largest = 0;
        if (before.cpu_base != arena.cpu_base || before.gpu_va_base != arena.gpu_va_base ||
            before.capacity != arena.capacity || !valid(arena, whole, before.used)) return false;
        if (whole.cs_bytes <= limit) {
            largest = whole.cs_bytes;
            return true;
        }
        if (!bp.ops || !bp.emit_scoreboard_init || !bp.tiler_heap_ctx_gpu_va ||
            bp.op_count < 2 || bp.op_count > 128 || whole.render_pass_count != bp.op_count ||
            whole.compute_op_count) return false;
        for (uint32_t i = 0; i < bp.op_count; ++i)
            if (bp.ops[i].kind != NM_MALI_CSF_BATCH_RENDER_PASS || !bp.ops[i].u.render_pass)
                return false;
        arena = before;
        if (divide(arena, bp, emit)) return true;
        pieces.clear();
        largest = 0;
        arena = before;
        return false;
    }

    template<class Submit>
    bool submit(Submit run) const {
        if (pieces.empty()) return false;
        for (const auto &piece : pieces)
            if (!run(piece)) return false;
        return true;
    }
};
} // namespace RothkoRender

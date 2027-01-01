// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "ComputeLinear.h"
#include "nm_mali_runtime.hpp"
#include <cstring>

namespace nm::mali::rt {

// All planes are premultiplied BGRA8. Each invocation consumes one pair.
// The caller owns these whole BOs and must exclude concurrent CPU/GPU writes
// and aliased backing pages until the synchronous submission has retired.
struct RothkoLayer {
    const NmGpuAllocation &bo;
    uint32_t width, height, pitch;
};

enum class RothkoReadback { updated_pages, full_plane };

struct RothkoBlendSpan {
    uint64_t offset, bytes;
};

inline bool rothko_layer_span(const RothkoLayer &layer, RothkoBlendRect rect,
                              RothkoBlendSpan &pages) {
    pages = {};
    if (!layer.width || layer.width > 1220 || !layer.height || layer.height > 2712 ||
        layer.pitch < layer.width * 4 || layer.pitch > 16384 || (layer.pitch & 7) ||
        !rect.width || !rect.height || ((rect.x | rect.width) & 1) ||
        rect.x >= layer.width || rect.width > layer.width - rect.x ||
        rect.y >= layer.height || rect.height > layer.height - rect.y ||
        layer.bo.size_bytes < uint64_t(layer.pitch) * layer.height) return false;
    // Include intervening rows, but no unrelated leading or trailing pages.
    constexpr uint64_t mask = ROTHKO_MALI_PAGE_SIZE - 1;
    const uint64_t first = uint64_t(rect.y)*layer.pitch + rect.x*4;
    const uint64_t end = first + uint64_t(rect.height-1)*layer.pitch + rect.width*4;
    const uint64_t beginPage = first & ~mask;
    const uint64_t endPage = (end + mask) & ~mask;
    if (endPage > layer.bo.size_bytes) return false;
    pages = {beginPage, endPage - beginPage};
    return true;
}

// A reusable queue-1 submission for a full plane, matching dirty rectangles,
// or an independently allocated smaller layer. Inputs must already have
// been published to the GPU. On failure discard the frame and close the
// backend before releasing imported pages. Never retry an in-place blend.
template<class Backend, class Clock>
bool rothko_blend_layer(Backend &be, const NmGpuAllocation &shader, const NmGpuAllocation &data,
                        const RothkoLayer &dst, const RothkoLayer &src, RothkoBlendRect r,
                        uint32_t srcX, uint32_t srcY, uint8_t increment,
                        RothkoReadback readback, Clock clock,
                        uint64_t &wait, std::string &error) {
    wait = 0;
    error.clear();
    RothkoBlendSpan write{}, read{};
    if (!rothko_layer_span(dst, r, write) ||
        !rothko_layer_span(src, {srcX,srcY,r.width,r.height}, read) ||
        (increment != 1 && increment != 4) ||
        !shader.executable || data.executable || dst.bo.executable || src.bo.executable ||
        shader.host_imported || data.host_imported) {
        error = "invalid G720 blend geometry or buffer role";
        return false;
    }
    const NmGpuAllocation *buffers[] = {&shader, &data, &dst.bo, &src.bo};
    for (unsigned i = 0; i < 4; ++i) {
        const auto &b = *buffers[i];
        const auto ptr = reinterpret_cast<uintptr_t>(b.cpu_ptr);
        if (!b.handle || !ptr || b.external || !b.size_bytes ||
            ((ptr | b.size_bytes | b.gpu_va) & ROTHKO_MALI_PAGE_MASK) ||
            b.size_bytes > UINTPTR_MAX - ptr || b.gpu_va < ROTHKO_MALI_USER_VA_MIN ||
            b.gpu_va >= ROTHKO_MALI_USER_VA_MAX || b.size_bytes > ROTHKO_MALI_USER_VA_MAX - b.gpu_va) {
            error = "invalid G720 blend allocation";
            return false;
        }
        for (unsigned j = 0; j < i; ++j) {
            const auto &a = *buffers[j];
            const auto prev = reinterpret_cast<uintptr_t>(a.cpu_ptr);
            if (a.handle == b.handle ||
                (prev < ptr + b.size_bytes && ptr < prev + a.size_bytes) ||
                (a.gpu_va < b.gpu_va + b.size_bytes && b.gpu_va < a.gpu_va + a.size_bytes)) {
                error = "overlapping G720 blend allocations";
                return false;
            }
        }
    }

    std::memset(shader.cpu_ptr, 0, 4096);
    std::memset(data.cpu_ptr, 0, 4096);
    auto *words = reinterpret_cast<uint64_t *>(data.cpu_ptr + 64);
    const size_t n = rothko_compute_linear_x(reinterpret_cast<uint64_t *>(shader.cpu_ptr), words,
        shader.gpu_va, dst.bo.gpu_va + uint64_t(r.y)*dst.pitch + r.x*4,
        src.bo.gpu_va + uint64_t(srcY)*src.pitch + srcX*4, data.gpu_va,
        r.width, r.height, dst.pitch, src.pitch, increment);
    if (n != 21 || !be.sync_cpu_to_gpu(shader, 0, 4096) || !be.sync_cpu_to_gpu(data, 0, 4096)) {
        error = "G720 blend command upload failed";
        return false;
    }
    NmMaliGpuArena arena{data.cpu_ptr, data.gpu_va, data.size_bytes, 64+n*8, 0, 0};
    NmMaliCsfBatchOut batch{};
    batch.cs_gpu_va = data.gpu_va + 64;
    batch.cs_bytes = static_cast<uint32_t>(n*8);
    batch.compute_op_count = 1;
    const uint64_t start = clock();
    if (!be.submit_batch_flags_on(1, arena, batch, 0, error)) return false;
    wait = clock() - start;
    if (!be.sync_gpu_to_cpu(data, 0, 64)) {
        error = "G720 completion readback failed";
        return false;
    }
    uint64_t sync;
    std::memcpy(&sync, data.cpu_ptr + 8, sizeof(sync));
    // Tests that check untouched rows must invalidate those pages as well.
    if (readback == RothkoReadback::full_plane) write = {0,dst.bo.size_bytes};
    if (sync != 1 || !be.sync_gpu_to_cpu(dst.bo, write.offset, write.bytes)) {
        error = sync != 1 ? "missing G720 completion" : "G720 layer readback failed";
        return false;
    }
    return true;
}

} // namespace nm::mali::rt

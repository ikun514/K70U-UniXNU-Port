// SPDX-License-Identifier: BSD-2-Clause-Patent
// Explicit offscreen bring-up probe for the patched NativeMaliMetal interface.
#include "RothkoComputeBackend.hpp"
#include "ComputeMarker.h"

using namespace nm::mali::rt;

int main(int argc, char **argv) {
    const bool imported = argc == 2 && std::strcmp(argv[1], "--import") == 0;
    if (argc != 1 && !imported) return 64;
    // Whole private page with process lifetime, including on failed waits.
    alignas(4096) static uint8_t host_page[4096];
    rothko::mali::RothkoIoKitTransport io;
    const char *why = nullptr;
    if (!io.open_service(0, &why)) {
        std::fprintf(stderr, "FAIL %s\n", why ? why : "IOKit");
        return 1;
    }
    RothkoComputeBackend backend(io, io);
    if (!backend.open()) return 2;
    INmMaliBackend &be = backend;
    NmGpuAllocation shader{}, data{};
    if (!be.alloc_bo(4096, 64, true, shader)) return 3;
    if (imported) {
        if (!be.import_host_bo(host_page, sizeof(host_page), false, data) ||
            !data.host_imported || data.cpu_ptr != host_page) return 9;
    } else if (!be.alloc_bo(4096, 64, false, data)) return 3;
    std::memset(shader.cpu_ptr, 0, 4096);
    std::memset(data.cpu_ptr, 0, 4096);
    constexpr uint64_t marker = 0x4b37305543534631ULL;
    auto *stream = reinterpret_cast<uint64_t *>(data.cpu_ptr + 64);
    size_t n = rothko_compute_marker(reinterpret_cast<uint64_t *>(shader.cpu_ptr),
                                     stream, shader.gpu_va, data.gpu_va, marker);
    if (n != 21 || stream[20] != 0x2500000200000000ULL) return 4;
    if (!be.sync_cpu_to_gpu(shader, 0, 4096) || !be.sync_cpu_to_gpu(data, 0, 4096)) return 5;
    NmMaliGpuArena arena{data.cpu_ptr, data.gpu_va, data.size_bytes, 64 + n * 8, 0, 0};
    NmMaliCsfStreamOut cs{};
    cs.cs_gpu_va = data.gpu_va + 64;
    cs.cs_bytes = static_cast<uint32_t>(n * 8);
    std::string err;
    if (!be.submit_compute(arena, cs, err)) {
        std::fprintf(stderr, "FAIL %s\n", err.c_str());
        return 6;
    }
    if (!be.sync_gpu_to_cpu(data, 0, 64)) return 7;
    uint64_t result[2];
    std::memcpy(result, data.cpu_ptr, sizeof(result));
    if (result[0] != marker || result[1] != 1) return 8;
    be.free_bo(data);
    be.free_bo(shader);
    std::puts(imported ? "PASS RothkoComputeBackend imported marker and sync" :
                         "PASS RothkoComputeBackend offscreen marker and sync");
    return 0;
}

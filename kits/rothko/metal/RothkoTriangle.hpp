// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "RothkoComputeDevice.hpp"
#include <cstdio>
#include <cstring>

namespace rothko::triangle {
// Sample centers are (x+.5,y+.5). The three primaries are interpolated
// at equal w in linear BGRA8. Exclude the edge strip from the color check.
inline bool verify(const uint8_t *bgra) {
    unsigned covered = 0, wrong = 0;
    for (unsigned y = 0; y < 128; ++y) {
        for (unsigned x = 0; x < 128; ++x) {
            const auto *p = bgra + 4*(128*y+x);
            const int b = 223 - 2*int(y);
            const int g = 2*int(x) - 31;
            // Barycentric weights in units of 1/384.
            int weights[] = {2*b, 2*g-b, 384-b-2*g};
            bool outside = false, edge = false;
            for (auto w : weights) {
                outside |= w < -4;
                edge |= w < 4;
            }
            bool black = !(p[0] | p[1] | p[2]);
            covered += !black;
            bool bad = p[3] != 255 || (outside && !black);
            if (!edge) {
                for (int i = 0; i < 3; ++i) {
                    const int diff = int(p[i]) - (255*weights[i]+192)/384;
                    bad |= diff < -3 || diff > 3;
                }
            }
            wrong += bad;
        }
    }
    auto center = bgra + 4*(128*64+64);
    std::printf("TRIANGLE covered=%u wrong=%u corner=%u,%u,%u,%u center=%u,%u,%u,%u\n",
                covered, wrong, bgra[0], bgra[1], bgra[2], bgra[3],
                center[0], center[1], center[2], center[3]);
    return !wrong && covered == 4608;
}

#if defined(ROTHKO_TRIANGLE)
struct Word { uint32_t offset; uint64_t value; };
#include "RothkoTriangle.inc"
using namespace nm::mali::rt;

template<size_t N> bool fill(const NmGpuAllocation &bo, const Word (&words)[N]) {
    if (!bo.cpu_ptr || bo.size_bytes < 8) return false;
    std::memset(bo.cpu_ptr, 0, bo.size_bytes);
    for (const auto &w : words) {
        if (w.offset % 8 || w.offset > bo.size_bytes - 8) return false;
        std::memcpy(bo.cpu_ptr + w.offset, &w.value, 8);
    }
    return true;
}

inline int run(RothkoComputeBackend &backend) {
    static_assert(targetOffset + 65536 <= dataSize);
    NmGpuAllocation code{}, data{};
    if (!backend.render_supported() || backend.tiler_heap_ctx_va() != heapVA ||
        backend.tiler_first_chunk_va() != chunkVA || backend.tiler_chunk_size() != chunkBytes)
        return 70;
    if (!backend.alloc_bo(codeSize,4096,true,code) || !backend.alloc_bo(dataSize,4096,false,data))
        return 71;
    // This is a single-use process. Never relocate arbitrary packed pointers.
    if (code.gpu_va != codeVA || data.gpu_va != dataVA || code.size_bytes != codeSize ||
        data.size_bytes != dataSize || !fill(code,program) || !fill(data,descriptors)) return 72;
    uint8_t *pixels = data.cpu_ptr + targetOffset;
    std::memset(pixels, 0xcc, 65536);
    if (!backend.sync_cpu_to_gpu(code,0,codeSize) || !backend.sync_cpu_to_gpu(data,0,dataSize)) return 73;
    NmMaliGpuArena a{data.cpu_ptr,dataVA,dataSize,dataSize,0,dataSize};
    NmMaliCsfRenderPassOut rp{};
    rp.vt_cs_gpu_va = vtVA;
    rp.vt_cs_bytes = vtBytes;
    rp.frag_cs_gpu_va = fragVA;
    rp.frag_cs_bytes = fragBytes;
    rp.tiler_ctx_gpu_va = tilerVA;
    rp.fbd_tagged_gpu_va = fbdVA;
    rp.emitted_draw_count = rp.rt_count = 1;
    std::string error;
    std::printf("TRIANGLE VT=%u FRAG=%u heap=%llx\n", rp.vt_cs_bytes, rp.frag_cs_bytes,
                (unsigned long long)heapVA);
    if (!backend.submit_render(a, rp, error)) {
        std::fprintf(stderr, "TRIANGLE %s\n", error.c_str());
        return 74;
    }
    if (!backend.sync_gpu_to_cpu(data,targetOffset,65536)) return 75;
    return verify(pixels) ? 0 : 76;
}

inline int probe(bool accelerator) {
    std::setvbuf(stdout,nullptr,_IONBF,0);
    std::string error;
    std::shared_ptr<RothkoComputeBackend> backend;
    if (accelerator) {
        void *lib = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return 65;
        auto match = reinterpret_cast<void *(*)(const char *)>(dlsym(lib, "IOServiceMatching"));
        auto get = reinterpret_cast<unsigned (*)(unsigned,void *)>(dlsym(lib, "IOServiceGetMatchingService"));
        auto release = reinterpret_cast<int (*)(unsigned)>(dlsym(lib, "IOObjectRelease"));
        void *dict = match && get && release ? match(ROTHKO_MALI_ACCELERATOR_NAME) : nullptr;
        unsigned port = dict ? get(0,dict) : 0;
        if (port) {
            backend = open_rothko_metal_backend(port,error);
            release(port);
        } else error = "no RothkoCPUDisplay";
        dlclose(lib);
    } else backend = open_rothko_backend(error);
    int rc = backend ? run(*backend) : 66;
    std::printf("TRIANGLE %s path=%s rc=%d %s\n", rc ? "FAIL" : "PASS",
                accelerator ? "IOAcceleratorES" : "CSF", rc, error.c_str());
    return rc;
}
#endif
} // namespace rothko::triangle

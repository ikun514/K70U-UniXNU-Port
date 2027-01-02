// SPDX-License-Identifier: BSD-2-Clause-Patent
// Explicit offscreen bring-up probe for the patched NativeMaliMetal interface.
#include "RothkoComputeDevice.hpp"
#include "ComputeMarker.h"

#include "RothkoBlend.hpp"
#ifdef ROTHKO_RGHA
#include "RothkoRghaProbe.hpp"
#endif
#ifdef ROTHKO_TRIANGLE
#include "RothkoTriangle.hpp"
#endif

using namespace nm::mali::rt;
#include <sys/mman.h>
#include <time.h>

// Public C entry points used by the probe, linked to the 24B156 frameworks.
// The Linux toolchain has Darwin libc headers only.
extern "C" {
extern const void *const kIOSurfaceWidth, *const kIOSurfaceHeight, *const kIOSurfaceBytesPerElement;
extern const void *const kIOSurfacePixelFormat, *const kIOSurfaceBytesPerRow, *const kIOSurfaceAllocSize;
extern const unsigned char kCFTypeDictionaryKeyCallBacks[], kCFTypeDictionaryValueCallBacks[];
void *CFDictionaryCreateMutable(const void *, long, const void *, const void *);
void CFDictionarySetValue(void *, const void *, const void *);
const void *CFNumberCreate(const void *, long, const void *);
void CFRelease(const void *);
void *IOSurfaceCreate(const void *);
int IOSurfaceLock(void *, uint32_t, uint32_t *);
int IOSurfaceUnlock(void *, uint32_t, uint32_t *);
void *IOSurfaceGetBaseAddress(void *);
size_t IOSurfaceGetAllocSize(void *);
size_t IOSurfaceGetBytesPerRow(void *);
size_t IOSurfaceGetPropertyMaximum(const void *);
}

namespace {
constexpr uint32_t width = 1220, height = 2712, pitch = 4928;
constexpr size_t plane_size = (pitch*height + 4095u) & ~4095u;

struct Plane {
    void *surface = nullptr;
    uint8_t *ptr = nullptr;
    size_t bytes = plane_size;
    uint32_t stride = pitch;
    bool locked = false;

    Plane() = default;
    Plane(const Plane &) = delete;
    Plane &operator=(const Plane &) = delete;
    ~Plane() {
        if (surface) {
            if (locked) IOSurfaceUnlock(surface, 0, nullptr);
            CFRelease(surface);
        } else if (ptr) {
            munmap(ptr, bytes);
        }
    }
    bool map() {
        void *p = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
        if (p == MAP_FAILED) return false;
        ptr = static_cast<uint8_t *>(p);
        return true;
    }
    bool lock() {
        if (!surface) return true;
        if (locked || IOSurfaceLock(surface, 0, nullptr)) return false;
        locked = true;
        auto *base = static_cast<uint8_t *>(IOSurfaceGetBaseAddress(surface));
        if (!base || (ptr && ptr != base)) return false;
        ptr = base;
        return true;
    }
    bool unlock() {
        if (!surface) return true;
        if (!locked || IOSurfaceUnlock(surface, 0, nullptr)) return false;
        locked = false;
        return true;
    }
    bool destination() {
        void *dict = CFDictionaryCreateMutable(nullptr, 0, kCFTypeDictionaryKeyCallBacks,
                                                kCFTypeDictionaryValueCallBacks);
        if (!dict) return false;
        const void *keys[] = {kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfaceBytesPerElement,
                              kIOSurfacePixelFormat, kIOSurfaceBytesPerRow, kIOSurfaceAllocSize};
        const int32_t values[] = {width, height, 4, 0x42475241, pitch, plane_size};
        for (unsigned i = 0; i < 6 && !surface; ++i) {
            const void *value = CFNumberCreate(nullptr, 3, &values[i]);
            if (!value || !keys[i]) {
                if (value) CFRelease(value);
                CFRelease(dict);
                return false;
            }
            CFDictionarySetValue(dict, keys[i], value);
            CFRelease(value);
            if (i == 3 || i == 5) {
                surface = IOSurfaceCreate(dict);
                std::printf("SURFACE keys=%u created=%u\n", i+1, unsigned(surface != nullptr));
            }
        }
        CFRelease(dict);
        if (!surface) {
            std::printf("SURFACE max_width=%zu backing=mmap\n", IOSurfaceGetPropertyMaximum(kIOSurfaceWidth));
            return map();
        }
        if (!lock()) return false;
        bytes = IOSurfaceGetAllocSize(surface);
        size_t bpr = IOSurfaceGetBytesPerRow(surface);
        std::printf("SURFACE bytes=%zu bpr=%zu aligned=%u\n", bytes, bpr,
                    unsigned((uintptr_t(ptr) & 4095) == 0));
        if (bpr < width*4 || (bpr & 7) || bpr > 16384 || bytes < height*bpr ||
            bytes > 64*1024*1024 || ((uintptr_t(ptr) | bytes) & 4095)) return false;
        stride = static_cast<uint32_t>(bpr);
        return true;
    }
};

uint64_t now_us() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return uint64_t(ts.tv_sec)*1000000 + ts.tv_nsec/1000;
}

uint32_t background(unsigned x, unsigned y) {
    return premul_px((3*x+5*y)&255, (7*x+13)&255, (19*y+x)&255, 255);
}
uint32_t foreground(unsigned x, unsigned y) {
    return premul_px(255-(x&255), (11*y+37)&255, (5*x+3*y)&255, (x+4*y)&255);
}

int linear(RothkoComputeBackend &be, Plane &dst, Plane &fg, bool regions, bool cache) {
    // Allocate distinct pages once per policy. Never alias a page across NC and WB.
    NmGpuAllocation outputs[2]{}, inputs[2]{};
    if (cache) {
        if (!be.alloc_bo(plane_size,64,false,outputs[0]) || !be.alloc_bo(plane_size,64,false,inputs[0]) ||
            !be.alloc_cached_data(plane_size,outputs[1]) || !be.alloc_cached_data(plane_size,inputs[1]))
            return 32;
    } else if (!dst.destination() || !fg.map()) return 20;
    std::vector<uint32_t> expected(width*height);
    auto initialize = [&](uint8_t *dest, uint8_t *front) {
        for (unsigned y = 0; y < height; ++y) {
            auto *d = reinterpret_cast<uint32_t *>(dest + y*dst.stride);
            auto *f = reinterpret_cast<uint32_t *>(front + y*pitch);
            for (unsigned x = 0; x < width; ++x) {
                d[x] = background(x,y);
                f[x] = foreground(x,y);
                expected[y*width+x] = over_ref(d[x], f[x]);
            }
            std::memset(d+width, 0xa5, dst.stride-width*4);
        }
    };
    if (cache) {
        for (unsigned i = 0; i < 2; ++i) {
            initialize(outputs[i].cpu_ptr, inputs[i].cpu_ptr);
            if (!be.sync_cpu_to_gpu(outputs[i],0,plane_size) ||
                !be.sync_cpu_to_gpu(inputs[i],0,plane_size)) return 33;
        }
    } else {
        initialize(dst.ptr,fg.ptr);
        if (!dst.unlock()) return 21;
    }
    NmGpuAllocation shader{}, data{};
    if (!be.alloc_bo(4096,64,true,shader) || !be.alloc_bo(4096,64,false,data)) return 22;
    if (!cache && !be.import_host_bo(dst.ptr,dst.bytes,false,outputs[0])) return 23;
    if (!cache && !be.import_host_bo(fg.ptr,fg.bytes,true,inputs[0])) return 24;
    constexpr RothkoBlendRect full{0,0,width,height};
    constexpr RothkoBlendRect rects[] = {full,full,full,full,{0,71,width,128},{1098,2587,122,125}};
    constexpr uint8_t increments[] = {1,4,4,1,4,4};
    const uint64_t output_alias = reinterpret_cast<uintptr_t>(dst.ptr);
    for (unsigned pass = 0; pass < (regions ? 6u : 1u); ++pass) {
        const auto r = rects[pass];
        const bool wb = cache && pass != 0 && pass != 3;
        const auto &out = outputs[wb], &in = inputs[wb];
        uint8_t *dest = cache ? out.cpu_ptr : dst.ptr;
        const uint8_t inc = cache ? 4 : increments[pass];
        if (pass && pass < 4) {
            if (!dst.lock()) return 28;
            for (unsigned y = 0; y < height; ++y) {
                auto *d = reinterpret_cast<uint32_t *>(dest + y*dst.stride);
                for (unsigned x = 0; x < width; ++x) d[x] = background(x,y);
            }
            if (!dst.unlock() || !(cache ? be.sync_cpu_to_gpu(out,0,plane_size)
                                         : be.sync_dirty_aliases(&output_alias,1))) return 31;
        } else if (pass >= 4) {
            // Reuse the previous GPU frame in place. No CPU rewrite or upload.
            for (unsigned y = r.y; y < r.y+r.height; ++y)
                for (unsigned x = r.x; x < r.x+r.width; ++x) {
                    auto &p = expected[y*width+x];
                    p = over_ref(p, foreground(x,y));
                }
        }
        uint64_t wait = 0;
        std::string error;
        if (!rothko_blend_layer(be, shader, data, {out,width,height,dst.stride},
                                {in,width,height,pitch}, r, r.x, r.y, inc,
                                RothkoReadback::full_plane, now_us, wait, error)) {
            std::fprintf(stderr, "FAIL linear %s\n", error.c_str());
            return 26;
        }
        uint64_t sync;
        std::memcpy(&sync, data.cpu_ptr+8, sizeof(sync));
        if (!dst.lock()) return 28;
        unsigned bad = 0, padding = 0;
        for (unsigned y = 0; y < height; ++y) {
            const auto *d = reinterpret_cast<const uint32_t *>(dest + y*dst.stride);
            for (unsigned x = 0; x < width; ++x)
                bad += d[x] != expected[y*width+x];
            for (unsigned x = width*4; x < dst.stride; ++x)
                padding += dest[y*dst.stride+x] != 0xa5;
        }
        if (!dst.unlock()) return 29;
        const bool ok = !bad && !padding && sync == 1;
        if (regions)
            std::printf("REGION fence=%u inc=%u rect=%u,%u,%u,%u\n",pass+3,
                        unsigned(inc),r.x,r.y,r.width,r.height);
        std::printf("%s linear backing=%s bpr=%u pixels=%u bad=%u padding=%u corrupt=%u sync=%llu wait_us=%llu\n",
            ok ? "PASS" : "FAIL",cache ? (wb ? "wb" : "nc") : (dst.surface ? "iosurface" : "mmap"),
            dst.stride,width*height,
            bad,(dst.stride-width*4)*height,padding,(unsigned long long)sync,(unsigned long long)wait);
        if (!ok) return 30;
    }
    for (unsigned i = 0; i < (cache ? 2u : 1u); ++i) {
        be.free_bo(inputs[i]);
        be.free_bo(outputs[i]);
    }
    be.free_bo(data);
    be.free_bo(shader);
    return 0;
}

// Independent, cropped foreground with a pitch unrelated to scanout. Audit
// the scoped readback before invalidating the rest of the destination.
int layer_test(RothkoComputeBackend &be) {
    constexpr uint32_t side = 96, stride = side*4, sx = 2, sy = 2;
    constexpr RothkoBlendRect r{1050,189,90,89};
    NmGpuAllocation shader{}, data{}, dst{}, src{};
    if (!be.alloc_bo(4096,64,true,shader) || !be.alloc_bo(4096,64,false,data) ||
        !be.alloc_cached_data(plane_size,dst) || !be.alloc_cached_data(stride*side,src)) return 34;
    std::memset(dst.cpu_ptr,0xa5,plane_size);
    for (unsigned y = 0; y < height; ++y) {
        auto row = reinterpret_cast<uint32_t *>(dst.cpu_ptr+y*pitch);
        for (unsigned x = 0; x < width; ++x) row[x] = background(x,y);
    }
    for (unsigned y = 0; y < side; ++y) {
        auto row = reinterpret_cast<uint32_t *>(src.cpu_ptr+y*stride);
        for (unsigned x = 0; x < side; ++x) row[x] = foreground(x,y);
    }
    if (!be.sync_cpu_to_gpu(dst,0,plane_size) || !be.sync_cpu_to_gpu(src,0,stride*side)) return 35;
    const RothkoLayer screen{dst,width,height,pitch};
    uint64_t wait = 0;
    std::string error;
    if (!rothko_blend_layer(be,shader,data,screen,{src,side,side,stride},r,sx,sy,4,
                            RothkoReadback::updated_pages,now_us,wait,error)) {
        std::fprintf(stderr,"FAIL layer %s\n",error.c_str());
        return 36;
    }
    auto check = [&](RothkoBlendRect box) {
        unsigned bad = 0;
        for (unsigned y = box.y; y < box.y+box.height; ++y) {
            auto row = reinterpret_cast<const uint32_t *>(dst.cpu_ptr+y*pitch);
            for (unsigned x = box.x; x < box.x+box.width; ++x) {
                uint32_t pixel = background(x,y);
                if (x >= r.x && x < r.x+r.width && y >= r.y && y < r.y+r.height)
                    pixel = over_ref(pixel,foreground(x-r.x+sx,y-r.y+sy));
                bad += row[x] != pixel;
            }
        }
        return bad;
    };
    const auto scoped = check(r);
    if (!be.sync_gpu_to_cpu(dst,0,plane_size)) return 37;
    const auto bad = check({0,0,width,height});
    unsigned corrupt = 0;
    for (size_t i = 0; i < plane_size; ++i)
        if (i/pitch >= height || i%pitch >= width*4) corrupt += dst.cpu_ptr[i] != 0xa5;
    const bool ok = !scoped && !bad && !corrupt;
    std::printf("%s layer src=2,2 dst=1050,189,90,89 scoped_bad=%u bad=%u corrupt=%u wait_us=%llu\n",
                ok ? "PASS" : "FAIL",scoped,bad,corrupt,(unsigned long long)wait);
    be.free_bo(src);
    be.free_bo(dst);
    be.free_bo(data);
    be.free_bo(shader);
    return ok ? 0 : 38;
}

int marker_test(INmMaliBackend &be, bool imported) {
    // Whole private page with process lifetime, including on failed waits.
    alignas(4096) static uint8_t host_page[4096];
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
}

#ifdef ROTHKO_ICON_EMBEDDED
extern "C" int rothko_icon_context(void);
extern "C" int rothko_app_state(void);
#endif

int main(int argc, char **argv) {
#ifdef ROTHKO_RGHA
    if (argc == 2 && std::strcmp(argv[1],"--metal-rgha") == 0)
        return RothkoRgha::probe::run();
#endif
#ifdef ROTHKO_TRIANGLE
    if (argc == 2 && std::strcmp(argv[1],"--triangle") == 0)
        return rothko::triangle::probe(false);
    if (argc == 2 && std::strcmp(argv[1],"--metal-triangle") == 0)
        return rothko::triangle::probe(true);
#endif
#ifdef ROTHKO_ICON_EMBEDDED
    // Separate invocations, before any GPU connection or submission.
    if (argc == 2 && std::strcmp(argv[1], "--app-state") == 0)
        return rothko_app_state();
    if (argc == 2 && std::strcmp(argv[1], "--icon") == 0)
        return rothko_icon_context();
#endif
    const bool layer = argc == 2 && std::strcmp(argv[1], "--layer") == 0;
    const bool imported = argc == 2 && std::strcmp(argv[1], "--import") == 0;
    const bool cache = argc == 2 && std::strcmp(argv[1], "--cache") == 0;
    const bool regions = cache || (argc == 2 && std::strcmp(argv[1], "--regions") == 0);
    const bool full = regions || (argc == 2 && std::strcmp(argv[1], "--submit") == 0);
    if (argc != 1 && !imported && !full && !layer) return 64;
    std::setvbuf(stdout,nullptr,_IONBF,0);
    std::puts("BEGIN RothkoComputeBackend 24B156");
    Plane dst,fg;
    std::string reason;
    auto owned = open_rothko_backend(reason);
    if (!owned) {
        std::fprintf(stderr, "FAIL open %s\n", reason.c_str());
        return 1;
    }
    auto &backend = *owned;
    auto &hw = backend.hw_props();
    std::printf("INFO gpu=0x%x cores=%u range=%u regs=%u\n",
                hw.gpu_id,hw.core_count,hw.core_id_range,hw.cs_reg_count);
    int rc = marker_test(backend, imported);
    if (!rc && layer) rc = layer_test(backend);
    if (!rc && full) rc = marker_test(backend,true);
    if (!rc && full) rc = linear(backend,dst,fg,regions,cache);
    if (rc) std::fprintf(stderr,"FAIL backend rc=%d %s\n",rc,backend.last_alloc_error().c_str());
    return rc;
}

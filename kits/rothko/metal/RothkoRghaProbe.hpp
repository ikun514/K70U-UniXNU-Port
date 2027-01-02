// SPDX-License-Identifier: BSD-2-Clause-Patent
// One synthetic N12 frame in a private BO. Never map scanout or a system surface.
#pragma once
#include "RothkoRghaLayout.hpp"
#include "RothkoProbeDevice.hpp"
#include "../../../drivers/RothkoRamMedia/RothkoPanel.h"
#include <cstdio>
#include <cstring>
#include <time.h>

namespace RothkoRgha::probe {
using namespace nm::mali::rt;
struct Word { uint32_t offset; uint64_t value; };
#include "RothkoRgha.inc"
static_assert(width == RothkoPanel::width && height == RothkoPanel::height &&
              dstPitch == RothkoPanel::pitch);
static_assert(used <= arenaBytes && csBytes && csBytes <= used &&
              csOffset <= used - csBytes && ((csBytes | csOffset) & 7) == 0);

// Verify the generated include independently of the host generator. The v12
// buffer table consists of four 32-byte records starting at byte 640.
constexpr uint64_t packed(unsigned offset)
{
    for (auto w : descriptors) if (w.offset == offset) return w.value;
    return 0;
}

static_assert(used == 920 && csOffset == 0 && csBytes == 176 && packed(552) == codeVA);
static_assert(packed(640) == (uint64_t(srcPitch * height) << 32 | 0x19) && packed(648) == dataVA + srcOffset);
static_assert(packed(672) == (uint64_t(dstPitch * height) << 32 | 0x19) && packed(680) == dataVA + dstOffset);
static_assert(packed(704) == (uint64_t(entries * 4) << 32 | 0x19) && packed(712) == dataVA + tableOffset);
static_assert(packed(736) == (uint64_t(sizeof(Pitches)) << 32 | 0x19) && packed(744) == dataVA + pitchesOffset);
static_assert(packed(768) == ((1ULL << 56) | (dataVA + 640)) && packed(776) == 128);

template<size_t N> bool fill(uint8_t *ptr, unsigned size, const Word (&words)[N])
{
    if (!ptr || size < 8) return false;
    std::memset(ptr, 0, size);
    for (const auto &w : words) {
        if ((w.offset & 7) || w.offset > size - 8) return false;
        std::memcpy(ptr + w.offset, &w.value, 8);
    }
    return true;
}

inline void pattern(uint8_t *line, unsigned y)
{
    for (unsigned x = 0; x < width; ++x) {
        unsigned n = y * width + x;
        const uint16_t px[] = {uint16_t(n), uint16_t(3 * n + 17),
                               uint16_t(n ^ 0xa5a5), uint16_t(13 * n + 23)};
        std::memcpy(line + x * 8, px, 8);
    }
    std::memset(line + width * 8, 0xa5, srcPitch - width * 8);
}

inline int verify(const uint8_t *data)
{
    unsigned bad = 0, corrupt = 0, changed = 0;
    uint8_t line[srcPitch], expected[width * 4];
    for (unsigned y = 0; y < height; ++y) {
        pattern(line, y);
        changed += std::memcmp(line, data + srcOffset + y * srcPitch, srcPitch) != 0;
        RothkoPanel::convertRghaRow(line, expected);
        const auto row = data + dstOffset + y * dstPitch;
        for (unsigned x = 0; x < width; ++x)
            bad += std::memcmp(row + 4*x, expected + 4*x, 4) != 0;
        for (unsigned b = sizeof(expected); b < dstPitch; ++b) corrupt += row[b] != 0xa5;
    }
    for (unsigned b = srcOffset + height * srcPitch; b < dstOffset; ++b) corrupt += data[b] != 0xa5;
    for (unsigned b = dstOffset + height * dstPitch; b < tableOffset; ++b) corrupt += data[b] != 0xa5;
    std::printf("RGHA pixels=%u bad=%u padding=%u corrupt=%u source_rows_changed=%u\n",
                width * height, bad, (dstPitch - width * 4) * height, corrupt, changed);
    return bad || corrupt || changed ? 76 : 0;
}

inline uint64_t micros()
{
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return uint64_t(t.tv_sec) * 1000000 + t.tv_nsec / 1000;
}

inline int dispatch(RothkoComputeBackend &backend, std::string &error)
{
    NmGpuAllocation code{}, data{};
    if (!backend.alloc_bo(codeBytes, 4096, true, code) ||
        !backend.alloc_bo(dataBytes, 4096, false, data)) {
        error = backend.last_alloc_error();
        return 71;
    }
    if (code.gpu_va != codeVA || data.gpu_va != dataVA || code.size_bytes != codeBytes ||
        data.size_bytes != dataBytes || !fill(code.cpu_ptr, codeBytes, program) ||
        !fill(data.cpu_ptr, arenaBytes, descriptors)) return 72;
    auto *p = data.cpu_ptr;
    std::memset(p + srcOffset, 0xa5, tableOffset - srcOffset);
    for (unsigned y = 0; y < height; ++y) pattern(p + srcOffset + y * srcPitch, y);
    makeTable(*reinterpret_cast<uint32_t (*)[entries]>(p + tableOffset));
    const Pitches pitches{srcPitch / 8, dstPitch / 4};
    std::memcpy(p + pitchesOffset, &pitches, sizeof(pitches));
    if (!backend.sync_cpu_to_gpu(code, 0, codeBytes) ||
        !backend.sync_cpu_to_gpu(data, 0, dataBytes)) return 73;
    NmMaliGpuArena arena{p, dataVA, arenaBytes, used, 0, used};
    NmMaliCsfStreamOut cs{};
    cs.cs_gpu_va = dataVA + csOffset;
    cs.cs_bytes = csBytes;
    std::printf("RGHA src=%u dst=%u cs=%u groups=%ux%u\n", srcPitch, dstPitch, csBytes, groupsX, groupsY);
    const auto start = micros();
    if (!backend.submit_compute(arena, cs, error)) return 74;
    const auto done = micros();
    if (!backend.sync_gpu_to_cpu(data, srcOffset, tableOffset - srcOffset)) return 75;
    std::printf("RGHA submit_wait_us=%llu readback_sync_us=%llu\n",
                (unsigned long long)(done - start), (unsigned long long)(micros() - done));
    return verify(p);
}

inline int run()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::string error;
    auto backend = open_probe_accelerator(error);
    int rc = backend ? dispatch(*backend, error) : 66;
    std::printf("RGHA %s path=IOAcceleratorES rc=%d %s\n", rc ? "FAIL" : "PASS", rc, error.c_str());
    return rc;
}
}

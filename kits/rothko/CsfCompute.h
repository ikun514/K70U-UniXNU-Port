// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "CsfArena.h"

namespace RothkoCsf {
// A fixed single-invocation Valhall store. No host-provided instructions,
// virtual addresses or data. All addresses are local to the lab allocation.
struct Compute {
    static constexpr uint32_t group = 0x04010000, user = group+0xe000;
    static constexpr uint32_t ring = 0x08010000, result = 0x08020000;
    static constexpr uint32_t shader = 0x08021000;
    static constexpr uint64_t expected = 0x4b37305543534631ULL;
    unsigned groupOff = 0, ringOff = 0, resultOff = 0, shaderOff = 0;
    unsigned insert = 0;
    bool prepare(const Arena &a, uint8_t *cpu) {
        if (!cpu || (uintptr_t(cpu) & 7) || !a.resolve(group, 65536, groupOff) ||
            !a.resolve(ring, 65536, ringOff) || !a.resolve(result, 4096, resultOff) ||
            !a.resolve(shader, 4096, shaderOff)) return false;
        auto *code = reinterpret_cast<uint64_t *>(cpu + shaderOff);
        // MOV.i32 r0..3, u0..3. STORE.i64 [r0:r1], r2:r3. Wait, end.
        for (unsigned r = 0; r < 4; ++r)
            code[r] = 0x0091c00000000080ULL | (uint64_t(r) << 40) | r;
        code[4] = 0x0061420428000000ULL;
        code[5] = 0x0800c00000000000ULL;
        code[6] = 0x7800c00000000000ULL;
        code[0x100/8] = (1ULL << 48) | 0x80000018u;
        code[0x108/8] = shader;
        code[0x140/8] = 31ULL << 32;
        code[0x180/8] = result + 0x100;
        code[0x188/8] = expected;
        auto *out = reinterpret_cast<uint64_t *>(cpu + resultOff);
        if (out[0x100/8] || out[0x108/8]) return false;
        auto *q = reinterpret_cast<uint64_t *>(cpu + ringOff);
        unsigned n = 0;
        auto emit = [&](unsigned op, unsigned reg, uint64_t value) {
            q[n++] = (uint64_t(op) << 56) | (uint64_t(reg) << 48) | value;
        };
        emit(34, 0, 1); // request compute
        emit(28, 0, 3); // endpoint scoreboard
        emit(1, 0, 0);
        emit(2, 8, shader + 0x180);
        emit(2, 9, 2 << 24);
        emit(1, 16, shader + 0x100);
        emit(1, 24, shader + 0x140);
        for (unsigned r = 32; r < 40; ++r) emit(2, r, r >= 37 ? 1 : 0);
        emit(4, 0, (4 << 16) | 1);
        emit(3, 0, 8 << 16); // wait for endpoint
        emit(28, 0, (2ULL << 32) | 3);
        emit(1, 0, result + 0x108);
        emit(1, 2, 1);
        emit(37, 0, 2ULL << 32); // completion counter, independent of shader store
        insert = n*8;
        return insert == 168;
    }
};
} // namespace RothkoCsf

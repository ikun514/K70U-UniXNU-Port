// SPDX-License-Identifier: BSD-2-Clause-Patent
// Fresh, single-use compute client only. All offsets are relative to dataVA.
#pragma once
#include "RothkoRgha.hpp"
#include "RothkoMaliCsfABI.h"

namespace RothkoRgha::probe {
constexpr uint64_t codeVA = 0x100000000ULL, dataVA = 0x200000000ULL + ROTHKO_MALI_DEFAULT_RING;
constexpr unsigned codeBytes = 65536, arenaBytes = 65536, dataBytes = 41u << 20;
constexpr unsigned srcOffset = arenaBytes, dstOffset = 26u << 20, tableOffset = 40u << 20;
constexpr unsigned pitchesOffset = tableOffset + entries * 4;
constexpr unsigned srcPitch = 9792, dstPitch = 4992;
static_assert(srcOffset + 9984 * height + 64 <= dstOffset);
static_assert(dstOffset + dstPitch * height + 64 <= tableOffset);
static_assert(pitchesOffset + sizeof(Pitches) <= dataBytes && dataBytes <= ROTHKO_MALI_MAX_BO_BYTES);
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace RothkoUfs {
// UFSHCI CAP describes support. MEM_CFG selects the active queue mode.
constexpr unsigned kCap = 0x00;
constexpr unsigned kHce = 0x34;
constexpr unsigned kUtrlDoorbell = 0x58;
constexpr unsigned kUtrlRunStop = 0x60;
constexpr unsigned kUtmrDoorbell = 0x78;
constexpr unsigned kUtmrRunStop = 0x80;
constexpr unsigned kMemCfg = 0x300;
constexpr uint32_t kNoSingleDoorbell = 1U << 29;
constexpr uint32_t kMcqSupported = 1U << 30;
constexpr uint32_t kMcqSelected = 1U;
constexpr uint32_t kDma64 = 1U << 24;

constexpr unsigned transferSlots(uint32_t cap) { return (cap & 31U) + 1; }
constexpr unsigned taskSlots(uint32_t cap) { return ((cap >> 16) & 7U) + 1; }

// No adoption of live queues and no mode switching. The caller still has to
// establish exclusive controller ownership and the DMA mapping independently.
enum class State { idle, invalid, singleUnavailable, multiActive, disabled, running, pending };

template <typename Read>
constexpr State inspect(uint32_t expectedCap, bool requireEnabled, Read read)
{
  if (!expectedCap || read(kCap) != expectedCap || transferSlots(expectedCap) < 2)
    return State::invalid;
  if (expectedCap & kNoSingleDoorbell) return State::singleUnavailable;
  if ((expectedCap & kMcqSupported) && (read(kMemCfg) & kMcqSelected))
    return State::multiActive;
  if (!(read(kHce) & 1U)) return requireEnabled ? State::disabled : State::idle;
  if ((read(kUtrlRunStop) | read(kUtmrRunStop)) & 1U) return State::running;
  if (read(kUtrlDoorbell) || read(kUtmrDoorbell)) return State::pending;
  return State::idle;
}

// The poller owns only one outstanding transfer. Completion interrupts alone
// do not return ownership of the descriptor or data buffer to the CPU.
template <typename ReadDoorbell, typename ReadStatus>
constexpr bool completed(unsigned tag, ReadDoorbell doorbell, ReadStatus ocs)
{
  if (tag >= 32 || (doorbell() & (1U << tag))) return false;
  return (ocs() & 15U) != 15U;
}

constexpr bool fullRead(const uint8_t *response)
{
  // UPIU response flags and big-endian residual transfer count (bytes 12..15).
  return !(response[1] & 0x60U) && !response[12] && !response[13] &&
         !response[14] && !response[15];
}
}  // namespace RothkoUfs

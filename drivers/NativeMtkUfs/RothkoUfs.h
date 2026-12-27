// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace RothkoUfs {
// UFSHCI CAP describes support. MEM_CFG selects the active queue mode.
constexpr unsigned kCap = 0x00;
constexpr unsigned kVersion = 0x08;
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
  if (!(read(kHce) & 1U)) return requireEnabled ? State::disabled : State::idle;
  if ((expectedCap & kMcqSupported) && (read(kMemCfg) & kMcqSelected))
    return State::multiActive;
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

// /soc/dma-ranges is an identity mapping over the first 64 GiB. Use only
// the smaller memory window described to XNU by dts/rothko.dts. Neither
// range proves DMA ownership or that an IOMMU is in an identity domain.
constexpr uint64_t kDmaEnd = 1ULL << 36;
constexpr uint64_t kRamBase = 0x40000000ULL;
constexpr uint64_t kRamEnd = kRamBase + 0x1C0000000ULL;

constexpr bool dmaSpanFits(uint64_t address, uint64_t bytes, bool wide)
{
  const uint64_t limit = wide ? kDmaEnd : 1ULL << 32;
  return address && bytes && address < limit && bytes <= limit - address;
}

constexpr bool bufferFits(uint64_t address, uint64_t bytes, bool wide)
{
  if (!dmaSpanFits(address, bytes, wide) || address % 4096 ||
      address < kRamBase || address >= kRamEnd || bytes > kRamEnd - address)
    return false;
  // Fixed dramc-rk0 reservation on the 12 GiB phone. The allocator must
  // independently account for all firmware reservations and live mappings.
  return address >= 0x1C0000000ULL || address + bytes <= 0x1BFFFE000ULL;
}

constexpr bool buffersFit(uint64_t host, uint64_t hostBytes,
                          uint64_t data, uint64_t dataBytes, bool wide)
{
  return bufferFits(host, hostBytes, wide) && bufferFits(data, dataBytes, wide) &&
         (host + hostBytes <= data || data + dataBytes <= host);
}

// MT6989 CLK_CFG_11. The UFS mux has eight sources, the UFS FDE mux six.
struct ClockPlan {
  uint32_t ufs, fde, clear, update;
  constexpr bool known() const { return ufs < 8 && fde < 6; }
};

constexpr ClockPlan clockPlan(uint32_t cfg)
{
  const uint32_t ufsGate = cfg & (1U << 31);
  const uint32_t fdeGate = cfg & (1U << 23);
  return {(cfg >> 24) & 7U, (cfg >> 16) & 7U, ufsGate | fdeGate,
          (ufsGate ? 1U << 16 : 0U) | (fdeGate ? 1U << 15 : 0U)};
}

// F22 samples only powered devices. Repeat the checks at driver entry,
// since the earlier snapshot cannot establish the current hardware state.
constexpr uint32_t kRothkoCap = 0x55c7051f;
// F23 recorded these raw values before the MMU. Accept only that handoff.
// Do not request a clock, cycle power or reset an already enabled host.
constexpr unsigned kRefClock = 0x144;
constexpr unsigned kXoufs = 0x140;
constexpr unsigned kIpVersion = 0x2240;
constexpr uint32_t kInheritedRef = 3; // request + acknowledge
template <typename Read>
constexpr bool coldEntry(Read read)
{
  return read(kCap) == kRothkoCap && read(kVersion) == 0x400 && read(kHce) == 0 &&
         read(kRefClock) == kInheritedRef && read(kXoufs) == 0x102 &&
         read(kIpVersion) == 0x01450000;
}

constexpr unsigned kPower = 0xe14;
constexpr unsigned kPhyPower = 0xe18;
constexpr uint32_t kPowerAck = 3U << 30;

enum class Access { unknownClock, topGated, aoGated, hostOff, phyOff, pdnGated, readable };

template <typename ReadAo, typename ReadPower, typename ReadPdn>
constexpr Access accessState(uint32_t cfg, ReadAo ao, ReadPower power, ReadPdn pdn)
{
  const auto plan = clockPlan(cfg);
  if (!plan.known()) return Access::unknownClock;
  if (plan.clear) return Access::topGated;
  if (ao() & 0x30fU) return Access::aoGated;
  if ((power(kPower) & kPowerAck) != kPowerAck) return Access::hostOff;
  if ((power(kPhyPower) & kPowerAck) != kPowerAck) return Access::phyOff;
  if (pdn() & 0x2bU) return Access::pdnGated;
  return Access::readable;
}
}  // namespace RothkoUfs

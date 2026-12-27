// SPDX-License-Identifier: BSD-2-Clause-Patent
// Compile with C++17, no target or SDK headers required.
#include "../RothkoUfs.h"
using namespace RothkoUfs;

constexpr uint32_t phone = 0x55c7051f;  // Android A, /proc/ufs_debug
static_assert(transferSlots(phone) == 32 && taskSlots(phone) == 8);
static_assert((phone & (kDma64 | kMcqSupported)) == (kDma64 | kMcqSupported));

struct Registers {
  uint32_t cap = phone, mode = 0, hce = 1, run = 0, taskRun = 0, tr = 0, tm = 0;
  constexpr uint32_t operator()(unsigned offset) const {
    switch (offset) {
      case 0: return cap;
      case 0x300: return mode;
      case 0x34: return hce;
      case 0x60: return run;
      case 0x80: return taskRun;
      case 0x58: return tr;
      case 0x78: return tm;
      default: return ~0U;
    }
  }
};

static_assert(inspect(phone, true, Registers{}) == State::idle);
static_assert(inspect(phone, false, Registers{phone, 1}) == State::multiActive);
static_assert(inspect(phone, true, Registers{phone, 1}) == State::multiActive);
static_assert(inspect(phone, false, Registers{phone, 0, 0}) == State::idle);
static_assert(inspect(phone, true, Registers{phone, 0, 0}) == State::disabled);
static_assert(inspect(phone, true, Registers{phone, 0, 1, 1}) == State::running);
static_assert(inspect(phone, false, Registers{phone, 0, 1, 0, 1}) == State::running);
static_assert(inspect(phone, true, Registers{phone, 0, 1, 0, 0, 1U<<31}) == State::pending);
static_assert(inspect(phone, false, Registers{phone, 0, 1, 0, 0, 0, 1}) == State::pending);
static_assert(inspect(phone, true, Registers{0}) == State::invalid);
static_assert(inspect(0, false, Registers{0}) == State::invalid);
static_assert(inspect(0x10000, false, Registers{0x10000}) == State::invalid);
constexpr auto multiOnly = phone | (1U<<29);
static_assert(inspect(multiOnly, false, Registers{multiOnly}) == State::singleUnavailable);
static_assert(inspect(31, true, Registers{31, 1}) == State::idle);

constexpr bool poll(unsigned tag, uint32_t doorbell, uint32_t ocs, bool expectRead)
{
  bool read = false;
  auto done = completed(tag, [=] { return doorbell; }, [&] { read = true; return ocs; });
  return read == expectRead && done == (expectRead && ocs != 15);
}
static_assert(poll(31, 1U << 31, 0, false));
static_assert(poll(32, 0, 0, false));
static_assert(poll(0, 1, 0, false));
static_assert(poll(0, 0, 15, true));
static_assert(poll(31, 0, 0, true));
static_assert(poll(0, 0, 2, true));  // completed with an error for the caller

constexpr bool readSizes()
{
  uint8_t response[32] = {};
  if (!fullRead(response)) return false;
  for (unsigned i = 12; i <= 15; ++i) {
    response[i] = 1;
    if (fullRead(response)) return false;
    response[i] = 0;
  }
  response[1] = 0x20;
  if (fullRead(response)) return false;
  response[1] = 0x40;
  return !fullRead(response);
}
static_assert(readSizes());

static_assert(dmaSpanFits(0xFFFFF000ULL, 4096, false));
static_assert(!dmaSpanFits(0xFFFFF000ULL, 4097, false));
static_assert(dmaSpanFits(0xFFFFFF000ULL, 4096, true));
static_assert(!dmaSpanFits(0xFFFFFF000ULL, 4097, true));
static_assert(!dmaSpanFits(~uint64_t(0) - 4095, 4097, true));
static_assert(!bufferFits(0x3FFFF000ULL, 4096, true));
static_assert(!bufferFits(0x40000001ULL, 4096, true));
static_assert(!bufferFits(0x40000000ULL, 0, true));
static_assert(bufferFits(0x1FFFFF000ULL, 4096, true));
static_assert(!bufferFits(0x1FFFFF000ULL, 4097, true));
static_assert(bufferFits(0x1BFFFD000ULL, 4096, true));
static_assert(!bufferFits(0x1BFFFD000ULL, 4097, true));
static_assert(!bufferFits(0x1BFFFF000ULL, 4096, true));
static_assert(bufferFits(0x1C0000000ULL, 4096, true));
static_assert(buffersFit(0x100000000ULL, 69632, 0x100011000ULL, 131072, true));
static_assert(!buffersFit(0x100000000ULL, 69632, 0x100010000ULL, 131072, true));
static_assert(!buffersFit(0x100000000ULL, 69632, 0x100011000ULL, 131072, false));
static_assert(buffersFit(0x100020000ULL, 69632, 0x100000000ULL, 131072, true));
static_assert(!buffersFit(0x10001F000ULL, 69632, 0x100000000ULL, 131072, true));

static_assert(clockPlan(0x07050000).known());
static_assert(!clockPlan(0x00060000).known());
static_assert(!clockPlan(0x00070000).known());
static_assert(clockPlan(0x0705ffff).clear == 0);
static_assert(clockPlan(0x0705ffff).update == 0);
static_assert(clockPlan(0x80000000).update == 0x10000);
static_assert(clockPlan(0x00800000).update == 0x8000);
static_assert(clockPlan(0x87850000).clear == 0x80800000);
static_assert(clockPlan(0x87850000).update == 0x18000);

constexpr bool allowedReads(uint32_t top, uint32_t ao, uint32_t pwr, uint32_t phy,
                            uint32_t pdn, Access expected, unsigned calls)
{
  unsigned n = 0;
  auto state = accessState(top, [&] { ++n; return ao; },
      [&](unsigned offset) { ++n; return offset == 0xe14 ? pwr : phy; },
      [&] { ++n; return pdn; });
  return state == expected && n == calls;
}

constexpr uint32_t top = 0x07050202, on = 0xc000000d;
static_assert(allowedReads(0x07060000, 0, on, on, 0, Access::unknownClock, 0));
static_assert(allowedReads(top | (1U << 31), 0, on, on, 0, Access::topGated, 0));
static_assert(allowedReads(top, 0x200, on, on, 0, Access::aoGated, 1));
static_assert(allowedReads(top, 0, 0x80000000, on, 0, Access::hostOff, 2));
static_assert(allowedReads(top, 0, on, 0x40000000, 0, Access::phyOff, 3));
static_assert(allowedReads(top, 0, on, on, 8, Access::pdnGated, 4));
static_assert(allowedReads(top, 0, on, on, 0, Access::readable, 4));
static_assert(inspect(phone, true, Registers{phone, 1, 0}) == State::disabled);

// Captured on K70U-F23/boot.lab.bin at the development XNU cold entry.
constexpr bool coldCase(uint32_t cap, uint32_t version, uint32_t hce, unsigned calls, bool expected,
                        uint32_t ref = 3, uint32_t xo = 0x102, uint32_t ip = 0x01450000)
{
  unsigned n = 0;
  bool accept = coldEntry([&](unsigned reg) {
    ++n;
    return reg == 0 ? cap : reg == 8 ? version : reg == 0x34 ? hce :
           reg == 0x144 ? ref : reg == 0x140 ? xo : reg == 0x2240 ? ip : ~0U;
  });
  return n == calls && accept == expected;
}
static_assert(allowedReads(0x07050202, 0, 0xe2f3000d, 0xe2f3000d, 0, Access::readable, 4));
static_assert(coldCase(0x55c7051f, 0x400, 0, 6, true));
static_assert(coldCase(0x55c7051f, 0x400, 1, 3, false));
static_assert(coldCase(0x55c7051f, 0x400, 2, 3, false));
static_assert(coldCase(0x55c7051f, 0x310, 0, 2, false));
static_assert(coldCase(0xffffffff, 0x400, 0, 1, false));
static_assert(coldCase(phone, 0x400, 0, 4, false, 0));
static_assert(coldCase(phone, 0x400, 0, 4, false, 1));
static_assert(coldCase(phone, 0x400, 0, 4, false, 2));
static_assert(coldCase(phone, 0x400, 0, 4, false, ~0U));
static_assert(coldCase(phone, 0x400, 0, 5, false, 3, 0x182));
static_assert(coldCase(phone, 0x400, 0, 6, false, 3, 0x102, 0x01440000));

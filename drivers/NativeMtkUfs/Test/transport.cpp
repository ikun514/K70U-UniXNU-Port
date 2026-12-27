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

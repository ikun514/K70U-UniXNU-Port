// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-only test. Optional standard input is a 128-entry primary GPT array.
// No platform headers or device APIs are used here.
#include "../RothkoMedia.h"
#undef NDEBUG
#include <assert.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include <stdio.h>

using namespace RothkoMedia;
static uint8_t entries[16384];

static void entry(unsigned i, uint32_t first, uint32_t last, const char *name) {
  uint8_t *p = entries + 128 * i;
  for (unsigned j = 0; j < 128; ++j) p[j] = 0;
  p[0] = 1;
  p[16] = i + 1;
  for (unsigned j = 0; j < 4; ++j) {
    p[32 + j] = first >> (8 * j);
    p[40 + j] = last >> (8 * j);
  }
  for (unsigned j = 0; name[j]; ++j) p[56 + 2 * j] = name[j];
}

int main(int argc, char **) {
  if (argc == 2) {
    #ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) < 0) return 4;
    #endif
    // The old reference range must never match this unit's userdata.
    if (fread(entries, 1, sizeof(entries), stdin) != sizeof(entries) || getchar() != EOF) return 2;
    const Window historical = {81964800, 129150720 - 81964800};
    constexpr uint64_t end = 129155064;  // first block after usable LU2
    Window ranges[128] = {};
    unsigned occupied = 0;
    auto named = [](const uint8_t *p, const char *name) {
      for (unsigned j = 0; j < 36; ++j) {
        if (p[56 + 2*j] != *name || p[57 + 2*j]) return false;
        if (!*name) return true;
        ++name;
      }
      return false;
    };
    Window user{}, info{}, misc{};
    for (unsigned i = 0; i < sizeof(entries); i += 128) {
      const uint8_t *p = entries + i;
      if (!le64(p) && !le64(p + 8)) continue;
      uint64_t first = le64(p + 32), last = le64(p + 40);
      if (last < first || last >= end || isTargetName(p + 56)) return 5;
      // Report the observed lab layout without relaxing matches(). The
      // primary header declares first usable 34, yet misc starts at 8.
      if (first < 34) {
        if (!named(p, "misc") || first != 8 || last != 135) return 10;
        misc = {first, last - first + 1};
      }
      Window part{first, last - first + 1};
      if (named(p, "userdata")) user = part;
      if (named(p, "flashinfo")) info = part;
      // GPT entry order need not be physical order.
      unsigned pos = occupied++;
      while (pos && ranges[pos - 1].first > first) {
        ranges[pos] = ranges[pos - 1];
        --pos;
      }
      ranges[pos] = part;
    }
    if (occupied != 92 || !user.contains(historical.first, historical.count)) return 6;
    if (!misc.count) return 11;
    puts("Layout refused: misc starts at LBA 8 before first usable LBA 34");
    uint64_t next = misc.first, gap = 0;
    for (unsigned i = 0; i < occupied; ++i) {
      if (ranges[i].first < next) return 7;
      if (ranges[i].first - next > gap) gap = ranges[i].first - next;
      next = ranges[i].first + ranges[i].count;
    }
    if (end - next > gap) gap = end - next;
    if (user.first + user.count != info.first || info.count != 4096 ||
        info.first + info.count != next) return 8;
    printf("userdata followed by flashinfo, largest gap = %llu blocks of 4096 bytes\n",
           static_cast<unsigned long long>(gap));
    if (gap >= 4126976) return 9;  // 24B156 reference pair including manifest
    if (matches(historical, entries, sizeof(entries), 34, 129155063)) return 3;
    puts("Historical window refused");
    return 0;
  }
  constexpr Window target = {500, 200};
  assert(!approved.fits(1000));
  assert(target.contains(500, 200) && target.contains(699, 1));
  assert(!target.contains(499, 1) && !target.contains(700, 1));
  assert(!target.contains(699, 2) && !target.contains(500, 0));
  assert(!target.contains(501, UINT64_MAX));
  assert(!(Window{UINT64_MAX - 1, 3}.fits(UINT64_MAX)));
  assert(tableFits(target, {2, 4}, 6, 994, 1000));
  assert(!tableFits(target, {2, 5}, 6, 994, 1000));
  assert(!tableFits(target, {2, 4}, 6, 995, 1000));
  assert(!tableFits(target, {2, 4}, 6, 699, 699));
  assert(!tableFits(target, {3, 4}, 7, 994, 1000));
  auto match = [] { return matches({500, 200}, entries, sizeof(entries), 6, 994); };
  assert(!match());
  entry(0, 500, 699, "unixnu");
  assert(match());
  entries[0] = 0;
  assert(!match());
  entries[0] = 1;
  entries[16] = 0;
  assert(!match());
  entry(0, 500, 698, "unixnu");
  assert(!match());
  entry(0, 500, 699, "unixnu");
  entry(1, 500, 699, "unixnu");
  assert(!match());
  entry(1, 100, 500, "userdata");
  assert(!match());
  entry(1, 699, 800, "lk_b");
  assert(!match());
  entry(1, 100, 499, "userdata");
  entry(2, 700, 994, "metadata");
  assert(match());
  assert(!matches(target, entries, sizeof(entries) - 1, 6, 994));
  uint8_t manifest[4096] = "SHNGROOT";
  auto put = [](uint8_t *p, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) p[i] = value >> (8 * i);
  };
  put(manifest + 8, (2ULL << 32) | 1);
  put(manifest + 16, 200 * 4096);
  auto row = [&](unsigned i, const char *name, uint64_t start, uint64_t size) {
    uint8_t *p = manifest + 24 + 128 * i;
    for (unsigned j = 0; j < 32; ++j) p[j] = 0;
    for (unsigned j = 0; name[j]; ++j) p[j] = name[j];
    put(p + 32, start);
    put(p + 40, size);
    put(p + 48, (1ULL << 32) | 512);
  };
  Window disks[2];
  auto valid = [&] { return diskWindows(target, manifest, sizeof(manifest), disks); };
  row(0, "SystemOS", 100 * 4096, 100 * 4096);
  row(1, "OS", 4096, 99 * 4096);
  assert(valid() && disks[0].first == 501 && disks[1].first == 600);
  manifest[12] = 3;
  assert(!valid() && !disks[0].count && !disks[1].count);
  manifest[12] = 2;
  manifest[8] = 2;
  assert(!valid());
  manifest[8] = 1;
  put(manifest + 16, 199 * 4096);
  assert(!valid());
  put(manifest + 16, 201 * 4096);
  assert(!valid());
  put(manifest + 16, 200 * 4096);
  manifest[24 + 52] = 2;
  assert(!valid());
  manifest[24 + 52] = 1;
  manifest[24 + 49] = 16;
  assert(!valid());
  manifest[24 + 49] = 2;
  row(1, "OS", 4096, 100 * 4096);
  assert(!valid());
  row(1, "OS", 0, 4096);
  assert(!valid());
  row(1, "OS", 4097, 4096);
  assert(!valid());
  row(1, "OS", 4096, UINT64_MAX - 4095);
  assert(!valid());
  row(1, "SystemOS", 4096, 4096);
  assert(!valid());
  row(1, "Data", 4096, 4096);
  assert(!valid());
  row(1, "OS", 4096, 99 * 4096);
  assert(valid());
  uint8_t header[4096] = {};
  Window published;
  put(header + 0x20, (4096ULL << 32) | 0x4253584e);
  put(header + 0x28, 98);
  assert(container(disks[0], header, sizeof(header), published));
  assert(published.contains(598, 1) && !published.contains(599, 1));
  put(header + 0x28, 100);
  assert(!container(disks[0], header, sizeof(header), published) && !published.count);
  put(header + 0x28, 0);
  assert(!container(disks[0], header, sizeof(header), published));
  puts("Partition, manifest and container bounds tests passed");
}

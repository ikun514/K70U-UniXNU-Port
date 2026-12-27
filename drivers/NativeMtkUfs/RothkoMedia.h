// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// All ranges are in 4096-byte LU2 blocks. A zero length grants no access.
namespace RothkoMedia {
struct Window {
  uint64_t first;
  uint64_t count;

  bool contains(uint64_t lba, uint64_t blocks) const {
    return blocks && lba >= first && lba - first < count && blocks <= count - (lba - first);
  }

  bool fits(uint64_t capacity) const {
    return count && first < capacity && count <= capacity - first;
  }
};

// No dedicated partition is provisioned on the laboratory phone. In particular,
// the November 2026 reference interval is part of Android userdata here.
constexpr Window approved = {0, 0};

inline uint64_t le64(const uint8_t *p) {
  uint64_t v = 0;
  for (unsigned i = 0; i < 8; ++i) v |= uint64_t(p[i]) << (8 * i);
  return v;
}

inline bool tableFits(Window target, Window table, uint64_t usableFirst,
                      uint64_t usableLast, uint64_t capacity) {
  return capacity <= (1ULL << 32) && target.fits(capacity) && table.first == 2 &&
         table.count >= 4 && table.count <= 16 && table.fits(usableFirst) &&
         usableFirst <= usableLast && usableLast < capacity &&
         capacity - usableLast >= table.count + 2 &&
         target.first >= usableFirst && target.fits(usableLast + 1);
}

inline bool isTargetName(const uint8_t *utf16) {
  constexpr char name[] = "unixnu";
  for (unsigned i = 0; i < 36; ++i) {
    if (utf16[2*i + 1] || utf16[2*i] != (i < 6 ? name[i] : 0)) return false;
  }
  return true;
}

// Called after the driver has checked the primary header and array CRCs.
// An unused entry has a zero type GUID, even if stale name bytes remain.
inline bool matches(Window target, const uint8_t *entries, uint32_t bytes,
                    uint64_t usableFirst, uint64_t usableLast) {
  if (!entries || bytes < 16384 || bytes > 65536 || bytes % 128 ||
      usableLast >= (1ULL << 32) || target.first < usableFirst ||
      !target.fits(usableLast + 1)) return false;
  bool found = false;
  for (uint32_t off = 0; off < bytes; off += 128) {
    const uint8_t *p = entries + off;
    if (!le64(p) && !le64(p + 8)) continue;
    const uint64_t first = le64(p + 32), last = le64(p + 40);
    if (first < usableFirst || last > usableLast || first > last) return false;
    if (isTargetName(p + 56)) {
      if (found || first != target.first || last - first + 1 != target.count ||
          (!le64(p + 16) && !le64(p + 24))) return false;
      found = true;
    } else if (last >= target.first && first < target.first + target.count) {
      return false;
    }
  }
  return found;
}

// SHNGROOT v1 as emitted by scripts/unixnu/userdata.py. The caller verifies
// the manifest digest first. Accept exactly the two read-only disk images.
inline uint32_t le32(const uint8_t *p) {
  return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

inline bool diskWindows(Window target, const uint8_t *manifest, uint32_t bytes,
                        Window (&out)[2]) {
  out[0] = out[1] = {};
  if (!manifest || bytes != 4096 || !target.fits(1ULL << 32) ||
      le32(manifest + 8) != 1 || le32(manifest + 12) != 2) return false;
  for (unsigned j = 0; j < 8; ++j)
    if (manifest[j] != "SHNGROOT"[j]) return false;
  const uint64_t total = le64(manifest + 16);
  if (total % 4096 || total / 4096 > target.count) return false;
  Window disks[2] = {};
  for (unsigned i = 0; i < 2; ++i) {
    const uint8_t *row = manifest + 24 + i * 128;
    const unsigned index = row[0] == 'O' ? 0 : 1;
    const char *name = index ? "SystemOS" : "OS";
    for (unsigned j = 0; j < 32; ++j) {
      if (row[j] != *name) return false;
      if (*name) ++name;
    }
    const uint64_t start = le64(row + 32), size = le64(row + 40);
    if (disks[index].count || le32(row + 48) != 512 || le32(row + 52) != 1 ||
        !start || !size || start % 4096 || size % 4096 ||
        start > total || size > total - start) return false;
    disks[index] = {target.first + start / 4096, size / 4096};
  }
  if (disks[0].contains(disks[1].first, 1) ||
      disks[1].contains(disks[0].first, 1)) return false;
  out[0] = disks[0];
  out[1] = disks[1];
  return true;
}

inline bool container(Window disk, const uint8_t *header, uint32_t bytes, Window &out) {
  out = {};
  if (!header || bytes != 4096 || le32(header + 0x20) != 0x4253584e ||
      le32(header + 0x24) != 4096) return false;
  const uint64_t blocks = le64(header + 0x28);
  if (!blocks || blocks > disk.count) return false;
  out = {disk.first, blocks};
  return true;
}
} // namespace RothkoMedia

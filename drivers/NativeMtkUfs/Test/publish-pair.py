#!/usr/bin/env python3
"""Exercise the real pair submission method against a mock service plane."""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile

from boot_files import command

HERE = Path(__file__).resolve().parent
# diting 54b7cd5, migration/ios27/target.toml. Only a geometry fixture.
OS = 10580131840
SYSTEM = 6322913280
START = 1 << 20


def geometry():
    header = bytearray(4096)
    struct.pack_into("<8sIIQ", header, 0, b"SHNGROOT", 1, 2, START + OS + SYSTEM)
    for i, (name, offset, size) in enumerate(((b"OS", START, OS), (b"SystemOS", START + OS, SYSTEM))):
        struct.pack_into("<32sQQII", header, 24 + 128*i, name, offset, size, 512, 1)
    return header


STUBS = r"""
#include "RothkoMedia.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
using RothkoMedia::Window;
enum Failure { None, Allocate, Init, Gate, Property, Attach, Start };
Failure failure;
unsigned submitted, detached, alive, native_mtkufs_stage;
uint64_t native_mtkufs_sectors;
bool locked;
int gateToken;
int *gUtpGate = &gateToken;
int *IOLockAlloc() { return failure == Gate ? nullptr : &gateToken; }
void IOLockLock(int *p) { assert(p && !locked); locked = true; }
void IOLockUnlock(int *p) { assert(p && locked); locked = false; }
void IOLog(const char *, ...) {}
struct NativeMtkUfs;
NativeMtkUfs *gBlockMedia, *child;
struct NativeMtkUfs {
  bool layoutVerified = false, online = false, secondaryWindow = false, utpReady = false;
  int *gate = nullptr;
  unsigned hwMajor = 3, refs = 1, deviceBlockSize = 0;
  uint64_t deviceCapacityBlocks = 0, windowBaseLba = 0, deviceBlocks = 0, mediaSectors = 0;
  Window osReads{}, systemReads{};
  static void *operator new(size_t bytes) noexcept {
    if (failure == Allocate) return nullptr;
    ++alive;
    return malloc(bytes);
  }
  static void operator delete(void *p) { --alive; free(p); }
  bool init(void *) { return failure != Init; }
  bool setBlockDeviceType() { return failure != Property; }
  bool attach(NativeMtkUfs *parent) {
    assert(!child && !parent->online && !online && secondaryWindow);
    if (failure == Attach) return false;
    ++refs;
    child = this;
    return true;
  }
  bool start(NativeMtkUfs *parent) {
    assert(this == child && !online && !parent->online && !submitted);
    return failure != Start;
  }
  void release() { if (!--refs) delete this; }
  void detach(NativeMtkUfs *) {
    assert(this == child);
    child = nullptr;
    ++detached;
    release();
  }
  void registerService() {
    assert(!locked && !native_mtkufs_stage && gBlockMedia && gBlockMedia->online);
    assert(child && child->online && gate && deviceBlockSize == 4096 && utpReady);
    assert(submitted < 2 && (submitted == 0 ? this == child : this == gBlockMedia));
    Window expected = secondaryWindow ? gBlockMedia->systemReads : gBlockMedia->osReads;
    assert(windowBaseLba == expected.first && deviceBlocks == expected.count);
    assert(mediaSectors == expected.count * 8);
    ++submitted;
  }
  bool publishReadOnlyPair();
};
"""

TEST = r"""
int main(int argc, char **argv) {
  assert(argc == 4);
  FILE *f = fopen(argv[1], "rb");
  uint8_t header[4096];
  assert(f && fread(header, 1, sizeof(header), f) == sizeof(header));
  fclose(f);
  Window disks[2], target{1024, 4126976};
  assert(RothkoMedia::diskWindows(target, header, sizeof(header), disks));
  assert(disks[0].first == 1280 && disks[0].count == 2583040);
  assert(disks[1].first == 2584320 && disks[1].count == 1543680);
  NativeMtkUfs os;
  os.gate = &gateToken;
  os.utpReady = true;
  os.deviceBlockSize = 4096;
  os.osReads = disks[0];
  os.systemReads = disks[1];
  os.windowBaseLba = disks[0].first;
  os.deviceBlocks = disks[0].count;
  os.mediaSectors = os.deviceBlocks * 8;
  os.deviceCapacityBlocks = target.first + target.count;
  assert(!os.publishReadOnlyPair());
  os.layoutVerified = true;
  --os.deviceCapacityBlocks;
  assert(!os.publishReadOnlyPair());
  ++os.deviceCapacityBlocks;
  for (int i = Allocate; i <= Start; ++i) {
    failure = static_cast<Failure>(i);
    assert(!os.publishReadOnlyPair());
    assert(!alive && !child && !gBlockMedia && !os.online && !submitted && !locked);
    assert(!native_mtkufs_stage && !native_mtkufs_sectors && detached == (i == Start));
  }
  failure = None;
  assert(os.publishReadOnlyPair() && submitted == 2 && child->refs == 1);
  assert(native_mtkufs_stage == 10 && native_mtkufs_sectors == os.mediaSectors);
  assert(!os.publishReadOnlyPair() && submitted == 2);
  child->detach(&os);
  assert(!alive);
  puts("pair: SystemOS -> OS, 6 injected failures, no partial submission");
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--android", metavar="SERIAL")
    parser.add_argument("compiler", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    source = (HERE.parent / "NativeMtkUfs.cpp").read_text(encoding="utf8")
    start = source.index("bool NativeMtkUfs::publishReadOnlyPair()")
    method = source[start:source.index("\n}", start)+2]
    with tempfile.TemporaryDirectory() as tmp:
        cpp, exe, fixture = (Path(tmp)/name for name in ("pair.cpp", "pair.exe", "geometry.bin"))
        cpp.write_text(STUBS + method + TEST, encoding="utf8")
        fixture.write_bytes(geometry())
        flags = ["-target", "aarch64-linux-musl", "-static", "-Os"] if args.android else []
        subprocess.run([*(args.compiler or ["clang++"]), *flags, "-std=c++17", "-UNDEBUG",
                        "-Wall", "-Wextra", "-Werror", "-fno-exceptions", "-fno-rtti",
                        "-I", HERE.parent, cpp, "-o", exe], check=True)
        with command(exe, fixture, 4096, "fixture", args.android) as cmd:
            result = subprocess.check_output(cmd, timeout=15).strip()
            if not result.startswith(b"pair: SystemOS -> OS, 6 injected failures, no partial submission"):
                raise RuntimeError(result)
            print(result.decode())


if __name__ == "__main__":
    main()

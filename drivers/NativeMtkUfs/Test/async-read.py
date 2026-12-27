#!/usr/bin/env python3
"""Run the driver's actual block callback with a fake UTP provider and destination."""
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
STUBS = r"""
#include <stdint.h>
#include <assert.h>
#ifdef APFS_REPLAY
#include <stdio.h>
#include <string.h>
static FILE *image;
static uint64_t imageBase, fileOffset;
static uint8_t resultBytes[512 * 4096];
#endif
using UInt64 = uint64_t;
using IOReturn = int;
enum { kIOReturnSuccess, kIOReturnBadArgument, kIOReturnNotReady,
       kIOReturnNotWritable, kIOReturnIOError, kIODirectionIn };
constexpr unsigned kDataBytes = 128*1024;
uint32_t native_mtkufs_block_requests;
void IOLog(const char*, ...) {}
int queue, client;
int *gUtpGate = &queue;
void IOLockLock(int *p) { assert(!*p); *p = 1; }
void IOLockUnlock(int *p) { assert(*p); *p = 0; }

unsigned reads, copies, callbacks, failRead, shortCopy;
UInt64 expected, transferred;
int status;
uint8_t bounce[kDataBytes];
struct IOMemoryDescriptor {
  int direction = kIODirectionIn;
  UInt64 getLength() { assert(!callbacks); return 512*4096; }
  int getDirection() { return direction; }
  unsigned writeBytes(UInt64 off, const uint8_t *src, unsigned bytes) {
    assert(queue && client && src == bounce);
#ifdef APFS_REPLAY
    assert(off <= sizeof(resultBytes) && bytes <= sizeof(resultBytes) - off);
    memcpy(resultBytes + off, src, bytes);
#else
    assert(src[0] == reads);
#endif
    assert(off == UInt64(copies)*kDataBytes && bytes && bytes <= kDataBytes);
    return ++copies == shortCopy ? bytes-1 : bytes;
  }
};
struct IOStorageAttributes {};
void complete(void*, void*, int result, UInt64 done) {
  assert(!queue && !client && !callbacks++);
  transferred = done;
  status = result;
}
struct IOStorageCompletion { void *target, *parameter; decltype(&complete) action; };
struct NativeMtkUfs {
  bool online = true, utpReady = true, secondaryWindow = false;
  int *gate = &client;
  uint32_t deviceBlockSize = 4096;
  UInt64 deviceBlocks = 100, windowBaseLba = 200;
  uint8_t *dataBytesPtr = bounce;
  bool readDeviceBlocksLocked(UInt64 lba, unsigned blocks, void *out) {
    assert(!secondaryWindow && queue && client && !out);
    assert(lba == expected && blocks && blocks <= 32);
    expected += blocks;
#ifdef APFS_REPLAY
    ++reads;
    assert(lba >= imageBase);
#ifdef _WIN32
    if (_fseeki64(image, fileOffset + (lba - imageBase)*4096, SEEK_SET)) return false;
#else
    if (fseeko(image, fileOffset + (lba - imageBase)*4096, SEEK_SET)) return false;
#endif
    if (fread(bounce, 4096, blocks, image) != blocks) return false;
#else
    bounce[0] = ++reads;
#endif
    return reads != failRead;
  }
  IOReturn doAsyncReadWrite(IOMemoryDescriptor*, UInt64, UInt64,
                            IOStorageAttributes*, IOStorageCompletion*);
};
NativeMtkUfs *gBlockMedia;
"""
TEST = r"""
int main() {
  NativeMtkUfs os, system;
  system.secondaryWindow = true;
  system.dataBytesPtr = nullptr;
  system.windowBaseLba = 500;
  gBlockMedia = &os;
  IOStorageCompletion cb{nullptr, nullptr, complete};
  IOMemoryDescriptor buf;
  auto run = [&](NativeMtkUfs &disk, unsigned n, unsigned fail, unsigned partial) {
    reads = copies = callbacks = 0;
    failRead = fail; shortCopy = partial; expected = disk.windowBaseLba + 1;
    assert(disk.doAsyncReadWrite(&buf, 1, n, nullptr, &cb) == kIOReturnSuccess);
    assert(callbacks == 1 && !queue && !client);
  };
  run(os, 33, 0, 0);
  assert(!status && reads == 2 && copies == 2 && transferred == 33*4096);
  run(system, 99, 0, 0);
  assert(!status && reads == 4 && copies == 4 && transferred == 99*4096);
  run(system, 65, 2, 0);
  assert(status == kIOReturnIOError && reads == 2 && copies == 1 && transferred == kDataBytes);
  run(os, 65, 0, 1);
  assert(status == kIOReturnIOError && reads == 1 && copies == 1 && !transferred);
  gBlockMedia = nullptr;
  run(system, 1, 0, 0);
  assert(status == kIOReturnIOError && !reads && !copies && !transferred);
  callbacks = 0;
  assert(os.doAsyncReadWrite(&buf, 99, 2, nullptr, &cb) == kIOReturnBadArgument);
  buf.direction = 0;
  assert(os.doAsyncReadWrite(&buf, 0, 1, nullptr, &cb) == kIOReturnNotWritable);
  assert(!callbacks && !reads && !copies);
}
"""

def callback():
    source = (HERE.parent / "NativeMtkUfs.cpp").read_text(encoding="utf8")
    start = source.index("IOReturn NativeMtkUfs::doAsyncReadWrite(")
    method = source[start:source.index("\n}", start)+2]
    return method


if __name__ == "__main__":
    compiler = sys.argv[1:] or ["clang++"]
    with tempfile.TemporaryDirectory() as tmp:
        cpp, exe = Path(tmp)/"async.cpp", Path(tmp)/"async.exe"
        cpp.write_text(STUBS + callback() + TEST, encoding="utf8")
        subprocess.run([*compiler, "-std=c++17", "-UNDEBUG", "-Wall", "-Wextra",
                        "-Werror", str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
        print("Block callback tests passed")

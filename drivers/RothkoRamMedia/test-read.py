#!/usr/bin/env python3
"""Exercise the provider callback with the unmodified 24B156 AppOS as input."""
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
STUBS = r"""
#include <stdint.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
using UInt64 = uint64_t;
using IOReturn = int;
enum { kIOReturnSuccess, kIOReturnIOError, kIOReturnBadArgument,
       kIOReturnNotWritable, kIODirectionIn };
#define ROTHKO_MARK(label) ((void)0)
struct IOStorageAttributes {};
struct IOStorageCompletion {
    void (*action)(void *, void *, IOReturn, UInt64);
    void *target, *parameter;
};
static unsigned char image[16*1024*1024], result[sizeof image];
struct IOMemoryDescriptor {
    int direction = kIODirectionIn;
    UInt64 length = sizeof result;
    bool shortCopy = false;
    UInt64 getLength() const { return length; }
    int getDirection() const { return direction; }
    UInt64 writeBytes(UInt64 offset, const void *data, UInt64 n) {
        assert(!offset && n <= length);
        if (shortCopy) --n;
        memcpy(result, data, n);
        return n;
    }
};
struct RothkoRamMedia {
    const unsigned char *bytes;
    IOReturn doAsyncReadWrite(IOMemoryDescriptor *, UInt64, UInt64,
                              IOStorageAttributes *, IOStorageCompletion *);
};
"""
TEST = r"""
static unsigned callbacks;
static UInt64 transferred;
static int code;
static void complete(void *, void *, IOReturn status, UInt64 n) {
    ++callbacks;
    transferred = n;
    code = status;
}
int main(int argc, char **argv) {
    assert(argc == 2);
    FILE *fp = fopen(argv[1], "rb");
    assert(fp && fread(image, 1, sizeof image, fp) == sizeof image && fgetc(fp) == EOF);
    fclose(fp);
    assert(!memcmp(image + 32, "NXSB", 4));
    RothkoRamMedia disk{image};
    IOStorageCompletion done{complete, nullptr, nullptr};
    IOMemoryDescriptor buf;
    auto read = [&](UInt64 block, UInt64 count) {
        callbacks = 0;
        return disk.doAsyncReadWrite(&buf, block, count, nullptr, &done);
    };
    assert(read(0, blocks) == 0 && callbacks == 1 && !code && transferred == sizeof image);
    assert(!memcmp(result, image, sizeof image));
    assert(read(blocks-1, 1) == 0 && callbacks == 1 && !code && transferred == blockBytes);
    assert(!memcmp(result, image + sizeof image - blockBytes, blockBytes));
    assert(read(blocks-1, 2) == kIOReturnBadArgument && !callbacks);
    assert(read(1, UINT64_MAX) == kIOReturnBadArgument && !callbacks);
    assert(read(UINT64_MAX, 1) == kIOReturnBadArgument && !callbacks);
    assert(read(0, 0) == kIOReturnBadArgument && !callbacks);
    buf.length = blockBytes - 1;
    assert(read(0, 1) == kIOReturnBadArgument && !callbacks);
    buf.length = blockBytes;
    buf.direction = 0;
    assert(read(0, 1) == kIOReturnNotWritable && !callbacks);
    buf.direction = kIODirectionIn;
    buf.shortCopy = true;
    assert(!read(0, 1) && callbacks == 1 && code == kIOReturnIOError && transferred == blockBytes-1);
    done.action = nullptr;
    assert(read(0, 1) == kIOReturnBadArgument && !callbacks);
}
"""

if __name__ == "__main__":
    source = (HERE / "RothkoRamMedia.cpp").read_text()
    constants = source[source.index("static constexpr"):source.index("class RothkoRamMedia")]
    callback = source[source.index("IOReturn RothkoRamMedia::"):source.index("// Only report media")]
    with tempfile.TemporaryDirectory() as tmp:
        cpp, exe = Path(tmp) / "read.cpp", Path(tmp) / "read.exe"
        cpp.write_text(STUBS + constants + callback + TEST)
        compiler = sys.argv[2:] or ["clang++"]
        subprocess.run([*compiler, "-std=c++17", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                        cpp, "-o", exe], check=True)
        subprocess.run([exe, sys.argv[1]], check=True)
    print("AppOS read callback, bounds, direction and short copy passed")

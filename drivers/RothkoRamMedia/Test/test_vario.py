"""Compile the actual F44e block I/O path with host memory and mock descriptors."""
from pathlib import Path
import subprocess
import sys
import tempfile

HOST = r"""
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
using UInt64 = uint64_t;
using UInt32 = uint32_t;
using IOReturn = int;
using IOStorageAttributes = int;
using IOStorageSynchronizeOptions = int;
using IOStorageUnmapOptions = int;
using IOBlockStorageDeviceExtent = int;
using IOLock = int;
#define override
#define ROTHKO_UFS_TRACE 1
#define ROTHKO_UFS_VERIFIED 1
#define OSDeclareDefaultStructors(x)
#define OSDefineMetaClassAndStructors(x,y)
#define ROTHKO_MARK(x) ((void)0)
#define bzero(x,y) memset(x,0,y)
#define IOMalloc malloc
#define IOFree(x,y) ::free(x)
enum {kIOReturnSuccess, kIOReturnUnsupported, kIOReturnNotWritable, kIOReturnNotReady,
      kIOReturnBadArgument, kIOReturnIOError, kIODirectionIn, kIODirectionOut,
      kIOBlockStorageDeviceTypeKey, kIOBlockStorageDeviceTypeGeneric};
int *IOLockAlloc(){ return (int*)calloc(1,sizeof(int)); }
void IOLockFree(int *p){ assert(!*p); free(p); }
void IOLockLock(int *p){ assert(!*p); *p=1; }
void IOLockUnlock(int *p){ assert(*p==1); *p=0; }
struct IOBlockStorageDevice {
    bool setProperty(int,int){return true;}
    void free(){}
};
struct IOMemoryDescriptor {
    int direction = kIODirectionOut;
    unsigned char bytes[4096] = {};
    UInt64 available = 4096;
    UInt64 getLength(){return available;}
    int getDirection(){return direction;}
    UInt64 readBytes(int,void *d,UInt64 n){memcpy(d,bytes,n);return n;}
    UInt64 writeBytes(int,const void *s,UInt64 n){memcpy(bytes,s,n);return n;}
};
struct IOStorageCompletion {
    unsigned target=0,parameter=0;
    void (*action)(unsigned,unsigned,int,UInt64);
};
extern "C" unsigned rothkoVarSeed(void *,unsigned){return ROTHKO_VAR_BYTES;}
static int rothkoUfsRead;
static struct {
    template<typename... Args> bool transfer(Args...){abort();}
} rothkoMediaPolicy;
static UInt64 mach_absolute_time(){return 0;}
static void absolutetime_to_nanoseconds(UInt64,UInt64*){}
#define rothkoTrace35(...) ((void)0)
#define rothkoProgress(...) ((void)0)
static unsigned failures;
static void rothkoReadFailure(const char *kind, unsigned volume, UInt64, unsigned stage, unsigned code) {
    assert(!strcmp(kind, "BIOERR") && volume == 4 && stage == 1 && code == kIOReturnBadArgument);
    ++failures;
}
#define rothkoHex32(...) ((void)0)
"""
MAIN = r"""
int main(){
    static int calls;
    IOMemoryDescriptor buf;
    IOStorageCompletion done{0,0,[](unsigned,unsigned,int ret,UInt64 n){
        assert(!ret && n==4096); ++calls;
    }};
    unsigned char app[4096]={};
    for(int slot=-1;slot<=1;++slot){
        RothkoRamMedia ro;
        assert(slot < 0 ? ro.configureRam(app,1) : ro.configureUfs(slot,1,"ro"));
        bool protectedMedia=false;
        assert(!ro.reportWriteProtection(&protectedMedia) && protectedMedia);
        assert(!ro.configureVar());
        assert(ro.doAsyncReadWrite(&buf,0,1,nullptr,&done)==kIOReturnNotWritable);
        ro.free();
    }
    RothkoRamMedia ram;
    assert(ram.configureVar());
    bool protect=true;
    assert(!ram.reportWriteProtection(&protect) && !protect);
    buf.bytes[4095]=17;
    auto io = [&](UInt64 b,UInt64 n){return ram.doAsyncReadWrite(&buf,b,n,nullptr,&done);};
    constexpr unsigned end = ROTHKO_VAR_BYTES / 4096;
    assert(io(end,1)==kIOReturnBadArgument && io(end - 1,2)==kIOReturnBadArgument);
    assert(io(~0ULL,1)==kIOReturnBadArgument && io(0,~0ULL)==kIOReturnBadArgument);
    buf.available=4095;
    assert(io(0,1)==kIOReturnBadArgument);
    buf.available=4096;
    assert(failures == 5 && !calls && !io(end - 1,1));
    buf.direction=kIODirectionIn;
    assert(!io(0,1) && buf.bytes[4095]==0);
    assert(!io(end - 1,1) && buf.bytes[4095]==17 && calls==3);
    ram.free();
}
"""


CACHE = r"""
#define ROTHKO_CPU_COMPOSITOR 1
static constexpr uint32_t kBlockBytes = 4096;
static constexpr uint64_t kApprovedUnixnuFirst = 100;
namespace Rothko { constexpr unsigned policyOffset = 64, policyBlocks = 32241; }
static int rawCalls, mutex;
static bool fail;
static struct {
    int *lock = &mutex;
    bool ready = true, layoutValid = true, dmaBad = false;
    uint64_t capBlocks = 40000;
    bool readRawLocked(uint64_t lba, unsigned n, uint8_t *dst, bool policy) {
        assert(mutex && n == 1 && policy && lba >= 164 && lba < 164 + Rothko::policyBlocks);
        ++rawCalls;
        if (fail || !ready || !layoutValid || dmaBad || lba >= capBlocks) return false;
        memset(dst, (lba - 164) / 4096 + 1, kBlockBytes);
        return true;
    }
} gEngine;
#define rothkoTrace35(...) ((void)0)
"""
CACHE_MAIN = r"""
int main() {
    uint8_t buf[4096];
    assert(!fetchPolicyPage(0, nullptr) && !fetchPolicyPage(32241, buf) && !rawCalls);
    assert(fetchPolicyPage(0, buf) && fetchPolicyPage(0, buf) && rawCalls == 2);
    rawPages.start();
    assert(fetchPolicyPage(0, buf) && buf[4095] == 1);
    memset(buf, 0, sizeof(buf));
    assert(fetchPolicyPage(0, buf) && buf[4095] == 1 && rawCalls == 3);
    fail = true;
    assert(!fetchPolicyPage(4096, buf) && !fetchPolicyPage(4096, buf));
    assert(fetchPolicyPage(0, buf) && rawCalls == 5);
    fail = false;
    assert(fetchPolicyPage(4096, buf) && buf[4095] == 2);
    assert(fetchPolicyPage(0, buf) && buf[4095] == 1 && rawCalls == 7);
    gEngine.ready = false;
    assert(!fetchPolicyPage(0, buf));
    gEngine.ready = true;
    gEngine.layoutValid = false;
    assert(!fetchPolicyPage(0, buf));
    gEngine.layoutValid = true;
    assert(fetchPolicyPage(32240, buf));
    rawPages.start();
    assert(fetchPolicyPage(32240, buf) && rawPages.hits == 0 && !mutex);
    free(rawPages.bytes);
}
"""


def run(compiler):
    source = (Path(__file__).resolve().parents[1] / "Ufs/RothkoUfsMedia.cpp").read_text()
    body = source[source.index("static constexpr UInt64 kBlockBytes"):source.index("#if ROTHKO_UFS_PAGED")]
    with tempfile.TemporaryDirectory() as tmp:
        cpp = Path(tmp) / "var.cpp"
        exe = cpp.with_suffix(".exe")
        for mib in (128, 192, 256):
            cpp.write_text(f"#define ROTHKO_VAR_BYTES {mib << 20}U\n" + HOST + body + MAIN)
            subprocess.run([*compiler, "-std=c++17", cpp, "-o", exe], check=True)
            subprocess.run([exe], check=True)
        engine = (Path(__file__).resolve().parents[1] / "Ufs/RothkoUfsEngine.cpp").read_text()
        cache = engine[engine.index("struct RawPageCache {"):engine.index("RawPageCache rawPages;")] + "RawPageCache rawPages;\n"
        fetch = engine[engine.rindex("static bool fetchPolicyPage("):].rsplit("#endif", 1)[0]
        cpp.write_text("#define ROTHKO_VAR_BYTES 0U\n" + HOST + CACHE + cache + fetch + CACHE_MAIN)
        subprocess.run([*compiler, "-std=c++17", cpp, "-o", exe], check=True)
        subprocess.run([exe], check=True)
    print("Raw transport cache hit, collision, failed fill, reset and bounds passed")
    print("RAM last block, overflow, short buffer and all three read-only providers passed")


if __name__ == "__main__":
    run(sys.argv[1:] or ["clang++"])

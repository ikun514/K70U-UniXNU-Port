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
extern "C" unsigned rothkoVarSeed(void *,unsigned){return 32U<<20;}
static int rothkoUfsRead;
static struct {
    template<typename... Args> bool transfer(Args...){abort();}
} rothkoMediaPolicy;
static UInt64 mach_absolute_time(){return 0;}
static void absolutetime_to_nanoseconds(UInt64,UInt64*){}
#define rothkoTrace35(...) ((void)0)
#define rothkoProgress(...) ((void)0)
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
    assert(io(8192,1)==kIOReturnBadArgument && io(8191,2)==kIOReturnBadArgument);
    assert(io(~0ULL,1)==kIOReturnBadArgument && io(0,~0ULL)==kIOReturnBadArgument);
    buf.available=4095;
    assert(io(0,1)==kIOReturnBadArgument);
    buf.available=4096;
    assert(!calls && !io(8191,1));
    buf.direction=kIODirectionIn;
    assert(!io(0,1) && buf.bytes[4095]==0);
    assert(!io(8191,1) && buf.bytes[4095]==17 && calls==3);
    ram.free();
}
"""


def run(compiler):
    source = (Path(__file__).resolve().parents[1] / "Ufs/RothkoUfsMedia.cpp").read_text()
    body = source[source.index("static constexpr UInt64 kBlockBytes"):source.index("#if ROTHKO_UFS_PAGED")]
    with tempfile.TemporaryDirectory() as tmp:
        cpp = Path(tmp) / "var.cpp"
        exe = cpp.with_suffix(".exe")
        cpp.write_text(HOST + body + MAIN)
        subprocess.run([*compiler, "-std=c++17", cpp, "-o", exe], check=True)
        subprocess.run([exe], check=True)
    print("RAM last block, overflow, short buffer and all three read-only providers passed")


if __name__ == "__main__":
    run(sys.argv[1:] or ["clang++"])

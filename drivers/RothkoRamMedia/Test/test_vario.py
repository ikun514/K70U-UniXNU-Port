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
static int allocationsBeforeFail = -1, outstanding;
void *IOMalloc(size_t n) {
    if (!allocationsBeforeFail) return nullptr;
    if (allocationsBeforeFail > 0) --allocationsBeforeFail;
    ++outstanding;
    return malloc(n);
}
#define IOFree(x,y) (--outstanding, ::free(x))
enum {kIOReturnSuccess, kIOReturnUnsupported, kIOReturnNotWritable, kIOReturnNotReady,
      kIOReturnBadArgument, kIOReturnNoMemory, kIOReturnIOError, kIODirectionIn, kIODirectionOut,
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
    unsigned char bytes[33*4096] = {};
    UInt64 available = 4096;
    UInt64 getLength(){return available;}
    int getDirection(){return direction;}
    UInt64 readBytes(int off,void *d,UInt64 n){memcpy(d,bytes+off,n);return n;}
    UInt64 writeBytes(int off,const void *s,UInt64 n){memcpy(bytes+off,s,n);return n;}
};
struct IOStorageCompletion {
    unsigned target=0,parameter=0;
    void (*action)(unsigned,unsigned,int,UInt64);
};
extern "C" uint64_t rothkoVarSeed(void *,unsigned);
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
    assert(!strcmp(kind, "BIOERR") && volume == 4);
    assert((stage == 1 && code == kIOReturnBadArgument) || (stage == 5 && code == kIOReturnNoMemory));
    ++failures;
}
#define rothkoHex32(...) ((void)0)
"""
MAIN = r"""
int main(){
    static int calls;
    static UInt64 expected = 4096;
    IOMemoryDescriptor buf;
    IOStorageCompletion done{0,0,[](unsigned,unsigned,int ret,UInt64 n){
        assert(!ret && n==expected); ++calls;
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
#ifdef ROTHKO_SPARSE_VAR
    for (int i=0; i<3; ++i) {
        allocationsBeforeFail=i;
        RothkoRamMedia partial;
        assert(!partial.configureVar());
        partial.free();
        assert(!outstanding && !gVarPages);
    }
    allocationsBeforeFail=-1;
#endif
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
    assert(!io(0,1) && buf.bytes[0]==42 && buf.bytes[4095]==0);
    assert(!io(end - 1,1) && buf.bytes[4095]==17 && calls==3);
    buf.available=expected=12288;
    assert(!io(0,3) && buf.bytes[0]==42 && buf.bytes[4096]==0 && buf.bytes[8192]==99);
    buf.direction=kIODirectionOut;
    memset(buf.bytes, 31, 12288);
#ifdef ROTHKO_SPARSE_VAR
    assert(gVarPages==3);
    allocationsBeforeFail=1;
    assert(io(2,3)==kIOReturnNoMemory && calls==4 && failures==6);
    allocationsBeforeFail=-1;
    buf.direction=kIODirectionIn;
    assert(!io(2,3) && buf.bytes[0]==99 && buf.bytes[4096]==0 && buf.bytes[8192]==0);
    buf.direction=kIODirectionOut;
#endif
    buf.bytes[0]=8;buf.bytes[4096]=15;buf.bytes[12287]=19;
    assert(!io(2,3) && !io(2,3));
    buf.direction=kIODirectionIn;
    memset(buf.bytes,0,12288);
    assert(!io(2,3) && buf.bytes[0]==8 && buf.bytes[4096]==15 && buf.bytes[12287]==19);
    ram.free();
    assert(!outstanding);
#ifdef ROTHKO_SPARSE_VAR
    assert(!gVarPages);
#endif
}
"""


STORE = r"""
#define ROTHKO_VARSTORE 1
namespace Rothko {
struct VarStore { static constexpr unsigned batch=32, bytes=batch*4096; };
}
static bool rothkoStoreOpen(unsigned char *p){return p != nullptr;}
static UInt64 nextBlock;
static unsigned batches;
static bool writing;
static unsigned char payload[33*4096];
static bool rothkoStoreIo(bool write, uint64_t block, unsigned n, void *p){
    assert(write==writing && block==nextBlock && batches<2);
    assert(n==(batches==0 ? 32 : 1));
    auto *pos = payload + batches * 32 * 4096;
    if(write) memcpy(pos,p,n*4096);
    else memcpy(p,pos,n*4096);
    nextBlock+=n;
    ++batches;
    return true;
}
"""
STORE_MAIN = r"""
int main(){
    constexpr UInt64 end = ROTHKO_VAR_BYTES / 4096;
    static int calls;
    RothkoRamMedia disk;
    UInt64 last=0;
    assert(rothkoVarSeed(nullptr,0)==ROTHKO_VAR_BYTES);
    assert(disk.configureVar() && disk.isVar());
    assert(!disk.reportMaxValidBlock(&last) && last==end-1);
    IOMemoryDescriptor buf;
    buf.available=sizeof(payload);
    IOStorageCompletion done{0,0,[](unsigned,unsigned,int ret,UInt64 n){
        assert(!ret && n==sizeof(payload)); ++calls;
    }};
    auto io = [&](UInt64 b,UInt64 n){return disk.doAsyncReadWrite(&buf,b,n,nullptr,&done);};
    assert(io(end,1)==kIOReturnBadArgument && io(end-32,33)==kIOReturnBadArgument);
    assert(io(UINT64_MAX,1)==kIOReturnBadArgument && io(0,UINT64_MAX)==kIOReturnBadArgument);
    assert(io(0,0)==kIOReturnBadArgument && io(0,34)==kIOReturnBadArgument);
    assert(failures==6 && !calls && !batches);
    const UInt64 starts[]={0, end/2-1, end-33};
    for(auto first: starts){
        for(unsigned i=0;i<sizeof(payload);++i) buf.bytes[i]=(i/4096)+1;
        for(int pass=0;pass<2;++pass){
            writing=!pass;
            nextBlock=first;
            batches=0;
            buf.direction=writing ? kIODirectionOut : kIODirectionIn;
            if(!writing) memset(buf.bytes,0,sizeof(payload));
            assert(!io(first,33) && batches==2 && nextBlock==first+33);
        }
        for(unsigned i=0;i<sizeof(payload);++i) assert(buf.bytes[i]==(i/4096)+1);
    }
    assert(calls==6);
    disk.free();
    assert(!outstanding);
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
        runtime = (Path(__file__).resolve().parents[1] / "Ufs/Runtime.cpp").read_text()
        seed = runtime[runtime.index('#if __has_include("RamVar.h")'):].rsplit("#endif", 1)[0]
        (cpp.parent / "RamVar.h").write_text(
            "static const struct { unsigned index; unsigned char data[4096]; } "
            "ramPages[] = {{0,{42}},{2,{99}}};\n")
        for mib in (128, 192, 256, 512, 1024, 2048, 4096):
            sparse = "#define ROTHKO_SPARSE_VAR 1\n" if mib >= 512 else ""
            cpp.write_text(f"#define ROTHKO_VAR_BYTES {mib << 20}ULL\n" + sparse + HOST + seed + body + MAIN)
            subprocess.run([*compiler, "-std=c++17", cpp, "-o", exe], check=True)
            subprocess.run([exe], check=True)
        for gib in (2, 4, 256):
            cpp.write_text(f"#define ROTHKO_VAR_BYTES {gib << 30}ULL\n" + HOST + STORE + seed + body + STORE_MAIN)
            subprocess.run([*compiler, "-std=c++17", cpp, "-o", exe], check=True)
            subprocess.run([exe], check=True)
        print("Persistent Data mock passed at 2, 4 and 256 GiB including final 32+1 blocks and bounds")
        engine = (Path(__file__).resolve().parents[1] / "Ufs/RothkoUfsEngine.cpp").read_text()
        cache = engine[engine.index("struct RawPageCache {"):engine.index("RawPageCache rawPages;")] + "RawPageCache rawPages;\n"
        start = engine.rindex("static bool fetchPolicyPage(")
        fetch = engine[start:engine.index("\n}\n", start)+2] + "\n"
        cpp.write_text("#define ROTHKO_VAR_BYTES 0U\n" + HOST + CACHE + cache + fetch + CACHE_MAIN)
        subprocess.run([*compiler, "-std=c++17", cpp, "-o", exe], check=True)
        subprocess.run([exe], check=True)
    print("Raw transport cache hit, collision, failed fill, reset and bounds passed")
    print("RAM seed, sparse holes, allocation failures, last block, overflow, short buffer and all three read-only providers passed")


if __name__ == "__main__":
    run(sys.argv[1:] or ["clang++"])

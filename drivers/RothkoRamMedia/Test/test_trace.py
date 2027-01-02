"""Host replay of the F44 writer and decoder with a simulated pmsg buffer."""
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
STAGE = runpy.run_path(str(ROOT / "scripts/entry/stage_verified.py"))["stage"]
DECODE = runpy.run_path(str(ROOT / "scripts/entry/boot_trace.py"))["decode"]
HOST = r'''
#include <stdio.h>
#include <stdint.h>
#include <assert.h>
using vm_offset_t = uintptr_t;
using vm_size_t = size_t;
static uint32_t page[0x80000/4] = {0x43474244};
static uint32_t regs[6] = {0, 0xf808, 0};
#define ROTHKO_TEST_RESET 1
static unsigned requests;
static void rothkoTestReset(unsigned fn, unsigned a, unsigned b, unsigned c) {
    assert(fn == 0x84000009 && !a && !b && !c);
    assert(regs[0] == 125 && regs[1] == 51200 && !regs[5]);
    ++requests;
}
static uint64_t now = 1234000;
extern "C" vm_offset_t ml_io_map(vm_offset_t pa, vm_size_t size) {
    if (pa == 0x480f0000 && size == sizeof(page)) return (uintptr_t)page;
    assert(pa == 0x1c00b000 && size == 0x100);
    return (uintptr_t)regs;
}
static uint64_t mach_absolute_time() { return now; }
static void absolutetime_to_nanoseconds(uint64_t t, uint64_t *out) { *out = t; }
'''
RENDER = r"""
#include <string.h>
struct backtrace_user_info { unsigned btui_error; uintptr_t btui_next_frame_addr; };
#define BTUINFO_INIT {}
static uintptr_t framePCs[8], nextFrame = 0x15430;
static unsigned char stackData[0x5440], mockDisplay[0x761e], context[0x120];
static bool devMode = true;
static bool developer_mode_state() { return devMode; }
struct arm_debug_state64_t { uint64_t bvr[16], bcr[16]; };
struct arm_debug_state_t { struct { arm_debug_state64_t ds64; } uds; };
struct MockThread { struct { arm_debug_state_t *DebugData; } machine; };
using thread_t = MockThread *;
using thread_state_t = void *;
struct arm_saved_state_t { uintptr_t pc, regs[27]; };
static MockThread th;
static thread_t current_thread() { return &th; }
static uint64_t mockTid = 65;
static uint64_t thread_tid(thread_t) { return mockTid; }
static uintptr_t get_saved_state_pc(arm_saved_state_t *s) { return s->pc; }
static uintptr_t get_saved_state_reg(arm_saved_state_t *s, unsigned i) { return s->regs[i]; }
static uintptr_t get_saved_state_sp(arm_saved_state_t *) { return 0x10000; }
static uintptr_t get_saved_state_fp(arm_saved_state_t *) { return 0x10500; }
struct Info { unsigned num_breakpoint_pairs; };
static Info *arm_debug_info() { static Info i = {4}; return &i; }
enum { ARM_DBG_CR_BYTE_ADDRESS_SELECT_MASK = 480, ARM_DBG_CR_ENABLE_ENABLE = 1,
       ARM_DEBUG_STATE64 = 15, ARM_DEBUG_STATE64_COUNT = 64, KERN_SUCCESS = 0 };
static int machine_thread_set_state(thread_t t, int flavor, void *raw, unsigned n) {
    assert(flavor == ARM_DEBUG_STATE64 && n == ARM_DEBUG_STATE64_COUNT);
    static arm_debug_state_t hw;
    memcpy(&hw.uds.ds64, raw, sizeof(hw.uds.ds64));
    t->machine.DebugData = hw.uds.ds64.bcr[2] ? &hw : nullptr;
    return 0;
}
static uint8_t mockPower[6] = {1, 0, 0, 0, 1, 1};
static unsigned backtrace_user(uintptr_t *p, unsigned n, void *, backtrace_user_info *info) {
    if (n == 24) { *p = 0x190000124; return 1; }
    assert(n == 4 || n == 6);
    memcpy(p, framePCs, n * sizeof(*p));
    info->btui_next_frame_addr = nextFrame;
    return n;
}
static int copyin(uintptr_t addr, void *out, size_t n) {
    if (addr >= 0x40000 && addr < 0x40120 && n <= 0x40120 - addr) {
        memcpy(out, context + (addr - 0x40000), n);
        return 0;
    }
    const unsigned offsets[] = {0x5eb40, 0x5f1ac, 0x5f1b0, 0x5f948, 0x74d80,
        0x5f548, 0x5f550, 0x5f8c8, 0x5f8f4, 0x5fabc, 0x5fb80};
    const uint32_t words[] = {0xb9436008, 0x97ff6740, 0xf941de93, 0xf940bbe8, 0x394b0c08,
        0xb500007a, 0xb4002b68, 0xb400019a, 0x36301468, 0x3957ce88, 0xb945f288};
    for (unsigned i = 0; i < sizeof(offsets)/sizeof(offsets[0]); ++i)
        if (addr == 0x1842e4000ULL + offsets[i] && n == 4) {
            memcpy(out, words + i, n);
            return 0;
        }
    if (addr >= 0x20000 && addr < 0x2761e && n <= 0x2761e - addr) {
        memcpy(out, mockDisplay + (addr - 0x20000), n);
        return 0;
    }
    if (addr == 0x30000 && n == 6) { memcpy(out, mockPower, n); return 0; }
    if (addr < 0x10000 || addr > 0x15440 || n > 0x15440 - addr) return 1;
    memcpy(out, stackData + (addr - 0x10000), n);
    return 0;
}
"""
MAIN = r'''
int main() {
    rothkoMapLabLog();
    ROTHKO_MARK("UFSIN!");
    rothkoTrace35("VMSTART", 43, 38, 0);
    rothkoTrace35("VARVOL", 3, 15, 1);
    rothkoTrace35("VARMNT", 2, 12, 0);
    rothkoTrace35("VARPATH", 0, 2, 13);
    rothkoTrace35("RAMVAR", 4, 2, 0);
    assert(!native_aks_state_enabled());
    rothkoTrace35("RAMVAR", 8, 1, 197);
    rothkoTrace35("RAMVAR", 8, 0, 196);
    rothkoTrace35("RAMVAR", 7, 0, 197);
    rothkoTrace35("RAMVAR", 8, 0, 31);
    assert(!native_aks_state_enabled());
    rothkoTrace35("RAMVAR", 8, 0, 32);
    assert(!native_aks_state_enabled());
    rothkoTrace35("RAMVAR", 8, 0, 197);
    assert(native_aks_state_enabled());
    for (unsigned i=0; i<80; ++i) rothkoTrace35("AKSSTATE", 3, 7, 0);
    for (unsigned i=0; i<50; ++i) rothkoTrace35("MKICK", 1, 0, 1);
    rothkoTrace35("MREFRESH", 3, 64, 60);
    rothkoTrace35("MSTACK", (65ULL<<32) | 7, 1072, 1ULL<<32);
    rothkoTrace35("MFRAME", 7, 0, 0x192120000);
    rothkoTrace35("MSTACK", (65ULL<<32) | 8, 334, 14);
    for (unsigned i=0; i<400; ++i) rothkoTrace35("MFRAME", 9, i, 0x180103004);
    rothkoIORequest("backboardd", "IOFIND", "NativeLegacyDisplay", 0, 0);
    rothkoTrace35("AKSPID", 65, 2, 0);
    for (unsigned i=0; i<60; ++i)
        rothkoTrace35("MSEND", 65, 22, (28ULL<<48) | (5ULL<<40) | (5ULL<<32) | 0xffffffff);
    rothkoTrace35("MOBILE", 12, 1, 0);
    rothkoTrace35("CPUDISP", 1, 0, 136);
    rothkoTrace35("CPUDISP", 4, 1, 1);
    rothkoIORequest("backboardd", "IOITER", "IOAcceleratorES", 0, 1);
    rothkoIORequest("backboardd", "IOFIND", "IOSurfaceAccelerator", 0, 0xe00002f0);
    rothkoTrace35("MCLIENT", 65, 0, 0);
    rothkoTrace35("MSWAP", 65, 0, 0x42475241);
    rothkoTrace35("APPATTR", 65, 68, 0);
    rothkoTrace35("APPFAULT", 65, 2, 0x1234000);
    rothkoTrace35("FTHID", 1, 208, 1);
    rothkoTrace35("FTRX", 2, 0, 33);
    rothkoTrace35("FTHEAD", 3, 0xa55f00350000a54cULL, 0x0000021bffff5ab3ULL);
    rothkoTrace35("FTGRID", 3, 1109, 285);
    rothkoTrace35("FTSEND", 2, 0, 81);
#if defined(ROTHKO_LAB_DAMAGE)
    rothkoTrace35("FTSEND", 1, 0, 81);
    rothkoTrace35("FTSEND", 0, 1, 81);
    assert(!rothkoTouchDown());
    rothkoTrace35("FTSEND", 0, 0, 81);
    assert(rothkoTouchDown()==1234);
    rothkoTrace35("MTOUCH",(82ULL<<16)|259,rothkoTouchDown(),(123ULL<<32)|8234);
#endif
    rothkoHex32("UOC", 15);
    rothkoHex32("SEL", 0x487d9);
    rothkoHex32("TUR", 0x2900);
    rothkoHex32("TUC", 0xf);
    rothkoHex32("TUF", 0x102);
    rothkoHex32("TUA", 0x2900);
    rothkoTrace35("UTPEND", 0, 0, 800);
    rothkoTrace35("UTPREG", 1, 15, 1);
    rothkoTrace35("TURUA", 1, 0x2900, 0);
    rothkoTrace35("UFSERR", 1234, 0x487d9, (1ULL<<56) | (2ULL<<32) | 5);
    rothkoTrace35("VRERR", 1234, 0x487da, (1ULL<<56) | (9ULL<<32) | 5);
    rothkoTrace35("BIOERR", 1234, 0x487d9, (1ULL<<56) | (4ULL<<32) | 0xe00002bc);
    rothkoTrace35("VMERR", (65ULL<<32) | 1234, 0x23fbc2, (255ULL<<56) | (769ULL<<32) | 10);
    rothkoTrace35("VARPAGES", 65536, 31400, 131072);
    rothkoTrace35("NOSPACE", (129ULL << 32) | 136, 4, 105000000);
    rothkoTrace35("ACTWAIT", (129ULL << 32) | 112, 48, (47 << 16) | (2 << 8) | 1);
    rothkoTrace35("ACTFRAME", 48, 0, 0x12340);
    rothkoTrace35("KLOCK", 3, 5, 12);
    rothkoTrace35("KVNODE", 3, 8, 2);
    rothkoTrace35("KFRAME", 3, 1, 0x12340);
    rothkoTrace35("FTSCAN", 500, 2, 2);
    unsigned copy = rothkoTrace35("BLKCALL", 0xfffffff00b406df4ULL, 3, 0);
    assert(copy == 1);
    rothkoTrace35("BLKDONE", copy, 1, 0);
    rothkoTrace35("SETWAIT", (208ULL << 32) | 252, 35, (47 << 16) | (2 << 8) | 1);
    rothkoTrace35("SETFRAME", 35, 0, 0x190000124ULL);
    rothkoTrace35("FTVOLT", 0, 12, 13);
    rothkoTrace35("FTSTART", 3, 8738, 17);
    rothkoTrace35("MBOX", 1, (400ULL<<48)|(2600ULL<<32)|(820<<16)|2670, 7200);
    rothkoTrace35("FTID", 0, 54, 131);
    rothkoTrace35("MQUEUE", 1, 1, 0);
    rothkoTrace35("MCPY", 3, (100ULL<<32)|400, 50);
    rothkoTrace35("MTAIL", 3, 820, 4);
    rothkoTrace35("MREAD", 1, 200, 0);
    for (unsigned i = 0; i <= 16512; ++i)
        assert(rothkoSampleCommit(i) == ((i >= 1 && i <= 48) ||
                                        (i >= 128 && i <= 16384 && i % 128 == 0)));
    rothkoTrace35("MCOMMIT", 1, 200, 5);
    rothkoTrace35("MCOMMIT", 49, 201, 5);
    rothkoTrace35("MCOMMIT", 128, 202, 5);
    rothkoTrace35("MCOMMIT", 16512, 203, 5);
    rothkoTrace35("APPMAP", 65, 0x0c0804ff00bb44ffULL, 0x307);
    rothkoTrace35("APPSTART", 20, 210, 372);
    rothkoTrace35("CHILD", 210, 9, (10ULL << 32) | 0x8badf00d);
    rothkoTrace35("SLIDE", 0x90000, 0x120000, 83);
    rothkoTrace35("SLIDE", 0xa0000, 0x120000, 83);
    for (unsigned n = 1; n <= 32769; ++n) {
        unsigned ticket = rothkoTrace35("CALL", 153, 0, 0);
        assert(ticket == n);
        rothkoTrace35("RETURN", ticket, 153, 0);
        ticket = rothkoTrace35("FAULT", ~0ULL, ~0ULL, ~0ULL);
        if (ticket) rothkoTrace35("RESULT", ticket, 0, 0);
    }
    rothkoLookupClass("/private/var/db/com.apple.xpc.launchd/config");
    rothkoLookupClass("/various/private");
    rothkoCacheRead("dyld_shared_cache_arm64e.81", 0, 10);
    rothkoCacheRead("dyld_shared_cache_arm64e.01", 5, 0);
    rothkoCacheRead("dyld_shared_cache_arm64e.25.dylddata", 0, 4096);
    rothkoCacheRead("dyld_shared_cache_arm64e.25.dylddata", 0, 4096);
    rothkoCacheRead("dyld_shared_cache_arm64e.80.dyldreadonly", 0, 4096);
    rothkoCacheRead("dyld_shared_cache_arm64e.81.dyldlinkedit", 0, 4096);
    rothkoCacheRead("dyld_shared_cache_arm64e.27", 0, 16384);
    assert(!regs[2]);
    regs[0] = 1;
    rothkoCacheRead("dyld_shared_cache_arm64e.28", 0, 16384);
    assert(regs[2] == 0x1971 && regs[0] == 1 && regs[1] == 0xf808);
    regs[2] = 0;
    rothkoCacheRead("dyld_shared_cache_arm64e.28", 0, 16384);
    rothkoCacheRead("dyld_shared_cache_arm64e.29", 1, 16384);
    rothkoTrace35("SPAWN", 9, rothkoJobId("/usr/libexec/logd"), 0);
    rothkoTrace35("SPRING", 29, 1, 372);
    rothkoTrace35("BACKBOARD", 61, 8, 375);
    rothkoTrace35("EXEC", 9, rothkoJobId("/usr/libexec/logd"), 0);
    rothkoTrace35("SPAWN", 10, rothkoJobId("/private/hidden"), 2);
    rothkoTrace35("LIVE", (7 << 8) | 4, 40, (3ULL << 48) | (2ULL << 32) | (1 << 16) | 2);
    rothkoTrace35("LIVE", (260 << 8) | 20, 151, 0xffffULL << 48);
    rothkoTrace35("LIVE", (2 << 8) | 2, 35, 0xffffULL << 48);
    rothkoTrace35("APPCALL", 40, 250, (375ULL << 32) | 0xffffffff);
    rothkoIORequest("SpringBoard", "IOFIND", "IOMobileFramebuffer", 0, 0xe00002f0);
    rothkoIORequest("backboardd", "IOITER", "private-name", 0, 1);
    rothkoIORequest("WindowServer", "IONOTIFY", nullptr, 2, 1);
    rothkoIORequest("other", "IOOPEN", "IOSurfaceRoot", 123, 0);
    rothkoIORequest("rothko-mali-smok", "IOOPEN", "RothkoMaliCsfService", 0, 0);
    rothkoIORequest("rothko-mali-smoke", "IOFIND", "IOSurfaceRoot", 0, 0);
    rothkoIORequest("rothko-mali-smok", "IOOPEN", "IOSurfaceRoot", 3, 0xe00002c1);
    rothkoIORequest("rothko-mali-smoke", "IOMETHOD", "IOSurfaceRootUserClient", 7, 0xe00002c2);
    rothkoIORequest("rothko-mali-smoke", "IOPROP", "IOSurfaceRoot", 7, 1);
    rothkoIORequest("rothko-mali-smoke", "IOOPEN", "other", 0, 0);
    rothkoIORequest("rothko-mali-smoke", "IOOPEN", nullptr, 0, 0);
    for (unsigned i = 0; i < 25; ++i)
        rothkoIORequest("rothko-mali-smoke", "IOMETHOD", "IOSurfaceUserClient", 9, 0);
    for (unsigned i = 0; i < 60; ++i)
        rothkoIORequest("backboardd", "IOMETHOD", "IOSurfaceRootUserClient", 7, 0);
    for (unsigned i = 0; i < 64; ++i)
        rothkoIORequest("backboardd", "IOMETHOD", "IOMobileFramebufferUserClient", 82, 0);
    rothkoIORequest("backboardd", "IOMETHOD", "IOMobileFramebufferUserClient", 82, 0xe00002c2);
    rothkoIORequest("backboardd", "IOMETHOD", "IOMobileFramebufferUserClient", 5, 0);
    const uintptr_t quartz = 0x1842d4000ULL + 0x10000;
    framePCs[2] = quartz + 0x94354;
    framePCs[3] = quartz + 0x32154;
    framePCs[4] = quartz + 0xa348;
    framePCs[5] = quartz + 0x9420;
    uintptr_t object = 0x20000, vt = 0xae000001e2277d98ULL, state = 0x30000;
    memcpy(stackData + 0x70, &object, 8);
    memcpy(mockDisplay, &vt, 8);
    memcpy(mockDisplay + 0x3a0, &state, 8);
    mockDisplay[0x2c3] = 0x10;
    mockDisplay[0x75e0] = 1;
    stackData[0x130] = 247;
    stackData[0x1a8] = 7;
    stackData[0x11c] = 1;
    stackData[0x660] = 0xf7; // bit 1 only, with unrelated bits set
    rothko_render_sample(framePCs, 6, 1); // mismatched caller
    memcpy(stackData + 0x5438, &framePCs[4], 8);
    rothko_render_sample(framePCs, 6, 2);
    mockDisplay[0] ^= 1; // reject a different vtable
    stackData[0x660] = 8;
    rothko_render_sample(framePCs, 6, 5);
    nextFrame += 16;
    rothko_render_sample(framePCs, 6, 3); // copyin fails
    nextFrame -= 16;
    framePCs[5]++;
    rothko_render_sample(framePCs, 6, 4); // different stack
    mockDisplay[0] ^= 1;
    mockPower[4] = 0;
    framePCs[1] = quartz + 0x2df28;
    framePCs[2] = quartz + 0x37c6c;
    framePCs[3] = quartz + 0x2f990;
    framePCs[5]--;
    rothko_render_sample(framePCs, 6, 6);
    rothkoTrace35("MWAIT", 6, 0x80000003, 0);
    framePCs[3] = 0x22cdb943cULL;
    framePCs[4] = quartz + 0x50530;
    framePCs[5] = quartz + 0x2e9ec;
    framePCs[6] = quartz + 0xa348;
    framePCs[7] = quartz + 0x9420;
    devMode = false;
    rothko_context_arm(framePCs, 8, 1, 65);
    assert(!th.machine.DebugData);
    devMode = true;
    arm_debug_state_t other = {};
    th.machine.DebugData = &other;
    rothko_context_arm(framePCs, 8, 2, 65);
    assert(th.machine.DebugData == &other);
    th.machine.DebugData = nullptr;
    rothko_context_arm(framePCs, 8, 64, 65);
    assert(th.machine.DebugData);
    context[0x10] = 37;
    context[0xec] = 29;
    context[0x118] = 1;
    mockDisplay[0x761d] = 0x40;
    stackData[0x170] = 8;
    stackData[0xf5] = 1;
    arm_saved_state_t cpu = {};
    cpu.regs[21] = 0x40000;
    cpu.regs[0] = object;
    cpu.regs[1] = cpu.regs[20] = 0x10520;
    assert(!rothko_context_hit(&cpu));
    const unsigned path[] = {0x5eb40, 0x5f1ac, 0x5f1b0, 0x5f548, 0x5f8c8, 0x5f948,
                             0x5eb40, 0x5f1ac, 0x5f1b0, 0x5f548, 0x5f8c8, 0x5f8f4, 0x5fb80, 0x74d80};
    cpu.regs[26] = 1;
    for (unsigned off : path) {
        cpu.pc = quartz + off;
        assert(rothko_context_hit(&cpu));
        assert(cpu.pc == quartz + off);
        assert(!rothko_context_hit(&cpu));
    }
    assert(!th.machine.DebugData);
    rothko_context_arm(framePCs, 8, 512, 65);
    const unsigned skip[] = {0x5eb40, 0x5f1ac, 0x5f1b0, 0x5f548, 0x5f550, 0x5fabc, 0x74d80};
    cpu.regs[26] = 0;
    for (unsigned off : skip) {
        cpu.pc = quartz + off;
        assert(rothko_context_hit(&cpu));
    }
    assert(!th.machine.DebugData);
    sb_wait.tid = 65;
    ls_wait.tid = 66;
    rothko_sb_receive(47, 1);
    assert(!sb_wait.calls && !ls_wait.calls);
    rothko_sb_receive(47, 3);
    rothko_receive_report(&sb_wait, 29, 52, 67, 2);
    rothko_receive_report(&sb_wait, 29, 52, 65, 1);
    rothko_receive_report(&sb_wait, 29, 57, 65, 2);
    rothko_receive_report(&sb_wait, 29, 62, 65, 2);
    mockTid = 66;
    rothko_sb_receive(47, 2);
    rothko_receive_report(&ls_wait, 114, 62, 65, 2);
    rothko_receive_report(&ls_wait, 114, 62, 66, 1);
    rothko_receive_report(&ls_wait, 114, 67, 66, 2);
    rothko_receive_report(&ls_wait, 114, 72, 66, 2);
    assert(sb_wait.calls == 1 && ls_wait.calls == 1);
    mockTid = 65;
    assert(rothkoJobId("/Applications/Setup.app/Setup") == 3014272336u);
    assert(!rothkoJobId("/Applications/Setup.app/SetupOther"));
    rothkoTrace35("MSLIMIT", 8192, 8192, 32768);
    rothkoIORequest("SpringBoard", "MSABI", nullptr, 40, 1);
    rothkoIORequest("backboardd", "MSABI", nullptr, 40, 1);
    rothkoIORequest("backboardd", "MSABI", nullptr, 32, 0);
    rothkoIORequest("backboardd", "IOOPEN", "IOSurfaceRoot", 3, 0);
    rothkoIORequest("backboardd", "IOPATH", "IODeviceTree:/arm-io", 0, 1);
    rothkoIORequest("backboardd", "IOPATH", "private-path", 0, 1);
    rothkoIORequest("SpringBoard", "IOPROP", "dot-pitch", 0, 0);
    rothkoIORequest("backboardd", "IOPROP", "TimingElements", 0, 1);
    rothkoIORequest("backboardd", "IOPROP", "ColorElements", 0, 1);
    rothkoTrace35("MBLOCK", 12, 1, 0);
    for (unsigned i = 0; i < 40; ++i)
        rothkoTrace35("MBLOCK", 79, 64, 0xe00002c7);
    rothkoTrace35("APPEXEC",14,0,120);
    rothkoTrace35("APPEXEC",15,0,121);
    rothkoTrace35("APPEXEC",16,0,122);
    for (unsigned i=0; i<20; ++i) rothkoTrace35("LSRENAME",1,120,1ULL<<32);
    rothkoTrace35("LSRENAME",2,120,(2ULL<<32)|13);
    rothkoTrace35("LSRENAME",3,120,0);
    for (unsigned i=0; i<8; ++i) rothkoTrace35("APPLOOK",24,120,0);
    rothkoTrace35("APPLOOK",17,120,2);
    for (unsigned i=25; i<=32; ++i) rothkoTrace35("APPLOOK",i,120,0);
    rothkoTrace35("APPLOOK",33,120,0);
    rothkoTrace35("APPTRAP", 29, 0x190000120, 0x191112220);
    rothkoTrace35("APPESR", 29, 1, 0xf2000001);
    rothkoTrace35("APPSTACK", 29, 1, 0);
    rothkoTrace35("APPFRAME", 29, 0, 0x190000120);
    for (unsigned pid=301; pid<=304; ++pid) {
        rothkoTrace35("APPTRAP", pid, 0x190000120, 0x191112220);
        rothkoTrace35("APPESR", pid, 23, 0xf2000001);
        rothkoTrace35("APPSTACK", pid, 16, 0);
        for (unsigned i=0; i<16; ++i)
            rothkoTrace35("APPFRAME", pid, i, 0x190000120 + i*4);
    }
    rothkoTrace35("REGISTRY", 731, 36, 0x6080);
    rothkoTrace35("SERVICES", 731, 65534, 24576);
    rothkoTrace35("CPUS", 0, 0, 1);
    rothkoTrace35("CHILD", 9, 11, (2ULL << 32) | 11);
    rothkoEventReturn(1, 2);
    assert(!regs[2]);
    now += 121000000000ULL;
    rothkoCacheRead("dyld_shared_cache_arm64e.30", 0, 16384);
    assert(!regs[2]);
    // Simulate a last header in the original 120-second cache window.
    now -= 2000000000ULL;
    rothkoCacheRead("dyld_shared_cache_arm64e.81.dyldlinkedit", 0, 16384);
    assert(regs[2] == 0x1971);
    regs[2] = 0;
    now += 10000000000ULL;
    rothkoEventReturn(2, 0);
    assert(!regs[2]);
    for (unsigned n = 0; n < 3; ++n) {
        if (n == 0) rothkoSpawnProgress(3);
        else rothkoEventReturn(3+n, 1);
        assert(regs[2] == 0x1971 && regs[0] == 1 && regs[1] == 0xf808);
        regs[2] = 0;
        rothkoEventReturn(6+n, 1);
        assert(!regs[2]);
        now += 10000000000ULL;
    }
    rothkoEventReturn(9, 1);
    assert(!regs[2]);
    rothkoCacheStep(0, 97);
    rothkoTrace35("REGION", 82, 250, 0);
    rothkoProgress(32768);
    for (unsigned i=0; i<100; ++i) rothkoTrace35("INIT", i, 0, 0);
    // The generic budget is exhausted. Saturate the Mali budget separately.
    rothkoTrace35("MALISVC", 1, 11, 1);
    for (unsigned i = 1; i <= 8; ++i) {
        rothkoTrace35("MLIVE", 1, 1, 168);
        rothkoTrace35("MENTRY", i, 1, 1);
        rothkoTrace35("MPOST", i, 1, 2);
        rothkoTrace35("MRUN", i, 3, 4);
        rothkoTrace35("MLIVECMP", 0, i, 0);
        rothkoTrace35("MRETURN", i, 5, 6);
    }
    for (unsigned i = 0; i < 90; ++i) rothkoTrace35("MLIVE", 5, 7, 100);
    for (unsigned i = 0; i < 6; ++i) {
        rothkoTrace35("MALICLOSE", 0, 8, 8);
        rothkoTrace35("MSYNCMAP", 2, 3, 2);
    }
    const char *kinds[] = {"REASON", "BREAK", "FAIL"}; for (auto k : kinds) rothkoTrace35(k, 2, 3, 4);
    rothkoTrace35("CONTEXT", 0x92000004, 0x100000001ULL, 0x100000008ULL);
    rothkoTrace35("KSTATE", 0x1234, 0x5678, 0x96000004);
    rothkoTrace35("SIGNAL", 2856, 328, 0);
    rothkoTrace35("FRAME", 2856, 2, 0x180001234ULL);
    rothkoTrace35("MEMORY", 2856, 384ULL << 20, 1234);
    rothkoPmsgStage("K70PAN", "test %d");
    assert(page[1] == page[2] && page[1] < kConsoleCap);
    fwrite(page+3, 1, page[1], stdout);
}
'''


RESET = r'''
#include <string.h>
static uint8_t ctl[32] = {'_', 'b', 0, 0, 'B','C','A','B', 1, 2, 0, 0, 0x9e, 0, 0x5f, 0};
static void boot(unsigned remaining) {
    regs[0] = 125; regs[1] = 51200; requests = 0;
    gHeader = nullptr; gInited = armedTries = priorTries = sealed = observedTries = 0;
    cacheWdt = nullptr;
    ctl[14] = (remaining << 4) | 15;
    rothkoMapLabLog();
    ROTHKO_MARK("UFSIN!");
    rothkoObserveSlot(ctl);
    assert(regs[0] == 125 && regs[1] == 51200 && !regs[2] && !regs[3] && !regs[4]);
}
int main() {
    page[0] = 0;
    boot(5);
    assert(timedPilot() && !armedTries && !gHeader && ringState == 2);
    regs[1] = 1;
    assert(!timedPilot());
    regs[1] = 51200;
    finishSample();
    assert(!requests && !page[0] && !page[1] && !page[2]);
    boot(4);
    assert(!timedPilot() && !requests && !page[0]);
    page[0] = 0x43474244;
    page[1] = 4; page[2] = sizeof(page) - 12;
    boot(5);
    assert(rothkoUsbPilot() && !timedPilot() && ringState == 3 && !gHeader && !armedTries);
    assert(!requests && page[1] == 4 && page[2] == sizeof(page) - 12);
    boot(4);
    assert(!rothkoUsbPilot() && !armedTries && !requests);
    page[1] = page[2] = 0;
    unsigned fields[] = {1,4,8,9,12,13,15};
    for (unsigned idx : fields) {
        ctl[idx] ^= 128;
        boot(5);
        assert(!armedTries && !requests && !rothkoUsbPilot());
        ctl[idx] ^= 128;
        page[1] = page[2] = 0;
    }
    boot(5);
    assert(armedTries == 5 && !requests && rothkoUsbPilot() && !ringState);
    rothkoTrace35("CLEAN", 0, 1, 0);
    assert(!requests);
    regs[1] = 0;
    rothkoPmsgStage("K70PAN", "test");
    assert(!requests);
    regs[1] = 51200;
    rothkoTrace35("CLEAN", 6, 0, 1);
    assert(requests == 1 && frozen());
    auto end = page[1];
    gBusy = 1;
    rothkoPmsgStage("K70PAN", "forced during checksum");
    gBusy = 0;
    rothkoLastCall(9216, 368, 0);
    finalHeader = 1;
    now = 18000000000ULL;
    rothkoSpawnProgress(9217);
    assert(!regs[2] && page[1] == end && page[2] == end);
    static uint32_t original[sizeof(page)/4];
    memcpy(original, page, sizeof(page));
    for (int tries = 5; tries >= 0; --tries) {
        boot(tries);
        assert(requests == (tries < 5 ? 1 : 0));
        rothkoPmsgStage("K70PAN", "retry");
        assert(!memcmp(original, page, sizeof(page)));
    }
    page[8] ^= 1;
    boot(2);
    assert(!requests && !gHeader);
    page[8] ^= 1;
    --page[1]; --page[2];
    boot(2);
    assert(!requests && !gHeader);
    page[1] = page[2] = 0;
    boot(4);
#ifdef ROTHKO_GRAPHICS_SECONDS
    assert(rothkoWindow() == 20);
    assert(rothkoMaliWindow() == 0);
    rothkoTrace35("WINDOW", 20, 4096, 0);
    rothkoTrace35("RETURN", 8192, 375, 0);
    assert(!requests);
    rothkoTrace35("WINDOW", 20, 15000, 1);
#else
    rothkoTrace35("RETURN", 8192, 375, 0);
#endif
    assert(requests == 1);
    page[1] = page[2] = 0;
    boot(5);
    rothkoPmsgStage("K70PAN", "terminal");
    assert(requests == 1);
    fwrite(page+3, 1, page[1], stdout);
}
'''


LONG_WINDOW = r"""
int main() {
    regs[0] = 125; regs[1] = 51200; cacheWdt = regs;
    assert(rothkoWindow() == ROTHKO_GRAPHICS_SECONDS);
#ifdef ROTHKO_LAB_MALI_LIVE
    assert(rothkoMaliWindow() == ROTHKO_GRAPHICS_SECONDS);
#else
    assert(rothkoMaliWindow() == 0);
#endif
#if ROTHKO_GRAPHICS_SECONDS > 300
    static_assert(denseCalls == 512);
#endif
    rothkoMapLabLog();
    ROTHKO_MARK("UFSIN!");
    auto key = rothkoLsPath("/private/var/mobile/Library/Caches/private-name");
    assert(key == rothkoLsPath("/var/mobile/Library/Caches/private-name"));
    assert((key >> 16) == 1 && rothkoLsPath("/various") == (16u << 16));
    for (unsigned i = 1; i <= 10; ++i) {
        rothkoLsEvent(118, 1, 169, i, 0);
        rothkoLsEvent(118, 2, 169, i, 13);
        rothkoLsEvent(118, 3, key, 0, 2);
    }
    unsigned offsets[20] = {0x1234, 0x89abcdef};
    rothkoLsSignal(119, 0, 7, offsets, 0);
    rothkoLsSignal(118, 1, 4, offsets, 21);
    offsets[0] = 0;
    rothkoLsSignal(118, 8, 1, offsets, 2);
    rothkoLsEvent(118, 5, 1, 0, 0);
    rothkoTrace35("SPAWNLIM", (118ULL << 32) | 256, (7ULL << 32) | 1, (128ULL << 32) | 256);
    rothkoTrace35("APPSTART", 19, 118, 372);
    rothkoTrace35("LSEXIT", 118, 2, 0x100000009ULL);
    rothkoTrace35("LSFLAGS", 118, 0x1004001, 1);
    rothkoTrace35("LSFLAGS", 119, 1, 0xffffffffU);
    rothkoLsEvent(118, 6, 0, 0, 0);
    rothkoLsEvent(119, 6, 0, 0, 0);
    auto catalog = rothkoLsPath("/System/Library/CoreServices/com.apple.launchservices.lsd.csdb");
    auto lsdDir = rothkoLsPath("/private/var/db/lsd");
    auto store = rothkoLsPath("/var/mobile/Library/Caches/test.csstore");
    assert(catalog == 18u << 16 && lsdDir == 19u << 16 && store == 20u << 16);
    assert(rothkoLsPath("/var/db/lsd/file") == lsdDir && rothkoLsPath("/var/db/lsdx") != lsdDir);
    assert(rothkoLsPath("x") != store && rothkoLsPath("x.csstore.tmp") != store);
    rothkoLsEvent(119, 3, catalog, 1, 0);
    rothkoLsEvent(119, 3, lsdDir, 0, 0);
    rothkoLsEvent(119, 3, store, 0, 2);
    rothkoLsPath("/Applications/A.app/Info.plist");
    rothkoLsPath("/Applications/A.app/PlugIns/X.app/Info.plist");
    rothkoLsPath("/Applications/B.app");
    rothkoLsPath("/Applications/B.appx/Info.plist");
    rothkoLsPath("/ApplicationsX/D.app");
    rothkoLsEvent(119, 7, 110, 0, 0);
    rothkoTrace35("EFIRUN", 0x48a00000, 485ULL << 20, 462ULL << 20);
    rothkoTrace35("EFISPAN", 0x16d004000ULL, 2560ULL << 20, 1);
    rothkoTrace35("EFIHOLE", 0, 0x1be000000ULL, 64ULL << 20);
    rothkoTrace35("RAMDIR2", 197, 14580, 128);
    rothkoTrace35("SMPRESET", 2, 4, 256);
    rothkoTrace35("SMPRESET", 2, 25, 256);
    rothkoTrace35("SMPSTEP", 7, 0, 0);
    rothkoTrace35("SMPIRQ", 256, 42, 5);
    rothkoTrace35("SMPBOOT", 1, 72, 8);
    rothkoTrace35("SMALLIO", 8192, 4096, 10000);
    rothkoTrace35("PIDSLOW", (77ULL << 32) | 375, 300000, 500000);
    rothkoTrace35("PIDRET", 77, 0, 1);
    rothkoTrace35("SMPTICK", (91ULL << 32) | 0x08070700, (13ULL << 35) | (5ULL << 32) | 0xfffffff0ULL, 0);
    rothkoTrace35("SMPCORE", (91ULL << 32) | 0x08070700, 112, 13);
    rothkoTrace35("SMPHAND", 0x70219, (0x700ULL << 32) | 0x700, 1ULL << 32);
    rothkoTrace35("LSFOOT", (119ULL << 32) | 62, 12345678, (16ULL << 32) | 10);
    rothkoTrace35("LSHIWAT", 119, 18000000, 16ULL << 20);
    rothkoTrace35("LSBAND", (119ULL << 32) | 10, (16ULL << 32) | 0xffffffff, 12345);
    rothkoTrace35("LSPRESS", 119, 13500, 4096);
    rothkoTrace35("LSWORK", (119ULL << 32) | 512, 220, 1ULL << 32);
    rothkoTrace35("LSWPC", (119ULL << 32) | 512, 0, 0x190000024ULL);
    fwrite(page+3, 1, page[1], stdout);
#if ROTHKO_GRAPHICS_SECONDS > 300
    for (unsigned i = 0; i < 2850; ++i) rothkoTrace35("CENSUS", i, 0, 0);
    unsigned before = page[1];
    rothkoTrace35("LIVE", (417u << 8) | 19, 111, 0);
    assert(before == page[1]);
    for (unsigned i = 0; i < 96; ++i) rothkoTrace35("LIVE", (417u << 8) | 20, 239, 0);
    assert(page[1] > before);
    before = page[1];
    rothkoTrace35("LIVE", (420u << 8) | 20, 239, 0);
    assert(page[1] == before);
    for (unsigned i = 0; i < 768; ++i) rothkoTrace35("KEVENT", i, 1, 0);
    for (unsigned i = 0; i < 96; ++i) rothkoTrace35("FTSEND", i & 1, 0, 10);
    before = page[1];
    rothkoTrace35("KEVENT", 769, 1, 0);
    rothkoTrace35("FTSEND", 0, 0, 10);
    assert(page[1] == before);
    for (unsigned i = 0; i <= 10000; i += 500) {
        before = page[1];
        rothkoTrace35("FTSCAN", i, i / 2, i / 4);
        assert(page[1] > before);
    }
    before = page[1];
    rothkoTrace35("FTSCAN", 10500, 0, 0);
    assert(page[1] == before);
#endif
    finalHeader = now / 1000;
    armedTries = 5;
    const unsigned cap = ROTHKO_GRAPHICS_SECONDS == 420 ? 42 : ROTHKO_GRAPHICS_SECONDS == 301 ? 31 :
                         ROTHKO_GRAPHICS_SECONDS > 210 ? 30 : ROTHKO_GRAPHICS_SECONDS > 110 ? 20 : ROTHKO_GRAPHICS_SECONDS > 55 ? 10 : 7;
    for (unsigned i = 0; i <= cap; ++i) {
        now += 10000000000ULL;
        rothkoEventReturn(i + 1, 0);
        assert(!regs[2]);
        if (i == 3) {
            armedTries = 4;
            rothkoEventReturn(i + 1, 1);
            assert(!regs[2]);
            armedTries = 5;
            regs[1] = 1;
            rothkoEventReturn(i + 1, 1);
            assert(!regs[2]);
            regs[1] = 51200;
        }
#if ROTHKO_GRAPHICS_SECONDS > 300
        before = page[1];
#endif
#if defined(ROTHKO_SPARSE_VAR) || defined(ROTHKO_DEDICATED_DATA)
        if (i == 1 || i == 6) {
            calls = 15782;
            const auto start = page[1];
            rothkoTrace35("SYSIO", i == 1 ? 81920 : 229376, 1500000, 38000000);
            assert(regs[2] == (i == 1 ? 0x1971 : 0));
            fwrite(reinterpret_cast<unsigned char *>(page+3)+start, 1, page[1]-start, stdout);
            regs[2] = 0;
        }
#endif
        rothkoEventReturn(i + 1, 1);
#if defined(ROTHKO_SPARSE_VAR) || defined(ROTHKO_DEDICATED_DATA)
        if (i == 1) { assert(!regs[2]); continue; }
#endif
        assert(regs[2] == (i < cap ? 0x1971 : 0));
#if ROTHKO_GRAPHICS_SECONDS > 300
        assert((page[1] > before) == (i < cap));
#endif
        regs[2] = 0;
    }
}
"""


def spawn_test(compiler, folder):
    """Compile the actual copyin branch against a native-layout fixture."""
    patch = (ROOT / "patches/xnu/ios27/0019-spawn-limits.patch").read_text()
    branch = patch[patch.index("+\t\t\tif (is_64"):patch.index("\n@@", patch.index("if (is_64"))]
    branch = "\n".join(line[1:] for line in branch.splitlines() if not line.startswith("+#"))
    source = folder / "spawn.c"
    source.write_text(r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
struct _posix_spawnattr {
    uint8_t prefix[0xac];
    uint32_t psa_crash_count, psa_throttle_timeout;
    uint32_t psa_kqworkloop_soft_limit, psa_kqworkloop_hard_limit, psa_conclave_mem_limit;
    void *psa_ports;
};
static unsigned copied;
static int copyin(const void *from, void *to, size_t len) {
    if (!from) return 14;
    memcpy(to, from, len);
    copied += len;
    return 0;
}
static int run(int is_64, unsigned size, const void *src, struct _posix_spawnattr *dst) {
    struct { unsigned attr_size; const void *attrp; } px_args = {size, src};
    struct _posix_spawnattr px_sa = {0};
    size_t px_sa_offset = offsetof(struct _posix_spawnattr, psa_ports);
    int error = 0;
    copied = 0;
""" + branch + r"""
    *dst = px_sa;
bad:
    return error;
}
int main(void) {
    uint32_t wire[64];
    memset(wire, 0xa5, sizeof(wire));
    wire[0xb4/4] = 7;
    wire[0xb8/4] = 1;
    wire[0xbc/4] = 128;
    wire[0xc0/4] = 256;
    wire[0xc4/4] = 512;
    struct _posix_spawnattr result;
    assert(!run(1, 256, wire, &result));
    assert(copied == 0xc8 && !result.psa_ports && !memcmp(&result, wire, 0xac));
    assert(result.psa_crash_count == 7 && result.psa_throttle_timeout == 1);
    assert(result.psa_kqworkloop_soft_limit == 128 && result.psa_kqworkloop_hard_limit == 256);
    assert(result.psa_conclave_mem_limit == 512);
    assert(!run(1, 248, wire, &result) && copied == 0xc0 && !memcmp(&result, wire, 0xc0));
    assert(!run(0, 256, wire, &result) && copied == 0xc0 && !memcmp(&result, wire, 0xc0));
    assert(run(1, 256, NULL, &result) == 14);
}
""")
    exe = folder / "spawn.exe"
    subprocess.run([*compiler, "-std=c11", source, "-o", exe], check=True)
    subprocess.run([exe], check=True)


def icon_test(compiler, folder):
    patch = ROOT / "patches/xnu/ios27/0068-rothko-icon-size.patch"
    candidate, hook = ("\n".join(line[1:] for line in part.splitlines()
                                  if line.startswith("+") and not line.startswith("+++"))
                       for part in patch.read_text().split("diff --git ")[1:])
    source = folder / "icon.c"
    source.write_text(r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
struct proc { char p_comm[17]; };
typedef struct proc *proc_t;
static struct proc p = {"Preferences"};
static proc_t current_proc(void) { return &p; }
static unsigned active, hits;
unsigned rothkoResidentPolling(void) { return active; }
void rothkoIconSize(uint64_t w, uint64_t h) { assert(w == 11 && h == 22); ++hits; }
typedef struct { uint64_t pc, lr, x[22]; } state_t;
typedef struct {
    state_t ss;
    struct { struct { struct { uint64_t q[10]; } v; } ns_64; } ns;
    unsigned sane;
} arm_context_t;
#define TEST_CONTEXT64_SANITY(c) ((c)->sane)
#define get_saved_state_pc(s) ((s)->pc)
#define get_saved_state_lr(s) ((s)->lr)
#define get_saved_state_reg(s,i) ((s)->x[i])
""" + candidate + r"""
static void observe(const state_t *state, uint64_t esr) {
""" + hook + r"""
}
int main(void) {
    arm_context_t c = {0};
    c.ss.pc = 0x155eec; c.ss.lr = c.ss.pc - 0x90; c.ss.x[19] = 1;
    c.ns.ns_64.v.q[8] = 11; c.ns.ns_64.v.q[9] = 22;
    const uint64_t esr = 0xf2000001ULL;
    observe(&c.ss, esr);
    active = 1;
    observe(&c.ss, esr);
    c.sane = 1;
    observe(&c.ss, esr+1);
    c.ss.lr++;
    observe(&c.ss, esr);
    c.ss.lr--;
    strcpy(p.p_comm,"PreferencesX");
    observe(&c.ss, esr);
    strcpy(p.p_comm,"Preferences");
    unsigned regs[] = {0,19,20,21};
    for (unsigned i=0;i<4;++i) {
        c.ss.x[regs[i]] ^= 1; observe(&c.ss, esr); c.ss.x[regs[i]] ^= 1;
    }
    assert(!hits);
    observe(&c.ss, esr);
    assert(hits == 1);
}
""")
    exe = folder / "icon.exe"
    subprocess.run([*compiler, "-std=c11", source, "-o", exe], check=True)
    subprocess.run([exe], check=True)


def exit_test(compiler, folder):
    # Replay the actual signal/name filter from kern_exit with the startup
    # window both open and closed. The consumer is tested in resident_log.
    patch = ROOT / "patches/xnu/ios27/0067-rothko-resident-exits.patch"
    hook = "\n".join(line[1:] for line in patch.read_text().splitlines()
                     if line.startswith("+") and not line.startswith("+++"))
    source = folder / "exits.c"
    source.write_text(r"""
#include <assert.h>
#include <string.h>
enum { SIGTRAP=5, SIGBUS=10, SIGSEGV=11, OS_REASON_SIGNAL=2 };
static unsigned window, calls, last;
unsigned rothkoWindow(void) { return window; }
void rothkoResidentExit(unsigned kind) { ++calls; last = kind; }
struct reason { unsigned osr_namespace, osr_code; };
static void observe(const char *name, const struct reason *exit_reason) {
    struct proc { char p_comm[17]; } process = {{0}}, *p = &process;
    assert(strlen(name) < sizeof(p->p_comm));
    strcpy(p->p_comm, name);
""" + hook + r"""
}
int main(void) {
    struct reason signal = {OS_REASON_SIGNAL, SIGTRAP};
    window = 180;
    observe("Preferences", &signal);
    window = 0;
    observe("Preferences", 0);
    observe("PreferencesApp", &signal);
    observe("lsd", &signal);
    signal.osr_namespace = 10;
    observe("SpringBoard", &signal);
    signal.osr_namespace = OS_REASON_SIGNAL;
    signal.osr_code = 9;
    observe("backboardd", &signal);
    assert(!calls);
    signal.osr_code = SIGTRAP;
    observe("Preferences", &signal);
    assert(calls == 1 && last == 1);
    signal.osr_code = SIGBUS;
    observe("SpringBoard", &signal);
    assert(calls == 2 && last == 2);
    signal.osr_code = SIGSEGV;
    observe("backboardd", &signal);
    assert(calls == 3 && last == 2);
}
""")
    exe = folder / "exits.exe"
    subprocess.run([*compiler, "-std=c11", source, "-o", exe], check=True)
    subprocess.run([exe], check=True)


def root_ref_test(compiler, folder):
    patch = (ROOT / "patches/xnu/ios27/0074-rothko-systemos-root-ref.patch").read_text()
    first = patch.split("@@\n", 1)[1].split("diff --git", 1)[0]
    body = "\n".join(line[1:] for line in first.splitlines() if line.startswith("+"))
    source = folder / "root-ref.c"
    source.write_text(r"""
#include <assert.h>
#include <string.h>
static int fail, held, uses, mounts, logged;
static int vnode_getwithref(int root) {
    assert(root && !held && uses == 1);
    if (fail == 2) return 2;
    held++;
    return 0;
}
static int vnode_ref(int root) {
    assert(root && held == 1);
    if (fail == 3) return 3;
    uses++;
    return 0;
}
static void vnode_put(int root) { assert(root && held == 1); held--; }
static void vnode_rele(int root) { assert(root && !held && uses > 0); uses--; }
static int mount(int p, int *request, int *result) {
    assert(p && request && result && !held && uses == 2);
    mounts++;
    if (fail == 4) return 4;
    vnode_rele(1); /* kernproc cwd */
    vnode_rele(1); /* rootvnode */
    return 0;
}
static void rothkoPmsgStage(const char *k, const char *s) {
    assert(!strcmp(k, "K70ROOT") && !strcmp(s, "balanced"));
    logged++;
}
static int prepare(int err) {
    int oldroot = 1, p = 1, request = 0, result = 0;
""" + body + r"""
    return err;
}
int main(void) {
    for (fail = 0; fail <= 4; fail++) {
        uses = 1;
        held = mounts = logged = 0;
        assert(prepare(fail == 1) == fail);
        assert(!held && uses == (fail != 0));
        assert(mounts == (fail == 0 || fail == 4) && logged == (fail == 0));
    }
}
""")
    exe = folder / "root-ref.exe"
    subprocess.run([*compiler, "-std=c11", source, "-o", exe], check=True)
    subprocess.run([exe], check=True)
    print("SystemOS root references and four failure paths passed")


def run(compiler):
    # The build resolver independently pins the device patch order.
    resolver = runpy.run_path(str(ROOT / "scripts/resolve-iphone.py"))
    series = ROOT / "patches/xnu/series"
    entries = tuple("patches/xnu/" + name for name in series.read_text().splitlines()
                    if name.strip() and not name.startswith("#"))
    assert entries == resolver["DEVICE_PATCHES"] and all((ROOT / path).is_file() for path in entries)
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        root_ref_test(compiler, d)
        spawn_test(compiler, d)
        exit_test(compiler, d)
        icon_test(compiler, d)
        compiler = [*compiler, "-I", ROOT / "drivers/RothkoMaliCsf", "-I", ROOT / "drivers/RothkoRamMedia/Ufs"]
        key = d / "fixture"
        key.write_bytes(b"VROOTKEY" + bytes(384) + b"\x01\x00\x01")
        media = STAGE(d / "media", key, True, True, "trust").parent
        log = (media / "LabLog.cpp").read_text()
        log = log.replace("#include <mach/mach_types.h>", "").replace("#include <kern/clock.h>", "")
        log = log.replace('__asm__ volatile("dsb sy" ::: "memory");', '(void)0;')
        # Exercise the real field extraction without executing a privileged read on ARM hosts.
        read_tcr = '__asm__ volatile("mrs %0, tcr_el1" : "=r"(tcr));'
        guard = '#if defined(__aarch64__)\n        uint64_t tcr;'
        assert log.count(read_tcr) == log.count(guard) == 1
        log = log.replace(guard, '#if 1\n        uint64_t tcr;')
        log = log.replace(read_tcr, 'tcr = (26ULL << 16) | 21;')
        read_mair = '__asm__ volatile("mrs %0, mair_el1" : "=r"(mair));'
        assert log.count(read_mair) == 1
        log = log.replace(read_mair, 'mair = 0x0c0804ff00bb44ffULL;')
        source = media / "test.cpp"
        patch = (ROOT / "patches/xnu/ios27/0017-display-wait.patch").read_text()
        helper = patch[patch.index("+static void\n+rothko_render_sample"):patch.index("+void rothko_display_wait")]
        sample = "\n".join(line[1:] for line in helper.splitlines())
        probe = patch[patch.index("+static struct {\n+\tuint64_t tid;"):]
        probe = probe[:probe.index("\n+#endif")]
        # Only the separate reset tests enable the real graphics timer.
        sample += "\n#define rothkoWindow() 80\n" + "\n".join(line[1:] for line in probe.splitlines())
        sb = patch[patch.index("+struct rothko_receive_sample {"):patch.index("\n struct rothko_activity {")]
        sample += "\n" + "\n".join(line[1:] for line in sb.splitlines())
        sample += "\n#undef rothkoWindow\n"
        source.write_text("#define ROTHKO_MOBILE_DISPLAY 1\n" + HOST + log + RENDER + sample + MAIN)
        exe = d / "trace.exe"
        subprocess.run([*compiler, "-std=c++17", source, "-o", exe], check=True)
        data = subprocess.check_output([exe]).replace(b"\r\n", b"\n")
        lines = list(DECODE(data))
        source.write_text("#define ROTHKO_LOW_LOG 1\n#define ROTHKO_MOBILE_DISPLAY 1\n#define ROTHKO_LAB_DAMAGE 1\n"
                          + HOST + log + RENDER + sample + MAIN)
        subprocess.run([*compiler, "-std=c++17", source, "-o", exe], check=True)
        quiet = subprocess.check_output([exe]).replace(b"\r\n", b"\n")
        reduced = list(DECODE(quiet))
        assert "FTSEND event=0 result=0 presented=81 us32=1234" in reduced
        assert "MTOUCH sequence=82 sample=1 pulse=3 down_us=1234 entry_delta_us=123 end_delta_us=8234" in reduced
        for raw in (data, quiet):
            for tag in (b"MENTRY", b"MPOST", b"MRUN", b"MLIVECMP", b"MRETURN"):
                assert raw.count(b"[S]"+tag+b":") == 8
            assert raw.count(b"[S]MALISVC:") == 1 and raw.count(b"[S]MLIVE:") == 39
            assert raw.count(b"[S]MALICLOSE:") == raw.count(b"[S]MSYNCMAP:") == 4
        for trace in (lines, reduced):
            io = [line for line in trace if line.startswith("MSURFIO ")]
            assert io[:4] == [
                "MSURFIO provider=RothkoMaliCsfService operation=IOOPEN argument=0 result=0x00000000",
                "MSURFIO provider=IOSurfaceRoot operation=IOFIND argument=0 result=0x00000000",
                "MSURFIO provider=IOSurfaceRoot operation=IOOPEN argument=3 result=0xe00002c1",
                "MSURFIO provider=IOSurfaceRootUserClient operation=IOMETHOD argument=7 result=0xe00002c2"]
            assert io[4:] == ["MSURFIO provider=IOSurfaceUserClient operation=IOMETHOD argument=9 result=0x00000000"]*20
            for app in ("contacts","files","mobilecal","mobiletimer"):
                for leaf in ("info","exec"):
                    assert sum(row.startswith(f"APPLOOK path=view-{app}-{leaf} pid=120 result=0 ")
                               for row in trace) == 1
            assert sum(row.startswith("APPLOOK path=ls-system-rename pid=120 result=0 ") for row in trace) == 6
            assert sum(row.startswith("APPLOOK path=ls-user-lookup pid=120 result=2 ") for row in trace) == 1
            assert sum(row.startswith("APPEXEC service=lsd error=0 pid=120 ") for row in trace) == 1
            assert sum(row.startswith("APPEXEC service=rothko-over error=0 pid=121 ") for row in trace) == 1
            assert sum(row.startswith("LSRENAME leaf=user pid=120 attempts=1 error=0 ") for row in trace) == 16
            assert sum(row.startswith("LSRENAME leaf=system pid=120 attempts=2 error=13 ") for row in trace) == 1
        assert len(quiet) < len(data)
        for name in ("CALL", "FAULT"):
            assert not any(line.startswith(name + " #129 ") for line in reduced)
            assert any(line.startswith(name + " #8192 ") for line in reduced)
        for name in ("RELOAD", "ACTIVE", "RAMVAR", "UFSERR", "SMPCORE"):
            assert [line for line in lines if line.startswith(name + " ")] == [
                line for line in reduced if line.startswith(name + " ")]
        assert not any("unmatched" in line or "without logged reply" in line for line in reduced)
        for capture in (lines, reduced):
            assert [row for row in capture if row.startswith("SLIDE ")] == [
                "SLIDE slide=0x90000 maximum=0x120000 files=83"]
        print(f"Low log fixture {len(quiet)} vs {len(data)} bytes")
        assert lines.count("AKSSTATE event=3 selector=7 result=0") == 48
        assert lines.count("MKICK subscribed=1 pending=0 powered=1") == 48
        assert "MREFRESH event=3 value=64 detail=60" in lines
        assert "MSTACK pid=65 sample=7 site=1072 frames=1 error=0" in lines
        assert "MFRAME sample=7 index=0 pc=0x192120000" in lines
        assert "MSTACK pid=65 sample=8 site=334 frames=0 error=14" in lines
        assert sum(s.startswith(("MFRAME ", "MSTACK ")) for s in lines) == 374
        assert "IOFIND role=backboardd target=NativeLegacyDisplay reserved=0 result=0x00000000" in lines
        assert "AKSPID pid=65 event=2 result=0" in lines
        assert lines.count("MSEND pid=65 seconds=22 receiver=28 depth=5 limit=5 msgid=4294967295") == 48
        assert "MOBILE stage=12 status=1 detail=0" in lines
        assert "IOPROP role=backboardd target=TimingElements reserved=0 direct=1" in lines
        assert "IOPROP role=backboardd target=ColorElements reserved=0 direct=1" in lines
        assert "MBLOCK selector=12 request=1 result=0x00000000" in lines
        assert lines.count("MBLOCK selector=79 request=64 result=0xe00002c7") == 23
        assert "CPUDISP stage=1 status=0 detail=136" in lines
        assert "CPUDISP stage=4 status=1 detail=1" in lines
        assert "IOITER role=backboardd target=IOAcceleratorES reserved=0 iterator=1" in lines
        assert "IOFIND role=backboardd target=IOSurfaceAccelerator reserved=0 result=0xe00002f0" in lines
        assert "MCLIENT pid=65 type=0 result=0" in lines
        assert "MSWAP pid=65 check=0 format=1111970369" in lines
        assert "APPATTR pid=65 attr=68 fsc=0" in lines
        assert "APPFAULT pid=65 code=2 far=0x1234000" in lines
        assert "FTHID step=1 result=208 detail=1" in lines
        assert "FTRX sample=2 status=0 header=0x21" in lines
        assert "FTHEAD sample=3 first=0xa55f00350000a54c second=0x0000021bffff5ab3" in lines
        assert "FTGRID sample=3 peak=1109 index=285" in lines
        assert "FTSEND event=2 result=0 presented=81" in lines
        assert "UFSHEX ocs=0xf" in lines
        assert [x for x in lines if x.startswith("UFSHEX tur_")] == [
            "UFSHEX tur_legacy_ambiguous=0x2900", "UFSHEX tur_ocs=0xf",
            "UFSHEX tur_status=0x102", "UFSHEX tur_ua=0x2900"]
        assert "TURUA ua_count=1 first_asc_ascq=10496 second_asc_ascq=0" in lines
        assert lines.index("UFSHEX SystemOS_block=0x487d9") < next(i for i,v in enumerate(lines) if v.startswith("UFSERR "))
        for key, suffix in [("UTPEND", "doorbell=0 ocs=0 late_us=800"), ("UTPREG", "is=1 hcs=15 run=1"),
                            ("UFSERR", "pid=0 available_pages=1234 volume=SystemOS block=0x487d9 stage=2 error=0x5"),
                            ("VRERR", "block=0x487da stage=9 error=0x5"),
                            ("BIOERR", "block=0x487d9 stage=4 error=0xe00002bc"),
                            ("VMERR", "pid=65 available_pages=1234 vpage=0x23fbc2 prot=1 type=3 error=10")]:
            assert any(v.startswith(key + " us32=") and v.endswith(suffix) for v in lines), key
        assert "VARPAGES call=65536 resident=31400 blocks=131072" in lines
        assert "NOSPACE pid=129 syscall=136 count=4 us=105000000" in lines
        assert "ACTWAIT pid=129 seconds=112 receive=48 trap=47 options=2 frames=1 error=0" in lines
        assert "ACTFRAME receive=48 index=0 pc=0x12340" in lines
        assert "KLOCK cpu=3 owner_cpu=5 current_ticket=12" in lines
        assert "KVNODE cpu=3 tag=8 type=2" in lines
        assert "KFRAME cpu=3 index=1 pc=0x12340" in lines
        assert "FTSCAN polls=500 reads=2 reports=2" in lines
        assert "BLKCALL lr=0xfffffff00b406df4 shape=3 sample=1" in lines
        assert "BLKDONE sample=1 copied=1 reserved=0" in lines
        assert "SETWAIT pid=208 seconds=252 receive=35 trap=47 options=2 frames=1 error=0" in lines
        assert "SETFRAME receive=35 index=0 pc=0x190000124" in lines
        assert "FTVOLT status=0 vio=12 va=13" in lines
        assert "FTSTART step=3 a=8738 b=17" in lines
        assert "MBOX sequence=1 left=400 top=2600 right=820 bottom=2670 last128=7200" in lines
        assert "FTID status=0 high=54 low=131" in lines
        assert "MQUEUE layers=1 validated=1 full=0" in lines
        assert "MCPY sequence=1 legacy=1 primary_us=100 second_us=400 ink_us=0 submit_us=50" in lines
        assert "MTAIL sequence=1 legacy=1 gap_us=0 check_us=820 tail_us=4" in lines
        assert "MREAD sequence=1 nonblack=200 different=0" in lines
        assert "MCOMMIT sequence=1 nonblack=200 pulse=5 us32=1234" in lines
        assert "MCOMMIT sequence=128 nonblack=202 pulse=5 us32=1234" in lines
        assert sum(line.startswith("MCOMMIT ") for line in lines) == 2
        assert "APPMAP pid=65 mair=0x0c0804ff00bb44ff dram=1 managed=1 page_wimg=0x7" in lines
        assert "MAIR mair=0x0c0804ff00bb44ff" in lines
        assert "APPSTART role=Setup pid=210 syscall=372 us32=1234" in lines
        assert f"CHILD pid=210 status=9 namespace=10 reason32={0x8badf00d} us32=1234" in lines
        assert b"private-name" not in data and b"private-path" not in data
        assert [s for s in lines if s.startswith("IOPATH ")] == [
            "IOPATH role=backboardd target=IODeviceTree:/arm-io reserved=0 found=1"]
        assert "IOPROP role=SpringBoard target=dot-pitch reserved=0 direct=0" in lines
        assert "APPTRAP pid=29 pc=0x190000120 lr=0x191112220" in lines
        assert "APPESR pid=29 role=SpringBoard esr=0xf2000001" in lines
        assert "APPSTACK pid=29 frames=1 error=0" in lines
        assert "APPFRAME pid=29 index=0 pc=0x190000120" in lines
        for pid in range(301, 305):
            assert [s for s in lines if s.startswith(f"APPFRAME pid={pid} ")] == [
                f"APPFRAME pid={pid} index={i} pc={0x190000120+i*4:#x}" for i in range(16)]
        assert sum(line.startswith("IOMETHOD ") for line in lines) == 48
        assert "MSLIMIT width=8192 height=8192 row_bytes=32768" in lines
        assert [s for s in lines if s.startswith("MRENDER ")] == [
            "MRENDER sample=2 status=247 entries=7 updated=1",
            "MRENDER sample=5 status=247 entries=7 updated=1"]
        assert [s for s in lines if s.startswith("MUPDATE ")] == [
            "MUPDATE sample=2 bit1=1 bit3=0", "MUPDATE sample=5 bit1=0 bit3=1",
            "MUPDATE sample=6 bit1=0 bit3=1"]
        assert [s for s in lines if s.startswith("MPOWER ")] == [
            "MPOWER sample=2 waiting=0 s0=1 s1=0 s2=0 s3=0 s4=1 s5=1 mode2c3=0x10 saved75e0=0x1 flags140=0xf7",
            "MPOWER sample=6 waiting=1 s0=1 s1=0 s2=0 s3=0 s4=0 s5=1 mode2c3=0x10 saved75e0=0x1 flags140=0x8"]
        assert "MWAIT selector=6 options=0x80000003 result=0x0" in lines
        assert "MCTX query=64 hit=6 offset=0x5f948 context=37 owner=29 source=1 root=1" in lines
        assert "MWORDS query=64 hit=6 sp170=0x8 spf0=0x10000000000" in lines
        assert "MCTX query=64 hit=13 offset=0x5fb80 context=37 owner=29 source=1 root=1" in lines
        assert "MCTX query=512 hit=6 offset=0x5fabc context=37 owner=29 source=1 root=1" in lines
        assert [s for s in lines if s.startswith(("LSWAIT ", "LSRECV "))] == [
            "LSWAIT pid=114 seconds=67 receive=1 trap=47 options=2 frames=1 error=0",
            "LSRECV receive=1 index=0 pc=0x190000124",
            "LSWAIT pid=114 seconds=72 receive=1 trap=47 options=2 frames=1 error=0"]
        assert [s for s in lines if s.startswith("MSB")] == [
            "MSBWAIT pid=29 seconds=57 receive=1 trap=47 options=3 frames=1 error=0",
            "MSBFRAME receive=1 index=0 pc=0x190000124",
            "MSBWAIT pid=29 seconds=62 receive=1 trap=47 options=3 frames=1 error=0"]
        assert "MGATE query=64 hit=14 flags140=0x8 byte761d=0x40 flags5f2=0x0" in lines
        assert "MLIST sample=2 contexts=0 byte761d=0x0 flags5f2=0x0 prepared=0 layer0=0" in lines
        assert [line for line in lines if line.startswith("MSABI ")] == [
            "MSABI actor=2 bytes=40 version_ok=1", "MSABI actor=2 bytes=32 version_ok=0"]
        assert "MSURFOP selector=7 calls=32 result=0x00000000" in lines
        assert "MFBOP selector=82 calls=64 result=0x00000000" in lines
        assert "MFBOP selector=82 calls=65 result=0xe00002c2" in lines
        assert "MFBOP selector=5 calls=1 result=0x00000000" in lines
        assert sum(line.startswith("IOOPEN ") for line in lines) == 1
        assert "IOFIND role=SpringBoard target=IOMobileFramebuffer reserved=0 result=0xe00002f0" in lines
        assert "IOITER role=backboardd target=other reserved=0 iterator=1" in lines
        assert "IONOTIFY role=WindowServer target=other notification=2 registered=1" in lines
        assert "IOOPEN role=backboardd target=IOSurfaceRoot type=3 result=0x00000000" in lines
        assert "IOMETHOD role=backboardd target=IOSurfaceRootUserClient selector=7 result=0x00000000" in lines
        # Run the actual GPU append site without pulling in the board MMIO driver.
        capture = (ROOT / "kits/rothko/GpuCapture.h").read_text().replace("#pragma once", "")
        gpu_log = log.replace('#include "BootTrace.cpp"', capture + """
static Rothko::GpuCapture gpuCapture{};
#define ROTHKO_LAB_GPU_RELEASE 1
#include "BootTrace.cpp"
#undef ROTHKO_LAB_GPU_RELEASE
""")
        source.write_text("#define ROTHKO_FAST_RESET 1\n#define ROTHKO_MOBILE_DISPLAY 1\n" + HOST + gpu_log + r"""
#include <cstring>
int main() {
    gHeader = page;
    uint8_t out[sizeof(gpuCapture.data)]{};
    rothkoTrace35("GREF", 31, 0, 0);
    rothkoTrace35("GREF", 38, 1, 0);
    const unsigned pos=page[1];
    rothkoTrace35("GCLIENT", 0, 1, 0);
    rothkoTrace35("GCLIENT", 6, 1, 0);
    assert(page[1]==pos);
    for (unsigned i=1; i<=5; ++i) {
        const unsigned old=page[1];
        rothkoTrace35("GCLIENT", i, 1, 0);
        const unsigned once=page[1];
        rothkoTrace35("GCLIENT", i, 1, 0);
        assert(once>old && page[1]==once);
    }
    assert(!gpuCapture.copy(out) && !gpuCapture.incomplete());
    rothkoTrace35("GREF", 34, 0, 0);
    assert(gpuCapture.copy(out)==108 && gpuCapture.data[1]==3);
    assert(gpuCapture.data[26]==logCrc(gpuCapture.data, 104));
    const char *text = reinterpret_cast<const char *>(page+3);
    for (unsigned i=0; i<3; ++i) {
        const char *entry = strstr(text, "[S]GREF: ");
        assert(entry);
        unsigned ticket, step, power, active;
        assert(sscanf(entry,"[S]GREF: %x %x %x %x",&ticket,&step,&power,&active)==4);
        const auto *r = gpuCapture.data+2+8*i;
        assert(r[0]==1 && r[1]==ticket && r[2]==step && r[4]==power && r[6]==active);
        text=entry+1;
    }
    gpuCapture={};
    const unsigned before=page[1];
    gBusy=1;
    rothkoTrace35("GREF", 31, 0, 0);
    gBusy=0;
    assert(page[1]==before && gpuCapture.incomplete() && !gpuCapture.copy(out));
    assert(gpuCapture.firstLoss()==0x103);
    gpuCapture.reject(5,4);
    assert(gpuCapture.firstLoss()==0x103);
    gpuCapture={};
    gHeader=nullptr;
    rothkoTrace35("GREF",31,0,0);
    assert(gpuCapture.firstLoss()==0x102);
    return 0;
}
""")
        subprocess.run([*compiler, "-std=c++17", source, "-o", exe], check=True)
        subprocess.run([exe], check=True)
        source.write_text("#define ROTHKO_FAST_RESET 1\n" + HOST + log + RESET)
        subprocess.run([*compiler, "-std=c++17", source, "-o", exe], check=True)
        pilot = subprocess.check_output([exe]).replace(b"\r\n", b"\n")
        decoded = list(DECODE(pilot))
        source.write_text("#define ROTHKO_FAST_RESET 1\n#define ROTHKO_GRAPHICS_SECONDS 20\n" + HOST + log + RESET)
        subprocess.run([*compiler, "-std=c++17", source, "-o", exe], check=True)
        assert subprocess.check_output([exe]).replace(b"\r\n", b"\n") == pilot
        trace = media / "BootTrace.cpp"
        trace.write_text(trace.read_text().replace('__asm__ volatile("dsb sy" ::: "memory");', '(void)0;'))
        source.write_text("#define ROTHKO_FAST_RESET 1\n#define ROTHKO_VARSTORE 1\n"
                          "#define ROTHKO_VAR_BYTES 4294967296ULL\n" + HOST + log + r"""
int main() {
    regs[0] = 125; regs[1] = 51200; cacheWdt = regs;
    rothkoMapLabLog();
    armedTries = 4;
    rothkoTrace35("APPSTEP", 64, 1, 0);
    assert(!regs[2]);
    armedTries = 5;
    rothkoTrace35("APPSTEP", 64, 1, 0);
    assert(regs[2] == 0x1971);
    regs[2] = 0;
    rothkoTrace35("APPSTEP", 128, 2, 0);
    now += 10000000000ULL;
    rothkoTrace35("APPSTEP", 128, 2, 0);
    rothkoTrace35("APPSTEP", 192, 3, 1);
    rothkoTrace35("APPSTEP", 192, 1, 0);
    assert(!regs[2]);
    rothkoTrace35("APPSTEP", 192, 3, 0);
    assert(regs[2] == 0x1971);
    regs[2] = 0;
    now += 180000000000ULL;
    rothkoTrace35("APPSTEP", 6016, 1243458174, 0);
    assert(!regs[2]);
}
""")
        subprocess.run([*compiler, "-std=c++17", source, "-o", exe], check=True)
        subprocess.run([exe], check=True)
        resident_log = log.replace('#include "BootTrace.cpp"', """
#include "Mtu3Ecm.h"
static Rothko::LabSamples labSamples{};
#define ROTHKO_LAB_ECM 1
#include "BootTrace.cpp"
#undef ROTHKO_LAB_ECM
""")
        source.write_text("#define ROTHKO_FAST_RESET 1\n#define ROTHKO_RESIDENT 1\n"
                          "#define ROTHKO_MOBILE_DISPLAY 1\n#define ROTHKO_CPU_COMPOSITOR 1\n"
                          "#define ROTHKO_GRAPHICS_SECONDS 180\n" + HOST + resident_log + r"""
int main(int argc, char **) {
    assert(!rothkoResidentPolling());
    rothkoIconSize(0, 0);
    rothkoResidentExit(1);
    rothkoResidentExit(2);
    regs[0] = 125; regs[1] = 51200; cacheWdt = regs;
    rothkoMapLabLog();
    ROTHKO_MARK("UFSIN!");
    unsigned v[4];
    assert(labSamples.read(152, v) && !v[0]);
    rothkoTrace35("TURUA", 1, 0x2900, 0);
    armedTries = observedTries = 5;
    finalHeader = now / 1000;
    rothkoTrace35("RAMVAR", 8, 0, 197);
    rothkoTrace35("WINDOW", 180, 4096, 0);
    rothkoTrace35("FTHID", 4, 15, 0);
    rothkoTrace35("MCOMMIT", 2, 100, 3);
    for (unsigned i=1; i<=18; ++i) {
        now += 10000000000ULL;
        rothkoEventReturn(4096+i, 1);
        assert(regs[2] == 0x1971);
        regs[2] = 0;
    }
    rothkoTrace35("LIVE", (180 << 8) | 1, 30, 0);
    assert(!enterResident());
    rothkoTrace35("LIVE", (180 << 8) | 2, 65, 0);
    armedTries = 4;
    assert(!enterResident());
    armedTries = 5;
    now += 21000000000ULL;
    assert(!enterResident());
    now -= 21000000000ULL;
    if (argc > 1) rothkoTrace35("FTHID", 5, 8, 1);
    rothkoTrace35("WINDOW", 180, 9000, 1);
    if (argc > 1) {
        assert(requests == 1 && frozen() && !residentActive());
        return 0;
    }
    assert(residentActive() && !requests && !rothkoWindow() && !rothkoSampleCommit(3));
    const auto size = page[1];
    assert(rothkoResidentPolling());
    assert(labSamples.read(22, v) && !v[1] && !v[2]);
    assert(labSamples.read(152, v) && v[0] == 1 && v[1] == 1 && v[2] == 0x2900 && !v[3]);
    assert(labSamples.read(151, v) && !v[0]);
    rothkoIconSize(0x403d800000000000ULL, 0x403e000000000000ULL);
    assert(labSamples.read(151, v) && v[0] && v[1] == 7552 && v[2] == 7680 && !v[3]);
    rothkoResidentExit(0);
    rothkoResidentExit(1);
    rothkoResidentExit(2);
    rothkoResidentExit(1);
    rothkoResidentExit(3);
    assert(labSamples.read(22, v) && v[1] == 1 && v[2] == 2);
    assert(!v[0] && !v[3] && page[1] == size && !requests && !regs[2]);
    rothkoResidentSample(180, 0, 0);
    assert(labSamples.read(4, v) && v[0] == 180 && v[1] == 30);
    rothkoResidentSample(190, 0, 65);
    assert(labSamples.read(4, v) && v[0] == 190 && !v[1]);
    assert(labSamples.read(5, v) && v[0] == 190 && v[1] == 65 && v[2] == 65535);
    for (unsigned i=0; i<8640; ++i) {
        rothkoResidentSample(200 + i*10, 42, 65);
        assert(labSamples.read(4, v) && v[0] == 200 + i*10 && v[1] == 42);
        now += 10000000000ULL;
        auto call = rothkoTrace35("CALL", 375, 0, 0);
        assert(call);
        rothkoEventProgress(call, 81920);
        rothkoEventReturn(call, 0);
        assert(!regs[2]);
        rothkoEventReturn(call, 1);
        assert(regs[2] == 0x1971);
        regs[2] = 0;
        rothkoTrace35("RETURN", call, 375, 0);
        assert(page[1] == size && !requests);
    }
    now += 10000000000ULL;
    regs[0] = 127;
    rothkoEventReturn(9001, 1);
    assert(!regs[2]);
    regs[0] = 125;
    rothkoTrace35("CLEAN", 0, 0, 1);
    assert(requests == 1 && frozen() && !rothkoResidentPolling());
    rothkoResidentExit(1);
    assert(labSamples.read(22, v) && v[1] == 1 && v[2] == 2);
}
""")
        subprocess.run([*compiler, "-std=c++17", source, "-o", exe], check=True)
        subprocess.run([exe, "touch-failure"], check=True)
        subprocess.run([exe], check=True)
        print("Resident admission, fallback, 24h simulated event progress and PID 1 exit passed")
        # Exercise inspection and slot decoding, not a fabricated armed count.
        source.write_text("#define ROTHKO_FAST_RESET 1\n#define ROTHKO_RESIDENT 1\n"
                          "#define ROTHKO_DEDICATED_DATA 1\n#define ROTHKO_MOBILE_DISPLAY 1\n"
                          "#define ROTHKO_CPU_COMPOSITOR 1\n#define ROTHKO_GRAPHICS_SECONDS 180\n"
                          + HOST + resident_log + RESET.split("int main()")[0] + r"""
int main(int argc, char **argv) {
    assert(argc == 2);
    const char mode = argv[1][0];
    page[0] = 0;
    boot(4);
    assert(!timedPilot() && !residentPilot());
    page[0] = 0x43474244;
    page[1] = 4; page[2] = 8;
    boot(5);
    assert(!residentPilot() && !timedPilot() && ringState == 3);
    page[1] = page[2] = kPmsgCap + 1;
    boot(5);
    assert(!residentPilot() && ringState == 4);
    page[0] = mode == '2' ? 0 : 0x43474244;
    page[1] = 4; page[2] = kPmsgCap;
    boot(5);
    assert(!armedTries && !gHeader && timedPilot() && residentPilot());
    const unsigned state = ringState;
    const unsigned blocked[] = {1, 4, 5, 6};
    for (unsigned other : blocked) {
        ringState = other;
        assert(!residentPilot());
    }
    ringState = state;
    priorTries = 5;
    assert(!residentPilot());
    priorTries = 0;
    regs[1] = 1;
    assert(!residentPilot());
    regs[1] = 51200;
    finalHeader = now / 1000;
    rothkoTrace35("RAMVAR", 8, 0, 197);
    rothkoTrace35("WINDOW", 180, 4096, 0);
    rothkoTrace35("FTHID", 4, 15, 0);
    rothkoTrace35("MCOMMIT", 2, 100, 3);
    for (unsigned i = 1; i <= 18; ++i) {
        now += 10000000000ULL;
        rothkoEventReturn(4096+i, 1);
        assert(regs[2] == 0x1971);
        regs[2] = 0;
    }
    rothkoTrace35("LIVE", (180 << 8) | 1, 30, 0);
    assert(!enterResident());
    rothkoTrace35("LIVE", (180 << 8) | 2, 65, 0);
    now += 21000000000ULL;
    assert(!enterResident());
    now -= 21000000000ULL;
    if (mode == 'E') rothkoTrace35("NOSPACE", 1, 0, 0);
    rothkoTrace35("WINDOW", 180, 9000, 1);
    assert(rothkoResidentPolling() == (mode != 'E'));
    if (mode != 'E') {
        now += 10000000000ULL;
        rothkoEventProgress(8100, 1);
        rothkoEventReturn(8100, 0);
        assert(!regs[2]);
        rothkoEventReturn(8101, 1);
        assert(regs[2] == 0x1971);
        regs[2] = 0;
        rothkoTrace35("CLEAN", 0, 0, 1);
        assert(!rothkoResidentPolling() && frozen());
        now += 10000000000ULL;
        rothkoEventReturn(8102, 1);
    }
    assert(!regs[2] && !requests && !armedTries && !gHeader);
    assert(page[0] == (mode == '2' ? 0 : 0x43474244) && page[1] == 4 && page[2] == kPmsgCap);
}
""")
        subprocess.run([*compiler, "-std=c++17", source, "-o", exe], check=True)
        for mode in ("2", "3", "E"):
            subprocess.run([exe, mode], check=True)
        print("Dedicated resident without writable pmsg, failure and PID 1 exit passed")
        # The opt-in timed image keeps the same admission gate. Simulate the
        # thread launch and normal reboot only, never reset the test host.
        source.write_text("""#define ROTHKO_FAST_RESET 1
#define ROTHKO_RESIDENT 1
#define ROTHKO_LAB_TIMED_RETURN 1
#define ROTHKO_DEDICATED_DATA 1
#define ROTHKO_MOBILE_DISPLAY 1
#define ROTHKO_CPU_COMPOSITOR 1
#define ROTHKO_GRAPHICS_SECONDS 180
""" + HOST + r"""
using wait_result_t = int;
using thread_t = void *;
static int jobs, shutdowns, released;
static const int KERN_SUCCESS = 0;
static void liveEvent(const char *, unsigned, unsigned) {}
static thread_t current_thread() { return &jobs; }
static void thread_terminate(thread_t t) { assert(t == &jobs); }
static void thread_deallocate(thread_t t) { assert(t == &jobs); ++released; }
extern "C" int reboot_kernel(int flags, char *message) {
    assert(!flags && !message); ++shutdowns; return 16;
}
static int kernel_thread_start(void (*fn)(void *, int), void *arg, thread_t *thread) {
    if (++jobs == 1) return 3;
    *thread = &jobs; fn(arg, 0); return 0;
}
""" + resident_log + RESET.split("int main()")[0] + r"""
int main(int argc, char **) {
    if (argc == 2) page[0] = 0;
    ctl[12] &= 0x7f;
    boot(4);
    assert(!requests && !frozen());
    ctl[12] |= 0x80;
    for (unsigned n = 0; n < 5; ++n) {
        boot(n);
        assert(requests == 1 && frozen() && !residentPilot());
    }
    if (argc != 2) {
        boot(5);
        assert(ringState == 5 && !residentPilot() && !requests);
        // Model a new selection from Android with an empty synthetic pmsg.
        page[1] = page[2] = 0;
    }
    boot(5);
    assert(!requests && !frozen() && residentPilot());
    if (argc == 4) {
        // If the reset path owns the window, USB must not start a worker
        // or report another USB worker as already running.
        assert(claimLabExit(labResetting) == labIdle);
        assert(rothkoHostShutdown() == 0 && jobs == 0);
        assert(returningToAndroid == labResetting);
        returningToAndroid = labIdle;
        rothkoTrace35("WINDOW", 180, 260837, 1);
        assert(requests == 1 && frozen() && !jobs);
        return 0;
    }
    if (argc == 3) {
        // A host request can land just before the 180 s window closes.
        // The first thread allocation fails. A retry must own shutdown
        // until normal BSD sync and unmount have run.
        assert(!residentActive());
        assert(rothkoHostShutdown() == 0 && !returningToAndroid);
        assert(rothkoHostShutdown() == 1 && rothkoHostShutdown() == 2);
        assert(jobs == 2 && shutdowns == 1 && released == 1);
        rothkoTrace35("WINDOW", 180, 260837, 1);
        assert(!requests && !frozen());
        rothkoTrace35("CLEAN", 0, 0, 1);
        assert(!requests && !frozen());
        return 0;
    }
    rothkoResidentSample(360, 30, 65);
    assert(!jobs);
    lastLaunchdReload = now / 1000;
    residentEvidence = readyMask;
    assert(enterResident());
    rothkoResidentSample(350, 30, 65);
    assert(!jobs);
    regs[0] = 127;
    rothkoResidentSample(360, 30, 65);
    assert(!jobs);
    regs[0] = 125;
    rothkoResidentSample(360, 30, 65);
    assert(jobs == 1 && !returningToAndroid);
    rothkoResidentSample(370, 30, 65);
    rothkoResidentSample(380, 30, 65);
    rothkoTrace35("CLEAN", 0, 0, 1);
    assert(jobs == 2 && shutdowns == 1 && released == 1);
    assert(returningToAndroid && !requests && !frozen());
}
""")
        subprocess.run([*compiler, "-std=c++17", source, "-o", exe], check=True)
        subprocess.run([exe], check=True)
        subprocess.run([exe, "no-pmsg"], check=True)
        subprocess.run([exe, "host", "window"], check=True)
        subprocess.run([exe, "window", "before", "host"], check=True)
        print("Timed return, retry, admission, thread allocation and clean shutdown guards passed")
        for seconds in (55, 80, 110, 180, 210, 300, 301, 420):
            cpu = "#define ROTHKO_CPU_COMPOSITOR 1\n" if seconds >= 80 else ""
            if seconds == 180:
                cpu += "#define ROTHKO_DEDICATED_DATA 1\n"
            if seconds == 210:
                cpu += "#define ROTHKO_LAB_MALI_LIVE 1\n"
            if seconds == 300:
                cpu += "#define ROTHKO_SPARSE_VAR 1\n"
            source.write_text(cpu + f"#define ROTHKO_FAST_RESET 1\n#define ROTHKO_GRAPHICS_SECONDS {seconds}\n"
                              "#define ROTHKO_MOBILE_DISPLAY 1\n" + HOST + log + LONG_WINDOW)
            subprocess.run([*compiler, "-std=c++17", source, "-o", exe], check=True)
            lsdata = subprocess.check_output([exe]).replace(b"\r\n", b"\n")
            assert b"private-name" not in lsdata
            ls = list(DECODE(lsdata))
            if seconds in (180, 300):
                assert sum(l.startswith("IOFEED ") for l in ls) == 1
                assert any(l.startswith("IOFEED reload=2 requests=81920 ") for l in ls)
            assert "SPAWNLIM pid=118 bytes=256 crashes=7 throttle=1 soft=128 hard=256" in ls
            assert "APPSTART role=lsd pid=118 syscall=372" in ls
            assert "LSEXIT pid=118 namespace=2 code=4294967305" in ls
            assert "LSFLAGS pid=118 csflags=0x1004001 valid=1 validated=1 killed=1 sender=1" in ls
            assert "LSFLAGS pid=119 csflags=0x1 valid=1 validated=0 killed=0 sender=-1" in ls
            assert "LSKERN pid=118 index=0 offset=0x1234" in ls
            assert "LSKERN pid=118 index=1 offset=0x89abcdef" in ls
            assert sum(l.startswith("LSKERN ") for l in ls) == 20
            assert "LSSEND pid=118 delivery=1 flavor=4 kill_caller=1" in ls
            assert "LSSEND pid=119 delivery=0 flavor=7 kill_caller=-1" in ls
            assert "LSLOOK system-catalog pid=119 group=18 found=1 noleaf=0 failed=0 last_error=0" in ls
            assert "LSLOOK lsd-dir pid=119 group=19 found=0 noleaf=1 failed=0 last_error=0" in ls
            assert "LSLOOK csstore pid=119 group=20 found=0 noleaf=0 failed=1 last_error=2" in ls
            assert "EFIRUN base=1218445312 bytes=508559360 aligned_bytes=484442112" in ls
            assert "EFISPAN base=6123700224 bytes=2684354560 measured=1" in ls
            assert "EFIHOLE index=0 base=7482638336 bytes=67108864" in ls
            assert "RAMDIR2 dirs=197 layout_bytes=14580 capacity_mib=128" in ls
            assert "SMPRESET call=2 phase=4 affinity=256" in ls
            assert "SMPRESET call=2 phase=25 affinity=256" in ls
            assert "SMPSTEP step=7 failure=0 psci_u32=0" in ls
            assert "SMPIRQ mpidr=256 timer=42 sgi=5" in ls
            assert "SMPBOOT conduit=1 timer=72 sgi=8" in ls
            assert "SMALLIO requests=8192 hits=4096 blocks=10000" in ls
            assert "PIDSLOW call=77 syscall=375 begin_us=300000 elapsed_us=500000 end_us=800000" in ls
            assert "PIDRET call=77 error=0 count=1" in ls
            assert "SMPTICK call=91 cpu=7 sgi=13 ctl=5 remaining_ticks=-16" in ls
            assert "SMPCORE call=91 cpus=8 cpu=7 step=7 failure=0 timer=112 sgi=13" in ls
            assert "SMPHAND cpu=7 call=2 phase=25 affinity=0x700 mpidr=0x700 conduit=1 psci_u32=0" in ls
            assert "LSFOOT pid=119 seconds=62 footprint=12345678 limit_mb=16 priority=10" in ls
            assert "LSHIWAT pid=119 footprint=18000000 limit_bytes=16777216" in ls
            assert "LSBAND pid=119 priority=10 active_mb=16 inactive_mb=-1 available_pages=12345" in ls
            assert "LSPRESS pid=119 soft_pages=13500 critical_pages=4096" in ls
            assert "LSAPPS pid=119 calls=0 distinct=2 skipped=0 paths=3 info=1" in ls
            assert "LSLIVE pid=119 seconds=110 calls=0" in ls
            assert "LSWORK pid=119 calls=512 syscall=220 frames=1 error=0" in ls
            assert "LSWPC pid=119 calls=512 index=0 pc=0x190000024" in ls
            assert "LSLAST pid=118 calls=10 syscall=169 error=13" in ls
            assert [l for l in ls if l.startswith("LSFAIL ")] == [
                f"LSFAIL pid=118 seq={i} syscall=169 operation={i} error=13" for i in range(3, 11)]
            assert sum(l.startswith("LSPATH mobile-caches pid=118 ") for l in ls) == 8
        service, = [line for line in lines if line.startswith("SERVICES ")]
        assert "active=IOCPU,IOMedia unknown=IOAESAccelerator,AGXAccelerator" in service
        assert "no_match=AppleKeyStore,AppleSEPManager" in service
        assert "RESET remaining=5 crc=ok trailing=430" in list(DECODE(pilot + bytes(430)))
        assert "RESET remaining=5 crc=ok trailing=0" in decoded and any("K70PAN" in x for x in decoded)
        try:
            list(DECODE(pilot.replace(b"terminal", b"corrupt!")))
        except ValueError as error:
            assert "CRC" in str(error)
        else:
            raise AssertionError("damaged reset log accepted")
        for expected in ("VMABI user_bits=43 kernel_bits=38 tg0=0",
                         "SPRING pid=29 sample=1 syscall=372",
                         "BACKBOARD pid=61 sample=8 syscall=375",
                         "EXEC pid=9 job=1583682340 error=0",
                         "SPAWN pid=9 job=1583682340 error=0",
                         "SPAWN pid=10 job=0 error=2",
                         "CHILD pid=9 status=11 namespace=2 reason32=11",
                         "LIVE seconds=7 role=mobileactivationd pid=40 threads=3 waiting=2 first_state=1 first_hint=2",
                         "LIVE seconds=260 role=Setup pid=151 threads=unknown",
                         "LIVE seconds=2 role=backboardd pid=35 threads=unknown",
                         "APPCALL pid=40 calls=250 syscall=375 error=pending",
                         "REGISTRY call=731 providers=36 loaded=24704 classes=IOSurfaceRoot,IOCPU,IOMedia",
                         "CPUS requested=0 secondaries=0 timers=1",
                         "SIGNAL call=2856 syscall=328 error=0",
                         "FRAME call=2856 index=2 pc=0x180001234",
                         "MEMORY call=2856 max_bytes=402653184 available_pages=1234",
                         "VMSTART user_bits=43 kernel_bits=38 tg0=0",
                         "VARVOL attempt=3 observed=15 matches=1",
                         "VARMNT error=2 flags=12 reserved=0",
                         "KSTATE pc=0x1234 lr=0x5678 esr=0x96000004",
                         "VARPATH mountpoint=0 device=2 store=13",
                         "RAMVAR stage=4 error=2 dirs=0",
                         "SLIDE slide=0x90000 maximum=0x120000 files=83",
                         "CONTEXT esr=0x92000004 lr=0x100000001 sp=0x100000008"):
            assert lines.count(expected) == 1, expected
        for prefix in ("CALL #129 ", "CALL #2048 ", "CALL #2856 ", "CALL #4096 ", "CALL #32768 ", "FAULT #512 ", "FAULT #8192 ",
                       "LAST #32769 syscall=153 return error=0 us32=1234", "REGION files=82 ",
                       "LOOKUP launchd-db ", "PROGRESS requests=32768 ", "REASON ", "BREAK ", "FAIL ",
                       "WDT mode=0 ", "RELOAD part=28 ", "FCNTL call=32769 command=97 ",
                       "K70PAN ", "Cache parts with positive reads: 6/81."):
            assert any(line.startswith(prefix) for line in lines), prefix
        assert not any("unmatched" in line or "without logged reply" in line for line in lines)
        assert data.count(b"[S]RELOAD:") == 2
        assert data.count(b"[S]ACTIVE:") == 3 and b"/usr/" not in data
        assert data.count(b"[S]LOOKUP:") == 1 and b"/private" not in data
        print(f"F44 synthetic trace: {len(data)} bytes, pairs, tail, cache and error markers passed")


if __name__ == "__main__":
    run(sys.argv[1:] or ["clang++"])

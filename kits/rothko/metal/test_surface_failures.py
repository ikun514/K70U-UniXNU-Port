# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run the patched linear IOSurface import and drawable completion checks with host spies."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

from build_metal_bundle import require, stage


def fragments(root):
    src = (root / 'objc/NativeMaliMetalV2/NMMDeviceQueue.mm').read_text(encoding='utf8')
    start = src.index('        _impl->add_completed_handler([drawables]')
    stop = src.index('        });', start)
    draw = src[start:stop] + '        });'
    loop = 'for (id<MTLDrawable> d in drawables) [d present];'
    require(draw.count(loop) == 1, 'expected a single drawable loop')
    # Substitute just the ObjC iteration. Keep the actual lambda and status guard.
    draw = draw.replace(loop, '*drawables += 1;')
    start = src.rindex('#if', 0, src.index('// Do not inspect or import an unlocked mapping'))
    stop = src.index('    if (!root_base || !plane_addr || bpr == 0u || alloc_sz == 0u)', start)
    surface = src[start:stop]
    require('IOSurfaceLock(' in surface and 'IOSurfaceUnlock(' in surface, 'missing lock pair')
    return MOCK.replace('/* Draw */', draw).replace('/* Surface */', surface)


MOCK = r'''
#include <stdint.h>
#include <stddef.h>
#include <assert.h>

enum class NmCommandBufferStatus { Scheduled, Completed, Error };
struct NmMaliCommandBuffer {
    NmCommandBufferStatus state;
    NmCommandBufferStatus status() const { return state; }
    template<class F> void add_completed_handler(F fn) { fn(*this); }
};
static int presents(NmCommandBufferStatus state) {
    NmMaliCommandBuffer command{state}, *_impl = &command;
    int count = 0, *drawables = &count;
    /* Draw */
    return count;
}

struct Surface {
    uint8_t data[256] = {};
    size_t stride=64, width=16, height=4, off=0, fallback=0;
    int lockRc=0, unlockRc=0, locks=0, unlocks=0, reads=0;
};
struct Descriptor { size_t width=16, height=4; };
constexpr int kIOSurfaceLockReadOnly=1;
[[maybe_unused]] constexpr int KERN_SUCCESS=0;
[[maybe_unused]] constexpr auto nil=nullptr;
static int IOSurfaceLock(Surface *s,int flag,void *) {
    assert(flag==1); ++s->locks; return s->lockRc;
}
static int IOSurfaceUnlock(Surface *s,int flag,void *) {
    assert(flag==1 && s->locks==1 && s->unlocks==0); ++s->unlocks; return s->unlockRc;
}
static void *IOSurfaceGetBaseAddress(Surface *s) { ++s->reads; return s->data; }
static void *IOSurfaceGetBaseAddressOfPlane(Surface *s,size_t) { return s->data+s->off; }
static size_t IOSurfaceGetBytesPerRow(Surface *s) { return s->stride; }
static size_t IOSurfaceGetWidth(Surface *s) { return s->width; }
static size_t IOSurfaceGetHeight(Surface *s) { return s->height; }
static size_t IOSurfaceGetBytesPerRowOfPlane(Surface *s,size_t) { return s->stride; }
static size_t IOSurfaceGetWidthOfPlane(Surface *s,size_t) { return s->width; }
static size_t IOSurfaceGetHeightOfPlane(Surface *s,size_t) { return s->height; }
static size_t IOSurfaceGetAllocSize(Surface *s) { return sizeof(s->data); }
static uint32_t IOSurfaceGetID(Surface *) { return 1; }
static bool b3a8PlanesFallback(Surface *s,size_t,size_t *out) {
    out[2]=s->fallback; out[3]=32; return true;
}
static void *probe(Surface *iosurface, Descriptor descriptor={}, size_t planes=0, size_t plane=0) {
    (void)descriptor;
    /* Surface */
    assert(sid==1 && plane_w && plane_h && bpr && alloc_sz==256);
    return plane_addr;
}
int main() {
    static_assert(sizeof(size_t)==8);
    using S=NmCommandBufferStatus;
    assert(presents(S::Completed)==1);
    Surface basic;
    assert(probe(&basic)==basic.data && basic.locks==1 && basic.unlocks==1);
    Surface plane; plane.off=64;
    assert(probe(&plane,{},2,1)==plane.data+64 && plane.unlocks==1);
    Surface alt; alt.stride=0; alt.fallback=128;
    assert(probe(&alt,{},2,1)==alt.data+128 && alt.unlocks==1);
    Surface bad; bad.lockRc=1;
    Surface stuck; stuck.unlockRc=1;
#if defined(NM_TARGET_IOS_24B156) && PAN_ARCH == 12
    assert(!presents(S::Scheduled) && !presents(S::Error));
    assert(!probe(&bad) && bad.locks==1 && !bad.reads && !bad.unlocks);
    assert(!probe(&stuck) && stuck.reads==1 && stuck.unlocks==1);
    Surface outside; outside.stride=0; outside.fallback=256;
    assert(!probe(&outside,{},2,1) && outside.unlocks==1);
    constexpr size_t wide = size_t(UINT32_MAX)+1;
    Surface a,b,c,d,e;
    a.stride=wide; b.width=wide; c.height=wide;
    assert(!probe(&a) && !probe(&b) && !probe(&c));
    assert(!probe(&d,{wide,1}) && !probe(&e,{1,wide}));
#else
    assert(presents(S::Error)==1);
    assert(probe(&bad) && probe(&stuck));
#endif
}
'''


if __name__ == '__main__':
    if len(sys.argv) < 3:
        raise SystemExit('test_surface_failures.py NM_REPOSITORY CXX [FLAGS...]')
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp).resolve()
        stage(Path(sys.argv[1]).resolve(), path)
        unit = path / 'test.cpp'
        unit.write_text(fragments(path), encoding='utf8')
        for arch, ios in [(12, True), (12, False), (13, True)]:
            binary = path / ('test.exe' if os.name == 'nt' else 'test')
            flags = [f'-DPAN_ARCH={arch}'] + (['-DNM_TARGET_IOS_24B156=1'] if ios else [])
            subprocess.run([*sys.argv[2:], '-std=c++20', '-Wall', '-Wextra', '-Werror',
                            '-UNDEBUG', *flags, unit, '-o', binary], check=True)
            subprocess.run([binary], check=True)
            print(f'PASS mock linear surface and presentation, PAN_ARCH={arch}, 24B156={ios}')

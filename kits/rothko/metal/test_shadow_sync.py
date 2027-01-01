# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Replay actual texture shadow methods with guarded host and GPU rows."""
from pathlib import Path
import subprocess
import sys
import tempfile

from build_metal_bundle import require, stage


def fragments(root):
    src = (root / "runtime/src/nm_mali_resources.cpp").read_text(encoding="utf8")
    methods = src[src.index("bool NmMaliTexture::sync_shadow_in()"):
                  src.index("bool NmMaliTexture::is_complete()")]
    cfg = (root / "runtime/src/nm_mali_runtime_internal.h").read_text(encoding="utf8")
    at = cfg.index("inline constexpr bool kRequireAliasSync")
    policy = cfg[cfg.rindex("#if", 0, at):cfg.index("#endif", at)+6]
    cmd = (root / "runtime/src/nm_mali_cmdbuf.cpp").read_text(encoding="utf8")
    require(cmd.count("->sync_shadow_in()") == 8 and cmd.count("->sync_shadow_out()") == 4,
            "recheck all command-buffer shadow call sites")
    require(cmd.count("if (!sync_sh_reads(") == 2 and cmd.count("texture shadow readback failed") == 4,
            "missing shadow error handlers")
    return MOCK.replace("// POLICY", policy).replace("// METHODS", methods)


MOCK = r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>

// POLICY
struct Buffer {
    uint8_t *contents() { return nullptr; }
    uint64_t length() { return 0; }
};
struct Alloc { uint8_t *cpu_ptr; uint64_t size_bytes; };
struct Device {
    unsigned uploads=0, downloads=0, writes=0;
    bool fail=false;
    Device &backend() { return *this; }
    bool sync_cpu_to_gpu(Alloc &a,uint64_t offset,uint64_t size) {
        assert(offset==5 && size==a.size_bytes-5); ++uploads; return !fail;
    }
    bool sync_gpu_to_cpu(Alloc &a,uint64_t offset,uint64_t size) {
        assert(offset==5 && size==a.size_bytes-5); ++downloads; return !fail;
    }
    void bump_cpu_wc_write_gen() { ++writes; }
};
struct Rotation { std::atomic<bool> needs_in{true}; };
static uint32_t primary_plane_bpp(uint32_t fmt) { return fmt; }
static bool env_shadow_seed_skip_enabled() { return true; }
template<class... A> static void cpu_copy_rotated_surface(A...) { assert(false); }
#if defined(__APPLE__)
static void sys_dcache_flush(void *,size_t) {}
#endif
static uint32_t seed=4;
struct NmMaliTexture {
    bool is_shadow_alias_=true, is_iosurface_=true, shadow_synced_once_=false;
    uint32_t shadow_synced_seed_=0, row_stride_bytes_=0, shadow_host_bpr_=0;
    uint64_t primary_offset_=5, shadow_host_plane_bytes_=0, backing_buf_offset_=0;
    uint32_t backing_buf_row_stride_=0;
    uint8_t *shadow_host_ptr_=nullptr;
    struct { uint32_t width, height, format, rotation; } desc_{};
    Alloc alloc_{};
    Device *dev_=nullptr;
    Buffer *backing_buf_=nullptr;
    Rotation *rot_phys_state_=nullptr;
    uint32_t (*seed_reader_)()=[](){return seed;};
    bool sync_shadow_in();
    bool sync_shadow_out();
};
// METHODS

static void trial(unsigned width,unsigned height,unsigned bytes,unsigned pad) {
    ++seed;
    Device dev;
    NmMaliTexture t;
    t.dev_=&dev;
    t.desc_={width,height,bytes,0};
    const unsigned active=width*bytes;
    const unsigned src=active+pad, dst=(active+63u)&~63u;
    const size_t host_size=(height-1)*src+active, gpu_size=(height-1)*dst+active;
    std::vector<uint8_t> host(3+host_size+19,0x7c), gpu(5+gpu_size+23,0x3b);
    t.shadow_host_ptr_=host.data()+3;
    t.shadow_host_plane_bytes_=host_size;
    t.shadow_host_bpr_=src;
    t.row_stride_bytes_=dst;
    t.alloc_={gpu.data(),5+gpu_size};
    auto expected=gpu;
    for (unsigned y=0;y<height;++y) for(unsigned i=0;i<active;++i)
        expected[5+dst*y+i]=host[3+src*y+i]=uint8_t(y*17+i);
    assert(t.sync_shadow_in() && gpu==expected && dev.uploads==1 && dev.writes==1);
    assert(t.sync_shadow_in() && dev.uploads==1);
    ++seed;
    dev.fail=true;
    assert(t.sync_shadow_in()==!kRequireAliasSync);
    assert(t.shadow_synced_once_==!kRequireAliasSync);
    if (kRequireAliasSync) {
        assert(dev.writes==1 && t.shadow_synced_seed_!=seed);
        dev.fail=false;
        assert(t.sync_shadow_in() && dev.uploads==3 && t.shadow_synced_seed_==seed);
    }
    auto output=host;
    for (unsigned y=0;y<height;++y) for(unsigned i=0;i<active;++i)
        output[3+src*y+i]=gpu[5+dst*y+i]=uint8_t(125+y-i);
    const auto old=host;
    dev.fail=true;
    assert(t.sync_shadow_out()==!kRequireAliasSync);
    if (kRequireAliasSync) assert(host==old && !t.shadow_synced_once_);
    dev.fail=false;
    assert(t.sync_shadow_out() && host==output && dev.downloads==2);
    if (kRequireAliasSync) {
        ++seed;
        --t.shadow_host_plane_bytes_;
        const auto saved=gpu;
        assert(!t.sync_shadow_in() && !t.sync_shadow_out() && host==output && gpu==saved);
        ++t.shadow_host_plane_bytes_;
        --t.alloc_.size_bytes;
        assert(!t.sync_shadow_in() && !t.sync_shadow_out() && host==output && gpu==saved);
        assert(dev.uploads==3 && dev.downloads==2);
    }
}
int main() {
    trial(28,28,4,0);
    trial(28,28,8,1);
    trial(84,84,4,12);
    trial(64,1,4,0);
    trial(137,135,8,7);
    trial(1220,2712,8,32);
}
'''


if __name__ == "__main__":
    if len(sys.argv) < 3:
        raise SystemExit("test_shadow_sync.py NM_REPOSITORY CXX [FLAGS...]")
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        stage(Path(sys.argv[1]).resolve(), root)
        source = root / "shadow.cpp"
        source.write_text(fragments(root), encoding="utf8")
        binary = root / "shadow.exe"
        for arch, ios in ((12, True), (12, False), (13, True)):
            flags = [f"-DPAN_ARCH={arch}"] + (["-DNM_TARGET_IOS_24B156=1"] if ios else [])
            subprocess.run([*sys.argv[2:], "-std=c++20", "-Wall", "-Wextra", "-Werror",
                            "-UNDEBUG", *flags, source, "-o", binary], check=True)
            subprocess.run([binary], check=True)
            print(f"PASS shadow rows, cache errors and retry PAN_ARCH={arch} 24B156={ios}")

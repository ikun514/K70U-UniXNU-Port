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
    methods += src[src.index("bool NmMaliTexture::replace_region_ex("):
                   src.index("bool NmMaliTexture::get_bytes(")]
    methods += src[src.index("bool NmMaliTexture::get_bytes_ex("):
                   src.index("} // namespace nm::mali::rt", src.index("bool NmMaliTexture::get_bytes_ex("))]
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
    uint8_t *ptr;
    uint64_t bytes;
    uint8_t *contents() { return ptr; }
    uint64_t length() { return bytes; }
    bool sync_gpu_to_cpu(uint64_t, uint64_t) { assert(false); return false; }
    bool is_wc_staged() { return false; }
    bool is_slab_suballocated() { return false; }
    bool sync_cpu_to_gpu(uint64_t, uint64_t) { assert(false); return false; }
};
struct Alloc { uint8_t *cpu_ptr; uint64_t size_bytes; };
struct Device {
    unsigned uploads=0, downloads=0, writes=0, pitch=256;
    bool fail=false;
    Device &backend() { return *this; }
    bool sync_cpu_to_gpu(Alloc &a,uint64_t offset,uint64_t size) {
        assert((offset == 5 && size == a.size_bytes - 5) ||
               (offset == 5 + 11 * pitch && size == 3 * pitch && offset+size <= a.size_bytes));
        ++uploads;
        return !fail;
    }
    bool sync_gpu_to_cpu(Alloc &a,uint64_t offset,uint64_t size) {
        assert(offset==5 && size==a.size_bytes-5); ++downloads; return !fail;
    }
    void bump_cpu_wc_write_gen() { ++writes; }
};
struct Rotation { std::atomic<bool> needs_in{true}; };
static uint32_t primary_plane_bpp(uint32_t fmt) { return fmt; }
static bool skip_seed = true;
static bool env_shadow_seed_skip_enabled() { return skip_seed; }
enum { NM_MALI_CSF_TEX_3D = 3, NM_MALI_CSF_FMT_DEPTH32_FLOAT = 4 };
static bool is_dual_plane_ds(uint32_t) { return false; }
static bool nm_mali_csf_format_block_info(uint32_t fmt, uint32_t *x, uint32_t *y, uint32_t *size) {
    *x = *y = 1; *size = fmt;
    return true;
}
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
    struct { uint32_t width, height, format, rotation, tex_dim=2; } desc_{};
    bool memoryless_=false, ycbcr_source_=false;
    bool sync_ycbcr_if_dirty(bool) { assert(false); return false; }
    void wait_until_complete() {}
    bool get_bytes_ex(void *,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,
                      uint32_t,uint32_t,uint32_t,uint32_t,uint32_t);
    bool is_afbc() const { return false; }
    unsigned width() const { return desc_.width; }
    unsigned height() const { return desc_.height; }
    unsigned depth() const { return 1; }
    unsigned mipmap_level_count() const { return 1; }
    unsigned array_length() const { return 1; }
    unsigned format() const { return desc_.format; }
    uint32_t mip_row_stride_bytes(unsigned) const { return row_stride_bytes_; }
    uint64_t mip_byte_offset(unsigned, unsigned) const { return primary_offset_; }
    bool replace_region_ex(uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,
                           uint32_t,uint32_t,const void *,uint32_t,uint32_t);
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
// A producer changes the IOSurface after the first texture upload. Replacing
// a small rectangle must not restore the old shadow over the other pixels.
template<unsigned edge, unsigned bpp>
static void partial(bool advance_seed, bool enable_skip, bool fail_upload) {
    Device dev;
    NmMaliTexture t;
    t.dev_=&dev;
    t.desc_={edge,edge,bpp,0};
    constexpr unsigned src=edge*bpp, dst=(src+63)&~63u, rectPitch=8*bpp;
    dev.pitch=dst;
    std::vector<uint8_t> host(src*edge+21,0x7c), gpu(5+dst*edge+23,0x3b);
    t.shadow_host_ptr_=host.data()+3;
    t.shadow_host_plane_bytes_=src*edge;
    t.shadow_host_bpr_=src;
    t.row_stride_bytes_=dst;
    t.alloc_={gpu.data(),5+dst*edge};
    skip_seed=enable_skip;
    assert(t.sync_shadow_in());
    if (advance_seed) ++seed;
    for (unsigned y=0; y<edge; ++y)
        for (unsigned x=0; x<src; ++x) host[3+y*src+x]=uint8_t(y*17+x);
    auto expected=host;
    uint8_t rect[3*rectPitch];
    for (unsigned i=0;i<sizeof(rect);++i) rect[i]=uint8_t(255-i);
    if (!fail_upload)
        for (unsigned r=0;r<3;++r)
            std::memcpy(expected.data()+3+(11+r)*src+7*bpp, rect+r*rectPitch, 5*bpp);
    dev.fail=fail_upload;
    assert(t.replace_region_ex(7,11,0,5,3,1,0,0,rect,rectPitch,0) == !fail_upload);
    assert(host==expected);
    assert(dev.uploads==(fail_upload ? 2u : 3u) && dev.downloads==!fail_upload);
    for (unsigned y=0; y<edge; ++y)
        for (unsigned x=src; x<dst; ++x) assert(gpu[5+y*dst+x]==0x3b);
}
// The Metal buffer view can share an unaligned, padded bitmap with the CPU.
// CPU changes after view creation must survive both getBytes and a later edit.
static void buffer_bitmap(unsigned edge, unsigned src, bool read, bool fail_upload, unsigned bpp=4) {
    const unsigned dst=(edge*bpp+63)&~63u, offset=3, rectPitch=8*bpp;
    Device dev;
    dev.pitch=dst;
    NmMaliTexture t;
    std::vector<uint8_t> host(offset+src*edge+15,0x71), gpu(5+dst*edge+13,0x3b);
    Buffer buf{host.data(),offset+src*edge};
    t.dev_=&dev;
    t.desc_={edge,edge,bpp,0};
    t.backing_buf_=&buf;
    t.backing_buf_offset_=offset;
    t.backing_buf_row_stride_=src;
    t.row_stride_bytes_=dst;
    t.alloc_={gpu.data(),5+dst*edge};
    t.is_iosurface_=false;
    assert(t.sync_shadow_in());
    for (unsigned y=0; y<edge; ++y)
        for (unsigned x=0; x<bpp*edge; ++x) host[offset+y*src+x]=uint8_t(y*17+x);
    auto expected=host;
    dev.fail=fail_upload;
    if (read) {
        std::vector<uint8_t> out(src*edge+11,0x43), want=out;
        if (!fail_upload)
            for (unsigned y=0; y<edge; ++y)
                std::memcpy(want.data()+4+y*src,host.data()+offset+y*src,bpp*edge);
        assert(t.get_bytes_ex(out.data()+4,src,0,0,0,0,edge,edge,1,0,0)==!fail_upload);
        assert(out==want);
    } else {
        uint8_t rect[3*64];
        for (unsigned i=0;i<sizeof(rect);++i) rect[i]=uint8_t(255-i);
        if (!fail_upload)
            for (unsigned r=0;r<3;++r)
                std::memcpy(expected.data()+offset+(11+r)*src+7*bpp,rect+r*rectPitch,5*bpp);
        assert(t.replace_region_ex(7,11,0,5,3,1,0,0,rect,rectPitch,0)==!fail_upload);
    }
    assert(host==expected);
    assert(dev.downloads==!fail_upload && dev.uploads==((fail_upload || read) ? 2u : 3u));
    for (unsigned y=0; y<edge; ++y)
        for (unsigned x=bpp*edge; x<dst; ++x) assert(gpu[5+y*dst+x]==0x3b);
}
int main() {
    trial(28,28,4,0);
    trial(28,28,8,1);
    // The GT7 client-backed icon cases use 232 and 240 active bytes
    // per row. Also check a source that is already padded to 256.
    trial(58,58,4,0);
    trial(60,60,4,0);
    trial(60,60,4,16);
    trial(84,84,4,12);
    // XID 13613 contains these square 8-byte payload sizes. Exercise
    // tight source rows and an already padded 204-pixel row separately.
    for (unsigned edge : {28u, 60u, 84u, 136u, 204u}) trial(edge,edge,8,0);
    trial(204,204,8,32);
    trial(64,1,4,0);
    trial(137,135,8,7);
    trial(1220,2712,8,32);
    if (kRequireAliasSync) {
        for (bool read : {true, false})
            for (bool fail : {false, true}) {
                buffer_bitmap(58, 232, read, fail);
                buffer_bitmap(60, 240, read, fail);
                buffer_bitmap(60, 256, read, fail);
                buffer_bitmap(204, 1632, read, fail, 8);
                buffer_bitmap(204, 1664, read, fail, 8);
            }
        for (bool advance : {false, true})
            for (bool skip : {false, true})
                for (bool fail : {false, true}) {
                    partial<56,4>(advance, skip, fail);
                    partial<204,8>(advance, skip, fail);
                }
    }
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
            print(f"PASS shadow rows, buffer views, cache errors and retry PAN_ARCH={arch} 24B156={ios}")

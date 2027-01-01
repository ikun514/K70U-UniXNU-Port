// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifdef NDEBUG
#error "Run blend checks with assertions"
#endif
#include "RothkoBlend.hpp"
#include <cassert>
#include <cstdio>

using namespace nm::mali::rt;
alignas(4096) static uint8_t code[4096], stream[4096], dst[13365248], src[36864];
static NmGpuAllocation shader{1,0x100000000,code,sizeof(code),true};
static NmGpuAllocation data{2,0x200000000,stream,sizeof(stream)};
static NmGpuAllocation output{3,0x210000000,dst,sizeof(dst)};
static NmGpuAllocation layer{4,0x220000000,src,sizeof(src)};
static constexpr RothkoBlendRect area{1050,189,90,89};

struct Mock {
    unsigned step = 0, fail = 0;
    uint64_t completion = 1;
    RothkoReadback mode = RothkoReadback::updated_pages;
    bool sync_cpu_to_gpu(const NmGpuAllocation &bo, uint64_t off, uint64_t n) {
        assert(!off && n == 4096 && bo.handle == step+1);
        return ++step != fail;
    }
    bool submit_batch_flags_on(unsigned q, const NmMaliGpuArena &arena,
                               const NmMaliCsfBatchOut &b, unsigned flags, std::string &) {
        assert(step == 2 && q == 1 && !flags && b.compute_op_count == 1);
        assert(b.cs_bytes == 168 && b.cs_gpu_va == data.gpu_va+64 && arena.used == 232);
        uint64_t args[4], words[21];
        std::memcpy(args,code+0x180,sizeof(args));
        std::memcpy(words,stream+64,sizeof(words));
        assert(args[0] == output.gpu_va + 189*4928+1050*4);
        assert(args[1] == layer.gpu_va + 2*384+2*4);
        assert(args[2] == ((89ULL << 32) | 45));
        assert(args[3] == ((384ULL << 32) | 4928));
        assert(words[12] == rothko_csf_v12_move32(37,6));
        assert(words[13] == rothko_csf_v12_move32(38,23));
        assert(words[18] == rothko_csf_v12_move64(0,data.gpu_va+8));
        return ++step != fail;
    }
    bool sync_gpu_to_cpu(const NmGpuAllocation &bo, uint64_t off, uint64_t n) {
        if (step == 3) {
            assert(bo.handle == data.handle && off == 0 && n == 64);
            uint64_t prior;
            std::memcpy(&prior,stream+8,8);
            assert(!prior);
            std::memcpy(stream+8,&completion,8);
        } else {
            assert(step == 4 && bo.handle == output.handle);
            if (mode == RothkoReadback::full_plane) assert(!off && n == sizeof(dst));
            else assert(off == 933888 && n == 438272);
        }
        return ++step != fail;
    }
};

int main() {
    const RothkoLayer screen{output,1220,2712,4928};
    const RothkoLayer sprite{layer,96,96,384};
    RothkoBlendSpan span{};
    assert(rothko_layer_span(screen,{0,0,1220,2712},span));
    assert(span.offset == 0 && span.bytes == sizeof(dst));
    assert(rothko_layer_span(screen,{0,71,1220,128},span));
    assert(span.offset == 348160 && span.bytes == 634880);
    assert(rothko_layer_span(screen,{1098,2587,122,125},span));
    assert(span.offset == 12750848 && span.bytes == 614400);
    assert(rothko_layer_span(sprite,{2,2,90,89},span) && !span.offset && span.bytes == 36864);
    assert(!rothko_layer_span(sprite,{0,0,89,89},span));
    assert(!rothko_layer_span(sprite,{2,UINT32_MAX,90,89},span));
    assert(!rothko_layer_span(sprite,{2,2,UINT32_MAX-1,89},span));
    assert(!rothko_layer_span({layer,96,96,376},{0,0,90,89},span));
    assert(over_ref(0xff004000, premul_px(255,0,0,128)) == 0xff002080);
    auto run = [&](Mock &mock, const RothkoLayer &srcLayer, uint32_t x) {
        uint64_t ticks = 0, wait = 123;
        std::string error;
        bool ok = rothko_blend_layer(mock,shader,data,screen,srcLayer,area,x,2,4,mock.mode,
                                     [&] { return ++ticks; },wait,error);
        if (ok) assert(wait == 1 && error.empty());
        return ok;
    };
    for (unsigned fail = 0; fail <= 5; ++fail) {
        Mock mock{0,fail};
        assert(run(mock,sprite,2) == !fail);
        assert(mock.step == (fail ? fail : 5));
    }
    for (auto count : {0u,2u}) {
        Mock stale{0,0,count};
        assert(!run(stale,sprite,2) && stale.step == 4);
    }
    Mock audit{0,0,1,RothkoReadback::full_plane};
    assert(run(audit,sprite,2) && audit.step == 5);
    Mock bad;
    assert(!run(bad,sprite,3) && !run(bad,sprite,8));
    assert(!run(bad,screen,2));
    for (unsigned i=0;i<5;++i) {
        auto b = layer;
        if (i==0) b.cpu_ptr = output.cpu_ptr+4096;
        if (i==1) b.gpu_va = output.gpu_va+4096;
        if (i==2) b.size_bytes -= 4096;
        if (i==3) b.handle = data.handle;
        if (i==4) b.executable = true;
        assert(!run(bad,{b,96,96,384},2));
    }
    assert(!bad.step);
    std::puts("PASS clipped G720 layer geometry, sync ranges and completion failures");
}

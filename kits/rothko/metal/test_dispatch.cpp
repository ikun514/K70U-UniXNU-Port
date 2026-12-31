// SPDX-License-Identifier: BSD-2-Clause-Patent
#define ROTHKO_LAB_GPU_TILE 1
#define ROTHKO_LAB_GPU_AIR 1
#define ROTHKO_LAB_GPU_PAIR 1
#define ROTHKO_LAB_GPU_BLEND 1
#if defined(ROTHKO_LAB_GPU_BAND)
#define ROTHKO_LAB_GPU_STREAM 1
#define ROTHKO_LAB_GPU_SURFACE 1
#define ROTHKO_LAB_GPU_OVER 1
#endif
#include "BlendDispatch.h"
#include <cassert>
#include <cstdio>
using namespace RothkoCsf;

#if defined(ROTHKO_LAB_GPU_OVER) && !defined(ROTHKO_LAB_GPU_BAND)
#include "OverQueue.h"
#include <initializer_list>
struct Arguments {
    unsigned version, selector;
    unsigned asyncWakePort, asyncReferenceCount, scalarInputCount, scalarOutputCount;
    unsigned structureInputSize, structureOutputSize, structureOutputDescriptorSize;
    void *asyncReference, *structureInputDescriptor, *structureOutputDescriptor;
    void *structureVariableOutputData, *structureInput, *structureOutput;
};
static void commandTests(const Arena &arena, uint8_t *cpu, const uint8_t *bg,
                         const uint8_t *fg, const uint64_t (&reference)[24][18]) {
    using Q = OverCommand;
    using C = Compute;
    struct Memory {
        uint8_t *bytes;
        uint64_t read64(unsigned off) {
            uint64_t value;
            __builtin_memcpy(&value,bytes+off,sizeof(value));
            return value;
        }
        void put(unsigned off, uint64_t value) {
            __builtin_memcpy(bytes+off,&value,sizeof(value));
        }
    } bus{cpu};
    struct Client {
        Q command{};
        unsigned refs=1;
        void retain() { assert(refs==1); ++refs; }
        void release() { assert(refs==2); --refs; }
    };
    for (unsigned scenario=0;scenario<12;++scenario) {
        Client client{},other{};
        OverQueue<Client> queue{};
        Q &q=client.command;
        assert(!queue.post(client) && !queue.claim());
        RothkoOverInput input{};
        RothkoOverOutput output{};
        input.version=1; input.width=32; input.height=12;
        for (unsigned y=0; y<12; ++y) {
            memcpy(input.background+y*32,bg+y*148,128);
            memcpy(input.foreground+y*32,fg+y*132,128);
        }
        assert(!q.claim() && !q.enqueue(&input,sizeof(input))); // missing tag
        input.tag=73;
        assert(!q.enqueue(nullptr,sizeof(input)));
        assert(!q.enqueue(&input,sizeof(input)-1) && !q.enqueue(&input,sizeof(input)+1));
        input.version=2; assert(!q.enqueue(&input,sizeof(input))); input.version=1;
        input.width=33; assert(!q.enqueue(&input,sizeof(input))); input.width=32;
        input.foreground[0]=255; assert(!q.enqueue(&input,sizeof(input))); input.foreground[0]=0;
        unsigned bytes=4;
        assert(!q.method(RothkoOverSubmit,&input,sizeof(input),&output,bytes) && !bytes);
        assert(!q.method(999,&input,sizeof(input),nullptr,bytes));
        Arguments a{};
        a.version=2; a.selector=RothkoOverSubmit;
        a.structureInput=&input; a.structureInputSize=sizeof(input);
        for (auto field:{&Arguments::asyncWakePort,&Arguments::asyncReferenceCount,
                         &Arguments::scalarInputCount,&Arguments::scalarOutputCount,
                         &Arguments::structureOutputDescriptorSize}) {
            auto bad=a;
            bad.*field=1;
            assert(!overExternal(q,a.selector,bad,2));
            assert(!bad.scalarOutputCount && !bad.structureOutputDescriptorSize);
        }
        for (auto field:{&Arguments::asyncReference,&Arguments::structureInputDescriptor,
                         &Arguments::structureOutputDescriptor,&Arguments::structureVariableOutputData}) {
            auto bad=a;
            bad.*field=&input;
            assert(!overExternal(q,a.selector,bad,2));
        }
        assert(!overExternal(q,a.selector,a,1) && !overExternal(q,1,a,2));
        assert(overExternal(q,a.selector,a,2) && !a.structureOutputSize);
        assert(!q.method(RothkoOverSubmit,&input,sizeof(input),nullptr,bytes));
        auto status=[&]() {
            uint32_t code=~0u;
            Arguments query{};
            query.version=2; query.selector=RothkoOverStatus;
            query.structureOutput=&code; query.structureOutputSize=sizeof(code);
            assert(overExternal(q,query.selector,query,2) && query.structureOutputSize==sizeof(code));
            return code;
        };
        assert(status()==RothkoOverPending);
        assert(queue.post(client) && client.refs==2);
        assert(other.command.enqueue(&input,sizeof(input)));
        assert(!queue.post(other) && other.refs==1 && !queue.post(client));
        OverQueue<Client> cancelled{};
        assert(cancelled.post(other) && other.refs==2);
        cancelled.stop(); cancelled.stop();
        assert(!cancelled.claim() && other.refs==1 && other.command.state()==Q::closed);
        memset(&input,0,sizeof(input));
        assert(!q.take(&output,sizeof(output)));
        if (scenario==1) {
            q.close(); q.close();
            assert(!queue.claim() && q.state()==Q::closed && client.refs==1);
            continue;
        }
        auto *w=queue.claim();
        assert(w && !q.claim() && q.state()==Q::running);
        auto &job=w->job;
        memset(cpu,0,arena.bytes());
        assert(job.prepare(arena,cpu,true));
        if (scenario==2) q.close();
        for (unsigned y=0; y<24; ++y) {
            auto *row=cpu+job.resultOff+C::offset(y,0);
            assert(!memcmp(row,y<12 ? bg+y*148 : fg+(y-12)*132,128));
            if (y<12) memcpy(row,reference[y]+1,128);
        }
        auto &s=w->submit;
        s.phase=Submit::extracted;
        s.extract=job.end()-(scenario==3 ? 8 : 0);
        s.terminated=scenario!=4;
        s.firstExtract=C::basicBytes;
        s.fencePolls=1; s.fenceSync=1; s.published=C::imageBytes;
        bus.put(job.resultOff+0x140,C::firstExpected);
        bus.put(job.resultOff+0x148,scenario==5 ? 0 : 1);
        bus.put(job.resultOff+0x100,C::expected);
        bus.put(job.resultOff+0x108,scenario==6 ? 2 : 1);
        if (scenario==7) cpu[job.resultOff+C::offset(23,16)]^=1;
        if (scenario==8) cpu[job.resultOff+C::offset(11,15)]^=1;
        if (scenario==9) cpu[job.resultOff+C::offset(12,0)]^=1;
        s.verify(bus,job);
        if (scenario==11) q.close();
        queue.stop();
        assert(!queue.claim() && client.refs==2);
        assert(queue.retire(scenario!=10,true)==(scenario==0));
        if (scenario==10) {
            assert(client.refs==2 && status()==RothkoOverFailed);
            assert(!queue.retire(false,false) && client.refs==2);
            assert(!queue.retire(true,true));
        }
        assert(!queue.retire(true,true) && client.refs==1);
        if (scenario) {
            assert(status()==RothkoOverFailed);
            bytes=sizeof(output);
            assert(!q.method(RothkoOverTake,nullptr,0,&output,bytes) && !bytes && !output.tag);
            assert(q.state()==((scenario==2 || scenario==11) ? Q::closed : Q::failed));
            continue;
        }
        assert(!q.take(nullptr,sizeof(output)) && !q.take(&output,sizeof(output)-1));
        assert(status()==RothkoOverReady);
        bytes=sizeof(output);
        assert(!q.method(RothkoOverTake,&input,sizeof(input),&output,bytes) && !bytes);
        Arguments read{};
        read.version=2; read.selector=RothkoOverTake;
        read.structureOutput=&output; read.structureOutputSize=sizeof(output);
        assert(overExternal(q,read.selector,read,2) && read.structureOutputSize==sizeof(output));
        assert(!overExternal(q,read.selector,read,2) && !read.structureOutputSize);
        assert(output.tag==73 && output.version==1 && output.width==32 && output.height==12);
        for (unsigned y=0; y<12; ++y)
            assert(!memcmp(output.pixels+y*32,reference[y]+1,128));
        assert(q.state()==Q::consumed);
    }
    puts("Command lifetime, eleven negative scenarios and 384 LLVM output pixels passed");
}
#endif

int main(int argc, char **argv) {
#if defined(ROTHKO_LAB_GPU_OVER)
    constexpr unsigned rows = 12, binaryBytes = 896;
    assert(argc==2);
#else
    (void)argv;
    assert(argc==1);
    constexpr unsigned rows = 24, binaryBytes = 512;
#endif
#if defined(ROTHKO_LAB_GPU_BAND)
    constexpr unsigned groups=77, bytes=117504, shader=0x0803d000;
#else
    constexpr unsigned groups=2, bytes=3456, shader=0x08021000;
#endif
    using E = BlendDispatch::Error;
    NmMaliCsfHwProps hw{};
    hw.gpu_id = 0xc8700008;
    hw.gpu_variant = 4;
    NmMaliCsfShaderDesc s{};
    s.stage = NM_MALI_CSF_STAGE_COMPUTE;
    s.code_gpu_va = shader+0x200;
    s.code_bytes = binaryBytes;
    s.work_reg_count = 32;
    s.preload_mask = 0x0680000000000000ULL;
    s.local_size[0]=8; s.local_size[1]=4; s.local_size[2]=1;
    s.writes_global = true;
    NmMaliCsfBufferBinding buffer{};
    buffer.gpu_va = 0x08020200;
    buffer.size_bytes = bytes;
    NmMaliCsfComputeDispatch d{};
    d.shader=&s;
    d.bindings.buffers=&buffer;
    d.bindings.buffer_count=1;
    d.grid_x=groups; d.grid_y=rows/4; d.grid_z=1;

    const uint64_t reference[] = {
        0x0110000000000000ULL | (shader+0x120), 0x0108000000000000, 0x0221000000000c07,
        0x0225000000000000ULL | groups, 0x0226000000000000 | (rows/4), 0x0400000000040001,
        0x0300000000080000
    };
    BlendDispatch out{};
    auto check = [&](E expected) {
        assert(out.lower(hw,d,airTile,sizeof(airTile))==expected);
        if (expected == E::ok) assert(!memcmp(out.words,reference,sizeof(reference)));
        else for (auto w: out.words) assert(!w);
    };
    check(E::ok);
    d.local_size_x=8; d.local_size_y=4; d.local_size_z=1;
    d.total_grid_x=groups; d.threads_per_grid_y=rows;
    d.threads_per_grid_x=groups*8;
    --d.total_grid_x; check(E::geometry); ++d.total_grid_x;
    --d.threads_per_grid_x; check(E::geometry); ++d.threads_per_grid_x;
    d.total_grid_y = rows==12 ? 6 : 3; check(E::geometry); d.total_grid_y=rows/4;
    d.grid_y = rows==12 ? 6 : 3; check(E::geometry); d.grid_y=rows/4;
    check(E::ok);
    hw.gpu_id=NM_MALI_CSF_GPU_ID_VIOLIN_G925; check(E::device); hw.gpu_id=0xc8700008;
    d.base_global_x=1; check(E::geometry); d.base_global_x=0;
    d.local_size_z=2; check(E::geometry); d.local_size_z=1;
    ++d.grid_x; check(E::geometry); --d.grid_x;
    d.threads_per_grid_y=rows-1; check(E::geometry); d.threads_per_grid_y=rows;
    d.repeat_count=2; check(E::geometry); d.repeat_count=1;
    s.preload_mask^=1; check(E::program); s.preload_mask^=1;
    s.code_gpu_va+=8; check(E::program); s.code_gpu_va-=8;
    s.tls_size_bytes=1; check(E::resources); s.tls_size_bytes=0;
    d.bindings.texture_count=1; check(E::resources); d.bindings.texture_count=0;
    --buffer.size_bytes; check(E::resources); ++buffer.size_bytes;
    ++buffer.gpu_va; check(E::resources); --buffer.gpu_va;
    check(E::ok);
    // A minimal synthetic layout exercises the same allocation and command
    // builder used on the phone, without firmware or any hardware access.
    const uint32_t header[] = {
        0xc3f13a6e, 3, 0, 0, 92,
        24 << 8, 5, 0x800000, 0x820000, 92, 96,
        24 << 8, 3 | sharedFlag, 0x4000000, 0x400c000, 0, 0,
        24 << 8, 3 | protectedFlag, 0x5000000, 0x5001000, 0, 0, 0xaabbccdd
    };
    alignas(4096) static uint8_t cpu[512*1024];
    Arena arena{};
    assert(arena.plan(reinterpret_cast<const uint8_t *>(header),sizeof(header),true));
    assert(arena.bytes() <= sizeof(cpu));
    static Compute job{};
#if defined(ROTHKO_LAB_GPU_BAND)
    static uint32_t bg[12*1220], fg[12*1220];
    for (unsigned i=0; i<12*1220; ++i) {
        const unsigned a=i%256, b=(i*79+255)%256;
        fg[i]=a | ((i*31%(a+1))<<8) | (a<<24);
        bg[i]=i*17%(b+1) | (b<<8) | (((i*53+1)%(b+1))<<16) | (b<<24);
    }
    assert(job.surface.layers.bind({bg,sizeof(bg),4880},{fg,sizeof(fg),4880}));
    job.surface.ready=1;
#elif defined(ROTHKO_LAB_GPU_OVER)
    assert(!job.prepare(arena,cpu,true));
    uint8_t bg[12*148+1]{}, fg[12*132+1]{};
    OverTile::Plane dst{bg+1,11*148+128,148}, src{fg+1,11*132+128,132};
    for (unsigned i=0; i<384; ++i) {
        unsigned a=i%256,b=(i*79+255)%256;
        uint8_t *f=fg+1+i/32*132+i%32*4, *d0=bg+1+i/32*148+i%32*4;
        f[0]=a; f[1]=i*31%(a+1); f[3]=a;
        d0[0]=i*17%(b+1); d0[1]=b; d0[2]=(i*53+1)%(b+1); d0[3]=b;
    }
    --src.length; assert(!job.layers.bind(dst,src)); ++src.length;
    dst.stride=UINT64_MAX; assert(!job.layers.bind(dst,src)); dst.stride=148;
    fg[1]=1; assert(!job.layers.bind(dst,src)); fg[1]=0;
    assert(job.layers.bind(dst,src) && !job.layers.bind(dst,src));
    assert(!job.prepare(arena,cpu,false));
#endif
    assert(job.prepare(arena,cpu,true) && job.insert == 480);
#if defined(ROTHKO_LAB_GPU_OVER)
#if defined(ROTHKO_LAB_GPU_BAND)
    assert(job.bindSurface(cpu,sizeof(cpu)));
#endif
    FILE *file=fopen(argv[1],"rb");
    static uint64_t expected[24][Compute::pairs+2];
    assert(file && fread(expected,1,sizeof(expected),file)==sizeof(expected));
    assert(fgetc(file)==EOF && !ferror(file));
    fclose(file);
    for (unsigned y=0; y<24; ++y) {
        const auto *staged=cpu+job.resultOff+Compute::offset(y,0)-8;
        assert(!memcmp(staged,expected[y],8));
        assert(!memcmp(staged+Compute::stride-8,expected[y]+Compute::pairs+1,8));
#if defined(ROTHKO_LAB_GPU_BAND)
        assert(!memcmp(staged+8,(y<12 ? bg+y*1220 : fg+(y-12)*1220),4880));
#else
        assert(!memcmp(staged+8,(y<12 ? bg+1+y*148 : fg+1+(y-12)*132),128));
#endif
        for (unsigned x=0; x<Compute::width; ++x)
            assert(job.expectedPixel(x,y)==uint32_t(expected[y][1+x/2]>>((x%2)*32)));
    }
#endif
    assert(!memcmp(job.tail+17,out.words,sizeof(out.words)));
    assert(!memcmp(cpu+job.shaderOff+0x200,airTile,sizeof(airTile)));
    uint64_t altered[binaryBytes/8];
    memcpy(altered,airTile,sizeof(altered));
    altered[binaryBytes/8-1]^=1;
    assert(out.lower(hw,d,altered,sizeof(altered))==E::program);
    for (auto w: out.words) assert(!w);
#if defined(ROTHKO_LAB_GPU_OVER) && !defined(ROTHKO_LAB_GPU_BAND)
    commandTests(arena,cpu,bg+1,fg+1,expected);
#endif
    puts("NativeMaliMetal grid and binding match all seven reviewed G720 CS words");
}

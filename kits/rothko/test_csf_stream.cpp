// SPDX-License-Identifier: BSD-2-Clause-Patent
#define ROTHKO_LAB_GPU_STREAM 1
#include "CsfStream.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <memory>

using namespace RothkoCsf;
using S = Submit;
using C = Compute;
using Tile = RothkoTile::SurfaceTile;
static constexpr unsigned stride = 4992;
static unsigned char frame[stride*Tile::lines];
struct Bus {
    C job{};
    FrameStream queue{};
    alignas(4096) uint8_t memory[0x21000+Arena::resultBytes]{};
    unsigned pages[0x8000/4]{}, pos=0, us=0, flushed=0, ready=0, test=0, bells=0;
    void offer(unsigned seq) {
        uint32_t pixel=seq*0x123456;
        memcpy(frame+(Tile::h/2)*stride+16*4,&pixel,4);
        queue.offer(job,frame,sizeof(frame),stride,seq,seq==1 ? 60000100 : 140000101);
    }
    void setup(unsigned scenario) {
        test=scenario;
        job.offscreen=true;
        job.insert=job.end();
        job.ringOff=0x10000;
        job.resultOff=0x20000;
        job.tail[0]=1;
        job.tail[C::imageBytes/8-1]=0x2500000200000000ULL;
        offer(1);
        assert(!job.surface.published());
        queue.arm(100);
        assert(!queue.accepts(99) && !queue.accepts(60000099));
        assert(queue.accepts(60000100) && queue.accepts(140000099));
        queue.offer(job,frame,sizeof(frame),stride,1,140000100);
        assert(!job.surface.published());
        offer(1);
        for (unsigned y=0; y<C::height; ++y) {
            store(C::offset(y,0)-8,C::guard);
            store(C::offset(y,C::pairs),C::guard);
        }
        assert(!job.bindSurface(memory,job.resultOff+Arena::resultBytes-1));
        assert(job.bindSurface(memory,sizeof(memory)));
        put(0,0x03060000); put(0x1004,0x4003000); put(0x1008,0x4007000);
        put(0x100c,0x6c00); put(0x1010,0x6c00); put(0x1014,8); put(0x1018,12);
        put(0x1040,0x7107f); put(0x1044,0x4003400); put(0x1048,0x4007200);
        assert(!queue.retire(job,1) && !job.publish(memory,sizeof(memory),C::frames));
    }
    void store(unsigned offset,uint64_t value) {
        memcpy(memory+job.resultOff+offset,&value,8);
    }
    void put(unsigned off,unsigned x) { assert(off<sizeof(pages)); pages[off/4]=x; }
    unsigned load(unsigned off) { assert(off<sizeof(pages)); return pages[off/4]; }
    unsigned cores() { return 0x7700bb; }
    unsigned shaderReady() {
#if defined(ROTHKO_LAB_GPU_ALL_CORES)
        return pos==480 ? 0x30000 : 1;
#else
        return 1;
#endif
    }
    unsigned status() { return 1; }
    bool fault() { return test==8 && flushed==1; }
    unsigned now() { return us; }
    void delay() { us+=10; }
    void pause() {
        us+=1000;
        if (!ready || !queue.frames[ready-1].available || queue.frames[ready-1].retired) return;
        if (test==1 && ready==2) return;
        if (ready>=3 && ready<C::frames) {
            // An early swap must not overwrite either old slot.
            offer(ready+1);
            assert(!queue.frames[ready].offered && job.source(ready).frame==ready-1);
            if (test==12 && ready==3) return;
        }
        assert(queue.retire(job,ready) && !queue.retire(job,ready));
        if (ready==1 && test==2) return;
        if (ready<C::frames) {
            if (test==13 && ready==3) return; // old ready bit is still set
            offer(ready+1);
            if (ready>=3) {
                assert(job.source(ready).frame==ready+1);
                offer(ready-1);
                assert(job.source(ready).frame==ready+1);
                assert(!queue.retire(job,ready-1));
            }
        }
    }
    bool publish(const C &c) { return c.publish(memory,sizeof(memory)); }
    bool stage(const FrameStream &q,const C &c,unsigned i) {
        if (test==3) memory[c.ringOff+c.end()]=1;
        if (test==4) memory[c.ringOff+512]=1;
        return q.stage(memory,sizeof(memory),c,i);
    }
    void insert(const C &,unsigned end) {
        assert(end==(!pos?168:pos==168?480:pos+256));
        us += end==168 ? 93 : end/256*17;
        pos=end;
    }
    void ring() {
        ++bells;
        if (bells==2) {
            assert(load(S::gi+0x20)==0x7700bb && !load(S::gi+0x24));
#if defined(ROTHKO_LAB_GPU_ALL_CORES)
            assert(load(S::gi+0x34)==12);
#else
            assert(load(S::gi+0x34)==1);
#endif
        }
        put(S::out,load(S::in));
        put(S::out+8,load(S::in+8));
        put(S::go,load(S::gi));
        put(S::go+8,load(S::gi+8));
        if (!(load(S::gi)&7)) return;
        put(S::so,1);
        if (pos==168) {store(0x140,C::firstExpected); store(0x148,1);}
        if (pos<480) return;
        const unsigned n=pos/256;
        store(0x100,C::expected);
        store(0x108,n==2 && test==5 ? 3 : n==2 && test==6 ? 1 : n);
        for (unsigned y=0; y<C::height; ++y) {
            for (unsigned x=0; x<C::width; ++x) {
                auto *p=memory+job.resultOff+C::offset(y,x/2)+(x%2)*4;
                uint32_t v;
                memcpy(&v,p,4);
                assert(v==job.source(n-1).input()[y*C::width+x]);
                v=job.source(n-1).expected(x,y);
                memcpy(p,&v,4);
            }
        }
#if defined(ROTHKO_LAB_GPU_RECYCLE)
        // Only the alpha byte of a black foreground pixel is stale.
        // The visible output and the sync count remain correct.
        if (test==15 && n==4) {
            auto *p=memory+job.resultOff+C::offset(Tile::h,0);
            assert(p[3]==225);
            p[3]=224;
        }
#endif
        if (test==14 && n==C::frames) store(C::offset(23,C::pairs),0);
        if (test==7 && n==2) store(0x200,0);
        if (test==9 && n==2) store(C::offset(23,C::pairs-1),0);
    }
    unsigned views=0;
    uint64_t snapshot[C::height*C::stride/8]{};
    const volatile uint64_t *beginImage(unsigned off,unsigned length) {
        assert(off==job.resultOff+512 && length==sizeof(snapshot));
        assert(flushed==views+1 || (flushed==C::frames && views==C::frames));
        if (test==11 && flushed==2) return nullptr;
        ++views;
        memcpy(snapshot,memory+off,length);
        return snapshot;
    }
    uint64_t read64(unsigned off) {
        assert(off < job.resultOff+512);
        if (off==0xf000) return pos;
        uint64_t v;
        assert(off>=job.resultOff && off+8<=sizeof(memory));
        memcpy(&v,memory+off,8);
        return v;
    }
    bool flush() { us+=41; return ++flushed!=2 || test!=10; }
    void work(unsigned seq,uint64_t untilSync,uint64_t verify) {
        assert(seq==ready+1 && untilSync==seq*17 && verify==41);
    }
    void confirm(unsigned seq,unsigned end,unsigned count,unsigned rows,unsigned guards) {
        assert(seq==++ready && count==seq && end==pos && flushed==seq);
        assert(rows==0xffffff && guards==rows);
        const unsigned i=seq-1;
        const auto &tile=job.source(i);
        assert(tile.frame==seq && tile.top==0 && tile.left==0);
        assert(uint32_t(queue.pixels(i)[Tile::h/2*C::pairs+8])==tile.expected(16,Tile::h/2));
#if defined(ROTHKO_LAB_GPU_OVER)
        const unsigned center=Tile::h/2*C::width+16;
        assert(tile.input()[center]==(0xff000000u|i*0x123456u));
        assert((tile.input()[center+Tile::count]>>24)==(i<3 ? 96+i*64 : 222+i));
        assert(tile.expected(16,Tile::h/2)!=tile.input()[center]);
#endif
    }
    bool stream(S &s,const C &c) { return queue.run(*this,s,c); }
};

int main() {
#if defined(ROTHKO_LAB_GPU_BAND)
    {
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
        constexpr uint64_t bus = 0x10000000;
        assert(arena.stage(cpu,bus,sizeof(cpu),[](const Segment &) { return 0x14u; }));
        Tables tables{reinterpret_cast<Tables::Page *>(cpu),arena.tables(),arena.tables(),bus,0};
        for (unsigned va=C::result; va<C::shader; va+=pageSize)
            assert((tables.lookup(va)&(Tables::xn|Tables::ro))==Tables::xn);
        assert((tables.lookup(C::shader)&(Tables::xn|Tables::ro))==Tables::ro);
        assert(!tables.lookup(C::shader+pageSize));
        auto job = std::make_unique<C>();
        assert(job->prepare(arena,cpu,true));
        unsigned off = 0;
        assert(!arena.resolve(C::result,Arena::resultBytes+1,off));
        assert(job->shaderOff==job->resultOff+Arena::resultBytes);
        assert(!memcmp(cpu+job->shaderOff+0x200,airTile,sizeof(airTile)));
        unsigned gx = 0;
        auto record = [&](unsigned op, unsigned reg, uint64_t value) {
            if (op==2 && reg==37) gx = unsigned(value);
        };
        assert(!C::emitAir(record,76,3,1,8,4,1) && !gx);
        assert(C::emitAir(record,77,3,1,8,4,1) && gx==77);
    }
#endif
#if defined(ROTHKO_LAB_GPU_OVER)
    {
        Tile crop{};
        auto write = [](unsigned x, unsigned y, uint32_t color) {
            memcpy(frame+y*stride+x*4,&color,4);
        };
        for (unsigned i=0; i<49; ++i) write(13+i%7,3+i/7,0x010101);
        assert(!crop.offer(frame,sizeof(frame),stride,1));
        assert(!crop.published() && !crop.layers.ready);
        write(48,6,2);
        assert(crop.offer(frame,sizeof(frame),stride,1));
        assert(crop.left==(Tile::w==32 ? 32 : 0) && crop.top==0 && crop.expected(48-crop.left,6)==0xff000001);
        memset(frame,0,sizeof(frame));
    }
#endif
    constexpr unsigned failures=C::frames>3 ? 15 : 11;
    static_assert(C::slots==3);
    for (unsigned test=0;test<=failures;++test) {
        auto storage = std::make_unique<Bus>();
        Bus &b = *storage;
        b.setup(test);
        S submit{};
        submit.run(b,b.job);
        submit.verify(b,b.job);
        assert(submit.terminated == (test!=8));
        if (!test) {
            assert(submit.phase==S::completed && submit.extract==C::tileStart*C::frames+C::imageBytes && submit.count==C::frames);
#if defined(ROTHKO_LAB_GPU_ALL_CORES)
            assert(submit.peakReady==0x30000 && submit.seen==0x30001);
#endif
            assert(b.views==C::frames+1 && b.queue.completed==C::frames &&
                   b.ready==C::frames && b.bells==C::frames+4);
            assert(!b.queue.allRetired());
            assert(!b.queue.retire(b.job,C::frames+1) && !b.queue.allRetired());
            assert(b.queue.retire(b.job,C::frames) && b.queue.allRetired());
            assert(b.job.surface.frame==1);
        } else if (test>11) {
            assert(submit.phase==S::failed && !b.queue.allRetired());
            assert(b.queue.reason==(test==12 ? 6u : test==13 ? 1u : 5u));
            assert(b.ready==(test==14 ? C::frames-1 : 3u));
        } else {
            assert(submit.phase==S::failed && b.queue.completed<2 && b.pos<=736);
            assert(!b.queue.frames[2].available);
        }
    }
    printf("%u swaps in one CSG and %u failure paths passed\n",C::frames,failures);
}

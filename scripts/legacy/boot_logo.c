// SPDX-License-Identifier: BSD-2-Clause-Patent
// Physical return from PE_init_platform. LAB_REFRESH additionally submits
// one command-mode frame on the already configured N12 36 display.
typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;
#define FB 0xfd91f000UL
#define STRIDE 1248
#define WIDTH 1220
#define HEIGHT 2712
#define PAGE_PIXELS (STRIDE * 2720)
#define PICTURE 384
#define X ((WIDTH-PICTURE)/2)
#define Y ((HEIGHT-PICTURE)/2+30)

static u32 be(const u8 *p) {
    return __builtin_bswap32(*(const u32 *)p);
}

static int same(const u8 *a, const char *b, u32 n) {
    for (u32 i=0; i<n; ++i) if (a[i] != (u8)b[i]) return 0;
    return 1;
}

// Recognize the live videolfb record and the exact independent reservation.
// Never derive a writable pointer from device-tree data.
static int display(const u8 *dt) {
    if (be(dt) != 0xd00dfeed) return 0;
    u32 size=be(dt+4), start=be(dt+8), bytes=be(dt+36);
    if (size<40 || size>0x400000 || start<40 || start>size ||
        bytes>size-start || bytes<80 || (start&3)) return 0;
    static const char panel[]="n12_36_02_0b_dsc_cmd_lcm_drv";
    int tag=0, reserved=0;
#ifdef LAB_REFRESH
    u32 regs=0;
#endif
    for (u32 i=start+12; i+16<=start+bytes; i+=4) {
        const u8 *p=dt+i;
        if (be(p-12)!=3) continue;
        u32 n=be(p-8);
#ifdef LAB_REFRESH
        if (n==16 && !be(p) && !be(p+8) && be(p+12)==4096) {
            u32 addr=be(p+4);
            if (addr==0x1420a000) regs|=1;
            for (u32 s=0;s<2;s++)
                for (u32 j=0;j<3;j++)
                    if (addr==0x14402000+s*0x200000+j*4096)
                        regs|=2U<<(3*s+j);
        }
        if (n==64 && n<=start+bytes-i) {
            u32 j=0;
            for (;j<4;j++) {
                const u8 *r=p+j*16;
                if (be(r) || be(r+4)!=0x14001000+j*0x200000 ||
                    be(r+8) || be(r+12)!=4096) break;
            }
            if (j==4) regs|=128;
        }
#endif
        if (n==16 && !be(p) && be(p+4)==FB && !be(p+8) && be(p+12)==0x26e0000)
            ++reserved;
        if (n>=24+sizeof(panel) && n<=start+bytes-i && *(const u32 *)p==FB &&
            !be(p+4) && *(const u32 *)(p+16)==0x26e0000 &&
            same(p+24,panel,sizeof(panel))) ++tag;
    }
#ifdef LAB_REFRESH
    if (regs!=255) return 0;
#endif
    return tag==1 && reserved==1;
}

#ifdef LAB_REFRESH
// Register layout and single-mode group selection based on
// ChallengeThePeak/Silicium-Rothko 68e275f, RothkoDisplayDxe.
#define REG(a) (*(volatile u32 *)(u64)(a))
#define BANK(n) (0x14001000UL+(n)*0x200000UL)
#define DSI 0x1420a000UL
#define DIM (WIDTH | (HEIGHT<<16))

#ifdef LAB_ACTIVITY
static u64 ticks(void);
// Sample INTSTA.BUSY without acknowledging or clearing any display status.
static u32 activity(u32 before) {
    u32 prev=before, rising=0, falling=0;
    u64 start=ticks();
    // The device timer is 13 MHz. Bound polling by both time and reads.
    for (u32 i=0; i<250000; i++) {
        u32 busy=REG(DSI+0x0c)>>31;
        if (!prev && busy) rising=1;
        if (rising && prev && !busy) falling=1;
        prev=busy;
        if (falling || (!(i&63) && ticks()-start>=650000)) break;
    }
    return (before<<27)|(rising<<26)|(falling<<25)|(prev<<24);
}
#endif

static u32 push(void) {
    if (REG(DSI+0x14)&3) return 0x10000000;
    u32 group=0, banks=0, layers=0;
    for (u32 id=0;id<10;id++) {
        u32 used=0, side=0, ovl=0, multi=0;
        for (u32 bank=0;bank<4;bank++) {
            u64 base=BANK(bank)+id*32;
            u32 mod=REG(base+0x30);
            if (!mod && !REG(base+0x34)) continue;
            used|=1U<<bank;
            multi|=REG(base+0x2c)&7;
            if (bank==1) side=mod&0x8000;
            if (bank>=2) ovl|=mod&7;
        }
        if (!side || !ovl || multi) continue;
        if (banks) return 0x20000000;
        banks=used;
        group=id;
    }
    if (!banks) return 0x30000000;
    u32 seen=0;
    for (u32 bank=2;bank<4;bank++) {
        if (!(banks&(1U<<bank))) continue;
        u32 units=REG(BANK(bank)+group*32+0x30);
        for (u32 j=0;j<3;j++) {
            if (!(units&(1U<<j))) continue;
            u64 base=BANK(bank)+4096*(1+j);
            u32 src=REG(base+0x2c);
            if (!(REG(base+12)&1) || !src || src>3) continue;
            seen|=1;
            if (REG(base+32)!=DIM) continue;
            seen|=2;
            for (u32 l=0;l<2;l++) {
                if (!(src&(1U<<l))) continue;
                u64 r=base+l*32;
                if (REG(r+0x38)!=DIM || (REG(r+0x30)&0xf000)!=0x2000) continue;
                seen|=4;
                if ((REG(r+0x40)&15) || (REG(r+0x44)&65535)!=STRIDE*4) continue;
                seen|=8;
                if (REG(r+0xf4c)&15) continue;
                u32 addr=REG(r+0xf40);
                if (addr==FB) layers|=1;
                if (addr==FB+PAGE_PIXELS*4) layers|=2;
            }
        }
    }
    u32 info=(group<<24)|(banks<<20)|(layers<<16);
    if (!layers) return 0x40000000|info|seen;
#ifdef LAB_ACTIVITY
    // b17209 observed group zero. Reserve its nibble for activity.
    if (group!=0) return 0x60000000|info;
    u32 before=REG(DSI+0x0c)>>31;
#endif
    // Only the enable bits of the existing group and DSI0 START are written.
    __asm__ volatile("dsb sy" ::: "memory");
    for (u32 bank=0;bank<4;bank++)
        if (banks&(1U<<bank)) REG(BANK(bank)+group*32+0x20)=1;
    __asm__ volatile("dsb sy" ::: "memory");
    REG(DSI)=0;
    __asm__ volatile("dsb sy" ::: "memory");
    REG(DSI)=1;
    __asm__ volatile("dsb sy" ::: "memory");
#ifdef LAB_ACTIVITY
    return 0xa0000000|activity(before)|info;
#else
    return 0x80000000|info;
#endif
}
#endif

static u64 ticks(void) {
    u64 t;
    __asm__ volatile("isb\nmrs %0, cntpct_el0" : "=r"(t));
    return t;
}

__attribute__((section(".entry")))
u32 render(const u8 *dt, const u64 *args, const u8 *pixels) {
    if (args[5]!=FB || args[7]!=STRIDE*4 || args[8]!=WIDTH ||
        args[9]!=HEIGHT || args[10]!=32) return 1;
    if (!display(dt)) return 2;
    // The two boot layer bases were observed in mtk_ovl_replace_bootup_mva.
    u32 ink=0;
    for (u32 layer=0; layer<2; ++layer) {
        volatile u32 *fb=(volatile u32 *)FB + layer*PAGE_PIXELS;
        for (u32 i=0; i<PAGE_PIXELS; i+=8) {
            u64 black=0xff000000ff000000UL;
            __asm__ volatile("stp %x0,%x0,[%1]\nstp %x0,%x0,[%1,#16]"
                             :: "r"(black),"r"(fb+i) : "memory");
        }
        for (u32 y=0; y<PICTURE; ++y) {
            volatile u32 *row=fb+(Y+y)*STRIDE+X;
            for (u32 x=0; x<128; ++x) {
                u32 gray=pixels[y/3*128+x];
                u32 rgb=0xff000000 | (gray*0x10101);
                row[3*x]=rgb;
                row[3*x+1]=rgb;
                row[3*x+2]=rgb;
            }
        }
        __asm__ volatile("dsb sy" ::: "memory");
        for (u32 y=0; y<PICTURE; y+=3) {
            volatile u32 *row=fb+(Y+y)*STRIDE+X;
            for (u32 x=0; x<PICTURE; x+=3)
                ink+=(row[x]&255)!=0;
        }
    }
#ifdef LAB_REFRESH
    if (ink!=11522) return 0x50000000|ink;
    u32 status=push();
    if (!(status>>31)) return status;
    ink|=status;
#endif
    u64 freq;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    if (freq && freq<=100000000) {
        u64 start=ticks();
#ifdef LAB_ACTIVITY
        while (ticks()-start < freq*6) __asm__ volatile("yield");
#else
        while (ticks()-start < freq*3) __asm__ volatile("yield");
#endif
    }
    return ink;
}

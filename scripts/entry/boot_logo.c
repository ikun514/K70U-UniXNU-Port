// SPDX-License-Identifier: BSD-2-Clause-Patent
// Physical return from PE_init_platform. RAM only, no panel registers.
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
    for (u32 i=start+12; i+16<=start+bytes; i+=4) {
        const u8 *p=dt+i;
        if (be(p-12)!=3) continue;
        u32 n=be(p-8);
        if (n==16 && !be(p) && be(p+4)==FB && !be(p+8) && be(p+12)==0x26e0000)
            ++reserved;
        if (n>=24+sizeof(panel) && n<=start+bytes-i && *(const u32 *)p==FB &&
            !be(p+4) && *(const u32 *)(p+16)==0x26e0000 &&
            same(p+24,panel,sizeof(panel))) ++tag;
    }
    return tag==1 && reserved==1;
}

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
    u64 freq;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    if (freq && freq<=100000000) {
        u64 start=ticks();
        while (ticks()-start < freq*3) __asm__ volatile("yield");
    }
    return ink;
}

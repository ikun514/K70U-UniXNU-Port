// SPDX-License-Identifier: BSD-2-Clause-Patent
// RAM-only b17208 display handoff. No block devices or Android services.
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include "display_inputs.h"
#define LAB_TAG "b17208"
#define _start unused_lab_start
#include "init.c"
#undef _start

static long logfd;
static long open_file(const char *name, int flags) {
    return call(56, AT_FDCWD,(long)name,flags,0,0);
}
static void delay(long ms) {
    long ts[2]={ms/1000,(ms%1000)*1000000};
    call(101,(long)ts,0,0,0,0);
}
static void log_result(const char *key, long result) {
    char buf[124]="<2>K70U-DRM d02 ";
    int i=16;
    for (;*key && i<95;key++) buf[i++]=*key;
    buf[i++]=' ';
    if (result<0) { buf[i++]='-'; result=-result; }
    int first=i;
    do { buf[i++]='0'+result%10; result/=10; } while(result);
    for (int j=first,k=i-1;j<k;j++,k--) {
        char t=buf[j]; buf[j]=buf[k]; buf[k]=t;
    }
    buf[i++]='\n';
    call(64,logfd,(long)buf,i,0,0);
}
static int contains(long n, const char *expected, unsigned length) {
    for (long i=0;i+length<=n;i++) {
        unsigned j=0;
        while (j<length && data[i+j]==expected[j]) j++;
        if (j==length) return 1;
    }
    return 0;
}
static int ready(void) {
    // /proc/version is based on the separate, unmodified UTS version.
    // Inspect the current boot's actual Linux banner via a private kmsg reader.
    long fd=open_file("/lab-kmsg",04000);
    if (fd<0) { log_result("reader",fd); return 0; }
    int ok=0;
    static const char banner[]="Linux version 6.1.162-android14-11-gddab21e1a7ae ";
    static const char expected[]="SMP PREEMPT K70U-XNU b17208:L:00002d02";
    for (int i=0;i<4096;i++) {
        long n=call(63,fd,(long)data,sizeof(data),0,0);
        if (n<0) { log_result("read",n); break; }
        if (contains(n,banner,sizeof(banner)-1)) {
            ok=contains(n,expected,sizeof(expected)-1);
            log_result("banner",ok);
            break;
        }
    }
    call(57,fd,0,0,0,0);
    return ok;
}
static long dc(long fd, unsigned long op, void *p) {
    return call(29,fd,op,(long)p,0,0);
}
static long mapping(long fd, unsigned long size, unsigned long off) {
    register long x0 asm("x0")=0,x1 asm("x1")=size,x2 asm("x2")=3,x3 asm("x3")=1;
    register long x4 asm("x4")=fd,x5 asm("x5")=off,x8 asm("x8")=222;
    asm volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");
    return x0;
}
static unsigned connectors[16],crtcs[16];
static struct drm_mode_modeinfo modes[32];
static struct drm_mode_crtc crtc, readback;
static struct drm_mode_fb_cmd2 fb;
static struct drm_mode_create_dumb dumb;
static struct drm_mode_map_dumb map;
static struct drm_mode_card_res res;
static struct drm_mode_get_connector conn;
#define TRY(cmd,ptr) do { long err=dc(fd,DRM_IOCTL_MODE_##cmd,ptr); \
    if(err<0) { log_result(#cmd,err); return; } } while (0)

static void present(long fd) {
    res.connector_id_ptr=(long)connectors;
    res.crtc_id_ptr=(long)crtcs;
    res.count_connectors=res.count_crtcs=16;
    TRY(GETRESOURCES,&res);
    if (!res.count_crtcs || res.count_crtcs>16 || res.count_connectors>16) {
        log_result("crtcs",res.count_crtcs); return;
    }
    for (unsigned i=0;i<res.count_connectors;i++) {
        conn.connector_id=connectors[i];
        conn.modes_ptr=(long)modes;
        conn.count_modes=32;
        conn.count_props=conn.count_encoders=0;
        if (dc(fd,DRM_IOCTL_MODE_GETCONNECTOR,&conn)<0 ||
            conn.connector_type!=DRM_MODE_CONNECTOR_DSI) continue;
        log_result("DSI modes",conn.count_modes);
        if (conn.count_modes>32 || conn.connection!=1) continue;
        for (unsigned j=0;j<conn.count_modes;j++) {
            if (modes[j].hdisplay==1220 && modes[j].vdisplay==2712) {
                crtc.mode=modes[j];
                crtc.set_connectors_ptr=(long)&connectors[i];
                break;
            }
        }
        if (crtc.set_connectors_ptr) break;
    }
    if (!crtc.set_connectors_ptr) { log_result("no DSI",res.count_connectors); return; }
    dumb.width=1220; dumb.height=2712; dumb.bpp=32;
    TRY(CREATE_DUMB,&dumb);
    log_result("pitch",dumb.pitch);
    if (dumb.pitch<4880 || dumb.pitch>8192 || dumb.pitch%4 ||
        dumb.size<2712UL*dumb.pitch || dumb.size>32UL*1024*1024) return;
    map.handle=dumb.handle;
    TRY(MAP_DUMB,&map);
    long addr=mapping(fd,dumb.size,map.offset);
    if (addr<=0) { log_result("mmap",addr); return; }
    for (int y=0;y<2712;y++) {
        volatile unsigned *p=(volatile unsigned *)(addr+y*dumb.pitch);
        for (int x=0;x<1220;x++) {
            unsigned gray=0;
            if (y>=1194 && y<1578 && x>=418 && x<802)
                gray=picture[(y-1194)/3*128+(x-418)/3];
            p[x]=0xff000000 | gray*0x10101;
        }
    }
    asm volatile("dsb sy":::"memory");
    fb.width=1220; fb.height=2712; fb.pixel_format=DRM_FORMAT_XRGB8888;
    fb.handles[0]=dumb.handle; fb.pitches[0]=dumb.pitch;
    TRY(ADDFB2,&fb);
    crtc.count_connectors=1; crtc.crtc_id=crtcs[0]; crtc.fb_id=fb.fb_id;
    crtc.mode_valid=1;
    TRY(SETCRTC,&crtc);
    log_result("commit",fb.fb_id);
    delay(250);
    readback.crtc_id=crtc.crtc_id;
    TRY(GETCRTC,&readback);
    log_result("scanout",readback.fb_id);
    log_result("mode",readback.mode_valid && readback.mode.hdisplay==1220 &&
               readback.mode.vdisplay==2712 && readback.fb_id==fb.fb_id);
    delay(5000);
}
static void worker(void) {
    int loaded=0;
    for (int i=0;modules[i];i++) {
        long fd=open_file(modules[i],0);
        long r=fd<0?fd:call(273,fd,(long)"",0,0,0);
        if (fd>=0) call(57,fd,0,0,0,0);
        if (r<0 && r!=-17) log_result(modules[i],r);
        else loaded++;
    }
    log_result("loaded",loaded);
    call(33,AT_FDCWD,(long)"/lab-card",0020600,226<<8,0);
    long fd=-1;
    for (int i=0;i<30 && fd<0;i++) { delay(100); fd=open_file("/lab-card",2); }
    log_result("card",fd);
    if (fd>=0) present(fd);
}
void _start(void) {
    if (call(172,0,0,0,0,0)!=1) {
        call(94,1,0,0,0,0); __builtin_unreachable();
    }
    call(34,AT_FDCWD,(long)"/proc",0555,0,0);
    call(34,AT_FDCWD,(long)"/sys",0555,0,0);
    call(40,(long)"proc",(long)"/proc",(long)"proc",14,0);
    call(40,(long)"sysfs",(long)"/sys",(long)"sysfs",14,0);
    call(33,AT_FDCWD,(long)"/lab-kmsg",0020600,0x10b,0);
    logfd=open_file("/lab-kmsg",1);
    int mailbox=read_marker("/k70u-entry");
    log_result("mailbox",mailbox);
    int ok=ready() && mailbox;
    log_result("gate",ok);
    if (ok) {
        long child=call(220,17,0,0,0,0);
        if (!child) {
            worker();
            call(94,0,0,0,0,0); __builtin_unreachable();
        }
        for (int i=0;i<115;i++) {
            if (call(260,child,0,1,0,0)!=0) break;
            delay(100);
        }
    }
    log_result("return",1);
    for (;;) {
        delay(500);
        call(142,0xfee1dead,672274793,0xa1b2c3d4,(long)"bootloader",0);
    }
}

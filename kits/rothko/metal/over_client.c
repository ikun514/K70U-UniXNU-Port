// SPDX-License-Identifier: BSD-2-Clause-Patent
// Standalone client for the dedicated offscreen service. Synthetic data only.
#include "OverWire.h"
#include <dlfcn.h>
#include <mach/mach.h>
#include <stdio.h>
#include <unistd.h>

static uint32_t over(uint32_t bg, uint32_t fg) {
    const unsigned inverse = 255u-(fg>>24);
    uint32_t out=0;
    for (unsigned shift=0; shift<32; shift+=8) {
        unsigned d=(bg>>shift)&255, s=(fg>>shift)&255;
        out |= (s+(d*inverse+127)/255)<<shift;
    }
    return out;
}

#define BIND(ret,name,signature) \
    ret (*name) signature=(ret (*) signature)dlsym(io,#name); \
    if (!name) { puts("missing " #name); return 2; }

int main(void) {
    void *io=dlopen("/System/Library/Frameworks/IOKit.framework/IOKit",RTLD_NOW);
    if (!io) { puts("IOKit unavailable"); return 1; }
    BIND(void *,IOServiceMatching,(const char *))
    BIND(mach_port_t,IOServiceGetMatchingService,(mach_port_t,void *))
    BIND(kern_return_t,IOServiceOpen,(mach_port_t,mach_port_t,uint32_t,mach_port_t *))
    BIND(kern_return_t,IOServiceClose,(mach_port_t))
    BIND(kern_return_t,IOObjectRelease,(mach_port_t))
    BIND(kern_return_t,IOConnectCallStructMethod,(mach_port_t,uint32_t,const void *,size_t,void *,size_t *))
    void *match=IOServiceMatching(ROTHKO_OVER_SERVICE);
    mach_port_t service=match ? IOServiceGetMatchingService(MACH_PORT_NULL,match) : MACH_PORT_NULL;
    if (!service) { puts("offscreen service absent"); return 3; }
    mach_port_t connection=MACH_PORT_NULL;
    kern_return_t rc=IOServiceOpen(service,mach_task_self(),0,&connection);
    IOObjectRelease(service);
    if (rc || !connection) { printf("open=%x\n",rc); return 4; }

    RothkoOverInput in={.version=RothkoOverVersion, .tag=1, .width=RothkoOverWidth, .height=RothkoOverHeight};
    for (unsigned i=0; i<RothkoOverPixels; ++i) {
        uint32_t a=i%256,b=(i*79+255)%256;
        in.background[i]=(b<<24)|(((i*53+1)%(b+1))<<16)|(b<<8)|(i*17%(b+1));
        in.foreground[i]=(a<<24)|((i*31%(a+1))<<8)|a;
    }
    int status=5;
    size_t bytes=0;
    rc=IOConnectCallStructMethod(connection,RothkoOverSubmit,&in,sizeof(in),NULL,&bytes);
    if (rc || bytes) goto done;
    status=6;
    for (unsigned i=0; i<1200; ++i) {
        uint32_t state=RothkoOverFailed;
        bytes=sizeof(state);
        rc=IOConnectCallStructMethod(connection,RothkoOverStatus,NULL,0,&state,&bytes);
        if (rc || bytes!=sizeof(state)) break;
        if (state==RothkoOverPending) { usleep(10000); continue; }
        if (state!=RothkoOverReady) break;
        RothkoOverOutput out={0};
        status=7;
        bytes=sizeof(out);
        rc=IOConnectCallStructMethod(connection,RothkoOverTake,NULL,0,&out,&bytes);
        if (rc || bytes!=sizeof(out) || out.version!=in.version || out.tag!=in.tag ||
            out.width!=in.width || out.height!=in.height) break;
        unsigned matches=0;
        for (unsigned k=0; k<RothkoOverPixels; ++k)
            matches += out.pixels[k]==over(in.background[k],in.foreground[k]);
        printf("verified=%u/%u\n",matches,RothkoOverPixels);
        status=matches==RothkoOverPixels ? 0 : 8;
        break;
    }
done:
    if (IOServiceClose(connection) && !status) status=9;
    printf("status=%d method=%x\n",status,rc);
    return status;
}

# SPDX-License-Identifier: BSD-2-Clause-Patent
# Exercise the real lab service against a minimal IOKit lifetime model.
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
MODEL = r'''
#include <stdint.h>
#include <cassert>
#include <cstdio>
#include <cstring>
using UInt32=unsigned;
using IOReturn=int;
using task_t=int *;
enum { kIOReturnSuccess, kIOReturnBadArgument, kIOReturnNotPrivileged,
       kIOReturnBusy, kIOReturnNoMemory, kIOReturnError };
constexpr unsigned kIOExternalMethodArgumentsCurrentVersion=2;
constexpr auto kIOClientPrivilegeForeground="foreground";
static int first, other;
static task_t current=&first;
static bool permittedGPU=true, attachOK=true, startOK=true;
task_t current_task(){return current;}
void task_reference(task_t t){++*t;}
void task_deallocate(task_t t){assert(*t);--*t;}
#define OSDeclareDefaultStructors(T)
#define OSDefineMetaClassAndStructors(T,S)
struct OSDictionary {};
struct OSObject {
    unsigned refs=1;
    void retain(){++refs;}
    void release(){assert(refs);if (!--refs) {free(); delete this;}}
    virtual void free(){}
    virtual ~OSObject()=default;
};
struct IOExternalMethodDispatch {};
struct IOExternalMethodArguments {
    unsigned version=2, selector=0;
    unsigned scalarInputCount=0, scalarOutputCount=0, asyncWakePort=0, asyncReferenceCount=0;
    void *asyncReference=nullptr, *structureInputDescriptor=nullptr, *structureOutputDescriptor=nullptr;
    void *structureVariableOutputData=nullptr;
    unsigned structureInputSize=0, structureOutputSize=0, structureOutputDescriptorSize=0;
    const void *structureInput=nullptr;
    void *structureOutput=nullptr;
};
struct IOUserClient;
struct IOService : OSObject {
    bool init(){return true;}
    bool attach(IOService*){return attachOK;}
    bool start(IOService*){return startOK;}
    void detach(IOService*){}
    void registerService(){}
    virtual IOReturn newUserClient(task_t,void*,UInt32,IOUserClient**){return -1;}
    virtual IOReturn newUserClient(task_t,void*,UInt32,OSDictionary*,IOUserClient**){return -1;}
};
struct IOUserClient : IOService {
    bool initWithTask(task_t,void*,UInt32,OSDictionary*){return true;}
    static IOReturn clientHasPrivilege(void *task,const char *p){
        assert(task==current && !strcmp(p,"foreground"));
        return permittedGPU ? kIOReturnSuccess : kIOReturnNotPrivileged;
    }
    void terminate(){}
    virtual IOReturn clientClose()=0;
    virtual IOReturn externalMethod(uint32_t,IOExternalMethodArguments *,
                      IOExternalMethodDispatch *,OSObject *,void *)=0;
};
#define ROTHKO_LAB_GPU_OVER 1
#define ROTHKO_LAB_GPU_BLEND 1
#define ROTHKO_LAB_GPU_PAIR 1
#define ROTHKO_LAB_GPU_AIR 1
#define ROTHKO_LAB_GPU_TILE 1
#include "RothkoOverService.h"

#include "metal/OverSession.h"

static IOUserClient *connection;
static unsigned calls=0, fault=0;
static int call(uint32_t port,uint32_t selector,const void *in,size_t len,void *out,size_t *bytes) {
    ++calls;
    assert(port==41 && len<=4096 && *bytes<=4096);
    if (fault) {
        if (fault==1) return kIOReturnBusy;
        if (fault==2) { *bytes=1; return 0; }
        if (fault==3) { *static_cast<uint32_t *>(out)=99; return 0; }
        auto *result=static_cast<RothkoOverOutput *>(out);
        result->version=1; result->tag=fault==4 ? 19 : 73;
        result->width=fault==5 ? 31 : 32; result->height=12;
        return 0;
    }
    IOExternalMethodArguments args{};
    args.selector=selector;
    args.structureInput=in; args.structureInputSize=unsigned(len);
    args.structureOutput=out; args.structureOutputSize=unsigned(*bytes);
    const auto rc=connection->externalMethod(selector,&args,nullptr,nullptr,nullptr);
    *bytes=args.structureOutputSize;
    return rc;
}

static void sessionTest() {
    RothkoOverService service;
    assert(!service.newUserClient(current,nullptr,0,&connection));
    RothkoOverInput in{1,73,32,12,{},{}};
    for (unsigned i=0; i<RothkoOverPixels; ++i) {
        in.background[i]=0xff001020;
        in.foreground[i]=0x80400000;
    }
    RothkoOverSession client{call,41,0,RothkoSessionFresh,0};
    RothkoOverOutput out{};
    assert(!rothkoOverTake(&client,&out) && !calls);
    assert(rothkoOverSubmit(&client,&in));
    assert(!rothkoOverSubmit(&client,&in) && calls==1);
    assert(rothkoOverPoll(&client)==RothkoOverPending);
    assert(!rothkoOverTake(&client,&out) && calls==2);
    auto *work=rothkoClaimOver();
    assert(work && connection->refs==2);
    // Exercise the complete client and service transport with a simulated
    // checked completion. test_dispatch.cpp tests shader readback separately.
    auto &s=work->submit;
    work->job.offscreen=true;
    work->job.insert=480;
    s.phase=RothkoCsf::Submit::completed;
    s.terminated=1; s.extract=work->job.end(); s.count=1;
    s.guards=s.rows=0xffffff; s.value=RothkoCsf::Compute::expected;
    for (unsigned i=0;i<RothkoOverPixels/2;++i) s.pixels[i]=0xff400810ff400810ULL;
    assert(rothkoRetireOver(true,true) && connection->refs==1);
    assert(rothkoOverPoll(&client)==RothkoOverReady);
    assert(rothkoOverTake(&client,&out) && out.tag==73);
    for (auto p:out.pixels) assert(p==0xff400810);
    assert(!rothkoOverTake(&client,&out) && calls==4);
    connection->clientClose(); connection->release(); connection=nullptr;
    assert(first==0);

    for (fault=1;fault<=5;++fault) {
        client={call,41,73,RothkoSessionFresh,0};
        if (fault<=2) assert(!rothkoOverSubmit(&client,&in) && client.phase==RothkoSessionError);
        if (fault<=3) {
            client.phase=RothkoSessionWaiting;
            assert(rothkoOverPoll(&client)==RothkoOverFailed && client.phase==RothkoSessionError);
        }
        if (fault!=3) {
            client.phase=RothkoSessionReady;
            out.tag=17;
            assert(!rothkoOverTake(&client,&out) && out.tag==17 && out.pixels[0]==0xff400810);
        }
        assert(client.phase==RothkoSessionError);
    }
    puts("one submission, pending, ready, checked take, duplicate and invalid replies passed");
}

int main(int argc, char **) {
    if (argc==2) { sessionTest(); return 0; }
    IOService parent;
    assert(startOverService(&parent));
    RothkoOverService provider;
    IOUserClient *a=nullptr,*b=nullptr;
    assert(provider.newUserClient(&other,nullptr,0,&a) && !a);
    assert(provider.newUserClient(current,nullptr,1,&a) && !a);
    permittedGPU=false;
    assert(provider.newUserClient(current,nullptr,0,&a) && !a);
    permittedGPU=true;
    attachOK=false;
    assert(provider.newUserClient(current,nullptr,0,&a) && !a && !first);
    attachOK=true;startOK=false;
    assert(provider.newUserClient(current,nullptr,0,&a) && !a && !first);
    startOK=true;
    assert(!provider.newUserClient(current,nullptr,0,&a) && first==1);
    assert(!provider.newUserClient(current,nullptr,0,nullptr,&b) && first==2);
    RothkoOverInput input{1,2,32,12,{},{}};
    IOExternalMethodArguments args;
    args.structureInput=&input;
    args.structureInputSize=sizeof(input);
    auto send=[&](IOUserClient *client) {
        return client->externalMethod(0,&args,nullptr,nullptr,nullptr);
    };
    current=&other;
    assert(send(a)==kIOReturnNotPrivileged);
    current=&first;
    permittedGPU=false;
    assert(send(a)==kIOReturnNotPrivileged);
    permittedGPU=true;
    assert(!send(a) && a->refs==2);
    assert(send(b)==kIOReturnBusy && b->refs==1);
    b->clientClose(); b->release();
    assert(first==1);
    assert(rothkoClaimOver() && !rothkoClaimOver());
    a->clientClose(); a->release();
    assert(first==1 && !rothkoRetireOver(false,false) && first==1);
    rothkoStopOver();
    assert(!rothkoRetireOver(true,false) && !first && !other);
    puts("IOKit model: owner, foreground, attach, start, contention, exit and drain passed");
}
'''


def run(compiler):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)
        for name in ("IOKit/IOUserClient.h", "kern/task.h", "kern/task_ref.h"):
            header = path/name
            header.parent.mkdir(exist_ok=True)
            header.write_text("#pragma once\n")
        source = path/"test.cpp"
        source.write_text(MODEL)
        output = path/"over.exe"
        subprocess.run([*compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-UNDEBUG",
                        "-I", path, "-I", ROOT/"drivers/RothkoRamMedia", "-I", ROOT/"kits/rothko",
                        source, "-o", output], check=True)
        subprocess.run([output], check=True)
        subprocess.run([output, "session"], check=True)


if __name__ == "__main__":
    run(sys.argv[1:] or ["clang++"])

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

int main() {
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


if __name__ == "__main__":
    run(sys.argv[1:] or ["clang++"])

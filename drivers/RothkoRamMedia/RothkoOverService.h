// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
// Staged into the CPU display translation unit only in the offscreen lab.
// This service has no IOAccelerator superclass, user mappings or display access.
#include <IOKit/IOUserClient.h>
#include <kern/task.h>
#include <kern/task_ref.h>
#include "metal/OverQueue.h"

class RothkoOverClient;
static RothkoCsf::OverQueue<RothkoOverClient> overQueue{};

class RothkoOverClient final : public IOUserClient {
    OSDeclareDefaultStructors(RothkoOverClient)
    task_t owner=nullptr;
public:
    RothkoCsf::OverCommand command{};
    static bool permitted(task_t task) {
        return task && task==current_task() &&
            clientHasPrivilege(task,kIOClientPrivilegeForeground)==kIOReturnSuccess;
    }
    bool bind(task_t task, void *security, OSDictionary *properties) {
        if (owner || !permitted(task) || !initWithTask(task,security,0,properties)) return false;
        task_reference(task);
        owner=task;
        return true;
    }
    void free() override {
        if (owner) task_deallocate(owner);
        owner=nullptr;
        IOUserClient::free();
    }
    IOReturn clientClose() override {
        command.close();
        terminate();
        return kIOReturnSuccess;
    }
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
                            IOExternalMethodDispatch *, OSObject *, void *) override {
        if (!args) return kIOReturnBadArgument;
        if (!permitted(owner)) {
            args->scalarOutputCount=0;
            args->structureOutputSize=0;
            args->structureOutputDescriptorSize=0;
            return kIOReturnNotPrivileged;
        }
        if (!RothkoCsf::overExternal(command,selector,*args,kIOExternalMethodArgumentsCurrentVersion))
            return kIOReturnBadArgument;
        if (selector==RothkoOverSubmit && !overQueue.post(*this)) {
            command.close();
            return kIOReturnBusy;
        }
        return kIOReturnSuccess;
    }
};
OSDefineMetaClassAndStructors(RothkoOverClient, IOUserClient)

class RothkoOverService final : public IOService {
    OSDeclareDefaultStructors(RothkoOverService)
    IOReturn openClient(task_t task, void *security, UInt32 type, OSDictionary *properties,
                        IOUserClient **out) {
        if (!out) return kIOReturnBadArgument;
        *out=nullptr;
        if (type || !RothkoOverClient::permitted(task)) return kIOReturnNotPrivileged;
        auto *client=new RothkoOverClient;
        if (!client) return kIOReturnNoMemory;
        if (!client->bind(task,security,properties) || !client->attach(this)) {
            client->release();
            return kIOReturnError;
        }
        if (!client->start(this)) {
            client->detach(this);
            client->release();
            return kIOReturnError;
        }
        *out=client;
        return kIOReturnSuccess;
    }
public:
    IOReturn newUserClient(task_t t, void *s, UInt32 type, OSDictionary *p, IOUserClient **out) override {
        return openClient(t,s,type,p,out);
    }
    IOReturn newUserClient(task_t t, void *s, UInt32 type, IOUserClient **out) override {
        return openClient(t,s,type,nullptr,out);
    }
};
OSDefineMetaClassAndStructors(RothkoOverService, IOService)

static bool startOverService(IOService *provider) {
    auto *service=new RothkoOverService;
    if (!service) return false;
    bool attached=service->init() && service->attach(provider);
    if (!attached || !service->start(provider)) {
        if (attached) service->detach(provider);
        service->release();
        return false;
    }
    service->registerService();
    service->release();
    return true;
}

// Worker entry points live here so the IOKit object retains its own command.
RothkoCsf::OverCommand::Work *rothkoClaimOver() { return overQueue.claim(); }
void rothkoStopOver() { overQueue.stop(); }
bool rothkoRetireOver(bool quiet, bool success) { return overQueue.retire(quiet,success); }

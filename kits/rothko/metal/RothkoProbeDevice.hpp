// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "RothkoComputeDevice.hpp"

namespace nm::mali::rt {
inline std::shared_ptr<RothkoComputeBackend> open_probe_accelerator(std::string &error) {
    std::shared_ptr<RothkoComputeBackend> backend;
    void *lib = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW | RTLD_LOCAL);
    if (!lib) { error = "no IOKit"; return {}; }
    auto match = reinterpret_cast<void *(*)(const char *)>(dlsym(lib, "IOServiceMatching"));
    auto get = reinterpret_cast<unsigned (*)(unsigned,void *)>(dlsym(lib, "IOServiceGetMatchingService"));
    auto release = reinterpret_cast<int (*)(unsigned)>(dlsym(lib, "IOObjectRelease"));
    void *dict = match && get && release ? match(ROTHKO_MALI_ACCELERATOR_NAME) : nullptr;
    unsigned port = dict ? get(0,dict) : 0;
    if (port) {
        backend = open_rothko_metal_backend(port,error);
        release(port);
    } else error = "no RothkoCPUDisplay";
    dlclose(lib);
    return backend;
}
}

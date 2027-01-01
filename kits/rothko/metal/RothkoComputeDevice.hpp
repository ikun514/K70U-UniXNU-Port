// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "RothkoComputeBackend.hpp"
#include <memory>

namespace nm::mali::rt {

// Queues, cached imports and retirement workers can retain the backend
// beyond the caller's scope. Keep both transport roles alive until all BOs
// have been unmapped and the group and heap have been destroyed.
inline std::shared_ptr<RothkoComputeBackend> make_rothko_backend(
    std::shared_ptr<rothko::mali::ITransport> io,
    std::shared_ptr<rothko::mali::IMemoryMapper> mapper,
    std::string &error) {
    error.clear();
    if (!io || !mapper) {
        error = "missing Rothko transport or mapper";
        return {};
    }
    struct Owner {
        std::shared_ptr<rothko::mali::ITransport> io;
        std::shared_ptr<rothko::mali::IMemoryMapper> mapper;
        RothkoComputeBackend backend;
        Owner(decltype(io) tr, decltype(mapper) mem)
            : io(std::move(tr)), mapper(std::move(mem)), backend(*io, *mapper) {}
    };
    auto owner = std::make_shared<Owner>(std::move(io), std::move(mapper));
    if (!owner->backend.open()) {
        error = owner->backend.last_alloc_error();
        if (error.empty()) error = "incompatible G720 capabilities or queue setup failed";
        return {};
    }
    return std::shared_ptr<RothkoComputeBackend>(owner, &owner->backend);
}

#if defined(__APPLE__)
// Metal passes a borrowed io_service_t to initWithAcceleratorPort:.
// A failed open must return nil to the framework, never a compute-only MTLDevice.
inline std::shared_ptr<RothkoComputeBackend> open_rothko_metal_backend(
    uint32_t accelerator, std::string &error) {
    if (!accelerator) {
        error = "missing Metal accelerator";
        return {};
    }
    auto io = std::make_shared<rothko::mali::RothkoIoKitTransport>();
    const char *reason = nullptr;
    if (!io->open_service(accelerator, &reason)) {
        error = reason ? reason : "Metal accelerator open failed";
        return {};
    }
    auto backend = make_rothko_backend(io, io, error);
    if (backend && !backend->render_supported()) {
        error = "G720 render endpoints unavailable";
        return {};
    }
    return backend;
}

// Discover only the dedicated compute service. Never pass an unrelated
// accelerator port to the Rothko selector table.
inline std::shared_ptr<RothkoComputeBackend> open_rothko_backend(std::string &error) {
    auto io = std::make_shared<rothko::mali::RothkoIoKitTransport>();
    const char *reason = nullptr;
    if (!io->open_service(0, &reason)) {
        error = reason ? reason : "RothkoMaliCsfService open failed";
        return {};
    }
    return make_rothko_backend(io, io, error);
}

// Requires the patched NativeMaliMetal runtime at link time. This opt-in
// entry point creates an offscreen device without publishing a display.
inline std::shared_ptr<NmMaliDevice> open_rothko_compute_device(
    std::string cache_dir, std::string &error) {
    auto backend = open_rothko_backend(error);
    if (!backend) return {};
    auto device = std::make_shared<NmMaliDevice>(std::move(backend), std::move(cache_dir));
    device->set_chain_l2_hot_opt_enabled(false);
    device->set_rp_pipeline_opt_enabled(false);
    device->set_iosurface_idle_limits(0, 0);
    return device;
}
#endif

} // namespace nm::mali::rt

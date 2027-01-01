// SPDX-License-Identifier: BSD-2-Clause-Patent
// Preserve the 24B156 IOAcceleratorES layout. NativeLegacyDisplay owns scanout.
// Only the opt-in Metal build advertises a plug-in to system processes.
#include "UfsConfig.h"
#include <IOKit/IOService.h>
#if defined(ROTHKO_LAB_GPU_CLIENT)
#include "RothkoOverService.h"
#endif
#if defined(ROTHKO_LAB_MALI_CSF)
#include "RothkoMaliCsfService.h"
#endif
#include <libkern/c++/OSSymbol.h>
#include <libkern/OSKextLib.h>
#include <mach/kmod.h>

class IOAcceleratorES : public IOService {
    OSDeclareAbstractStructors(IOAcceleratorES)
};
static_assert(sizeof(IOAcceleratorES) == 136 && sizeof(IOService) == 136, "24B156 accelerator extent");

#if defined(ROTHKO_LAB_MALI_METAL) && !defined(ROTHKO_LAB_MALI_LIVE)
#error "NativeMaliMetalV2 requires a live G720 bridge"
#endif
#if defined(ROTHKO_LAB_MALI_LIVE)
static RothkoMaliXnu::HwBridge rothkoLiveBridge();
#endif

class RothkoCPUDisplay final : public IOAcceleratorES {
    OSDeclareDefaultStructors(RothkoCPUDisplay)
#if defined(ROTHKO_LAB_MALI_LIVE)
public:
    IOReturn newUserClient(task_t t, void *s, UInt32 type, OSDictionary *p, IOUserClient **out) override {
        if (type != ROTHKO_MALI_METAL_CONNECT) {
            if (out) *out = nullptr;
            return kIOReturnUnsupported;
        }
        return rothkoOpenMaliClient(this, rothkoLiveBridge(), t, s, type, p, out);
    }
    IOReturn newUserClient(task_t t, void *s, UInt32 type, IOUserClient **out) override {
        return newUserClient(t, s, type, nullptr, out);
    }
#endif
};
OSDefineMetaClassAndStructors(RothkoCPUDisplay, IOAcceleratorES)

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
void initCPUDisplay() __asm__("__GLOBAL__sub_I_RothkoCPUDisplay.cpp");
unsigned rothkoTrace35(const char *, unsigned long long, unsigned long long, unsigned long long);
}

#if defined(ROTHKO_LAB_MALI_LIVE)
static int rothkoMaliLiveSubmitThunk(void *client, uint64_t pgd_pa, uint64_t group_id,
                                     uint64_t core_mask, uint32_t csg_slot, uint32_t subq_idx,
                                     uint64_t stream_addr, uint32_t stream_size, uint64_t fence, bool render)
{
    return rothkoMaliLivePost(client, pgd_pa, group_id, core_mask, csg_slot, subq_idx,
                              stream_addr, stream_size, fence, render);
}
static int rothkoMaliLiveCloseThunk(void *client)
{
    return rothkoMaliLiveClose(client);
}
static uint32_t rothkoMaliLiveLatestFlushThunk(void)
{
    return rothkoMaliLiveLatestFlush();
}
static RothkoMaliXnu::HwBridge rothkoLiveBridge()
{
    RothkoMaliXnu::HwBridge maliBridge{};
    maliBridge.submit_live = rothkoMaliLiveSubmitThunk;
    maliBridge.close_live = rothkoMaliLiveCloseThunk;
    maliBridge.latest_flush_live = rothkoMaliLiveLatestFlushThunk;
    // The live worker flushes GPU caches before and after every stream.
    maliBridge.hw_flags = ROTHKO_MALI_DEV_FLAG_HW_LIVE | ROTHKO_MALI_DEV_FLAG_MCU_READY |
                          ROTHKO_MALI_DEV_FLAG_GPU_WB | ROTHKO_MALI_DEV_FLAG_RENDER_EP |
                          ROTHKO_MALI_DEV_FLAG_HOST_IMPORT;
    return maliBridge;
}
#endif

void rothkoStartCPUDisplay(IOService *provider)
{
    auto rc = OSKextLoadKextWithIdentifier("com.apple.iokit.IOGPUFamily");
    auto *name = OSSymbol::existingSymbolForCString("IOAcceleratorES");
    auto *meta = name ? OSMetaClass::getMetaClassWithName(name) : nullptr;
    if (name) name->release();
    rothkoTrace35("CPUDISP", 1, (unsigned)rc, meta ? meta->getClassSize() : 0);
    if (rc || !meta || meta->getClassSize() != sizeof(IOAcceleratorES)) return;
    auto *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return;
    initCPUDisplay();
    auto status = OSMetaClass::postModLoad(handle);
    rothkoTrace35("CPUDISP", 2, (unsigned)status, 0);
    if (status != kOSReturnSuccess) return;
    auto *cpu = new RothkoCPUDisplay;
    bool attached = cpu && cpu->metaCast(meta) && cpu->init() && cpu->attach(provider);
    bool started = attached && cpu->start(provider);
    rothkoTrace35("CPUDISP", 3, attached, started);
    if (!started) {
        if (attached) cpu->detach(provider);
        if (cpu) cpu->release();
        return;
    }
#if defined(ROTHKO_LAB_MALI_METAL)
    // Stage 2: expose 0x4147 to backboardd (render server) alongside the lab probes.
    // All submissions remain synchronous with full PoC cache maintenance before return.
    const bool published = cpu->setProperty("NativeSandboxGrantProcess", "rothko-mali-smok,metal_surface,backboardd") &&
                           cpu->setProperty("MetalPluginClassName", "NativeMaliMetalV2Device") &&
                           cpu->setProperty("MetalPluginName", "NativeMaliMetalV2");
    if (!published) {
        cpu->removeProperty("NativeSandboxGrantProcess");
        cpu->removeProperty("MetalPluginClassName");
        cpu->removeProperty("MetalPluginName");
    }
    rothkoTrace35("MTLPLUG", 1, published, ROTHKO_MALI_METAL_CONNECT);
#endif
    cpu->registerService();
    auto *query = IOService::serviceMatching("IOAcceleratorES");
    auto *match = query ? IOService::waitForMatchingService(query, 1000000000ULL) : nullptr;
    if (query) query->release();
    rothkoTrace35("CPUDISP", 4, match != nullptr, match == cpu);
    if (match) match->release();
#if defined(ROTHKO_LAB_GPU_CLIENT)
    // Sibling service. No change to IOAcceleratorES methods or display clients.
    rothkoTrace35("GCLIENT", 1, startOverService(provider), 0);
#endif
#if defined(ROTHKO_LAB_MALI_CSF)
#if defined(ROTHKO_LAB_MALI_LIVE)
    rothkoStartMaliCsfService(provider, rothkoLiveBridge());
#else
    // Phase-1 standalone RothkoMaliCsf sibling service (4 KiB LPAE, 15 selectors).
    rothkoStartMaliCsfService(provider);
#endif
#endif
}

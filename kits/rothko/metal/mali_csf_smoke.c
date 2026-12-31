// SPDX-License-Identifier: BSD-2-Clause-Patent
// Standalone Phase-1 userspace smoke client for the sibling RothkoMaliCsf service.
// Zero libc++ / Objective-C dependencies; links -lSystem and dlopens IOKit.
#include "../../../drivers/RothkoMaliCsf/RothkoMaliCsfABI.h"
#include <dlfcn.h>
#include <mach/mach.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define BIND(ret, name, sig)                                              \
    ret (*name) sig = (ret (*) sig)dlsym(io, #name);                      \
    if (!name) {                                                          \
        puts("missing " #name);                                           \
        return 2;                                                         \
    }

static int check_rejected(
    kern_return_t (*call)(mach_port_t, uint32_t, const void *, size_t, void *, size_t *),
    mach_port_t conn, uint32_t sel, const void *in, size_t in_sz, void *out, size_t out_sz,
    const char *label) {
    size_t got = out_sz;
    kern_return_t kr = call(conn, sel, in, in_sz, out, &got);
    if (kr == KERN_SUCCESS) {
        printf("FAIL expected reject for %s (sel=%u)\n", label, sel);
        return 0;
    }
    return 1;
}

int main(int argc, char **argv) {
    int want_submit = 0;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--submit") == 0) want_submit = 1;
    }

    void *io = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW);
    if (!io) { puts("IOKit unavailable"); return 1; }
    BIND(void *, IOServiceMatching, (const char *))
    BIND(mach_port_t, IOServiceGetMatchingService, (mach_port_t, void *))
    BIND(kern_return_t, IOServiceOpen, (mach_port_t, mach_port_t, uint32_t, mach_port_t *))
    BIND(kern_return_t, IOServiceClose, (mach_port_t))
    BIND(kern_return_t, IOObjectRelease, (mach_port_t))
    BIND(kern_return_t, IOConnectCallStructMethod,
         (mach_port_t, uint32_t, const void *, size_t, void *, size_t *))
    BIND(kern_return_t, IOConnectMapMemory64,
         (mach_port_t, uint32_t, mach_port_t, mach_vm_address_t *, mach_vm_size_t *, uint32_t))
    BIND(kern_return_t, IOConnectUnmapMemory64,
         (mach_port_t, uint32_t, mach_port_t, mach_vm_address_t))

    void *match = IOServiceMatching(ROTHKO_MALI_SERVICE_NAME);
    mach_port_t svc = match ? IOServiceGetMatchingService(MACH_PORT_NULL, match) : MACH_PORT_NULL;
    if (!svc) { puts("RothkoMaliCsf absent"); return 3; }

    mach_port_t conn = MACH_PORT_NULL;
    kern_return_t kr = IOServiceOpen(svc, mach_task_self(), 0U, &conn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS || !conn) { printf("open=%x\n", kr); return 4; }

    int rc = 0;
    /* 1. QUERY_DEVICE_INFO */
    RothkoMaliAbiDeviceInfo info;
    memset(&info, 0, sizeof(info));
    size_t out_sz = sizeof(info);
    kr = IOConnectCallStructMethod(conn, ROTHKO_MALI_METHOD_QUERY_DEVICE_INFO, NULL, 0, &info, &out_sz);
    if (kr != KERN_SUCCESS || out_sz != sizeof(info) ||
        info.abi_version != ROTHKO_MALI_ABI_VERSION ||
        info.gpu_id != ROTHKO_MALI_GPU_ID_G720 ||
        info.arch != ROTHKO_MALI_GPU_ARCH_V12 ||
        info.page_size != ROTHKO_MALI_PAGE_SIZE ||
        info.memattr_nc_idx != ROTHKO_MALI_MEMATTR_IDX_NC) {
        printf("FAIL info kr=%x ver=%u id=%x arch=%u pg=%u nc=%u\n",
               kr, info.abi_version, info.gpu_id, info.arch, info.page_size, info.memattr_nc_idx);
        rc = 5;
        goto close_conn;
    }
    printf("INFO ok ver=%u id=0x%x arch=%u pg=%u cores=0x%llx flags=0x%x nc=%u\n",
           info.abi_version, info.gpu_id, info.arch, info.page_size,
           (unsigned long long)info.shader_present, info.flags, info.memattr_nc_idx);

    /* 2. Negative ABI checks: dropped legacy selectors 8..11 and truncated output */
    uint8_t dummy[16] = {0};
    if (!check_rejected(IOConnectCallStructMethod, conn, 8U, NULL, 0, dummy, 8, "sel8") ||
        !check_rejected(IOConnectCallStructMethod, conn, 11U, NULL, 0, dummy, 8, "sel11") ||
        !check_rejected(IOConnectCallStructMethod, conn, 19U, NULL, 0, dummy, 8, "sel19") ||
        !check_rejected(IOConnectCallStructMethod, conn, 23U, NULL, 0, dummy, 8, "sel23") ||
        !check_rejected(IOConnectCallStructMethod, conn, ROTHKO_MALI_METHOD_QUERY_DEVICE_INFO,
                        NULL, 0, dummy, 8, "info-short")) {
        rc = 6;
        goto close_conn;
    }

    /* 3. BO_ALLOC (16 KiB, WC) -> BO_CPU_MAP -> map into user VA -> write -> sync -> VM_MAP */
    RothkoMaliAbiBoAlloc balloc = { 16384ULL, ROTHKO_MALI_BO_FLAG_WRITE_COMBINE, 12U };
    RothkoMaliAbiBoAllocReply brep = { 0, 0 };
    out_sz = sizeof(brep);
    kr = IOConnectCallStructMethod(conn, ROTHKO_MALI_METHOD_BO_ALLOC,
                                   &balloc, sizeof(balloc), &brep, &out_sz);
    if (kr != KERN_SUCCESS || !brep.handle || brep.bytes != 16384ULL) {
        printf("FAIL bo_alloc kr=%x\n", kr);
        rc = 7;
        goto close_conn;
    }

    RothkoMaliAbiBoCpuMap cmap = { brep.handle };
    RothkoMaliAbiBoCpuMapReply crep = { 0, 0, 0 };
    out_sz = sizeof(crep);
    kr = IOConnectCallStructMethod(conn, ROTHKO_MALI_METHOD_BO_CPU_MAP,
                                   &cmap, sizeof(cmap), &crep, &out_sz);
    if (kr != KERN_SUCCESS || !crep.token || crep.bytes != 16384ULL) {
        printf("FAIL bo_cpu_map kr=%x\n", kr);
        rc = 8;
        goto close_conn;
    }

    mach_vm_address_t cpu_va = 0;
    mach_vm_size_t cpu_sz = 0;
    kr = IOConnectMapMemory64(conn, crep.token, mach_task_self(), &cpu_va, &cpu_sz, 1U /* kIOMapAnywhere */);
    if (kr != KERN_SUCCESS || !cpu_va || cpu_sz != 16384ULL) {
        printf("FAIL map_mem kr=%x sz=%llu\n", kr, (unsigned long long)cpu_sz);
        rc = 9;
        goto close_conn;
    }
    uint32_t *words = (uint32_t *)(uintptr_t)cpu_va;
    for (uint32_t i = 0; i < 64U; ++i) words[i] = 0xA5A50000U ^ i;

    RothkoMaliAbiBoCpuSync csync = { brep.handle, 0ULL, 16384ULL, ROTHKO_MALI_SYNC_TO_DEVICE, 0U };
    out_sz = 0;
    kr = IOConnectCallStructMethod(conn, ROTHKO_MALI_METHOD_BO_CPU_SYNC,
                                   &csync, sizeof(csync), NULL, &out_sz);
    if (kr != KERN_SUCCESS) { printf("FAIL sync_to kr=%x\n", kr); rc = 10; goto close_conn; }

    /* Verify BO_FREE rejects while CPU mapped */
    RothkoMaliAbiBoFree bfree = { brep.handle };
    if (!check_rejected(IOConnectCallStructMethod, conn, ROTHKO_MALI_METHOD_BO_FREE,
                        &bfree, sizeof(bfree), NULL, 0, "free-while-mapped")) {
        rc = 11;
        goto close_conn;
    }

    RothkoMaliAbiVmMap vmap = {
        brep.handle, 0x0000000010000000ULL, 16384ULL, 0ULL,
        ROTHKO_MALI_VM_FLAG_READ | ROTHKO_MALI_VM_FLAG_WRITE | ROTHKO_MALI_VM_FLAG_NON_CACHEABLE, 0U
    };
    RothkoMaliAbiVmMapReply vrep = { 0 };
    out_sz = sizeof(vrep);
    kr = IOConnectCallStructMethod(conn, ROTHKO_MALI_METHOD_VM_MAP,
                                   &vmap, sizeof(vmap), &vrep, &out_sz);
    if (kr != KERN_SUCCESS || vrep.gpu_va != 0x10000000ULL) {
        printf("FAIL vm_map kr=%x va=0x%llx\n", kr, (unsigned long long)vrep.gpu_va);
        rc = 12;
        goto close_conn;
    }

    /* 4. GROUP_CREATE -> GROUP_GET_STATE -> (optional GROUP_SUBMIT) -> GROUP_DESTROY */
    RothkoMaliAbiGroupCreate gcreate = { 1U, 0U, info.shader_present, 65536U, 0U };
    RothkoMaliAbiGroupCreateReply grep = { 0, 0, 0, 0, 0 };
    out_sz = sizeof(grep);
    kr = IOConnectCallStructMethod(conn, ROTHKO_MALI_METHOD_GROUP_CREATE,
                                   &gcreate, sizeof(gcreate), &grep, &out_sz);
    if (kr != KERN_SUCCESS || !grep.group_id) {
        printf("FAIL group_create kr=%x\n", kr);
        rc = 13;
        goto close_conn;
    }
    RothkoMaliAbiGroupGetState gstate = { grep.group_id };
    RothkoMaliAbiGroupGetStateReply gsrep = { 0, 0 };
    out_sz = sizeof(gsrep);
    kr = IOConnectCallStructMethod(conn, ROTHKO_MALI_METHOD_GROUP_GET_STATE,
                                   &gstate, sizeof(gstate), &gsrep, &out_sz);
    if (kr != KERN_SUCCESS || gsrep.state != 0U) {
        printf("FAIL group_state kr=%x st=%u\n", kr, gsrep.state);
        rc = 14;
        goto close_conn;
    }
    if (want_submit && !(info.flags & ROTHKO_MALI_DEV_FLAG_HW_LIVE)) {
        printf("SKIP submit: HW_LIVE=0 (Phase-1 LPAE/ABI smoke only)\n");
    }

    RothkoMaliAbiGroupDestroy gdest = { grep.group_id };
    out_sz = 0;
    kr = IOConnectCallStructMethod(conn, ROTHKO_MALI_METHOD_GROUP_DESTROY,
                                   &gdest, sizeof(gdest), NULL, &out_sz);
    if (kr != KERN_SUCCESS) { printf("FAIL group_destroy kr=%x\n", kr); rc = 15; goto close_conn; }

    /* 5. Read back CPU pattern after FROM_DEVICE sync & tear down cleanly */
    csync.direction = ROTHKO_MALI_SYNC_FROM_DEVICE;
    out_sz = 0;
    kr = IOConnectCallStructMethod(conn, ROTHKO_MALI_METHOD_BO_CPU_SYNC,
                                   &csync, sizeof(csync), NULL, &out_sz);
    if (kr != KERN_SUCCESS) { printf("FAIL sync_from kr=%x\n", kr); rc = 16; goto close_conn; }
    for (uint32_t i = 0; i < 64U; ++i) {
        if (words[i] != (0xA5A50000U ^ i)) { printf("FAIL pattern[%u]=%x\n", i, words[i]); rc = 17; goto close_conn; }
    }

    IOConnectUnmapMemory64(conn, crep.token, mach_task_self(), cpu_va);
    RothkoMaliAbiVmUnmap vunmap = { vrep.gpu_va, 16384ULL };
    out_sz = 0;
    kr = IOConnectCallStructMethod(conn, ROTHKO_MALI_METHOD_VM_UNMAP, &vunmap, sizeof(vunmap), NULL, &out_sz);
    if (kr != KERN_SUCCESS) { printf("FAIL vm_unmap kr=%x\n", kr); rc = 18; goto close_conn; }

    RothkoMaliAbiBoCpuUnmap cunmap = { brep.handle, crep.token, 0U };
    out_sz = 0;
    kr = IOConnectCallStructMethod(conn, ROTHKO_MALI_METHOD_BO_CPU_UNMAP, &cunmap, sizeof(cunmap), NULL, &out_sz);
    if (kr != KERN_SUCCESS) { printf("FAIL cpu_unmap kr=%x\n", kr); rc = 19; goto close_conn; }

    out_sz = 0;
    kr = IOConnectCallStructMethod(conn, ROTHKO_MALI_METHOD_BO_FREE, &bfree, sizeof(bfree), NULL, &out_sz);
    if (kr != KERN_SUCCESS) { printf("FAIL bo_free kr=%x\n", kr); rc = 20; goto close_conn; }

    RothkoMaliAbiStatus st = { 0, 0, 0, 0, 0 };
    out_sz = sizeof(st);
    kr = IOConnectCallStructMethod(conn, ROTHKO_MALI_METHOD_GET_STATUS, NULL, 0, &st, &out_sz);
    if (kr != KERN_SUCCESS || st.faults || st.quarantined_slots || st.deferred_retires) {
        printf("FAIL status kr=%x f=%llu q=%u def=%u\n",
               kr, (unsigned long long)st.faults, st.quarantined_slots, st.deferred_retires);
        rc = 21;
        goto close_conn;
    }
    printf("PASS mali_csf_smoke sub=%llu cmp=%llu faults=%llu q=%u def=%u\n",
           (unsigned long long)st.submissions, (unsigned long long)st.completions,
           (unsigned long long)st.faults, st.quarantined_slots, st.deferred_retires);

close_conn:
    if (IOServiceClose(conn) != KERN_SUCCESS && !rc) rc = 22;
    return rc;
}

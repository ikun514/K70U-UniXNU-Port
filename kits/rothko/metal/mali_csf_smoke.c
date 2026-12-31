// SPDX-License-Identifier: BSD-2-Clause-Patent
// Standalone Phase-1/M3 userspace smoke client for sibling RothkoMaliCsf IOService.
// Zero libc++ / Objective-C dependencies; links -lSystem and dlopens IOKit.
#include "../../../drivers/RothkoMaliCsf/RothkoMaliCsfDispatch.h"
#include <dlfcn.h>
#include <mach/mach.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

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

static const uint64_t kMarkerExpected = 0x4b37305543534631ULL;

static int run_hw_submit(
    kern_return_t (*call)(mach_port_t, uint32_t, const void *, size_t, void *, size_t *),
    kern_return_t (*map64)(mach_port_t, uint32_t, mach_port_t, mach_vm_address_t *, mach_vm_size_t *, uint32_t),
    kern_return_t (*unmap64)(mach_port_t, uint32_t, mach_port_t, mach_vm_address_t),
    mach_port_t conn, uint64_t group_id) {
    const uint64_t kStreamVa = 0x10000000ULL;
    const uint64_t kShaderVa = 0x10001000ULL;
    const uint64_t kResultVa = 0x10002000ULL;
    const uint64_t vas[3] = { kStreamVa, kShaderVa, kResultVa };
    const uint32_t vm_flags[3] = {
        ROTHKO_MALI_VM_FLAG_READ | ROTHKO_MALI_VM_FLAG_NON_CACHEABLE,
        ROTHKO_MALI_VM_FLAG_READ | ROTHKO_MALI_VM_FLAG_EXEC | ROTHKO_MALI_VM_FLAG_NON_CACHEABLE,
        ROTHKO_MALI_VM_FLAG_READ | ROTHKO_MALI_VM_FLAG_WRITE | ROTHKO_MALI_VM_FLAG_NON_CACHEABLE,
    };
    RothkoMaliAbiBoAllocReply bos[3];
    RothkoMaliAbiBoCpuMapReply maps[3];
    mach_vm_address_t uvas[3] = { 0, 0, 0 };
    memset(bos, 0, sizeof(bos));
    memset(maps, 0, sizeof(maps));

    int rc = 0;
    for (int i = 0; i < 3; ++i) {
        RothkoMaliAbiBoAlloc ba = { 4096ULL, ROTHKO_MALI_BO_FLAG_WRITE_COMBINE | ROTHKO_MALI_BO_FLAG_CONTIGUOUS, 12U };
        size_t out_sz = sizeof(bos[i]);
        if (call(conn, ROTHKO_MALI_METHOD_BO_ALLOC, &ba, sizeof(ba), &bos[i], &out_sz) != KERN_SUCCESS) {
            printf("FAIL submit bo_alloc[%d]\n", i);
            rc = 30 + i;
            goto cleanup;
        }
        RothkoMaliAbiBoCpuMap cm = { bos[i].handle };
        out_sz = sizeof(maps[i]);
        if (call(conn, ROTHKO_MALI_METHOD_BO_CPU_MAP, &cm, sizeof(cm), &maps[i], &out_sz) != KERN_SUCCESS) {
            printf("FAIL submit cpu_map[%d]\n", i);
            rc = 33 + i;
            goto cleanup;
        }
        mach_vm_size_t sz = 0;
        if (map64(conn, maps[i].token, mach_task_self(), &uvas[i], &sz, 1U) != KERN_SUCCESS || sz != 4096ULL) {
            printf("FAIL submit map64[%d]\n", i);
            rc = 36 + i;
            goto cleanup;
        }
        memset((void *)(uintptr_t)uvas[i], 0, 4096U);
        RothkoMaliAbiVmMap vm = { bos[i].handle, vas[i], 4096ULL, 0ULL, vm_flags[i], 0U };
        RothkoMaliAbiVmMapReply vr = { 0 };
        out_sz = sizeof(vr);
        if (call(conn, ROTHKO_MALI_METHOD_VM_MAP, &vm, sizeof(vm), &vr, &out_sz) != KERN_SUCCESS || vr.gpu_va != vas[i]) {
            printf("FAIL submit vm_map[%d]\n", i);
            rc = 39 + i;
            goto cleanup;
        }
    }

    /* Populate verified MT6989 G720 v12 marker shader + descriptors + uniform. */
    uint64_t *code = (uint64_t *)(uintptr_t)uvas[1];
    for (unsigned r = 0; r < 4U; ++r) {
        code[r] = 0x0091c00000000080ULL | ((uint64_t)r << 40U) | r;
    }
    code[4] = 0x0061420428000000ULL; /* STORE.i64 [r0:r1], r2:r3 */
    code[5] = 0x0800c00000000000ULL; /* WAIT */
    code[6] = 0x7800c00000000000ULL; /* END */
    code[0x100U / 8U] = (1ULL << 48U) | 0x80000018U;
    code[0x108U / 8U] = kShaderVa;
    code[0x140U / 8U] = 31ULL << 32U;
    code[0x180U / 8U] = kResultVa;
    code[0x188U / 8U] = kMarkerExpected;

    uint64_t *stream = (uint64_t *)(uintptr_t)uvas[0];
    size_t n = 0U;
    stream[n++] = rothko_csf_v12_enable_compute(1ULL);
    stream[n++] = rothko_csf_v12_set_sb_entry(3U, 0U);
    stream[n++] = rothko_csf_v12_move64(0U, 0ULL);
    stream[n++] = rothko_csf_v12_move32(8U, (uint32_t)(kShaderVa + 0x180ULL));
    stream[n++] = rothko_csf_v12_move32(9U, 2U << 24U);
    stream[n++] = rothko_csf_v12_move64(16U, kShaderVa + 0x100ULL);
    stream[n++] = rothko_csf_v12_move64(24U, kShaderVa + 0x140ULL);
    for (uint8_t r = 32U; r < 40U; ++r) {
        stream[n++] = rothko_csf_v12_move32(r, r >= 37U ? 1U : 0U);
    }
    stream[n++] = rothko_csf_v12_run_compute(4U, 1U);
    stream[n++] = rothko_csf_v12_wait_sb(8U);
    stream[n++] = rothko_csf_v12_set_sb_entry(3U, 2U);
    stream[n++] = rothko_csf_v12_move64(0U, kResultVa + 8ULL);
    stream[n++] = rothko_csf_v12_move64(2U, 1ULL);
    stream[n++] = rothko_csf_v12_sync_add32(2U);
    const size_t words_written = n;
    if (words_written != 21U || stream[20] != 0x2500000200000000ULL) {
        puts("FAIL emit_marker_sync");
        rc = 42;
        goto cleanup;
    }

    for (int i = 0; i < 3; ++i) {
        RothkoMaliAbiBoCpuSync sy = { bos[i].handle, 0ULL, 4096ULL, ROTHKO_MALI_SYNC_TO_DEVICE, 0U };
        size_t out_sz = 0;
        if (call(conn, ROTHKO_MALI_METHOD_BO_CPU_SYNC, &sy, sizeof(sy), NULL, &out_sz) != KERN_SUCCESS) {
            printf("FAIL submit sync_to[%d]\n", i);
            rc = 43 + i;
            goto cleanup;
        }
    }

    RothkoMaliAbiGroupSubmit sub = { group_id, kStreamVa, (uint32_t)(words_written * 8U), 0U, 0U, 0U };
    RothkoMaliAbiGroupSubmitReply srep = { 0, 0 };
    size_t out_sz = sizeof(srep);
    kern_return_t kr = call(conn, ROTHKO_MALI_METHOD_GROUP_SUBMIT, &sub, sizeof(sub), &srep, &out_sz);
    if (kr != KERN_SUCCESS || !srep.fence) {
        printf("FAIL group_submit kr=%x\n", kr);
        rc = 46;
        goto cleanup;
    }

    RothkoMaliAbiGroupWaitReply wrep = { 0, 0, 0 };
    int done = 0;
    for (unsigned i = 0; i < 500U; ++i) {
        RothkoMaliAbiGroupWait wreq = { group_id, srep.fence, 10000000ULL, 0U, 0U };
        out_sz = sizeof(wrep);
        if (call(conn, ROTHKO_MALI_METHOD_GROUP_WAIT, &wreq, sizeof(wreq), &wrep, &out_sz) == KERN_SUCCESS &&
            wrep.completed_fence >= srep.fence) {
            done = 1;
            break;
        }
        usleep(10000U);
    }
    if (!done) {
        printf("FAIL group_wait timeout fence=%llu got=%llu state=%u\n",
               (unsigned long long)srep.fence, (unsigned long long)wrep.completed_fence, wrep.group_state);
        rc = 47;
        goto cleanup;
    }

    RothkoMaliAbiBoCpuSync rs = { bos[2].handle, 0ULL, 4096ULL, ROTHKO_MALI_SYNC_FROM_DEVICE, 0U };
    out_sz = 0;
    (void)call(conn, ROTHKO_MALI_METHOD_BO_CPU_SYNC, &rs, sizeof(rs), NULL, &out_sz);
    uint64_t *res = (uint64_t *)(uintptr_t)uvas[2];
    if (res[0] != kMarkerExpected || res[1] != 1ULL) {
        printf("FAIL submit result marker=0x%llx sync=%llu\n",
               (unsigned long long)res[0], (unsigned long long)res[1]);
        rc = 48;
        goto cleanup;
    }
    printf("PASS mali_csf_submit marker=0x%llx sync=%llu fence=%llu state=%u\n",
           (unsigned long long)res[0], (unsigned long long)res[1],
           (unsigned long long)wrep.completed_fence, wrep.group_state);

cleanup:
    for (int i = 2; i >= 0; --i) {
        size_t z = 0;
        if (uvas[i]) unmap64(conn, maps[i].token, mach_task_self(), uvas[i]);
        if (bos[i].handle) {
            RothkoMaliAbiVmUnmap vu = { vas[i], 4096ULL };
            (void)call(conn, ROTHKO_MALI_METHOD_VM_UNMAP, &vu, sizeof(vu), NULL, &z);
        }
        if (maps[i].token) {
            RothkoMaliAbiBoCpuUnmap cu = { bos[i].handle, maps[i].token, 0U };
            (void)call(conn, ROTHKO_MALI_METHOD_BO_CPU_UNMAP, &cu, sizeof(cu), NULL, &z);
        }
        if (bos[i].handle) {
            RothkoMaliAbiBoFree bf = { bos[i].handle };
            (void)call(conn, ROTHKO_MALI_METHOD_BO_FREE, &bf, sizeof(bf), NULL, &z);
        }
    }
    return rc;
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

    /* Negative check: low VA below 256 MiB CSF guard (0x04000000 shared window) must fail. */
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
    RothkoMaliAbiVmMap low_vmap = {
        brep.handle, 0x04000000ULL, 16384ULL, 0ULL,
        ROTHKO_MALI_VM_FLAG_READ | ROTHKO_MALI_VM_FLAG_WRITE | ROTHKO_MALI_VM_FLAG_NON_CACHEABLE, 0U
    };
    RothkoMaliAbiVmMapReply vrep = { 0 };
    if (!check_rejected(IOConnectCallStructMethod, conn, ROTHKO_MALI_METHOD_VM_MAP,
                        &low_vmap, sizeof(low_vmap), &vrep, sizeof(vrep), "csf-low-va")) {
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
    kr = IOConnectMapMemory64(conn, crep.token, mach_task_self(), &cpu_va, &cpu_sz, 1U);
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

    RothkoMaliAbiBoFree bfree = { brep.handle };
    if (!check_rejected(IOConnectCallStructMethod, conn, ROTHKO_MALI_METHOD_BO_FREE,
                        &bfree, sizeof(bfree), NULL, 0, "free-while-mapped")) {
        rc = 11;
        goto close_conn;
    }

    RothkoMaliAbiVmMap vmap = {
        brep.handle, 0x10100000ULL, 16384ULL, 0ULL,
        ROTHKO_MALI_VM_FLAG_READ | ROTHKO_MALI_VM_FLAG_WRITE | ROTHKO_MALI_VM_FLAG_NON_CACHEABLE, 0U
    };
    out_sz = sizeof(vrep);
    kr = IOConnectCallStructMethod(conn, ROTHKO_MALI_METHOD_VM_MAP,
                                   &vmap, sizeof(vmap), &vrep, &out_sz);
    if (kr != KERN_SUCCESS || vrep.gpu_va != 0x10100000ULL) {
        printf("FAIL vm_map kr=%x va=0x%llx\n", kr, (unsigned long long)vrep.gpu_va);
        rc = 12;
        goto close_conn;
    }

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

    if (want_submit) {
        if (info.flags & ROTHKO_MALI_DEV_FLAG_HW_LIVE) {
            rc = run_hw_submit(IOConnectCallStructMethod, IOConnectMapMemory64,
                               IOConnectUnmapMemory64, conn, grep.group_id);
            if (rc) goto close_conn;
        } else {
            printf("SKIP submit: HW_LIVE=0 (Phase-1 LPAE/ABI smoke only)\n");
        }
    }

    RothkoMaliAbiGroupDestroy gdest = { grep.group_id };
    out_sz = 0;
    kr = IOConnectCallStructMethod(conn, ROTHKO_MALI_METHOD_GROUP_DESTROY,
                                   &gdest, sizeof(gdest), NULL, &out_sz);
    if (kr != KERN_SUCCESS) { printf("FAIL group_destroy kr=%x\n", kr); rc = 15; goto close_conn; }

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

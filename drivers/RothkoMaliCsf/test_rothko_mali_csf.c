/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "RothkoMaliCsfKmd.h"
#include "RothkoMaliCsfDispatch.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- Host mock 4 KiB page-table pool --- */
#define POOL_MAX 64U

typedef struct MockPool {
    uint64_t *pages[POOL_MAX];
    uint64_t pas[POOL_MAX];
    uint8_t used[POOL_MAX];
    uint32_t allocs;
    uint32_t frees;
    uint32_t flushes;
} MockPool;

static uint64_t *pool_alloc(void *ctx, uint64_t *pa_out) {
    MockPool *p = (MockPool *)ctx;
    for (uint32_t i = 0; i < POOL_MAX; ++i) {
        if (!p->used[i]) {
            if (!p->pages[i]) {
                p->pages[i] = (uint64_t *)calloc(512U, sizeof(uint64_t));
                p->pas[i] = 0x100000000ULL + (uint64_t)i * 4096ULL;
            }
            p->used[i] = 1U;
            p->allocs++;
            *pa_out = p->pas[i];
            return p->pages[i];
        }
    }
    return NULL;
}

static void pool_free(void *ctx, uint64_t pa, uint64_t *cpu) {
    MockPool *p = (MockPool *)ctx;
    for (uint32_t i = 0; i < POOL_MAX; ++i) {
        if (p->used[i] && p->pas[i] == pa && p->pages[i] == cpu) {
            p->used[i] = 0U;
            p->frees++;
            return;
        }
    }
    assert(!"pool_free mismatched table");
}

static uint64_t *pool_pa_to_cpu(void *ctx, uint64_t pa) {
    MockPool *p = (MockPool *)ctx;
    for (uint32_t i = 0; i < POOL_MAX; ++i) {
        if (p->used[i] && p->pas[i] == pa) return p->pages[i];
    }
    return NULL;
}

static void pool_flush(void *ctx, uint64_t *cpu, size_t bytes) {
    MockPool *p = (MockPool *)ctx;
    assert(cpu != NULL && bytes == 4096U);
    p->flushes++;
}

static void pool_cleanup(MockPool *p) {
    for (uint32_t i = 0; i < POOL_MAX; ++i) {
        free(p->pages[i]);
        p->pages[i] = NULL;
    }
}

/* --- Host mock HW ops --- */
typedef struct MockHw {
    uint32_t tlb_flushes;
    uint32_t releases;
    uint32_t syncs;
    uint32_t last_sync_dir;
    uint32_t packets;
    uint32_t terminates;
    int fail_terminate;
    int fail_enqueue;
} MockHw;

static void hw_release_bo(void *ctx, void *cookie, uint64_t bytes, uint32_t flags) {
    MockHw *h = (MockHw *)ctx;
    (void)cookie; (void)bytes; (void)flags;
    h->releases++;
}

static void hw_flush_tlb(void *ctx) {
    ((MockHw *)ctx)->tlb_flushes++;
}

static int hw_sync(void *ctx, void *cookie, uint64_t off, uint64_t sz, uint32_t dir) {
    MockHw *h = (MockHw *)ctx;
    (void)cookie; (void)off; (void)sz;
    h->syncs++;
    h->last_sync_dir = dir;
    return ROTHKO_MALI_OK;
}

static int hw_enqueue(void *ctx, uint32_t slot, uint32_t subq, uint64_t ring_off,
                      uint64_t stream_addr, uint32_t stream_size,
                      uint64_t fence, uint32_t latest_flush) {
    MockHw *h = (MockHw *)ctx;
    (void)slot; (void)subq; (void)ring_off; (void)stream_addr;
    (void)stream_size; (void)fence; (void)latest_flush;
    if (h->fail_enqueue) return ROTHKO_MALI_ERR_FAULT;
    h->packets++;
    return ROTHKO_MALI_OK;
}

static int hw_terminate(void *ctx, uint32_t slot, uint64_t gid) {
    MockHw *h = (MockHw *)ctx;
    (void)slot; (void)gid;
    h->terminates++;
    return h->fail_terminate ? -1 : 0;
}

static void test_lpae_defects_fixed(void) {
    MockPool pool = {0};
    RothkoLpaeOps ops = { &pool, pool_alloc, pool_free, pool_pa_to_cpu, pool_flush };
    RothkoLpaeTableMeta meta[32];
    RothkoLpaeCtx ctx;
    assert(rothko_lpae_init(&ctx, &ops, meta, 32U) == ROTHKO_MALI_OK);
    assert(ctx.used_tables == 1U);

    /* Reject r=0,w=0 (previously produced AP=00 privileged RW). */
    RothkoLpaeAttr bad = { 0, 0, 0, 0, ROTHKO_MALI_MEMATTR_IDX_NC };
    assert(rothko_lpae_map_page(&ctx, 0x10200000ULL, 0x200000000ULL, bad) == ROTHKO_MALI_ERR_PERM);
    /* Reject write-only (invalid LPAE AP encoding). */
    RothkoLpaeAttr wo = { 0, 1, 0, 0, ROTHKO_MALI_MEMATTR_IDX_NC };
    assert(rothko_lpae_map_page(&ctx, 0x10200000ULL, 0x200000000ULL, wo) == ROTHKO_MALI_ERR_PERM);
    /* Reject PA >= 2^40 and memattr_idx > 7. */
    RothkoLpaeAttr nc_rw = { 1, 1, 0, 0, ROTHKO_MALI_MEMATTR_IDX_NC };
    assert(rothko_lpae_map_page(&ctx, 0x10200000ULL, (1ULL << 40), nc_rw) == ROTHKO_MALI_ERR_RANGE);
    RothkoLpaeAttr bad_attr = { 1, 1, 0, 0, 8U };
    assert(rothko_lpae_map_page(&ctx, 0x10200000ULL, 0x200000000ULL, bad_attr) == ROTHKO_MALI_ERR_INVAL);
    assert(ctx.used_tables == 1U); /* zero leak on failed map */

    /* Map and verify MT6989 MEMATTR idx 1 (NC), AP=RW, NX, SH_OUTER. */
    assert(rothko_lpae_map_page(&ctx, 0x10200000ULL, 0x200000000ULL, nc_rw) == ROTHKO_MALI_OK);
    assert(ctx.used_tables == 4U);
    uint64_t pa = 0ULL, pte = 0ULL;
    assert(rothko_lpae_translate(&ctx, 0x10200123ULL, &pa, &pte) == ROTHKO_MALI_OK);
    assert(pa == 0x200000123ULL);
    assert(((pte >> 2U) & 7ULL) == ROTHKO_MALI_MEMATTR_IDX_NC);
    assert((pte & ROTHKO_LPAE_NX) != 0ULL);
    assert((pte & (3ULL << 6U)) == ROTHKO_LPAE_AP_RW);

    /* Reject silent L3 overwrite. */
    assert(rothko_lpae_map_page(&ctx, 0x10200000ULL, 0x200001000ULL, nc_rw) == ROTHKO_MALI_ERR_EXISTS);
    assert(rothko_lpae_translate(&ctx, 0x10200000ULL, &pa, NULL) == ROTHKO_MALI_OK);
    assert(pa == 0x200000000ULL);

    /* Unmap reclaims all 3 child tables cleanly. */
    assert(rothko_lpae_unmap_page(&ctx, 0x10200000ULL) == ROTHKO_MALI_OK);
    assert(ctx.used_tables == 1U);
    assert(ctx.mapped_pages == 0ULL);

    /* Inject non-table block entry (type 0x1) at L0; must reject with FAULT, not walk it. */
    ctx.pgd_cpu[0] = 0x200000001ULL;
    assert(rothko_lpae_map_page(&ctx, 0x10200000ULL, 0x200000000ULL, nc_rw) == ROTHKO_MALI_ERR_FAULT);
    ctx.pgd_cpu[0] = 0ULL;

    rothko_lpae_destroy(&ctx);
    assert(pool.allocs == pool.frees);
    pool_cleanup(&pool);
    puts("PASS: lpae defects fixed (type check, AP=00, no overwrite, table reclaim)");
}

static void init_client(RothkoMaliClient *c, MockHw *hw, MockPool *pool,
                        RothkoLpaeTableMeta *meta, uint32_t max_tables) {
    RothkoMaliHwOps hops = { hw, hw_release_bo, hw_flush_tlb, hw_sync, hw_enqueue, hw_terminate, NULL, NULL };
    RothkoLpaeOps lops = { pool, pool_alloc, pool_free, pool_pa_to_cpu, pool_flush };
    assert(rothko_mali_init(c, &hops, &lops, meta, max_tables,
                            ROTHKO_MALI_DEV_FLAG_HW_LIVE | ROTHKO_MALI_DEV_FLAG_MCU_READY) == ROTHKO_MALI_OK);
    RothkoMaliAbiDeviceInfo info;
    rothko_mali_query_info(c, &info);
    assert(info.gpu_id == ROTHKO_MALI_GPU_ID_G720);
    assert(info.arch == 12U && info.page_size == 4096U);
    assert(info.memattr_nc_idx == 1U);
    assert(info.timestamp_frequency == 13000000ULL);
    assert((info.flags & ROTHKO_MALI_DEV_FLAG_NON_COHERENT) != 0U);
}

/* Two nonadjacent CPU pages, 4 Mali translations per page. */
static uint64_t imported_subpage(void *cookie, uint64_t off) {
    const uint64_t *pages = (const uint64_t *)cookie;
    assert(off < 32768 && !(off & 4095));
    return pages[off / 16384] + (off & 16383);
}

static void test_16k_backing(void) {
    MockPool pool = {0};
    MockHw hw = {0};
    RothkoLpaeTableMeta meta[32];
    RothkoMaliClient c;
    init_client(&c, &hw, &pool, meta, 32U);
    uint64_t physical[2] = { 0x210004000ULL, 0x22800c000ULL };
    RothkoMaliAbiBoAllocReply bo;
    /* Logical size 28 KiB. The last 4 KiB of padding must stay unmapped. */
    assert(!rothko_mali_bo_register(&c, 28672, ROTHKO_MALI_BO_FLAG_HOST_IMPORTED,
                                   0, physical, imported_subpage, &bo));
    RothkoMaliAbiVmMap m = { bo.handle, 0x101ff000ULL, 32768, 0, ROTHKO_MALI_VM_FLAG_READ, 0 };
    RothkoMaliAbiVmMapReply r;
    assert(rothko_mali_vm_map(&c, &m, &r) == ROTHKO_MALI_ERR_RANGE);
    m.size = 28672;
    assert(!rothko_mali_vm_map(&c, &m, &r));
    uint64_t pa = 0;
    for (unsigned i = 0; i < 7; ++i) {
        assert(!rothko_lpae_translate(&c.lpae, m.gpu_va + 4096 * i + 4095, &pa, NULL));
        assert(pa == physical[i / 4] + (i % 4) * 4096 + 4095);
    }
    assert(rothko_lpae_translate(&c.lpae, m.gpu_va + m.size, &pa, NULL) == ROTHKO_MALI_ERR_NOT_FOUND);
    assert(!rothko_mali_client_close(&c));
    assert(hw.releases == 1 && pool.allocs == pool.frees);
    pool_cleanup(&pool);
    puts("PASS: discontiguous 16 KiB backing, 4 KiB PTE offsets and inaccessible tail");
}

static void test_gpu_cache_policy(void) {
    MockPool pool = {0};
    MockHw hw = {0};
    RothkoLpaeTableMeta meta[32];
    RothkoMaliClient c;
    init_client(&c, &hw, &pool, meta, 32U);
    RothkoMaliAbiBoAllocReply data, imported, code;
    assert(!rothko_mali_bo_register(&c, 8192, 0, 0x210000000ULL, NULL, NULL, &data));
    assert(!rothko_mali_bo_register(&c, 8192, ROTHKO_MALI_BO_FLAG_HOST_IMPORTED,
                                    0x220000000ULL, NULL, NULL, &imported));
    assert(!rothko_mali_bo_register(&c, 8192, ROTHKO_MALI_BO_FLAG_EXEC,
                                    0x230000000ULL, NULL, NULL, &code));
    RothkoMaliAbiVmMapReply result;
    const uint32_t rw = ROTHKO_MALI_VM_FLAG_READ | ROTHKO_MALI_VM_FLAG_WRITE;
    RothkoMaliAbiVmMap m = { data.handle, 0x10200000ULL, 8192, 0, rw | ROTHKO_MALI_VM_FLAG_GPU_WB, 0 };
    assert(rothko_mali_vm_map(&c, &m, &result) == ROTHKO_MALI_ERR_PERM);
    c.hw_flags |= ROTHKO_MALI_DEV_FLAG_GPU_WB;
    c.hw.cache_sync = NULL;
    assert(rothko_mali_vm_map(&c, &m, &result) == ROTHKO_MALI_ERR_PERM);
    c.hw.cache_sync = hw_sync;
    m.handle = imported.handle;
    assert(rothko_mali_vm_map(&c, &m, &result) == ROTHKO_MALI_ERR_PERM);
    m.handle = code.handle;
    assert(rothko_mali_vm_map(&c, &m, &result) == ROTHKO_MALI_ERR_PERM);
    m.handle = data.handle;
    m.flags |= ROTHKO_MALI_VM_FLAG_NON_CACHEABLE;
    assert(rothko_mali_vm_map(&c, &m, &result) == ROTHKO_MALI_ERR_INVAL);
    m.flags = rw | ROTHKO_MALI_VM_FLAG_GPU_WB | ROTHKO_MALI_VM_FLAG_EXEC;
    assert(rothko_mali_vm_map(&c, &m, &result) == ROTHKO_MALI_ERR_PERM);
    m.flags = rw | ROTHKO_MALI_VM_FLAG_GPU_WB;
    assert(!c.lpae.mapped_pages && !rothko_mali_vm_map(&c, &m, &result));
    for (uint64_t off = 0; off < 8192; off += 4096) {
        uint64_t pa, pte;
        assert(!rothko_lpae_translate(&c.lpae, m.gpu_va + off, &pa, &pte));
        assert(pa == 0x210000000ULL + off && (pte & ROTHKO_LPAE_NX));
        assert(((pte >> 2) & 7) == ROTHKO_MALI_MEMATTR_IDX_WB);
        assert((pte & (3ULL << 8)) == ROTHKO_LPAE_SH_INNER);
    }
    RothkoMaliAbiVmUnmap u = {m.gpu_va,m.size};
    m.gpu_va += 8192;
    m.flags = rw;
    assert(rothko_mali_vm_map(&c, &m, &result) == ROTHKO_MALI_ERR_PERM);
    assert(!rothko_mali_vm_unmap(&c, &u));
    assert(rothko_mali_vm_map(&c, &m, &result) == ROTHKO_MALI_ERR_PERM);
    m.flags |= ROTHKO_MALI_VM_FLAG_GPU_WB;
    assert(!rothko_mali_vm_map(&c, &m, &result));
    assert(!rothko_mali_client_close(&c));
    assert(pool.allocs == pool.frees);
    pool_cleanup(&pool);
    puts("PASS: opt-in internal-shareable GPU write-back for owned data only");
}

static void test_stream_bounds_and_deferred_retire(void) {
    MockPool pool = {0};
    MockHw hw = {0};
    RothkoLpaeTableMeta meta[32];
    RothkoMaliClient c;
    init_client(&c, &hw, &pool, meta, 32U);

    RothkoMaliAbiBoAllocReply stream_bo, data_bo;
    assert(rothko_mali_bo_register(&c, 8192ULL, ROTHKO_MALI_BO_FLAG_WRITE_COMBINE,
                                   0x210000000ULL, NULL, NULL, &stream_bo) == ROTHKO_MALI_OK);
    assert(rothko_mali_bo_register(&c, 8192ULL, ROTHKO_MALI_BO_FLAG_HOST_IMPORTED,
                                   0x220000000ULL, NULL, NULL, &data_bo) == ROTHKO_MALI_OK);

    RothkoMaliAbiVmMapReply vm1, vm2;
    RothkoMaliAbiVmMap m1 = { stream_bo.handle, 0x10200000ULL, 8192ULL, 0ULL,
                              ROTHKO_MALI_VM_FLAG_READ | ROTHKO_MALI_VM_FLAG_NON_CACHEABLE, 0U };
    RothkoMaliAbiVmMap m2 = { data_bo.handle, 0x10300000ULL, 8192ULL, 0ULL,
                              ROTHKO_MALI_VM_FLAG_READ | ROTHKO_MALI_VM_FLAG_WRITE | ROTHKO_MALI_VM_FLAG_NON_CACHEABLE, 0U };
    assert(rothko_mali_vm_map(&c, &m1, &vm1) == ROTHKO_MALI_OK);
    assert(rothko_mali_vm_map(&c, &m2, &vm2) == ROTHKO_MALI_OK);

    /* Reject kernel-range mapping & overlapping mapping. */
    RothkoMaliAbiVmMap kern = m1;
    kern.gpu_va = ROTHKO_MALI_KERN_GROUP_VA_BASE;
    assert(rothko_mali_vm_map(&c, &kern, &vm1) == ROTHKO_MALI_ERR_RANGE);
    assert(rothko_mali_vm_map(&c, &m1, &vm1) == ROTHKO_MALI_ERR_EXISTS);

    /* BO_CPU_SYNC range validation. */
    RothkoMaliAbiBoCpuSync syn = { data_bo.handle, 0ULL, 4096ULL, ROTHKO_MALI_SYNC_TO_DEVICE, 0U };
    assert(rothko_mali_bo_cpu_sync(&c, &syn) == ROTHKO_MALI_OK);
    syn.offset = 8192ULL;
    assert(rothko_mali_bo_cpu_sync(&c, &syn) == ROTHKO_MALI_ERR_RANGE);
    assert(hw.syncs == 1U);

    RothkoMaliAbiGroupCreate gc = { 2U, 0U, 0ULL, 4096ULL, 0U };
    RothkoMaliAbiGroupCreateReply gcr;
    assert(rothko_mali_group_create(&c, &gc, &gcr) == ROTHKO_MALI_OK);

    assert(c.groups[0].compute_core_mask == ROTHKO_MALI_MAX_CORES_MASK);

    /* Reject kernel VA, unmapped VA, overflowing span, and misaligned stream. */
    RothkoMaliAbiGroupSubmit sub = { gcr.group_id, ROTHKO_MALI_KERN_GROUP_VA_BASE, 64U, 0U, 0U, 0U };
    RothkoMaliAbiGroupSubmitReply srep;
    assert(rothko_mali_group_submit(&c, &sub, NULL, 0U, &srep) == ROTHKO_MALI_ERR_RANGE);
    sub.stream_addr = 0x10200000ULL + 8192ULL - 16ULL; sub.stream_size = 64U;
    assert(rothko_mali_group_submit(&c, &sub, NULL, 0U, &srep) == ROTHKO_MALI_ERR_RANGE);
    sub.stream_addr = 0x10200004ULL; sub.stream_size = 64U;
    assert(rothko_mali_group_submit(&c, &sub, NULL, 0U, &srep) == ROTHKO_MALI_ERR_UNALIGNED);

    assert(!rothko_mali_stream_span(0U) && !rothko_mali_stream_span(7U));
    assert(rothko_mali_stream_span(4032U) == 4096U);
    assert(rothko_mali_stream_span(4040U) == 8192U);
    assert(rothko_mali_stream_span(4080U) == 8192U);
    assert(rothko_mali_stream_span(4096U) == 8192U);
    assert(rothko_mali_stream_span(4104U) == 8192U);
    assert(rothko_mali_stream_span(8128U) == 8192U);
    assert(rothko_mali_stream_span(8136U) == 16384U);
    assert(rothko_mali_stream_span(8168U) == 16384U);
    assert(rothko_mali_stream_span(8192U) == 16384U);
    assert(rothko_mali_stream_span(16328U) == 32768U);
    assert(rothko_mali_stream_span(32752U) == 65536U);
    assert(rothko_mali_stream_span(43808U) == 65536U);
    assert(rothko_mali_stream_span(65536U) == 65536U);
    assert(!rothko_mali_stream_span(65544U));
    sub.stream_addr = 0x10200008ULL;
    assert(rothko_mali_group_submit(&c, &sub, NULL, 0U, &srep) == ROTHKO_MALI_ERR_RANGE);
    /* The F46fv command at the second page cannot use the next VMA. */
    sub.stream_addr = 0x10201000ULL; sub.stream_size = 4080U;
    assert(rothko_mali_group_submit(&c, &sub, NULL, 0U, &srep) == ROTHKO_MALI_ERR_RANGE);
    assert(hw.packets == 0U);
    /* The same command at the base has a full 8 KiB to work with. */
    uint64_t refs[1] = { data_bo.handle };
    sub.stream_addr = 0x10200000ULL; sub.stream_size = 4080U;
    assert(rothko_mali_group_submit(&c, &sub, refs, 1U, &srep) == ROTHKO_MALI_OK);
    assert(srep.fence == 1ULL && hw.packets == 1U);

    /* Attempt bo_free while CPU mapped -> MUST return BUSY. */
    RothkoMaliAbiBoCpuMap cm = { data_bo.handle };
    RothkoMaliAbiBoCpuMapReply cmr;
    assert(rothko_mali_bo_cpu_map(&c, &cm, &cmr) == ROTHKO_MALI_OK);
    RothkoMaliAbiBoFree f2 = { data_bo.handle };
    assert(rothko_mali_bo_free(&c, &f2) == ROTHKO_MALI_ERR_BUSY);
    assert(rothko_mali_bo_cpu_unmap(&c, &(RothkoMaliAbiBoCpuUnmap){ data_bo.handle, cmr.token, 0U }) == ROTHKO_MALI_OK);

    /* Attempt vm_unmap + bo_free while fence 1 is still in flight -> must DEFER! */
    RothkoMaliAbiVmUnmap u2 = { 0x10300000ULL, 8192ULL };
    assert(rothko_mali_vm_unmap(&c, &u2) == ROTHKO_MALI_OK);
    assert(rothko_mali_bo_free(&c, &f2) == ROTHKO_MALI_OK);
    assert(hw.releases == 0U);
    uint64_t pa = 0ULL;
    assert(rothko_lpae_translate(&c.lpae, 0x10300000ULL, &pa, NULL) == ROTHKO_MALI_OK);
    RothkoMaliAbiStatus st;
    rothko_mali_get_status(&c, &st);
    assert(st.deferred_retires == 2U);

    /* Submit fence 2 on subq 1; completing fence 2 BEFORE fence 1 must NOT prematurely retire! */
    RothkoMaliAbiGroupSubmit sub1 = { gcr.group_id, 0x10200000ULL, 64U, 1U, 0U, 0U };
    RothkoMaliAbiGroupSubmitReply srep1;
    assert(rothko_mali_group_submit(&c, &sub1, NULL, 0U, &srep1) == ROTHKO_MALI_OK);
    assert(srep1.fence == 2ULL);
    uint32_t rb = 0U, rv = 0U;
    assert(rothko_mali_complete_and_retire(&c, gcr.group_id, 1U, 2ULL, srep1.ring_insert_off, 0U, &rb, &rv) == ROTHKO_MALI_OK);
    assert(rv == 0U && rb == 0U && hw.releases == 0U);

    /* Reject invalid extract_off going past insert_off. */
    assert(rothko_mali_complete_and_retire(&c, gcr.group_id, 0U, 1ULL, srep.ring_insert_off + 32ULL, 0U, &rb, &rv) == ROTHKO_MALI_ERR_RANGE);

    /* Complete fence 1 -> deferred unmap + BO release happen together! */
    assert(rothko_mali_complete_and_retire(&c, gcr.group_id, 0U, 1ULL, srep.ring_insert_off, 0U, &rb, &rv) == ROTHKO_MALI_OK);
    assert(rv == 1U && rb == 1U && hw.releases == 1U);
    assert(rothko_lpae_translate(&c.lpae, 0x10300000ULL, &pa, NULL) == ROTHKO_MALI_ERR_NOT_FOUND);

    assert(rothko_mali_client_close(&c) == ROTHKO_MALI_OK);
    assert(hw.releases == 2U && pool.allocs == pool.frees);
    pool_cleanup(&pool);
    puts("PASS: stream VMA bounds, BO_CPU_SYNC range, out-of-order subq, and deferred retire");
}

static void test_ring_full_refcount_and_quarantine(void) {
    MockPool pool = {0};
    MockHw hw = {0};
    RothkoLpaeTableMeta meta[32];
    RothkoMaliClient c;
    init_client(&c, &hw, &pool, meta, 32U);

    RothkoMaliAbiBoAllocReply sbo;
    assert(rothko_mali_bo_register(&c, 4096ULL, ROTHKO_MALI_BO_FLAG_WRITE_COMBINE,
                                   0x230000000ULL, NULL, NULL, &sbo) == ROTHKO_MALI_OK);
    RothkoMaliAbiVmMapReply vmr;
    RothkoMaliAbiVmMap vm = { sbo.handle, 0x10400000ULL, 4096ULL, 0ULL,
                              ROTHKO_MALI_VM_FLAG_READ | ROTHKO_MALI_VM_FLAG_NON_CACHEABLE, 0U };
    assert(rothko_mali_vm_map(&c, &vm, &vmr) == ROTHKO_MALI_OK);

    /* 4096 B ring / 32 B slot = 128 packets; 129th MUST return BUSY with zero overwrite. */
    RothkoMaliAbiGroupCreate gc = { 1U, 0U, 0ULL, 4096ULL, 0U };
    RothkoMaliAbiGroupCreateReply gcr;
    assert(rothko_mali_group_create(&c, &gc, &gcr) == ROTHKO_MALI_OK);
    RothkoMaliAbiGroupSubmit sub = { gcr.group_id, 0x10400000ULL, 64U, 0U, 0U, 0U };
    RothkoMaliAbiGroupSubmitReply srep;
    for (uint32_t i = 0; i < 128U; ++i) {
        assert(rothko_mali_group_submit(&c, &sub, NULL, 0U, &srep) == ROTHKO_MALI_OK);
    }
    assert(rothko_mali_group_submit(&c, &sub, NULL, 0U, &srep) == ROTHKO_MALI_ERR_BUSY);
    assert(hw.packets == 128U);

    /* Drain all 128 submits. */
    assert(rothko_mali_complete_and_retire(&c, gcr.group_id, 0U, 128ULL, srep.ring_insert_off, 0U, NULL, NULL) == ROTHKO_MALI_OK);
    /* Slot accepts a new submit again after draining. */
    assert(rothko_mali_group_submit(&c, &sub, NULL, 0U, &srep) == ROTHKO_MALI_OK);
    assert(rothko_mali_complete_and_retire(&c, gcr.group_id, 0U, 129ULL, srep.ring_insert_off, 0U, NULL, NULL) == ROTHKO_MALI_OK);

    /* Refcount keeps group alive across destroy while waiter holds ref. */
    RothkoMaliGroup *held = rothko_mali_group_acquire(&c, gcr.group_id);
    assert(held != NULL && held->refcount == 2U);
    RothkoMaliAbiGroupDestroy gd = { gcr.group_id };
    assert(rothko_mali_group_destroy(&c, &gd) == ROTHKO_MALI_OK);
    assert(held->in_use == 1U && held->destroying == 1U && held->refcount == 1U);
    assert(rothko_mali_group_submit(&c, &sub, NULL, 0U, &srep) == ROTHKO_MALI_ERR_NOT_FOUND);
    rothko_mali_group_release(&c, held);
    assert(held->in_use == 0U);

    /* Pin blocks eviction; failed terminate QUARANTINES slot and refuses BO release on close! */
    assert(rothko_mali_group_create(&c, &gc, &gcr) == ROTHKO_MALI_OK);
    assert(rothko_mali_group_submit(&c, &(RothkoMaliAbiGroupSubmit){ gcr.group_id, 0x10400000ULL, 64U, 0U, 0U, 0U },
                                    NULL, 0U, &srep) == ROTHKO_MALI_OK);
    assert(rothko_mali_complete_and_retire(&c, gcr.group_id, 0U, srep.fence, srep.ring_insert_off, 0U, NULL, NULL) == ROTHKO_MALI_OK);
    assert(rothko_mali_group_pin(&c, gcr.group_id) == ROTHKO_MALI_OK);
    assert(rothko_mali_evict_csg_slot(&c, 0U) == ROTHKO_MALI_ERR_BUSY);
    assert(rothko_mali_group_unpin(&c, gcr.group_id) == ROTHKO_MALI_OK);

    gd.group_id = gcr.group_id;
    hw.fail_terminate = 1;
    assert(rothko_mali_group_destroy(&c, &gd) == ROTHKO_MALI_ERR_QUARANTINE);
    assert(c.groups[0].destroying && c.groups[0].quarantined && c.slots[0].occupied);
    assert(rothko_mali_group_destroy(&c, &gd) == ROTHKO_MALI_ERR_NOT_FOUND);
    assert(rothko_mali_client_close(&c) == ROTHKO_MALI_ERR_QUARANTINE);
    assert(c.slots[0].quarantined == 1U && c.slots[0].occupied == 1U);
    assert(hw.releases == 0U); /* sbo MUST remain pinned in quarantined AS, never freed! */
    RothkoMaliAbiStatus st;
    rothko_mali_get_status(&c, &st);
    assert(st.quarantined_slots == 1U);

    rothko_lpae_destroy(&c.lpae);
    assert(pool.allocs == pool.frees);
    pool_cleanup(&pool);
    puts("PASS: ring-full BUSY, refcounted destroy-during-wait, pin & failed-terminate quarantine");
}

static int mock_alloc_bo(void *ctx, uint64_t bytes, uint32_t flags, uint32_t align_log2,
                         uint64_t *pa_base_out, void **os_cookie_out,
                         uint64_t (**page_pa_cb_out)(void *, uint64_t)) {
    (void)ctx; (void)bytes; (void)flags; (void)align_log2;
    *pa_base_out = 0x240000000ULL;
    *os_cookie_out = NULL;
    *page_pa_cb_out = NULL;
    return ROTHKO_MALI_OK;
}

static void test_dispatch_and_v12_encoder(void) {
    MockPool pool = {0};
    MockHw hw = {0};
    RothkoLpaeTableMeta meta[32];
    RothkoMaliClient c;
    init_client(&c, &hw, &pool, meta, 32U);
    RothkoMaliAllocOps aops = { NULL, mock_alloc_bo, NULL };

    size_t wrote = 0U;
    RothkoMaliAbiDeviceInfo info;
    assert(rothko_mali_dispatch(&c, &aops, ROTHKO_MALI_METHOD_QUERY_DEVICE_INFO,
                                NULL, 0U, &info, sizeof(info), &wrote) == ROTHKO_MALI_OK);
    assert(wrote == sizeof(info) && info.gpu_id == ROTHKO_MALI_GPU_ID_G720);

    /* Reject legacy single-queue selectors 8..11 and deferred selectors 19..21, 23. */
    for (uint32_t bad = 8U; bad <= 11U; ++bad) {
        assert(rothko_mali_dispatch(&c, &aops, bad, NULL, 0U, NULL, 0U, &wrote) == ROTHKO_MALI_ERR_INVAL);
    }
    assert(rothko_mali_dispatch(&c, &aops, 19U, NULL, 0U, NULL, 0U, &wrote) == ROTHKO_MALI_ERR_INVAL);
    assert(rothko_mali_dispatch(&c, &aops, 23U, NULL, 0U, NULL, 0U, &wrote) == ROTHKO_MALI_ERR_INVAL);

    /* Reject bad struct size & missing import callback. */
    assert(rothko_mali_dispatch(&c, &aops, ROTHKO_MALI_METHOD_QUERY_DEVICE_INFO,
                                NULL, 0U, &info, sizeof(info) - 1U, &wrote) == ROTHKO_MALI_ERR_INVAL);
    RothkoMaliAbiBoImport imp = { 0x100000ULL, 4096ULL, 0U, 0U };
    RothkoMaliAbiBoAllocReply arep;
    assert(rothko_mali_dispatch(&c, &aops, ROTHKO_MALI_METHOD_BO_IMPORT,
                                &imp, sizeof(imp), &arep, sizeof(arep), &wrote) == ROTHKO_MALI_ERR_PERM);

    /* Full BO_ALLOC -> VM_MAP -> GROUP_CREATE -> GROUP_SUBMIT -> GROUP_WAIT(timeout) via wire dispatch. */
    RothkoMaliAbiBoAlloc areq = { 4096ULL, ROTHKO_MALI_BO_FLAG_WRITE_COMBINE, 12U };
    assert(rothko_mali_dispatch(&c, &aops, ROTHKO_MALI_METHOD_BO_ALLOC,
                                &areq, sizeof(areq), &arep, sizeof(arep), &wrote) == ROTHKO_MALI_OK);
    RothkoMaliAbiVmMap vm = { arep.handle, 0x10500000ULL, 4096ULL, 0ULL,
                              ROTHKO_MALI_VM_FLAG_READ | ROTHKO_MALI_VM_FLAG_NON_CACHEABLE, 0U };
    RothkoMaliAbiVmMapReply vmr;
    assert(rothko_mali_dispatch(&c, &aops, ROTHKO_MALI_METHOD_VM_MAP,
                                &vm, sizeof(vm), &vmr, sizeof(vmr), &wrote) == ROTHKO_MALI_OK);
    /* Reject low VA inside CSF firmware/shared window (< 0x10000000). */
    RothkoMaliAbiVmMap low_vm = { arep.handle, 0x04000000ULL, 4096ULL, 0ULL,
                                  ROTHKO_MALI_VM_FLAG_READ | ROTHKO_MALI_VM_FLAG_NON_CACHEABLE, 0U };
    assert(rothko_mali_dispatch(&c, &aops, ROTHKO_MALI_METHOD_VM_MAP,
                                &low_vm, sizeof(low_vm), &vmr, sizeof(vmr), &wrote) == ROTHKO_MALI_ERR_RANGE);
    RothkoMaliAbiTimestampReply ts0, ts1;
    assert(rothko_mali_dispatch(&c, &aops, ROTHKO_MALI_METHOD_READ_TIMESTAMP,
                                NULL, 0U, &ts0, sizeof(ts0), &wrote) == ROTHKO_MALI_OK);
    assert(wrote == sizeof(ts0) && ts0.timestamp > 0ULL);

    RothkoMaliAbiTilerHeapCreate thc = { 2097152U, 2U, 4U, 65535U };
    RothkoMaliAbiTilerHeapCreateReply thr;
    assert(rothko_mali_dispatch(&c, &aops, ROTHKO_MALI_METHOD_TILER_HEAP_CREATE,
                                &thc, sizeof(thc), &thr, sizeof(thr), &wrote) == ROTHKO_MALI_OK);
    assert(wrote == sizeof(thr) && thr.handle == 1ULL);
    assert(thr.tiler_heap_ctx_gpu_va == ROTHKO_MALI_KERN_TILER_VA_BASE);
    assert(thr.first_heap_chunk_gpu_va == ROTHKO_MALI_KERN_TILER_VA_BASE + 0x10000ULL);
    assert(rothko_mali_tiler_encode_chunk_ptr(thr.first_heap_chunk_gpu_va + 2097152ULL, 2097152U) ==
           ((thr.first_heap_chunk_gpu_va + 2097152ULL) | 0x200ULL));

    /* Destroy while fence 1 is in flight -> deferred until fence 1 completes! */
    RothkoMaliAbiGroupCreate gc = { 1U, 0U, 0ULL, 4096ULL, 0U };
    RothkoMaliAbiGroupCreateReply gcr;
    /* A nonzero request must never fall back to all cores after masking. */
    const uint64_t invalid[] = {4ULL, 5ULL, 1ULL << 63, ~0ULL};
    const uint64_t next = c.next_group_id;
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        gc.compute_core_mask = invalid[i];
        assert(rothko_mali_dispatch(&c, &aops, ROTHKO_MALI_METHOD_GROUP_CREATE,
                                    &gc, sizeof(gc), &gcr, sizeof(gcr), &wrote) == ROTHKO_MALI_ERR_INVAL);
        assert(!wrote && c.next_group_id == next && !c.groups[0].in_use);
    }
    gc.compute_core_mask = 0x400001ULL;
    assert(rothko_mali_dispatch(&c, &aops, ROTHKO_MALI_METHOD_GROUP_CREATE,
                                &gc, sizeof(gc), &gcr, sizeof(gcr), &wrote) == ROTHKO_MALI_OK);
    assert(c.groups[0].compute_core_mask == 0x400001ULL);
    RothkoMaliAbiGroupSubmit sub = { gcr.group_id, 0x10500000ULL, 64U, 0U, 0U, 0U };
    RothkoMaliAbiGroupSubmitReply srep;
    assert(rothko_mali_dispatch(&c, &aops, ROTHKO_MALI_METHOD_GROUP_SUBMIT,
                                &sub, sizeof(sub), &srep, sizeof(srep), &wrote) == ROTHKO_MALI_OK);
    RothkoMaliAbiTilerHeapDestroy thd = { thr.handle };
    assert(rothko_mali_dispatch(&c, &aops, ROTHKO_MALI_METHOD_TILER_HEAP_DESTROY,
                                &thd, sizeof(thd), NULL, 0U, &wrote) == ROTHKO_MALI_OK);
    assert(hw.releases == 0U);
    RothkoMaliAbiGroupWait gw = { gcr.group_id, srep.fence, 1000ULL, 0U, 0U };
    RothkoMaliAbiGroupWaitReply gwr;
    assert(rothko_mali_dispatch(&c, &aops, ROTHKO_MALI_METHOD_GROUP_WAIT,
                                &gw, sizeof(gw), &gwr, sizeof(gwr), &wrote) == ROTHKO_MALI_ERR_TIMEOUT);
    assert(rothko_mali_complete_and_retire(&c, gcr.group_id, 0U, srep.fence, srep.ring_insert_off, 0U, NULL, NULL) == ROTHKO_MALI_OK);
    assert(hw.releases == 3U); /* ctx + 2 tiler chunks reclaimed once fence 1 retired! */
    assert(rothko_mali_dispatch(&c, &aops, ROTHKO_MALI_METHOD_READ_TIMESTAMP,
                                NULL, 0U, &ts1, sizeof(ts1), &wrote) == ROTHKO_MALI_OK);
    assert(ts1.timestamp > ts0.timestamp);
    assert(rothko_mali_dispatch(&c, &aops, ROTHKO_MALI_METHOD_GROUP_WAIT,
                                &gw, sizeof(gw), &gwr, sizeof(gwr), &wrote) == ROTHKO_MALI_OK);
    assert(gwr.completed_fence == srep.fence);

    /* Verify exact 21-word (168-byte) marker+sync encoding vs kits/rothko/CsfCompute.h. */
    uint64_t words[21];
    size_t nwords = 0U;
    assert(rothko_csf_v12_emit_marker_sync(words, 21U, 0x0803D000ULL, 0x0803D1A0ULL, 0x08020148ULL, &nwords) == ROTHKO_MALI_OK);
    assert(nwords == 21U && nwords * 8U == 168U);
    assert(words[0] == ((34ULL << 56) | 1ULL));
    assert(words[1] == ((28ULL << 56) | 3ULL));
    assert(words[3] == ((2ULL << 56) | (8ULL << 48) | 0x0803D1A0ULL));
    assert(words[4] == ((2ULL << 56) | (9ULL << 48) | (2ULL << 24)));
    assert(words[5] == ((1ULL << 56) | (16ULL << 48) | 0x0803D100ULL));
    assert(words[6] == ((1ULL << 56) | (24ULL << 48) | 0x0803D140ULL));
    assert(words[15] == ((4ULL << 56) | (4ULL << 16) | 1ULL));
    assert(words[16] == ((3ULL << 56) | (8ULL << 16)));
    assert(words[17] == ((28ULL << 56) | (2ULL << 32) | 3ULL));
    assert(words[18] == ((1ULL << 56) | 0x08020148ULL));
    assert(words[19] == ((1ULL << 56) | (2ULL << 48) | 1ULL));
    assert(words[20] == 0x2500000200000000ULL); /* exact CsfCompute.h:168 SYNC_ADD32 terminator */
    assert(rothko_csf_v12_emit_marker_sync(words, 21U, 0x0803D000ULL, 0x100000000ULL, 0x08020148ULL, &nwords) == ROTHKO_MALI_ERR_RANGE);
    assert(nwords == 0U);

    assert(rothko_mali_client_close(&c) == ROTHKO_MALI_OK);
    assert(pool.allocs == pool.frees);
    pool_cleanup(&pool);
    puts("PASS: 15-selector wire dispatch and bit-exact G720 v12 marker/SYNC_ADD32 encoder");
}

static void test_destroy_retry_after_busy(void) {
    MockPool pool = {0};
    MockHw hw = {0};
    RothkoLpaeTableMeta meta[32];
    RothkoMaliClient c;
    init_client(&c, &hw, &pool, meta, 32U);
    RothkoMaliAbiGroupCreate gc = { 1U, 0U, 0ULL, 4096ULL, 0U };
    RothkoMaliAbiGroupCreateReply group;
    assert(rothko_mali_group_create(&c, &gc, &group) == ROTHKO_MALI_OK);
    RothkoMaliAbiGroupSubmit sub = { group.group_id, 0ULL, 0U, 0U, 0U, 0U };
    RothkoMaliAbiGroupSubmitReply reply;
    assert(rothko_mali_group_submit(&c, &sub, NULL, 0U, &reply) == ROTHKO_MALI_OK);
    RothkoMaliAbiGroupDestroy gd = { group.group_id };
    assert(rothko_mali_group_destroy(&c, &gd) == ROTHKO_MALI_ERR_BUSY);
    assert(!c.groups[0].destroying && c.groups[0].refcount == 1U && c.slots[0].occupied);
    assert(rothko_mali_complete_and_retire(&c, group.group_id, 0U, reply.fence,
        reply.ring_insert_off, 0U, NULL, NULL) == ROTHKO_MALI_OK);
    int retry = rothko_mali_group_destroy(&c, &gd);
    fprintf(stderr, "destroy retry=%d, occupied=%u, in_use=%u\n", retry,
            (unsigned)c.slots[0].occupied, (unsigned)c.groups[0].in_use);
    assert(retry == ROTHKO_MALI_OK);
    assert(!c.slots[0].occupied && !c.groups[0].in_use);
    assert(rothko_mali_client_close(&c) == ROTHKO_MALI_OK);
    assert(pool.allocs == pool.frees);
    pool_cleanup(&pool);
}

static void test_large_bo_vma_capacity(void) {
    MockPool pool = {0};
    MockHw hw = {0};
    RothkoLpaeTableMeta meta[32];
    RothkoMaliClient *c = (RothkoMaliClient *)calloc(1, sizeof(*c));
    assert(c != NULL);
    init_client(c, &hw, &pool, meta, 32U);
    RothkoMaliAbiBoAllocReply bos[128];
    uint64_t vas[128];
    for (uint32_t i = 0; i < 128U; ++i) {
        assert(rothko_mali_bo_register(c, ROTHKO_MALI_PAGE_SIZE, ROTHKO_MALI_BO_FLAG_WRITE_COMBINE,
                                       0x220000000ULL + (uint64_t)i * ROTHKO_MALI_PAGE_SIZE,
                                       NULL, NULL, &bos[i]) == ROTHKO_MALI_OK);
        RothkoMaliAbiVmMap m = {
            bos[i].handle, 0x10200000ULL + (uint64_t)i * ROTHKO_MALI_PAGE_SIZE,
            ROTHKO_MALI_PAGE_SIZE, 0ULL,
            ROTHKO_MALI_VM_FLAG_READ | ROTHKO_MALI_VM_FLAG_WRITE | ROTHKO_MALI_VM_FLAG_NON_CACHEABLE,
            0U
        };
        RothkoMaliAbiVmMapReply r;
        assert(rothko_mali_vm_map(c, &m, &r) == ROTHKO_MALI_OK);
        vas[i] = r.gpu_va;
    }
    for (uint32_t i = 0; i < 128U; ++i) {
        uint64_t pa = 0ULL;
        assert(rothko_lpae_translate(&c->lpae, vas[i], &pa, NULL) == ROTHKO_MALI_OK);
        assert(pa == 0x220000000ULL + (uint64_t)i * ROTHKO_MALI_PAGE_SIZE);
    }
    for (uint32_t i = 0; i < 128U; ++i) {
        RothkoMaliAbiVmUnmap u = { vas[i], ROTHKO_MALI_PAGE_SIZE };
        assert(rothko_mali_vm_unmap(c, &u) == ROTHKO_MALI_OK);
        RothkoMaliAbiBoFree f = { bos[i].handle };
        assert(rothko_mali_bo_free(c, &f) == ROTHKO_MALI_OK);
    }
    assert(hw.releases == 128U);
    assert(rothko_mali_client_close(c) == ROTHKO_MALI_OK);
    assert(pool.allocs == pool.frees);
    pool_cleanup(&pool);
    free(c);
    puts("PASS: 128 concurrent BOs and VMAs mapped, translated, unmapped, and freed");
}

int main(void) {
    test_destroy_retry_after_busy();
    test_large_bo_vma_capacity();
    test_lpae_defects_fixed();
    test_16k_backing();
    test_gpu_cache_policy();
    test_stream_bounds_and_deferred_retire();
    test_ring_full_refcount_and_quarantine();
    test_dispatch_and_v12_encoder();
    puts("ALL RothkoMaliCsf Phase-1 host tests passed");
    return 0;
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifdef NDEBUG
#error "Backend checks require assertions"
#endif
#include "RothkoComputeDevice.hpp"
#include "TransportFixture.hpp"
#include "ComputeMarker.h"
#include "ComputeLinear.h"

using namespace nm::mali::rt;
using namespace rothko::mali;

// The host dispatcher enqueues only. Emulate the worker's retire step before
// returning to the caller and check that the adapter also validates GROUP_WAIT.
struct Worker final : ITransport {
    RothkoMaliClient &kmd;
    LoopbackTransport loop;
    bool reject_sync = false;
    RothkoMaliAbiBoCpuSync last_sync{};
    uint32_t fault = 0;
    uint32_t packets = 0, expectedBytes = 168;
    bool render = false;
    uint64_t offsets[2]{};
    explicit Worker(RothkoMaliClient &c, RothkoMaliAllocOps &a) : kmd(c), loop(&c, &a) {}
    TransportResult call(uint32_t method, const void *in, size_t len, void *out, size_t cap) override {
        if (method == ROTHKO_MALI_METHOD_BO_CPU_SYNC)
            last_sync = *static_cast<const RothkoMaliAbiBoCpuSync *>(in);
        if (reject_sync && method == ROTHKO_MALI_METHOD_BO_CPU_SYNC)
            return {ROTHKO_MALI_ERR_NOMEM, 0};
        auto r = loop.call(method, in, len, out, cap);
        if (r.rc == ROTHKO_MALI_OK && method == ROTHKO_MALI_METHOD_GROUP_SUBMIT) {
            auto &s = *static_cast<const RothkoMaliAbiGroupSubmit *>(in);
            auto &reply = *static_cast<RothkoMaliAbiGroupSubmitReply *>(out);
            const uint32_t want = ROTHKO_MALI_SUBMIT_FLAG_WAIT_SYNC |
                                  (render ? uint32_t(ROTHKO_MALI_SUBMIT_FLAG_RENDER) : 0u);
            assert(s.flags == want);
            assert(s.subqueue_idx == (packets % 2));
            assert(s.stream_addr == kRothkoDefaultDataVaBase && s.stream_size == expectedBytes);
            offsets[s.subqueue_idx] += ROTHKO_MALI_SUBMIT_PKT_BYTES;
            assert(rothko_mali_complete_and_retire(&kmd, s.group_id, s.subqueue_idx,
                    reply.fence, offsets[s.subqueue_idx], fault, nullptr, nullptr) == ROTHKO_MALI_OK);
            ++packets;
        }
        return r;
    }
};

int main() {
    uint64_t code[512]{}, words[21]{};
    assert(rothko_compute_marker(code, words, 0x100000000ULL, 0x200001000ULL, 42) == 21);
    assert(words[3] == rothko_csf_v12_move32(8, 0x180));
    assert(words[4] == rothko_csf_v12_move32(9, 0x02000001));
    assert(code[0x180/8] == 0x200001000ULL && code[0x188/8] == 42);
    assert(rothko_compute_marker(code, words, 0x10001000ULL, 0x10002000ULL, 42) == 21);
    assert(words[4] == rothko_csf_v12_move32(9, 0x02000000));
    assert(rothko_compute_linear(code, words, 0x100000000ULL, 0x200001000ULL,
                                 0x210000000ULL, 0x220000000ULL, 1220, 2712, 4992, 4928) == 21);
    assert(words[4] == rothko_csf_v12_move32(9, 0x04000001));
    assert(code[0x180/8] == 0x200001000ULL && code[0x188/8] == 0x210000000ULL);
    assert(code[0x190/8] == ((2712ULL << 32) | 610));
    assert(code[0x198/8] == ((4928ULL << 32) | 4992));
    assert(words[12] == rothko_csf_v12_move32(37, 77));
    assert(words[13] == rothko_csf_v12_move32(38, 678));
    assert(words[18] == rothko_csf_v12_move64(0, 0x220000008ULL));
    assert(over_ref(0xff004000, premul_px(255, 0, 0, 128)) == 0xff002080);
    Pool pool{};
    HwState hw{};
    FakeMapper mapper{};
    RothkoMaliHwOps hops{ &hw, hw_release, nullptr, hw_sync, hw_enqueue, hw_terminate, hw_write_qword, hw_read_ts };
    RothkoLpaeOps lops{ &pool, p_alloc, p_free, p_map, nullptr };
    RothkoLpaeTableMeta meta[64];
    RothkoMaliClient kmd{};
    assert(rothko_mali_init(&kmd, &hops, &lops, meta, 64U, ROTHKO_MALI_DEV_FLAG_HW_LIVE |
                            ROTHKO_MALI_DEV_FLAG_MCU_READY | ROTHKO_MALI_DEV_FLAG_HOST_IMPORT |
                            ROTHKO_MALI_DEV_FLAG_GPU_WB) == ROTHKO_MALI_OK);
    RothkoMaliAllocOps aops{ &hw, hw_alloc, hw_import };
    Worker worker(kmd, aops);
    {
        RothkoComputeBackend backend(worker, mapper);
        INmMaliBackend &be = backend;
        assert(backend.open() && backend.open());
        assert(!backend.render_supported());
        assert(be.hw_props().core_count == 12 && be.hw_props().core_id_range == 23);
        assert(be.hw_props().cs_reg_count == 128 && be.hw_props().gpu_id == NM_MALI_CSF_GPU_ID_ROTHKO_G720);
        assert(be.tiler_heap_ctx_va() == ROTHKO_MALI_KERN_TILER_VA_BASE);
        assert(mapper.maps.size() == 1);
        auto *ring = mapper.maps.begin()->second;
        NmGpuAllocation data{}, scratch{}, cached{};
        assert(backend.alloc_cached_data(8192, cached) && cached.cpu_ptr && !cached.host_imported);
        uint64_t phys, pte;
        assert(!rothko_lpae_translate(&kmd.lpae, cached.gpu_va + 4096, &phys, &pte));
        assert(phys && ((pte >> 2) & 7) == ROTHKO_MALI_MEMATTR_IDX_WB);
        assert((pte & ROTHKO_LPAE_SH_INNER) == ROTHKO_LPAE_SH_INNER);
        backend.free_bo(cached);
        assert(!be.alloc_bo(64, 8192, false, data));
        assert(be.alloc_bo(8192, 64, false, data));
        assert(be.alloc_bo_gpu_only(8192, 64, scratch) && !scratch.cpu_ptr);
        assert(!be.sync_cpu_to_gpu(data, UINT64_MAX, 1));
        assert(be.sync_cpu_to_gpu(data, 0, 256));
        assert(be.sync_gpu_to_cpu(data, 0, 256));
        std::memset(data.cpu_ptr + 64, 0x47, 168);
        NmMaliGpuArena a{data.cpu_ptr, data.gpu_va, data.size_bytes, 512, 0, 512};
        NmMaliCsfStreamOut cs{};
        cs.cs_gpu_va = a.gpu_va_base + 64;
        cs.cs_bytes = 168;
        std::string err;
        assert(be.submit_compute(a, cs, err));
        assert(std::memcmp(ring, data.cpu_ptr+64, 168) == 0 && !ring[168]);
        NmMaliCsfBatchOut b{};
        b.cs_gpu_va = cs.cs_gpu_va;
        b.cs_bytes = cs.cs_bytes;
        b.compute_op_count = 1;
        assert(!be.submit_batch_flags_on(2, a, b, 0, err));
        assert(!be.submit_batch_flags(a, b, INmMaliBackend::kBatchFlagChainContinuation, err));
        b.render_pass_count = 1;
        assert(!be.submit_batch(a, b, err));
        b.render_pass_count = 0;
        assert(be.submit_batch_flags_on(1, a, b, INmMaliBackend::kBatchFlagGpuPrivate, err));
        assert(hw.sync_to == 3 && hw.sync_from == 1);
        assert(!be.scanout_write_begin(1, nullptr, 0));
        NmGpuAllocation imp{};
        alignas(4096) static uint8_t plane[8192];
        assert(!be.import_host_bo(plane + 1, 4096, false, imp));
        assert(!be.import_host_bo(plane, sizeof(plane) - 1, false, imp));
        assert(!be.import_host_bo(plane, UINT64_MAX, false, imp));
        const auto releases = hw.releases;
        worker.reject_sync = true;
        assert(!be.import_host_bo(plane, sizeof(plane), false, imp));
        assert(!imp.handle && hw.releases == releases + 1);
        worker.reject_sync = false;
        for (bool ro : {true, false}) {
            assert(be.import_host_bo(plane, sizeof(plane), ro, imp));
            assert(imp.host_imported && imp.cpu_ptr == plane && imp.size_bytes == sizeof(plane));
            unsigned mapped = 0;
            for (const auto &v : kmd.vmas) {
                if (!v.in_use || v.bo_handle != imp.handle) continue;
                assert((v.flags & ROTHKO_MALI_VM_FLAG_READ) && !(v.flags & ROTHKO_MALI_VM_FLAG_EXEC));
                assert(bool(v.flags & ROTHKO_MALI_VM_FLAG_WRITE) == !ro);
                ++mapped;
            }
            assert(mapped == 1 && be.sync_cpu_to_gpu(imp, 64, 64));
            if (!ro) assert(be.sync_gpu_to_cpu(imp, 0, sizeof(plane)));
            be.free_bo(imp);
        }
        assert(hw.sync_to == 7 && hw.sync_from == 2 && hw.releases == releases + 3);
        const auto base = reinterpret_cast<uintptr_t>(plane);
        const uint64_t aliases[] = {base, base, base + 4096};
        assert(be.sync_dirty_aliases(nullptr, 0) && be.sync_written_aliases(nullptr, 0));
        assert(!be.sync_dirty_aliases(nullptr, 1) && !be.sync_written_aliases(aliases, 1));
        NmGpuAllocation ro{}, small{}, full{};
        assert(be.import_host_bo_ex(plane, sizeof(plane), true, true, ro));
        assert(!be.sync_written_aliases(aliases, 1));
        assert(be.import_host_bo(plane, 4096, false, small));
        auto before = hw.sync_to;
        assert(!be.sync_dirty_aliases(aliases, 3) && hw.sync_to == before);
        assert(be.sync_dirty_aliases(aliases, 2) && hw.sync_to == before + 1);
        assert(worker.last_sync.handle == ro.handle && worker.last_sync.size == sizeof(plane));
        assert(be.sync_written_aliases(aliases, 2) && hw.sync_from == 3);
        assert(worker.last_sync.handle == small.handle && worker.last_sync.size == 4096);
        assert(be.import_host_bo(plane, sizeof(plane), false, full));
        assert(be.sync_written_aliases(aliases, 1) && hw.sync_from == 4);
        assert(worker.last_sync.handle == full.handle && worker.last_sync.size == sizeof(plane));
        const uint32_t scoped = INmMaliBackend::kBatchFlagScopedImportSync;
        assert(!be.submit_batch_flags(a, b, scoped | INmMaliBackend::kBatchFlagChainContinuation, err));
        assert(!be.submit_batch_flags(a, b, scoped | 0x80000000u, err));
        assert(be.sync_cpu_to_gpu(full, 0, full.size_bytes));
        assert(be.submit_batch_flags_on(0, a, b, scoped, err));
        assert(be.sync_gpu_to_cpu(full, 0, full.size_bytes));
        assert(be.submit_batch_flags_on(1, a, b, scoped | INmMaliBackend::kBatchFlagGpuPrivate, err));
        assert(worker.packets == 4);
        be.free_bo(full);
        assert(be.sync_written_aliases(aliases, 1) && worker.last_sync.handle == small.handle);
        be.free_bo(small);
        assert(!be.sync_written_aliases(aliases, 1) && be.sync_dirty_aliases(aliases, 1));
        NmGpuAllocation second{};
        assert(be.import_host_bo(plane + 4096, 4096, true, second));
        before = hw.sync_to;
        assert(be.sync_dirty_aliases(aliases, 3) && hw.sync_to == before + 2);
        assert(worker.last_sync.handle == second.handle && worker.last_sync.offset == 0);
        be.free_bo(second);
        be.free_bo(ro);
        assert(!be.sync_dirty_aliases(aliases, 1));
        NmGpuAllocation shader{};
        assert(be.alloc_bo(4096, 64, true, shader));
        bool found = false;
        for (const auto &v : kmd.vmas) {
            if (!v.in_use || v.bo_handle != shader.handle) continue;
            assert((v.flags & ROTHKO_MALI_VM_FLAG_EXEC) && !(v.flags & ROTHKO_MALI_VM_FLAG_WRITE));
            found = true;
        }
        assert(found);
        be.free_bo(shader);
        b.cs_gpu_va = a.gpu_va_base + 384;
        assert(!be.submit_batch(a, b, err));
        b.cs_gpu_va = a.gpu_va_base;
        a.used = a.capacity;
        b.cs_bytes = ROTHKO_MALI_DEFAULT_RING + 8;
        assert(!be.submit_batch(a, b, err) && worker.packets == 4);
        // A heap view has a shifted VA but shares the original kernel handle.
        auto sub = data;
        sub.external = true;
        sub.gpu_va += 4096;
        sub.cpu_ptr += 4096;
        sub.size_bytes = 4096;
        assert(be.sync_cpu_to_gpu(sub, 64, 128));
        assert(worker.last_sync.handle == data.handle && worker.last_sync.offset == 4160);
        assert(worker.last_sync.size == 128 && worker.last_sync.direction == ROTHKO_MALI_SYNC_TO_DEVICE);
        assert(be.sync_gpu_to_cpu(sub, 4032, 64));
        assert(worker.last_sync.offset == 8128 && worker.last_sync.direction == ROTHKO_MALI_SYNC_FROM_DEVICE);
        auto count = hw.sync_to;
        assert(!be.sync_cpu_to_gpu(sub, 4032, 65));
        sub.gpu_va = data.gpu_va - 1;
        assert(!be.sync_cpu_to_gpu(sub, 0, 1));
        sub.gpu_va = data.gpu_va + 4097;
        assert(!be.sync_cpu_to_gpu(sub, 0, 1));
        sub.gpu_va = UINT64_MAX;
        assert(!be.sync_cpu_to_gpu(sub, 1, 1));
        assert(hw.sync_to == count);
        assert(be.sync_cpu_to_gpu(data, 64, 128) && worker.last_sync.offset == 64);
        be.free_bo(scratch);
        worker.fault = ROTHKO_MALI_GROUP_STATE_FATAL_FAULT;
        assert(!be.submit_compute(a, cs, err));
        assert(!be.submit_compute(a, cs, err) && worker.packets == 5);
    }
    worker.fault = 0;
    {
        // The earlier legacy-capability case must continue to reject render.
        kmd.hw_flags |= ROTHKO_MALI_DEV_FLAG_RENDER_EP;
        Worker io(kmd,aops);
        io.render = true;
        RothkoComputeBackend be(io,mapper);
        assert(be.open() && be.render_supported());
        auto *ring = mapper.maps.begin()->second;
        NmGpuAllocation buf{};
        constexpr uint32_t capacity = ROTHKO_MALI_DEFAULT_RING + ROTHKO_MALI_PAGE_SIZE;
        assert(be.alloc_bo(capacity,64,false,buf));
        assert(buf.gpu_va == kRothkoDefaultDataVaBase + ROTHKO_MALI_DEFAULT_RING);
        NmMaliGpuArena arena{buf.cpu_ptr,buf.gpu_va,buf.size_bytes,capacity,0,capacity};
        std::memset(buf.cpu_ptr+64,0x37,104);
        std::memset(buf.cpu_ptr+512,0x53,64);
        NmMaliCsfRenderPassOut rp{};
        rp.vt_cs_gpu_va = buf.gpu_va+64;
        rp.vt_cs_bytes = 104;
        rp.frag_cs_gpu_va = buf.gpu_va+512;
        rp.frag_cs_bytes = 64;
        rp.fbd_tagged_gpu_va = buf.gpu_va+1024;
        rp.emitted_draw_count = 1;
        std::string err;
        assert(!be.submit_render(arena,rp,err));
        rp.tiler_ctx_gpu_va = buf.gpu_va+2048;
        for (unsigned off : {64u,128u,513u,capacity-8u}) {
            auto bad = rp;
            bad.frag_cs_gpu_va = buf.gpu_va+off;
            assert(!be.submit_render(arena,bad,err));
        }
        auto large = rp;
        // One instruction beyond the ring still fits in the source arena.
        large.frag_cs_bytes = ROTHKO_MALI_DEFAULT_RING - rp.vt_cs_bytes + 8;
        assert(!be.submit_render(arena,large,err) && !io.packets);
        assert(be.submit_render(arena,rp,err) && io.packets == 1);
        assert(!std::memcmp(ring,buf.cpu_ptr+64,104));
        assert(!std::memcmp(ring+104,buf.cpu_ptr+512,64));
        NmMaliCsfBatchOut b{};
        b.cs_gpu_va = buf.gpu_va+64;
        b.cs_bytes = 168;
        b.render_pass_count = 1;
        b.total_draw_count = 1;
        assert(be.submit_batch_flags_on(1,arena,b,0,err) && io.packets == 2);
        b.render_pass_count = 0;
        assert(!be.submit_batch(arena,b,err) && io.packets == 2);
        for (uint32_t span : {4104u, 8168u, 16328u, 43808u, ROTHKO_MALI_DEFAULT_RING}) {
            io.expectedBytes = span;
            large.frag_cs_bytes = span - rp.vt_cs_bytes;
            std::memset(buf.cpu_ptr+512, 0x53, large.frag_cs_bytes);
            // The render path always uses queue zero. Pair it with queue one.
            assert(be.submit_render(arena,large,err));
            assert(!std::memcmp(ring,buf.cpu_ptr+64,104));
            assert(!std::memcmp(ring+104,buf.cpu_ptr+512,large.frag_cs_bytes));
            b.render_pass_count = 1;
            b.cs_bytes = span;
            assert(be.submit_batch_flags_on(1,arena,b,0,err));
        }
        assert(io.packets == 12);
        be.free_bo(buf);
        kmd.hw_flags &= ~ROTHKO_MALI_DEV_FLAG_RENDER_EP;
    }
    for (bool upload : {true, false}) {
        Worker io(kmd, aops);
        RothkoComputeBackend be(io, mapper);
        assert(be.open());
        alignas(4096) static uint8_t host[4096];
        NmGpuAllocation imp{}, buf{};
        assert(be.import_host_bo(host, sizeof(host), false, imp));
        assert(be.alloc_bo(4096, 64, false, buf));
        NmMaliGpuArena a{buf.cpu_ptr, buf.gpu_va, buf.size_bytes, 168, 0, 168};
        NmMaliCsfBatchOut batch{};
        batch.cs_gpu_va = buf.gpu_va;
        batch.cs_bytes = 168;
        batch.compute_op_count = 1;
        const auto flag = INmMaliBackend::kBatchFlagScopedImportSync;
        std::string error;
        io.reject_sync = upload;
        assert(be.sync_cpu_to_gpu(imp, 0, imp.size_bytes) == !upload);
        if (!upload) {
            assert(be.submit_batch_flags(a, batch, flag, error));
            io.reject_sync = true;
            assert(!be.sync_gpu_to_cpu(imp, 0, imp.size_bytes));
        }
        io.reject_sync = false;
        assert(!be.submit_batch_flags_on(io.packets, a, batch, flag, error));
        assert(io.packets == (upload ? 0u : 1u));
    }
    {
        RothkoComputeBackend retry(worker, mapper);
        assert(retry.open());
        alignas(4096) static uint8_t page[4096];
        NmGpuAllocation buffer{};
        assert(retry.import_host_bo(page, sizeof(page), false, buffer));
        const uint64_t alias = reinterpret_cast<uintptr_t>(page);
        worker.reject_sync = true;
        assert(!retry.sync_written_aliases(&alias, 1));
        worker.reject_sync = false;
        assert(!retry.sync_dirty_aliases(&alias, 1) && !retry.open());
    }
    {
        auto transport = std::make_shared<Worker>(kmd, aops);
        auto maps = std::make_shared<FakeMapper>();
        std::weak_ptr<Worker> io_ref = transport;
        std::weak_ptr<FakeMapper> map_ref = maps;
        std::string error;
        assert(!make_rothko_backend({}, maps, error) && !error.empty());
        assert(!make_rothko_backend(transport, {}, error) && !error.empty());
        auto device_ref = make_rothko_backend(transport, maps, error);
        assert(device_ref && error.empty() && maps->maps.size() == 1);
        NmGpuAllocation buffer{};
        auto queue_ref = device_ref;
        device_ref.reset();
        transport.reset();
        maps.reset();
        assert(!io_ref.expired() && !map_ref.expired());
        assert(queue_ref->alloc_bo(4096, 64, false, buffer));
        assert(map_ref.lock()->maps.size() == 2);
        // Keep just the mapper to check teardown of an outstanding BO.
        maps = map_ref.lock();
        queue_ref.reset();
        assert(io_ref.expired() && maps->maps.empty() && maps->map_calls == maps->unmap_calls);
        maps.reset();
        assert(map_ref.expired());
    }
    assert(mapper.maps.empty() && mapper.map_calls == mapper.unmap_calls);
    assert(rothko_mali_client_close(&kmd) == ROTHKO_MALI_OK);
    assert(pool.allocs == pool.frees);
    for (auto *pg : pool.pages) std::free(pg);
    std::puts("PASS NativeMaliMetal G720 transport, split VT/FRAG, unified render, legacy rejection and fault stop");
}

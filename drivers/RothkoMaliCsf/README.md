# RothkoMaliCsf (Phase-1/2 Core & Resident Live XNU Service)

Platform-independent, pure-C11 kernel core plus sibling `IOService`/`IOUserClient` wrapper for the MT6989 Immortalis-G720 (`v12`, `0xC8700008` variant 4, `4 KiB` pages, non-coherent interconnect).

## Scope

Decouples the general-purpose GPU user-client ABI from `drivers/RothkoRamMedia/Ufs/LabLog.cpp`. `RothkoMaliCsfService` is wired into lab builds (`--lab-mali-csf --lab-mali-live`) and verified live on device (`F46df`–`F46do`) with a resident 12-core (`0x7700bb`) GPUEB/CSF 3.6 session and deferred close teardown — **not** yet overriding `IOAcceleratorES` or linked into `NativeMaliMetalV2.bundle`.

- `RothkoMaliCsfABI.h` — v1 wire ABI (`18` active selectors aligned with `XringMaliCsfABI` v2 slots `1..7`, `12..22` covering `NativeMetal`'s `GpuBackendPrimitives`, `TILER_HEAP_CREATE`/`DESTROY` `19..20`, `READ_TIMESTAMP` `21`, and `ROTHKO_MALI_SUBMIT_FLAG_WAIT_SYNC`). Reserves `[0x0000FC0000000000, 0x0000FE0000000000)` (`ROTHKO_MALI_KERN_TILER_VA_BASE`, 256 MiB stride) for kernel-managed tiler heaps (`ROTHKO_MALI_USER_VA_MAX = 0x0000FC0000000000`). Keeps MT6989 `MEMATTR = 0x4C88` (`idx 1 = NC`, never `Xring`'s `idx 5`), `TRANSCFG = 0x420001C6`, `303104 B` firmware, `13 MHz` timestamp clock, and `4 KiB` page alignment.
- `RothkoMaliCsfLpae.{h,c}` — 48-bit VA / 40-bit PA 4-level `4 KiB` LPAE page tables: strict `TYPE_TABLE` validation, forbids `r=0,w=0` (`AP=00`) and write-only mappings, forbids silent L3 overwrites, and reclaims empty child tables bottom-up (including `L0[504..507]` high-VA tiler-heap tables).
- `RothkoMaliCsfKmd.{h,c}` — client BO/VMA/group/CSG/tiler-heap lifecycle: group refcounting across unlocked submit/wait, per-BO / per-VMA / per-tiler-heap in-flight fence deferred retire, Valhall `v12` 32-byte `TILER_HEAP` descriptor + `128 KiB..8 MiB` linked chunk initialization (`next_va | (chunk_size >> 12)`), safe `CNTPCT_EL0` `13 MHz` timestamp query across power states, strict `stream_addr`/`stream_size` single-readable-VMA bounds, `ROTHKO_MALI_ERR_BUSY` on full rings, CSG slot pin checks, and failed-terminate quarantine.
- `RothkoMaliCsfDispatch.{h,c}` — strict 18-selector `IOExternalMethod`-shaped wire dispatcher (rejecting reserved selectors `8..11`, `>22` and mismatched struct sizes) plus hardware-verified G720 `v12` CSF 3.6 instruction encoders matching `kits/rothko/CsfCompute.h` bit-for-bit (`0x2500000200000000ULL` `SYNC_ADD32` terminator).
- `RothkoMaliCsfService.h` — sibling `IOService`/`IOUserClient` wrapper (`RothkoMaliCsfService`). Keeps user and kernel BO mappings both `kIOMapDefaultCache` (Normal-WB, matching `IOBufferMemoryDescriptor`), uses `CTR_EL0.DminLine`, invalidates zeroed BOs (`dc civac`), unconditionally performs `dc cvac` (`TO_DEVICE`) / `dc civac` (`FROM_DEVICE`) PoC maintenance, wakes sleeping waiters via `IOLockSleepDeadline`/`IOLockWakeup` on `GROUP_WAIT` and `ROTHKO_MALI_SUBMIT_FLAG_WAIT_SYNC`, and runs deadlock-free `close_live` teardown on `clientClose()`.
- `RothkoMaliCsfClient.hpp` — C++17 `ITransport` + `LoopbackTransport` + `Phase1Client` mapping the six `NativeMetal` `GpuBackendPrimitives` directly over `rothko_mali_dispatch`.
- `RothkoMaliCsfTransport.hpp` — C++17 adapter implementing the `NativeMaliMetal` transport surface (`open_service`, `make_hw_props` with `core_id_range = 23`, `alloc_bo`, chunked `alloc_bo_gpu_only`, `import_bo`, mandatory `bo_cpu_sync`, `create_tiler_heap`, `destroy_tiler_heap`, `read_timestamp`, `create_group`, `submit`, `submit_sync`, `wait`) over `RothkoMaliCsfABI.h` v1 (`RothkoIoKitTransport` on Darwin, `LoopbackTransport` on host).
- `test_rothko_mali_csf.c` / `test_client_loopback.cpp` / `test_transport_loopback.cpp` — host unit test suites covering all invariants above.

## Host Test

```sh
cc -std=c11 -Wall -Wextra -Werror -O2 \
  drivers/RothkoMaliCsf/RothkoMaliCsfLpae.c \
  drivers/RothkoMaliCsf/RothkoMaliCsfKmd.c \
  drivers/RothkoMaliCsf/RothkoMaliCsfDispatch.c \
  drivers/RothkoMaliCsf/test_rothko_mali_csf.c \
  -o /tmp/test_rothko_mali_csf && /tmp/test_rothko_mali_csf

cc -std=c11 -Wall -Wextra -Werror -O2 -I drivers/RothkoMaliCsf \
  -c drivers/RothkoMaliCsf/RothkoMaliCsfLpae.c -o /tmp/lpae.o && \
cc -std=c11 -Wall -Wextra -Werror -O2 -I drivers/RothkoMaliCsf \
  -c drivers/RothkoMaliCsf/RothkoMaliCsfKmd.c -o /tmp/kmd.o && \
cc -std=c11 -Wall -Wextra -Werror -O2 -I drivers/RothkoMaliCsf \
  -c drivers/RothkoMaliCsf/RothkoMaliCsfDispatch.c -o /tmp/disp.o && \
c++ -std=c++17 -Wall -Wextra -Werror -O2 -I drivers/RothkoMaliCsf \
  /tmp/lpae.o /tmp/kmd.o /tmp/disp.o \
  drivers/RothkoMaliCsf/test_client_loopback.cpp \
  -o /tmp/test_client_loopback && /tmp/test_client_loopback && \
c++ -std=c++17 -Wall -Wextra -Werror -O2 -I drivers/RothkoMaliCsf \
  /tmp/lpae.o /tmp/kmd.o /tmp/disp.o \
  drivers/RothkoMaliCsf/test_transport_loopback.cpp \
  -o /tmp/test_transport_loopback && /tmp/test_transport_loopback
```

## Mapping reuse for imported planes

The first full synchronization of a 1 to 16 MiB imported buffer can keep
its kernel mapping until the BO retires. All clients share a 32 MiB
budget. Over budget, the original temporary mapping path still works.
Each sync still maintains the requested cache lines and issues a barrier.
The last reference to a retained mapping drops before descriptor completion.

```sh
c++ -std=c++17 -Wall -Wextra -Werror -O2 drivers/RothkoMaliCsf/test_sync_mapping.cpp -o /tmp/test_sync_mapping
/tmp/test_sync_mapping
```

For the F46do workload with mmap backing, check for two retained mappings,
three reuses on the destination and two releases in MSYNCMAP. Compare
sync-to-device, GPU wait and sync-from-device independently.

Use local logs only. Omit `--reuse` on the F46do baseline. This profile
checks the mmap smoke workload and excludes IOSurface and display timings.

```sh
python scripts/entry/check_mali_resident.py PMSG CLIENT_LOG --reuse
```

Add `--latency` for images with MPOST, MRUN and MRETURN. Queue time starts
just before publishing the job. Setup includes any cold start. Run covers
executeStream, including polling. Finish includes logging and acquisition
of the completion lock. Observe ends at the first successful matching wait.
It includes any delay before polling or wakeup, and excludes the return
to userspace. Use this check with one serial smoke client.

## Resident session shutdown

The worker alone consumes published jobs. On window exit it atomically
stops new publications and fails any queued submission. A pending close
waits for completed teardown even if logging has frozen. A session reference
keeps the client alive beyond the final job. An unconfirmed close retains
that reference and its backing until reset. A failed reset after requesting
L2 prevents an IDLE request. The host test models handoff and cancellation
without hardware or task references.

```sh
c++ -std=c++17 -pthread -Wall -Wextra -Werror -O2 drivers/RothkoMaliCsf/test_live_slot.cpp -o /tmp/test_live_slot
/tmp/test_live_slot
```

## Opt-in GPU caching for owned data

`RothkoComputeBackend::alloc_cached_data` requires the GPU_WB capability.
The live worker retains explicit CPU cache maintenance and GPU cache
flushes before and after each stream. Only non-executable driver allocations
qualify. The first successful mapping fixes the policy until BO destruction.
Imported memory, the normal command stream, shader pages and existing
clients continue to use NC. Do not use a cached data allocation for commands.

For AS_MEMATTR 0x4c88, slot 0 uses internal GPU shareability with the
SH_IS page-table bits. See the [Panthor memory attribute conversion](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/panthor/panthor_mmu.c#L2029-L2066)
and [register definitions](https://codebrowser.dev/linux/linux/drivers/gpu/drm/panthor/panthor_regs.h.html#159).
The host tests inspect the resulting L3 entries and reject policy changes,
mixed flags and missing sync support. Hardware correctness and throughput
remain unverified.

## Remaining Next Steps

1. Run the [24B156 stub probe](../../kits/rothko/metal/README.md#24b156-linker-inputs) with an arm64e-capable linker and link `NativeMaliMetalV2.bundle` for `v12` using `patches/native-mali-v12/0001..0003`, `~/mesa-61a4146/build-v12` static archives, and `RothkoMaliCsfTransport.hpp`.
2. Test `FLUSH_CACHE2` (op 36) / `SYNC_SET64` (op 52) on G720 `v12` hardware before executing `csf_v13_dispatch.c` render/IDVS streams; keep `0x3304` / `SYNC_ADD32` fallback.
3. Verify MT6989 doorbell stride for CSG slots `1..7` (`DB0 = 0x13080000` is verified in `drivers/RothkoRamMedia/Ufs/LabLog.cpp`) before multi-CSG concurrency.
4. Resolve `IOSurfaceRoot` access / zero-copy `IOMemoryDescriptor` import and transition `RothkoMaliCsfService` toward `IOAcceleratorES` system registration once standalone `MTLDevice` compute + tiler render passes pass.

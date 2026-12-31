# RothkoMaliCsf (Phase-1 Core & Live XNU Service)

Platform-independent, pure-C11 kernel core plus sibling `IOService`/`IOUserClient` wrapper for the MT6989 Immortalis-G720 (`v12`, `0xC8700008` variant 4, `4 KiB` pages, non-coherent interconnect).

## Scope

Decouples the general-purpose GPU user-client ABI from `drivers/RothkoRamMedia/Ufs/LabLog.cpp`. `RothkoMaliCsfService` is wired into lab builds (`--lab-mali-csf --lab-mali-live`) and verified live on device (`F46df`–`F46dg`) — **not** yet overriding `IOAcceleratorES` or linked into `NativeMaliMetalV2`.

- `RothkoMaliCsfABI.h` — v1 wire ABI (`15` Phase-1 selectors aligned with `XringMaliCsfABI` v2 slots `1..7`, `12..18`, `22` for `NativeMetal`'s `GpuBackendPrimitives`). Keeps MT6989 `MEMATTR = 0x4C88` (`idx 1 = NC`, never `Xring`'s `idx 5`), `TRANSCFG = 0x420001C6`, `303104 B` firmware, `13 MHz` timestamp clock, and `4 KiB` page alignment.
- `RothkoMaliCsfLpae.{h,c}` — 48-bit VA / 40-bit PA 4-level `4 KiB` LPAE page tables: strict `TYPE_TABLE` validation, forbids `r=0,w=0` (`AP=00`) and write-only mappings, forbids silent L3 overwrites, and reclaims empty child tables bottom-up.
- `RothkoMaliCsfKmd.{h,c}` — client BO/VMA/group/CSG lifecycle: group refcounting across unlocked submit/wait, per-BO and per-VMA in-flight fence deferred retire, strict `stream_addr`/`stream_size` single-readable-VMA bounds, `ROTHKO_MALI_ERR_BUSY` on full rings (never overwrites), CSG slot pin checks, and failed-terminate quarantine (never frees backing pages on timeout).
- `RothkoMaliCsfDispatch.{h,c}` — strict 15-selector `IOExternalMethod`-shaped wire dispatcher (rejecting reserved selectors `8..11`, `19..21`, `>22` and mismatched struct sizes) plus hardware-verified G720 `v12` CSF 3.6 instruction encoders matching `kits/rothko/CsfCompute.h` bit-for-bit (`0x2500000200000000ULL` `SYNC_ADD32` terminator).
- `RothkoMaliCsfService.h` — sibling `IOService`/`IOUserClient` wrapper (`RothkoMaliCsfService`). Keeps user and kernel BO mappings both `kIOMapDefaultCache` (Normal-WB, matching `IOBufferMemoryDescriptor` to avoid ARM64 mismatched cacheability aliases), uses `CTR_EL0.DminLine`, invalidates zeroed BOs (`dc civac`), and unconditionally performs `dc cvac` (`TO_DEVICE`) / `dc civac` (`FROM_DEVICE`) PoC maintenance in `hw_cache_sync_cb` even for `WRITE_COMBINE`-flagged BOs.
- `RothkoMaliCsfClient.hpp` — C++17 `ITransport` + `LoopbackTransport` + `Phase1Client` mapping the six `NativeMetal` `GpuBackendPrimitives` directly over `rothko_mali_dispatch` (mandatory PoC `BO_CPU_SYNC` and deferred retire).
- `RothkoMaliCsfTransport.hpp` — C++17 adapter implementing the `NativeMaliMetal` transport surface (`open_service`, `make_hw_props` with `core_id_range = 23`, `alloc_bo`, chunked `alloc_bo_gpu_only`, `import_bo`, mandatory `bo_cpu_sync`, `create_group`, `submit`, `wait`) over `RothkoMaliCsfABI.h` v1 (`RothkoIoKitTransport` on Darwin, `LoopbackTransport` on host).
- `test_rothko_mali_csf.c` / `test_client_loopback.cpp` / `test_transport_loopback.cpp` — host unit test suites covering all invariants above.

## Host Test

```sh
cc -std=c11 -Wall -Wextra -Werror -O2 \
  drivers/RothkoMaliCsf/RothkoMaliCsfLpae.c \
  drivers/RothkoMaliCsf/RothkoMaliCsfKmd.c \
  drivers/RothkoMaliCsf/RothkoMaliCsfDispatch.c \
  drivers/RothkoMaliCsf/test_rothko_mali_csf.c \
  -o /tmp/test_rothko_mali_csf && /tmp/test_rothko_mali_csf

g++ -std=c++17 -Wall -Wextra -Werror -O2 -I drivers/RothkoMaliCsf \
  drivers/RothkoMaliCsf/RothkoMaliCsfLpae.c \
  drivers/RothkoMaliCsf/RothkoMaliCsfKmd.c \
  drivers/RothkoMaliCsf/RothkoMaliCsfDispatch.c \
  drivers/RothkoMaliCsf/test_client_loopback.cpp \
  -o /tmp/test_client_loopback && /tmp/test_client_loopback

g++ -std=c++17 -Wall -Wextra -Werror -O2 -I drivers/RothkoMaliCsf \
  drivers/RothkoMaliCsf/RothkoMaliCsfLpae.c \
  drivers/RothkoMaliCsf/RothkoMaliCsfKmd.c \
  drivers/RothkoMaliCsf/RothkoMaliCsfDispatch.c \
  drivers/RothkoMaliCsf/test_transport_loopback.cpp \
  -o /tmp/test_transport_loopback && /tmp/test_transport_loopback
```

## Remaining Next Steps

1. Verify MT6989 doorbell stride for slots `1..7` (`DB0 = 0x13080000` is verified in `drivers/RothkoRamMedia/Ufs/LabLog.cpp`) before multi-CSG concurrency.
2. Add ABI v2 selectors for tiler heap (`create_tiler_heap`), timestamp, and scanout handoff once render passes begin.
3. Test `FLUSH_CACHE2` (op 36) / `SYNC_SET64` (op 52) on G720 `v12` hardware; keep `0x3304` / `SYNC_ADD32` fallback.
4. Link `NativeMaliMetalV2.bundle` against a real `iPhoneOS27.2.sdk` using `patches/native-mali-v12/0001..0003` and `RothkoMaliCsfTransport.hpp`.

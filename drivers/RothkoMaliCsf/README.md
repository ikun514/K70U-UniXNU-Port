# RothkoMaliCsf (Phase-1 Core)

Platform-independent, pure-C11 kernel core for the MT6989 Immortalis-G720 (`v12`, `0xC8700008` variant 4, `4 KiB` pages, non-coherent interconnect).

## Scope

Decouples the future general-purpose GPU user-client ABI from `drivers/RothkoRamMedia/Ufs/LabLog.cpp`. This directory currently provides the host-verified state machine and page-table layer — **not** yet wired into XNU MMIO, `IOUserClient`, or `NativeMaliMetalV2`.

- `RothkoMaliCsfABI.h` — v1 wire ABI (`15` Phase-1 selectors aligned with `XringMaliCsfABI` v2 slots `1..7`, `12..18`, `22` for `NativeMetal`'s `GpuBackendPrimitives`). Keeps MT6989 `MEMATTR = 0x4C88` (`idx 1 = NC`, never `Xring`'s `idx 5`), `TRANSCFG = 0x420001C6`, `303104 B` firmware, `13 MHz` timestamp clock, and `4 KiB` page alignment.
- `RothkoMaliCsfLpae.{h,c}` — 48-bit VA / 40-bit PA 4-level `4 KiB` LPAE page tables: strict `TYPE_TABLE` validation, forbids `r=0,w=0` (`AP=00`) and write-only mappings, forbids silent L3 overwrites, and reclaims empty child tables bottom-up.
- `RothkoMaliCsfKmd.{h,c}` — client BO/VMA/group/CSG lifecycle: group refcounting across unlocked submit/wait, per-BO and per-VMA in-flight fence deferred retire, strict `stream_addr`/`stream_size` single-readable-VMA bounds, `ROTHKO_MALI_ERR_BUSY` on full rings (never overwrites), CSG slot pin checks, and failed-terminate quarantine (never frees backing pages on timeout).
- `RothkoMaliCsfDispatch.{h,c}` — strict 15-selector `IOExternalMethod`-shaped wire dispatcher (rejecting reserved selectors `8..11`, `19..21`, `>22` and mismatched struct sizes) plus hardware-verified G720 `v12` CSF 3.6 instruction encoders matching `kits/rothko/CsfCompute.h` bit-for-bit (`0x2500000200000000ULL` `SYNC_ADD32` terminator).
- `RothkoMaliCsfClient.hpp` — C++17 `ITransport` + `LoopbackTransport` + `Phase1Client` mapping the six `NativeMetal` `GpuBackendPrimitives` directly over `rothko_mali_dispatch` (enforcing `COHERENCY_NONE` sync on WB/imported BOs, WC skip, and deferred retire).
- `test_rothko_mali_csf.c` / `test_client_loopback.cpp` — host unit test suites covering all invariants above.

## Host Test

```sh
zig cc -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
  drivers/RothkoMaliCsf/RothkoMaliCsfLpae.c \
  drivers/RothkoMaliCsf/RothkoMaliCsfKmd.c \
  drivers/RothkoMaliCsf/RothkoMaliCsfDispatch.c \
  drivers/RothkoMaliCsf/test_rothko_mali_csf.c \
  -o /tmp/test_rothko_mali_csf && /tmp/test_rothko_mali_csf

zig c++ -std=c++17 -Wall -Wextra -Werror -fsanitize=undefined \
  drivers/RothkoMaliCsf/RothkoMaliCsfLpae.c \
  drivers/RothkoMaliCsf/RothkoMaliCsfKmd.c \
  drivers/RothkoMaliCsf/RothkoMaliCsfDispatch.c \
  drivers/RothkoMaliCsf/test_client_loopback.cpp \
  -o /tmp/test_client_loopback && /tmp/test_client_loopback
```

## Remaining Before Device Bring-Up

1. Verify MT6989 doorbell stride for slots `1..7` (`DB0 = 0x13080000` is already verified in `drivers/RothkoRamMedia/Ufs/LabLog.cpp:1204`) before enabling multi-CSG MMIO wrappers.
2. Wire `IOUserClient` + `RothkoGpueb` singleton (with `CsfShutdown.h` `beforeL2Off()` and `CsfLayout.h` 48 KiB shared region) and `24B156` XNU hooks (`zzw-native-adreno-sandbox-grant.patch` scoped to `NativeSandboxGrantProcess`, MIG `2863–2865`, `HW_PAGESIZE`, generic GPU `VM_WIMG_WCOMB` PTEs — do not widen `VM_WIMG_RT` globally; `diting-iogpu-24B156.json` gives `IOAcceleratorES` 136 B / 168 vtable entries).
3. Test `FLUSH_CACHE2` (op 36) / `SYNC_SET64` (op 52) on G720 `v12` hardware; keep `0x3304` / `SYNC_ADD32` fallback.
4. Port `NativeMaliMetalV2` with `-DPAN_ARCH=12` aligned to Mesa commit `61a4146` (`build_and_test_phase1.py:236`; local `work/mesa` is `85fda3b` with 2-arg `pan_get_model`), removed `24A446` blind `writeTaskMem()` calls (`NMMDeviceQueue.mm:748-750`), `1220×2712`, bounded pools, and real encoder fences.

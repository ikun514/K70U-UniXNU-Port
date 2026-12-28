# K70U (rothko) 交接说明 · F27–F34（2026-12-28）

本轮接手后已打通 **MT6989 UFS 4.0 直通物理 DMA 只读** → **独立 `unixnu` 分区** → **iOS 27.2.1 (24B156) `OS` + `SystemOS` 联合挂载为根 `/`** → **`/sbin/launchd` 通过签名校验并在 EL0 `arm64e` 进入 `/usr/lib/dyld` 执行（已观测到至少 4 个独立代码/数据页缺页调入）**。

> [!IMPORTANT]
> **安全边界保持不变**：全程未写入、未擦除、未修改 `lk`、`lk_a`、`lk_b`、`boot_a`、`init_boot_a`、`super`、`misc`（LBA 8–135）或 `flashinfo`（LBA 129,150,968–129,155,063）。全部实验镜像仅刷写 `boot_b`，Android A 槽正常可用且 KernelSU Root（Enforcing）完整保留。

---

## 1. 阶段里程碑总览（F27 → F34）

所有实验镜像均基于固件 `SILICIUM_UEFI-966c370-release.fd`、严格式预链接（`unresolved closure references: 0; stubbed functions: 0`）、独立工程签名（`boot_b`），并通过回退 Android A 后读取 `pmsg-ramoops-0` 取证。

| 轮次 | 变量 / 改动 | 关键真机 `pmsg-ramoops-0` 结果 |
| --- | --- | --- |
| **F27** | 零 SMC 只读 UFS DMA 探针（跳过 `DEVICE_RESET`） | 通过 `HOFOK!`、`MEMOK!`、`HCEOK!`、`UPV=0x6`、`PREOK!`；4 次 `DME_LINKSTARTUP` (`0x16`) 均返回 `UECPA=0x80000010`、`UER=0x00160001`、`LHS=0x8`（`DP=0`），正常清理退出 `CLNOK!` |
| **F28** | 仅增加 `MTK_SIP_UFS_CONTROL DEVICE_RESET`（`0xC2000276`, bit 1, `0→1`, `10 us` 低电平 + `100 ms` 稳定） | **`GPTOK!`**：`RSL=0`/`RSH=0`/`RSTOK!`，第 1 次尝试即建链 `LHS=0xf`/`LNKOK!` → `OPROK!` → `NOPOK!` → `INIOK!` → `DSCOK!`（UFS 4.0、SK hynix `0x01ad`、`4096 B`、`129,155,072` 块）→ `RD0OK!`（遇预期 `UNIT_ATTENTION` `06/29/02` 重试成功，PMBR `0xee/0xaa55`）→ **`GPTOK!`**（`EFI PART`、CRC32 通过、`bak=129,155,071`）→ `CLNOK!` |
| **分区** | 新建 `unixnu` 分区并写入已处理的 24B156 `OS` + `SystemOS`（`SHNGROOT` v1） | 详见第 2 节，`/dev/block/sdc` 全量回读 SHA-256 校验通过，硬件 fastboot 确认 `userdata=0x7357600000` |
| **F29** | 复用 F26 `RothkoBlockBase`（144 B）+ F28 UFS `READ(10)`（128 KiB 缓冲），发布 `SystemOS`、`OS` 及 `AppOS` 内存盘 | **`OSUUID`、`OSR128`**：Apple 原厂 `apfs.kext` 从 UFS 4.0 解析真实 10.58 GB `OS` 卷并发布 UUID `2913A3C9-CACD-44DB-A47E-90F19C3610A5`；`SYSR01`、`APPUUI` 正常，零 I/O 错误 |
| **F30** | `pmsg-ramoops-0` 扩到完整 **512 KiB**（预留尾 32 KiB），挂接 `_cnputc`/`PE_kputc`/`vfs_mountroot`/`load_init_program`/`load_machfile`/`exit` | **`[S]MOUNT_OK`**：`SYSUUI`（`SystemOS` `C78313FC-...`）与 `OSUUID` 均就绪，**`vfs_mountroot()` 返回 `0`**，真实 iOS 27.2.1 根目录挂载成功 |
| **F31** | `panic()`/`panic_with_data()` 抓格式化字符串；追踪 `VFS_ROOT_OK` / `ROOTAUTH` / `DEVFS_OK` / `UTASK_OK` / `BSDINIT_TASK`；只读 APFS 根卷记录 `autherr` 后放行 | **`[P]ROOTAUTH pid=1 apfs code=80`**（确认 F30 停在 `FSIOC_KERNEL_ROOTAUTH = EAUTH (80)`）→ `ROOTAUTH_RO_ALLOW` → `DEVFS_OK` → `UTASK_OK` → `BSDINIT_TASK` → `INIT_PROG` → **`EXEC_DONE pid=1 init code=0`** |
| **F32** | 尝试在 `IOMedia` 发布回调读取 `BSD Name` 并联合挂载 `SystemOS`；记录 `CRIT_EXIT` | 发现 `IOMedia` 发布时 `BSD Name` 尚未挂上（`SYS_MOUNT_NODEV`）；`INIT_PATH` 先试 `/usr/appleinternal/sbin/launchd.development`，再进入 `/sbin/launchd`（`EXEC_DONE=0`）。注：插桩 `panic_with_options` 会触发严格预链接 1 处未解析引用，已撤回 |
| **F33** | 改用 `IOMediaBSDClient` 回调 + 实时 `IORegistry` 查询解析 `SystemOS` 设备节点，并在 `load_init_program()` 中只读 `MNT_UNION` 挂载到 `/` + 设置 `dyld_flags \|= 8` | **`[S]SYS_MOUNT_OK: /dev/disk4s1`**、**`[S]DYLD_FLAGS_8`**；6.32 GB 密封 `SystemOS` 成功联合挂载到 `/`；`EXIT_DET` 打印 `rv=0x0 sig=0 st=0 cs=0 ns=-1`（发生在 `EXEC_LOAD` 前后各一次） |
| **F34** | 在 F33 基础上追加 `INIT_RET`、`PROC_SIG`、`EXEC_DONE`（`entry`/`sp`）、`EXIT_DET`（`ra`/`p_lflag`）以及 `sleh.c` 前 4 次 `UBRK`/`UABORT`（`pc`/`esr`/`far`） | **`[P]PROC_SIG pid=1 launchd code=0`**、**`[S]EXEC_DONE: pid=1 lret=0 entry=0x1010229f0 sp=0x16f062000`**、**`[P]INIT_RET pid=1 /sbin/launchd code=0`**，随后捕获到 4 次 EL0 `dyld` 缺页（`UABORT`）：`pc=0x101020bcc`（`IABT 0x82000007`）、`pc=0x10102b0c4`（`IABT`）、`pc=0x101022dd8`（`DABT 0x92000007` `far=0x10101d018`）、`pc=0x101020634`（`DABT` `far=0x1010bd318`） |

> [!NOTE]
> `F34` 中 `EXIT_DET`（`ra=0xfffffff00b11bf70 pid=1 init rv=0x0 lf=0xa`）在 `execve` 之前与 4 次 `UABORT` 之后各出现一次，但 `pmsg` 尚未追踪超过 4 次的 `UABORT`、系统调用或 `exit_with_reason` 的完整调用链，因此**尚不能宣称 `launchd` 主循环已常驻运行或已完成用户空间启动**。

---

## 2. 本机分区与镜像状态

### 2.1 GPT 布局（4 KiB LBA，主表 LBA 1–5，备用表原厂全零未改动）

| 分区 | 原 LBA 范围 | 现 LBA 范围 | 容量 / 说明 |
| --- | --- | --- | --- |
| `misc` (entry 0) | `8–135` | 未改动 | 注意 `< first_usable=34`，驱动校验允许 `f >= 8` 且仍严查不重叠 |
| `userdata` (entry 90) | `2,963,712–129,150,967` | `2,963,712–123,907,839` | 已缩小为 `0x7357600000`（Android `/data` 约 `461G`，已干净擦除重挂并重新授权 KernelSU） |
| `unixnu` (entry 92) | 不存在 | **`123,907,840–129,150,967`** | `5,243,128` 块（约 `20.00 GiB`），起点 1 MiB 对齐，Linux FS Type GUID `0FC63DAF-8483-4772-8E79-3D69D8477DE4` |
| `flashinfo` (entry 91) | `129,150,968–129,155,063` | 未改动 | 原样保留 |

Android `dmesg` 与 DT 核对确认 `ufshci@112b0000` **无 `iommus` 属性**，直接物理 DMA 已真机证实可用。

### 2.2 `unixnu` 内 `SHNGROOT` v1 布局与校验摘要

- 清单（4 KiB，`LBA 123,907,840`，零填充至 1 MiB）：SHA-256 `dce77da303d2c90192a380426e320965f789b87be9e8cf69025304e1ded930ac`
- `OS`（偏移 `1 MiB`，`10,580,131,840` B = `10,090 MiB` exact）：SHA-256 `dbd4bad7728c37d0ba727aa2001c9927d83f05aa8783837f63a70a1a6bff9be8`
  - 卷名 `RaveB24B156.V54OS`，UUID `2913A3C9-CACD-44DB-A47E-90F19C3610A5`
- `SystemOS`（偏移 `10,091 MiB`，`6,322,913,280` B = `6,030 MiB` exact）：SHA-256 `351e055403cbdbc44f8908b8bb98d5104f3297a0054df21a875cdc4b48145bbb`
  - 卷名 `RaveB24B156.V54SystemCryptex`，UUID `C78313FC-73C7-461D-A8A7-D3273E1B2B7B`
- 上述三段均已从 `/dev/block/sdc` 全量回读校验通过；Android A 可见 `/dev/block/by-name/unixnu -> /dev/block/sdc93`。

### 2.3 本地处理好的镜像与清理说明

- **处理好的系统镜像（已就绪，位于仓库外 `D:\k70u-ios27-decrypted\`）**：
  - `141-10103-223.dmg`（`10,580,131,840` B，`OS`）
  - `141-10617-235.dmg`（`6,322,913,280` B，`SystemOS`）
- **原 `work\iphone24B156\` 下的未解密 `.dmg.aea` 容器已按要求删除**（释放约 `11.68 GB` 空间）；对应的 `*.trustcache`、`BuildManifest.plist`、`kernelcache*` 和 `141-08824-252.dmg`（AppOS）均完整保留。
- 前任留下的 4 个未提交 `HostBlocks.h` 相关文件已备份到仓库外，因直通 UFS 4.0 DMA 已打通，仓库已恢复干净状态。
- 本轮使用的临时 GCP 构建机（`f27-ufs-builder`、`f29-ufs-builder`、`f30-builder`）已全部**删除**，无残留计费实例。

---

## 3. 本仓库附带的脱敏参考源码

位于 [experiments/f27-f34/](../experiments/f27-f34/)，仅包含纯驱动与 XNU 补丁钩子脚本（无镜像、无密钥、无设备序列号、无原始日志、无本地绝对路径或云端 IP）：

- `f27-ufs-probe/RothkoUfsProbe.cpp`：零 SMC 只读 UFS 探针对照版本
- `f28-ufs-probe/RothkoUfsProbe.cpp`：加入 `MTK_SIP_UFS_CONTROL DEVICE_RESET` 后通过 `GPTOK!` 的探针
- [F34 原始目录](https://github.com/ikun514/K70U-UniXNU-Port/tree/92e33047fe15f42540e1423cc20448f016c722e4/experiments/f27-f34/f34-final)保留当时的只读双卷驱动（`RothkoUfsEngine.{h,cpp}`、`RothkoUfsMedia.cpp`、`Runtime.cpp`、`LabLog.{h,cpp}`、`build.py`）与各阶段 XNU 钩子脚本（`hook_f30.py`、`hook_f31.py`、`hook_f32.py`、`hook_f34.py`）。当前构建使用 [RothkoRamMedia/Ufs](../drivers/RothkoRamMedia/Ufs/)，不调用这些钩子。

---

## 4. 关键技术注意点（给接手者避坑）

1. **不要插桩 `osfmk/kern/debug.c` 的 `panic_with_options()`**：改变其指令形态会导致 `strict_fileset.py` 对 `AppleARMWatchdogTimer` 产生 1 处未解析引用。`panic()` 与 `proc_handle_critical_exit()` 可安全插桩。
2. **获取 `IOMedia` 的 `BSD Name` 不能只挂 `IOMedia` 发布通知**：`BSD Name` 由随后挂载的 `IOMediaBSDClient` 写入，必须监听 `IOMediaBSDClient` 或在 `load_init_program()` 时实时查 `IORegistry`。
3. **本机 `pmsg-ramoops-0` 实际容量为 `0x80000`（512 KiB）**：地址 `0x480f0000..0x48170000`，`LabLog.cpp` 预留末尾 32 KiB 给里程碑和 panic 信息。注意 `ROTHKO_APPOS_MEDIA=1` 会覆盖 `build-xnu-4k-baseline.sh` 流程，`hook_f30.py` 必须放在 `EXTRA_CFLAGS="$EXTRA_CFLAGS -DROTHKO_APPOS_MEDIA=1"` 之后、`make` 之前。
4. **重建工具链小坑**：`setup-toolchain.py` 的 `mod.shims(clt, xct, clang_bin)` 第三个参数必须是 `clang` 可执行文件路径（如 `/opt/unixnu-linux/llvm/bin/clang`），不能传目录。
5. **Android 侧恢复**：当前手机停留在干净 Android A（`_a`、`461G` `/data`、`uid=0`、`Enforcing`），`boot_b` 装着 F34；原主 GPT（`LBA 0–7`）和 `KernelSU.apk` 均已离线备份。

---

## 5. 下一步建议（F35+）

1. **扩大 EL0 追踪范围定位 F34 之后的第一停点**：
   - 将 `sleh.c` 的 `UABORT`/`UBRK` 日志上限从 4 放宽（比如前 32 次 + 第 128/512 次，或过滤去重）；
   - 记录 `EXIT_DET` 中 `ra=0xfffffff00b11bf70` 对应符号（用本地 `dev-f34.macho` / `llvm-symbolizer` 查 `0xfffffff00b11bf70` 立刻就知道为什么 `EXEC_LOAD` 前后各调了一次 `proc_prepareexit`！）；
   - 增加 `SYSCALL` 级精简日志（如 `open_nocancel` / `mmap` / `write` / `exit_with_reason`），确认 `dyld` 是否成功打开 `/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e` 并进入 `launchd` `main()`。
2. **准备可写 `/private/var`（`Data`）卷**：参考 `UniXNU` 的 `offline-owner-systemos-mount.patch` 中的 `native_owner_data_prepare`，先用稀疏 RAM 盘挂载 `/private/var`，避免改动更多 UFS 分区。
3. **打开 `HS-G1` 提速**：一旦 `dyld_shared_cache` 开始大量换页，开启 `NativeMtkUfs.cpp` 里已有的 `gearUpHighSpeed()`（PWM-G1 仅数 MB/s，HS-G1 约 8 倍提速）。
4. **后续硬件阻塞点**：`F19` 已观测到的 `IOAESAccelerator` / `AKSKernelServices` / `sep-endpoint` / `AppleCredentialManager` 等待、8 核 SMP、触控（FocalTech SPI6）与显示/GPU（Immortalis-G720）。

---

本交接记录（F27–F34）由 **Antigravity**（Gemini）协作完成。

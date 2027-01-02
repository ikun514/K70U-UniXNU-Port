# K70U 的 CPU 页大小

从 F46fw 起，K70U 的 iPhone iOS 27.2.1（24B156）构建目标为 **16 KiB CPU 页、4 KiB Mali 页**。F46fv 及以前的 4 KiB 实测保留作对照。运行时是否生效以每次实测结果为准。

同为 MT6989 的真我 Neo7 留下了 [16 KiB 内核构建记录](https://github.com/aaabbk/UniXNU-realme-neo7/blob/6ebe18eb7bc41f0555d5862b86d58d328031c84f/docs/verification.md)。该次采用另一版系统和另一块主板。Android 启动镜像的对齐值、UFS 逻辑块大小和外设 SMMU 页大小应分别记录，均不能用于推断 CPU 页大小。

## 主机核对

[UniXNU 的解析器](https://github.com/UniXNU/UniXNU/blob/988d8affbe863b62a4101cef5164b8acfd1e555e/scripts/unixnu/config.py#L119)优先采用生成的 `.config` 中的显式开关，缺省时才读取 `[arch].page_size`。使用该版本解析器与本机型的四个配置片段，在内存中比对得到以下结果。此项测试只覆盖配置解析。

| `[arch].page_size` | `CONFIG_XNU_ARM64_16K_PAGES` | 有效页大小 |
| --- | --- | --- |
| 4096 | 未设置（旧配置） | 4 KiB |
| 16384 | `y` | 16 KiB |
| 16384 | `n` | 4 KiB |
| 4096 | `y`（F46fw 起） | 16 KiB |

每次编译先核对生成的 `.config`，再看输出目录下的 `tree/build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/.page-size-mode`。该值为 `0` 表示 4 KiB，`1` 表示 16 KiB。[构建脚本](https://github.com/UniXNU/UniXNU/blob/988d8affbe863b62a4101cef5164b8acfd1e555e/scripts/build-xnu-4k-baseline.sh#L271)在编译完成前就会写入该标志。还需核对 C 和启动汇编编译命令中的 `-DXNU_ARM64_16K_PAGES=1` 是否与所选模式一致。给两种配置分配独立输出目录。

## 16 KiB 真机验证条件

按照 [UniXNU 页表说明](https://github.com/UniXNU/UniXNU/blob/988d8affbe863b62a4101cef5164b8acfd1e555e/docs/porting/page-tables.md)，先取得全部启用核心的 `ID_AA64MMFR0_EL1.TGran16` 能力记录，确认 EL2 允许 EL1 使用 16 KiB 粒度。后续在可恢复的开发设备上核对实际 `TCR_EL1.TG0=2`、`TG1=1`、MMU 开启后的连续日志与各核心启动情况。当前缺少 K70U 在这一版本上的上述证据，保留 16 KiB 为单独测试项。


Android A 的 4 KiB 内核上，分别绑定 8 核执行用户态 MRS，TGran16 均返回 0。[Linux 6.1 对该字段使用 FTR_HIDDEN](https://github.com/torvalds/linux/blob/v6.1/arch/arm64/kernel/cpufeature.c#L310-L312)。此值无法证明实际的 EL1 能力。ArmCpu 在 initCPU 保存原始 TGran16 与当前 TCR_EL1 的 TG1、TG0，服务快照以 CPUPAGE 每核报告一次。期望 TGran16 为 1 或 2，tg1_tg0 为 6，即 (1 << 2) | 2。结合 VMABI、8 核中断计数和用户界面检查，不把编译成功视为启动证据。

## 图形与存储边界

[Kbase 页大小定义](https://android.googlesource.com/kernel/google-modules/gpu/+/refs/heads/android-gs-tangorpro-5.10-android15-qpr1-beta/mali_kbase/mali_kbase_mem_lowlevel.h)和 [Panthor MMU](https://codebrowser.dev/linux/linux/drivers/gpu/drm/panthor/panthor_mmu.c.html#2326)支持保留 Mali 的 4 KiB 小页。IOKit 为私有 BO 分配整 CPU 页并清零尾部，描述符对外报告原有逻辑长度。导入 IOSurface 时按真实偏移逐个查询 4 KiB 物理段。每个完整 CPU 页用四个 Mali PTE，下一 CPU 页允许物理不连续。独立主机回归检查 28 KiB 的逻辑范围，第二页末尾 4 KiB 不纳入 GPU 映射。缓存同步仍以有效字节范围和缓存行执行。G720 的 AS0 页表、命令环、UFS 扇区、APFS 块和 Android 启动容器各自保持原协议。

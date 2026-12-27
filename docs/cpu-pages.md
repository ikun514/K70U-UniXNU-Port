# K70U 的 CPU 页大小

本轮 iPhone iOS 27.2.1（24B156）先按 **4 KiB** 编译。K70U [旧版验证记录](https://github.com/woaphone/UniXNU-rothko/blob/d5808a2aec900ff9b99c027e96f375a3bf120bf8/docs/verification.md)中有 4 KiB 启动记录。新版 arm64e 的默认配置也选择 4 KiB。两项依据都无法证明 24B156 已能在 K70U 上启动。

同为 MT6989 的真我 Neo7 留下了 [16 KiB 内核构建记录](https://github.com/aaabbk/UniXNU-realme-neo7/blob/6ebe18eb7bc41f0555d5862b86d58d328031c84f/docs/verification.md)。该次采用另一版系统和另一块主板。Android 启动镜像的对齐值、UFS 逻辑块大小和外设 SMMU 页大小应分别记录，均不能用于推断 CPU 页大小。

## 主机核对

[UniXNU 的解析器](https://github.com/UniXNU/UniXNU/blob/988d8affbe863b62a4101cef5164b8acfd1e555e/scripts/unixnu/config.py#L119)优先采用生成的 `.config` 中的显式开关，缺省时才读取 `[arch].page_size`。使用该版本解析器与本机型的四个配置片段，在内存中比对得到以下结果。此项测试只覆盖配置解析。

| `[arch].page_size` | `CONFIG_XNU_ARM64_16K_PAGES` | 有效页大小 |
| --- | --- | --- |
| 4096 | 未设置（当前） | 4 KiB |
| 16384 | `y` | 16 KiB |
| 16384 | `n` | 4 KiB |
| 4096 | `y` | 16 KiB |

每次编译先核对生成的 `.config`，再看输出目录下的 `tree/build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/.page-size-mode`。该值为 `0` 表示 4 KiB，`1` 表示 16 KiB。[构建脚本](https://github.com/UniXNU/UniXNU/blob/988d8affbe863b62a4101cef5164b8acfd1e555e/scripts/build-xnu-4k-baseline.sh#L271)在编译完成前就会写入该标志。还需核对 C 和启动汇编编译命令中的 `-DXNU_ARM64_16K_PAGES=1` 是否与所选模式一致。给两种配置分配独立输出目录。

## 16 KiB 真机验证条件

按照 [UniXNU 页表说明](https://github.com/UniXNU/UniXNU/blob/988d8affbe863b62a4101cef5164b8acfd1e555e/docs/porting/page-tables.md)，先取得全部启用核心的 `ID_AA64MMFR0_EL1.TGran16` 能力记录，确认 EL2 允许 EL1 使用 16 KiB 粒度。后续在可恢复的开发设备上核对实际 `TCR_EL1.TG0=2`、`TG1=1`、MMU 开启后的连续日志与各核心启动情况。当前缺少 K70U 在这一版本上的上述证据，保留 16 KiB 为单独测试项。

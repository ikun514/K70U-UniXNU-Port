# K70U UniXNU Port

Redmi K70 至尊版（`rothko`，天玑 9300+ / MT6989）的实验性 UniXNU 移植。目标系统为 **iPadOS 17.7.11（21H461，iPad7,1）**。本仓库从 [woaphone/UniXNU-rothko](https://github.com/woaphone/UniXNU-rothko) 派生，保留原始提交和 [BSD-2-Clause-Patent 许可证](LICENSE)。

> [!WARNING]
> **目前没有可推荐刷入的版本。** 上游测试 unx17 后报告设备只能进入联发科 Boot ROM（BROM），原因尚未查明。unx18 只做过离线检查，存储安全和恢复能力仍待验证。请勿将这些构建用于主力机。详见[事故审计](docs/offline-audit-2026-11-07.md)。

### 当前进度

| 范围 | 已有证据 | 尚待验证 |
| --- | --- | --- |
| 本分支，主机检查 | 18 个 XNU 补丁逐个重放，每一步的 Git 文件树均匹配。UniXNU 检查器通过 14 项记录检查 | 完整编译、打包和本分支真机启动 |
| 上游，显示与输入 | unx7 到达激活页，unx8 记录到八核启动及 Goodix/HID 输入事件 | 界面实际响应触控、锁屏唤醒和稳定桌面 |
| 上游，存储 | unx16 有 UFS 持续读取和根卷匹配记录 | UEFI 存储交接、写入保护与 BROM 事故原因 |
| 外设 | 已整理硬件信息 | GPU 加速、Wi-Fi、蓝牙、蜂窝、音频及电池服务 |

[上游分版本验证记录](docs/verification.md) · [机器可读进度](porting.toml) · [同芯片项目和开发路线](docs/mt6989.md) · [English device notes](#unixnu-rothko)

### 复现源码检查

在仓库根目录运行，依赖 Python 3.11+ 和 Git。第一条命令离线检查板级配置、源码版本和补丁顺序。后两条用于下载公开 XNU 源码并在临时 Git 索引中逐个比对，不需要手机或 IPSW。

```sh
python scripts/verify-rothko.py
git clone --bare --single-branch --branch rothko https://github.com/woaphone/xnu-mtk.git ../xnu-mtk.git
python scripts/verify-rothko.py --xnu ../xnu-mtk.git
```

当前预期的最终文件树为 `31ccd3607150c341acdd4da7ee6341716a95969f`。补丁只覆盖设备层，完整发行构建另需核对 XNU 基线、驱动编译和 UEFI 打包流程。

欢迎通过 [Issues](https://github.com/ikun514/K70U-UniXNU-Port/issues) 提交复现结果。请提供源码提交号、环境、命令和脱敏后的首个错误。请勿上传设备标识、原始日志、固件、密钥或分区镜像。

## UniXNU-rothko

Experimental fork. The device observations below are from the upstream project. This fork has verified the device patch series on a host only. No image is recommended for installation.

Device repository for the Xiaomi Redmi K70 Ultra (`rothko`, MediaTek MT6989 / Dimensity 9300).
It follows UniXNU's [Port a device](https://unixnu.com/porting/) and [device repository](https://unixnu.com/porting/device-repository) format 2. The public repository contains the board contract, XNU patch series, board drivers, package kit and verification record. UEFI remains in the separate [`ChallengeThePeak/Silicium-Rothko`](https://github.com/ChallengeThePeak/Silicium-Rothko) repository and is selected through `board.toml`.

The XNU source is maintained separately in
[`woaphone/xnu-mtk`](https://github.com/woaphone/xnu-mtk). The K70U branch is
`rothko` at `fd4edc747395525a914987bb88f063b5e549ecc7`; this device repository
stores the ordered 18-patch series from immutable base
`53bc420e5acda41c1689f6690a85841393a347cf` for reproducible builds.

The port targets the iPad7,1 / iPadOS 17.7.11 / build 21H461 donor used by the established UniXNU sheng/yunluo ports. The board inventory records eight CPUs, a 13 MHz timer, MT6989 GICv3, UFS4 storage, a 1220x2712 panel and Goodix Berlin9916K touch hardware.

## Repository map

- `board.toml` — format 2 board identity, IPSW hashes, GPT/userdata windows, XNU/prelink, external UEFI contract, payload and ADT inputs.
- `feeds.toml` — published MT6989 common SoC source, local UFS driver and xnu-mtk source pins.
- `porting.toml` — official schema version 1 record with configuration, firmware, CPU, memory, storage, display, input, GPU, network, cellular, audio, power, packaging and diagnostics areas.
- `configs/rothko_defconfig` and `patches/xnu/series` — selected kernel configuration and ordered XNU patches.
- `dts/rothko.dts` — reviewable board hardware inventory and profile input. The current ADT generator emits a separate minimal tree from command-line arguments and constants; it does not parse this DTS.
- `drivers/` and `kits/rothko/` — board and device implementations, including MT6989 platform/CPU, UFS with read-only OS/SystemOS and bounded LU2 Data/Log writes, display, HID, Goodix and fixed FDVFS request code.
- `package/` and `scripts/package.sh` — board package and the official `unixnu release` wrapper.
- `docs/verification.md` — compact evidence boundary and reproducibility record.
- `unixnu.lock` — pins the XNU repository, stable branch, immutable patch base and final revision.

Large IPSW, firmware, logs, images and generated output stay outside Git. Their hashes and locations belong in the parent K70U bring-up reports or the local build record.

## Porting workflow

The repository follows the eight official stages:

1. **Collect inputs.** Hardware addresses, partition geometry, panel/touch resources, CPU topology and firmware facts are recorded in `dts/rothko.dts`, `board.toml` and `porting.toml`.
2. **Choose shared support.** The iPadOS profile, ARM64/XNU patch base, `UniXNU-mt6989-common` and reusable catalog components are selected in `board.toml`; the board DTS keeps only device-specific hardware.
3. **Create the device repository.** The format 2 files, device kit, package, patch series, workflows and local override example are tracked here. `example = false` is set.
4. **Resolve and inspect.** Run the commands below from the main UniXNU checkout and review source revisions, overrides and patch order.
5. **Prepare hardware and firmware.** Compare the board DTS inventory with the separately generated XNU ADT. The UEFI repository supplies DarwinBoot, GOP, FAT initrd support and the boot FD.
6. **Adapt drivers in dependency order.** Platform/memory, storage/root, display, input, GPU, network, audio and power each have an area in `porting.toml`; unfinished areas stay `planned`.
7. **Build and start.** Build kernel, prelink, firmware, payload and boot image through the official tools. Device observations are recorded separately from host results.
8. **Complete and publish.** Run the record checker, review the generated diff, publish the repository and add the `unixnu` GitHub topic. The UEFI checkout is required for a complete package build.

## Resolve and inspect

From the main UniXNU checkout:

```sh
./unixnu defconfig rothko_defconfig -D ../UniXNU-rothko
./unixnu fetch -D ../UniXNU-rothko
./unixnu status --json -D ../UniXNU-rothko
./unixnu tree -D ../UniXNU-rothko
python3 scripts/porting-record.py check --device ../UniXNU-rothko
```

The official record checker reports 14 structured areas. This checks record
structure; it does not build or apply the complete selected patch graph.
Shared CPU, PSCI, GICv3 and timer resources resolve from
`woaphone/UniXNU-mt6989-common`.

The 2026-11-07 offline audit found that the OS profile overrides the raw XNU
feed pin with Apple revision `d8b80295118ef25ac3a784134bcf95cd8e88109f`.
The resolved 77-patch graph is not a verified reproduction of the K70U
candidate. The separately verified 18-patch replay starts at `53bc420` and
produces exactly the source tree of `fd4edc7`.

## Build and package

`local.toml` is for source/module overrides. Build options use a separate
`[build]` file passed through `--config`; copy `build.local.toml.example` to
the ignored `build.local.toml` and set the UEFI/IPSW inputs there. Select a
Format 2 main checkout with `UNIXNU_BASE` if the default sibling `../UniXNU`
is an older source without the `release` command.

From this device checkout, inspect the release plan without fetching:

```sh
scripts/package.sh --no-deps --check --os 17 --uefi ../uefi-rothko
```

The wrapper delegates to the main checkout's official `unixnu release` command.
The full release build remains blocked: current driver recipes do not accept
`NativeMtkUfs` or `MtkCpuFreq`, the complete patch graph has not been
qualified, and the main firmware adapter invokes BaseTools directly instead
of the Rothko `DeviceBuild.py`/stuart entry. Earlier isolated bring-up builds
do not validate this new release route. See
[`docs/offline-audit-2026-11-07.md`](docs/offline-audit-2026-11-07.md).
Do not commit proprietary inputs or generated images.

## Evidence state

The device record is deliberately conservative:

- **Observed on the device:** early XNU K1-K4/MMU/serial, eight-core startup/timer/IPI activity, Goodix reports and HID queue activity, XNU UFS HS-G5 dual-lane/LU2 reads and root matching, and the activation page on the unx7 baseline.
- **Implemented but not closed on the device:** UI touch interaction, physical-key wake, long-term display/userland stability and the fixed FDVFS request's effect on perceived lag.
- **Pending:** native GPU, Wi-Fi, Bluetooth, cellular, audio and battery service.
- **Unresolved:** the later UEFI/BROM incident. The record does not claim a proven LUN0 write, preloader overwrite or safe recovery state.

See [`porting.toml`](porting.toml) for the machine-readable record and [`docs/verification.md`](docs/verification.md) for the compact evidence summary.

## References

- [Port a device](https://unixnu.com/porting/)
- [Device repository requirements](https://unixnu.com/porting/device-repository)
- [Porting record format](https://unixnu.com/porting/records)
- [MediaTek XNU source repository](https://github.com/woaphone/xnu-mtk)
- [UFS adaptation](https://unixnu.com/porting/ufs)
- [Bring-up and log capture](https://unixnu.com/porting/bring-up)


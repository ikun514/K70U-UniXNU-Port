# K70U UniXNU · iPhone iOS 27.2.1

为 **Redmi K70 至尊版**（`rothko`，天玑 9300+ / MT6989）适配 iPhone 版 iOS。当前候选为 **iOS 27.2.1（24B156）**，参考固件为 `iPhone18,2`（V54AP），目标界面类型为 `phone`。

> [!WARNING]
> **[K70U F26 真机结果](docs/rothko-lab.md#f26-真机结果)。** XNU 已通过只读内存驱动识别 AppCryptex 卷的 UUID。OS 和 SystemOS 仍缺可挂载的卷。尚未启动 iOS 用户空间，无可供刷入的完整系统。早期 K70U 参考项目曾报告设备只能进入 BROM，原因尚未查明。详见[历史事故审计](docs/offline-audit-2026-11-07.md)。

> [!CAUTION]
> **请勿刷入 842a7f6 的入口测试样本。** 失败记录显示 boot_a 元数据头无效。已恢复配套 boot_a，Android A 槽和 Root 正常。该旧样本没有执行证据。详见[本次测试记录](docs/rothko-lab.md#入口样本首次上机)。

## 当前进度

按 [UniXNU 移植顺序](https://unixnu.com/porting/bring-up) 对照，当前进入第 6 阶段，尚未完成存储和根挂载。F18 恢复 XNU 默认平台注册后，启动核等待正常返回。F19 确认 vfsinit 和 IOKitBSDInit 返回，随后进入 IOFindBSDRoot。多项设备服务仍有等待记录。

参见 [F17 服务依赖核对](docs/rothko-lab.md#f17-服务依赖核对)。当前集合包含 IOCryptoAcceleratorFamily，真机还没有观察到所需服务匹配成功。

[rothko 参考机记录](https://unixnu.com/devices/rothko)中的 UFS 地址范围不适用于这台实验机。该机没有单独的 unixnu 分区，旧范围落在 Android userdata 内。当前镜像不访问 UFS，未包含 OS 或 SystemOS。命令模式面板需要 XNU 主动提交画面，UniXNU 标志和内核的屏幕初始化记录都不能证明已进入 iOS。

| B 槽真机实验 | 实测结果 | 边界 |
| --- | --- | --- |
| [F26](docs/rothko-lab.md#f26-真机结果) | 只读介质发布成功，XNU 读到 AppCryptex 卷 UUID | 仅 AppOS，未挂载系统根卷，A 已恢复 |
| [F25](docs/rothko-lab.md#f25-真机结果) | IOStorageFamily 和 APFS 都开始注册类，内存盘创建成功 | 等待 OS 根服务，A 已恢复 |
| [F24](docs/rothko-lab.md#f24-真机结果) | XNU 注册 AppOS 内存盘并读到 APFS 容器头 MDNXSB | RDWAIT，未挂载 OS，A 已恢复 |
| [F23](docs/rothko-lab.md#f23-真机结果) | 实测 REFCLK=3、XOUFS=0x102、IP 版本 0x01450000 | 等待根设备，A 已恢复 |
| [F22](docs/rothko-lab.md#f22-真机结果) | 主机和 PHY 有供电应答，UFSHCI 4.0，HCE 为零，已到 RDWAIT | 无 DMA 或读盘，A 已恢复 |
| [F21](docs/rothko-lab.md#f21-真机结果) | XNU 入口读到 TOP 07050202、AO 00000000，已到 RDWAIT | 未挂载，A 已恢复 |
| [F20](docs/rothko-lab.md#f20-真机结果) | /chosen 中的根卷匹配字典进入 XML 解析路径，随后等待根设备 | 未见 HFS 回退、选中卷或挂载，A 已恢复 |
| [F19](docs/rothko-lab.md#f19-真机结果) | VFSOUT、BSDOUT、ROOTIN 和 RDWAIT，最后等待 IOMedia | 未见根挂载，A 已恢复 |
| [F18](docs/rothko-lab.md#f18-真机结果) | 默认匹配调度，首次进入 BSD 并调用 vfsinit | 日志页满，A 已恢复 |
| [F17](docs/rothko-lab.md#f17-真机结果) | 类名和等待名均指向 IOAESAccelerator，最后为 SLEEP! | A 已恢复 |
| [F16](docs/rothko-lab.md#f16-真机结果) | TOPLST 后到 SVCGET、SUBSCR、SLEEP! | A 已恢复 |
| [F15](docs/rothko-lab.md#f15-真机结果) | 已通过 ITEMOK、PMDONE、CPUDRN，末条 STARTD | 未见 PLATOK 或 BSDINI，A 已恢复 |
| [F14](docs/rothko-lab.md#f14-真机结果) | 14 条阶段记录到 PLATPM，随后捕获异常与 panic | 未见 PMROOT，A 已恢复 |
| [F13](docs/rothko-lab.md#f13-真机结果) | 8 条记录到 STARTD | 未确认平台配置、CPU 登记或 BSD，A 已恢复 |
| [F12](docs/rothko-lab.md#f12-真机结果) | 11 条记录到 CPUSLP，vm_set_restrictions 已返回 | 未见 CPUSET 或 BSDINI，A 已恢复 |
| [F11](docs/rothko-lab.md#f11-真机结果) | 25 条记录到 VMLIM!，越过 LOCKOK 和 MATCHD | 尚未确认 CPU 驱动注册或 BSD 启动，A 已恢复 |
| [F10](docs/rothko-lab.md#f10-真机结果) | 8 条记录到 PLKTXT | 未到 PLKDAT，A 已恢复 |
| [F09](docs/rothko-lab.md#f09-真机结果) | 16 条记录到 LOCKIN，已返回静态信任缓存加载和扩展清理调用 | 未读到 LOCKOK、BSDINI 或 ROOTIN，A 已恢复 |
| [F08](docs/rothko-lab.md#f08-真机结果) | GIC 句柄修复后 20 次 IRQMAP，117 条记录到 COMMPG | 未确认 XNU 面板输出或根挂载，A 已恢复 |
| [F07](docs/rothko-lab.md#f07-真机结果) | 19 个子节点和 16 次 IRQMAP，GIC 缺少 AAPL,phandle | 未读到 KLDIN!，A 已恢复 |
| [F06](docs/rothko-lab.md#f06-真机结果) | 25 条记录，进入平台设备初始化，最后读到 DTDATA | 尚未观察到 ConfigureIOKit，A 已恢复 |
| [F05](docs/rothko-lab.md#f05-真机结果) | 41 条记录，内存分配器、任务和首线程启动，执行到 PE_init_iokit 调用前 | 未读到 IONEXT 和 SCREEN，A 已恢复 |
| [F04](docs/rothko-lab.md#f04-真机结果) | 24 条记录，虚拟内存初始化已返回，内核映射可用，machine_conf 已返回 | KSTART 位于 kernel_bootstrap 前，未定位复位原因 |
| [F03](docs/rothko-lab.md#f03-真机结果) | 14 条记录，MMU 和高地址入口通过，cpu_init 已返回 | 最后记录在 arm_vm_init 调用前，A 已恢复 |
| [F02](docs/rothko-lab.md#f02-真机结果) | pmsg 依次记录 `STACK!`、`TABLES`，证实 DarwinBoot 已交接给 XNU | 记录点在 TCR_EL1 写入前，未定位复位原因，A 已恢复 |
| [F01](docs/rothko-lab.md#f01-真机结果) | 实屏显示 UniXNU、K70U F01、DarwinBoot 内存窗口和屏幕参数，随后自动回到 A | 未确认 ExitBootServices 成功或 XNU 开始执行 |
| [68e275f](docs/rothko-lab.md#68e275f-真机结果) | 机主目视确认出现 UEFI 界面 | 未确认 UniXNU 菜单、DarwinBoot 交接或 iOS。该镜像无系统卷 |
| [b1720b](docs/rothko-lab.md#b1720b-真机结果) | `K:0802000d`，首线程和 13 MHz 时基配置通过检查 | 仅启动核，未到 cpu_init。后续转向 UEFI、DarwinBoot 与 MH_FILESET |
| [b1720a](docs/rothko-lab.md#b1720a-真机结果) | `L:a6712d02`，XNU 平台初始化后提交启动图，DSI 控制器由空闲变忙再回到空闲 | 实屏画面待确认 |
| [b17209](docs/rothko-lab.md#b17209-真机结果) | `L:80712d02`，核对显示图层并发出一次 DSI 刷新请求 | 等待实屏确认，未运行 iOS 用户空间 |
| [b17208](docs/rothko-lab.md#b17208-真机结果) | `L:00002d02`，显存回读通过，实屏未显示苹果 | d02 发生内核崩溃，已撤下 |
| [b17207](docs/rothko-lab.md#b17207-真机结果) | `P:087bc001`，XNU 首次 PE_init_platform 返回，启动参数副本和 SecureDT 边界匹配 | 使用合成设备树，尚未验证 CPU 拓扑和外设 |
| [b17206](docs/rothko-lab.md#b17206-真机结果) | `N:07e53ff1`，XNU 启用 MMU、执行 arm_init 序言与 EL1t 同步异常向量前段 | 诊断代码完成 ERET，尚未初始化平台 |
| [b17205](docs/rothko-lab.md#b17205-真机结果) | `S:56007205`，高地址同步异常和 ERET 返回 | 诊断页向量，尚未测试 XNU 原生异常处理 |
| [b17204](docs/rothko-lab.md#b17204-真机结果) | `H:07000681`，高虚拟地址取指与内核头读取 | XNU 设置转换寄存器，诊断页短暂启用 MMU |
| [b17203](docs/rothko-lab.md#b17203-真机结果) | `T:43a00601`，原生 XNU 创建两套启动页表 | 检查 12 对块描述符，在写入 TCR_EL1 前返回 |

[实验机记录](docs/rothko-lab.md)已确认本机使用 FocalTech 触控和 N12 36 面板。引导加载程序拒绝一次性启动命令。[启动镜像结构检查](scripts/entry/boot_layout.py)识别配套 ROM 的 GKI 证书区和 AVB 链。[40 MiB FAT32 测试卷](docs/rothko-lab.md)已完成菜单与文件布局验证，不能直接刷入。

| 范围 | 状态 |
| --- | --- |
| 固件与设备标识 | 已对照外部配置核对版本、机型、arm64e 和手机界面参数 |
| 内核 | XNU 12377.121.6 应用 104 个补丁后完成[开发内核链接](docs/linux-build.md)，已提供 24B156 所需的栈对齐符号。原厂扩展的预链接单独验证 |
| 加载器 | [F01 真机](docs/rothko-lab.md#f01-真机结果)显示 DarwinBoot 的 ARM64 与视频参数。内核集合包含 31 个可执行扩展和 7 个 KPI，静态预链接未解析引用和存根均为零 |
| CPU 与设备树 | K70U ArmCpu 和 ArmDTPlatform 通过编译检查，八个核心均在 Android 下测得 13 MHz，固件和 [iPhone ADT 对照](scripts/check-iphone-adt.py)通过 CPU 与中断检查，XNU 多核启动待验证 |
| UEFI 与存储 | 3e0d77d 已从 96 MiB 只读 FAT32 卷读取菜单和载荷。未启用 UFS，缺少系统卷。旧 db63110 有三处内存冲突，禁止刷入 |
| 显示、触控与外设 | 在 N12 36 面板上验证了命令模式刷新请求，持续显示和触控待验证 |

### UEFI 界面和 UniXNU 菜单

b1720b 入口直接调用 XNU，便于在早期平台初始化后保存回执。68e275f 已在实验机上显示 UEFI 界面，F01 照片已确认 UniXNU 从外部配置启动 DarwinBoot。上游的 [UniXNU 菜单](https://github.com/UniXNU/UniXNU/blob/988d8affbe863b62a4101cef5164b8acfd1e555e/package/UniXNUPkg/Library/UniXNULib/Menu.c#L126) 需要先运行 UEFI 图形环境。[K70U 固件清单](https://github.com/ikun514/Silicium-Rothko/blob/68e275f1858886268703cbc23c3fdeaac8a2ad6f/Platforms/Xiaomi/rothkoPkg/Include/DXE.inc#L27-L50) 列出了 RothkoDisplayDxe 和 UniXNU 应用，未列出 [AdvancedLogDxe 二维码插件](https://github.com/UniXNU/UniXNU/blob/988d8affbe863b62a4101cef5164b8acfd1e555e/package/UniXNUPkg/Driver/AdvancedLogDxe/AdvancedLogDxe.c#L383)。菜单、XNU 早期回执和 iOS 用户空间是三个独立的验证点。

[设备配置](board.toml) · [适配记录](porting.toml) · [同芯片项目与路线](docs/mt6989.md) · [提交问题](https://github.com/ikun514/K70U-UniXNU-Port/issues)

## 在电脑上检查配置

使用 Python 3.11 或更高版本，在仓库根目录运行。检查不需要手机或固件。

```sh
python scripts/verify-rothko.py
```

如需与[固定版本的外部配置](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/os-profiles/ios-27.2.1-24B156/profile.toml)比对，可运行以下命令。下载内容仅为 TOML 文本。

```sh
curl -fLsS -H "Accept: application/vnd.github.raw+json" "https://api.github.com/repos/dddqmmx/UniXNU-diting/contents/os-profiles/ios-27.2.1-24B156/profile.toml?ref=54b7cd546edd1124323e92cfff363812d05beaa9" -o .reference-iphone.toml
python scripts/verify-rothko.py --profile .reference-iphone.toml
```

[复现配置与补丁检查](docs/iphone-check.md) · [编译内核与检查设备树](docs/linux-build.md)。旧的打包入口已停用，避免生成此前的平板镜像。原有 18 个补丁及激活页记录仅供历史对照。

## 贡献

提交问题时请附上源码提交号、环境、复现命令和脱敏后的首个错误。请勿上传设备标识、原始日志、固件、密钥或分区镜像。

本项目派生自 [woaphone/UniXNU-rothko](https://github.com/woaphone/UniXNU-rothko)，保留原始历史及 [BSD-2-Clause-Patent 许可证](LICENSE)。感谢 UniXNU、MT6989 和各设备项目的贡献者。

### 贡献者

- **Codex**（OpenAI）：推进 F01–F26 阶段及后续分析——建立 `strict_fileset.py` 严格预链接、独立工程签名链、稀疏 FAT 内存盘、F26 只读 AppOS 传输驱动与 `NativeMtkUfs` 校验框架，并在 F34 交接后继续定位退出调用链与 `dyld` 缺页。

- **Antigravity**：完成 F27–F34 阶段（[交接说明](docs/handover-f27-f34.md)）——打通 MT6989 UFS 4.0 直通物理 DMA 只读（`MTK_SIP_UFS_CONTROL DEVICE_RESET`）、规划并校验独立 `unixnu` 分区（`SHNGROOT` v1）、实现 512 KiB `pmsg-ramoops-0` 控制台与 `panic()` 抓取、完成 24B156 `OS` 根卷与 `SystemOS` 只读联合挂载，并推进至 `/sbin/launchd` 签名校验通过及 EL0 `/usr/lib/dyld` 缺页执行（4 次 `UABORT` 观测）。

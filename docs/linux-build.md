# 在 Linux 上编译 K70U 的 iPhone 版 XNU

默认生成 iOS 27.2.1（24B156）的 arm64e 开发内核。构建中的 `--skip-prelink` 仅用于导出原生内核。可选的 `--release-reference` 还会用同一份组件、SDK 和配置构建供后续匹配使用的 RELEASE LTO 对照内核。两者都不能直接刷写。

## RELEASE 对照构建

准备下文中的工具链。在同一版本的 LLVM 构建目录中编译 LTO、llvm-config 和 llvm-nm，使用 diting 54b7cd5 的 scripts/build-diting-ios27-linker.py 生成支持 LTO 的 ld64。指定脚本输出的链接器和配套 libLTO，使用新的输出目录。

```sh
export UNIXNU_LTO_LD="$HOME/linker/prefix/bin/ld"
export LIBLTO_PATH="$HOME/llvm/lib/libLTO.so"
export LIBLTO="$LIBLTO_PATH"
python3 scripts/build-iphone-linux.py ../deps ../with-reference --release-reference -j 12
```

经 Linux 配置检查，五个 tooling 补丁均能在隔离副本应用。为保留 988d8af 已有的 sys 导入及 16 KiB 条件分支，脚本更新了两个补丁的上下文。F46fw 起开发内核和 RELEASE 对照均选 16 KiB。必须使用独立输出目录重建二者，不沿用旧参考文件。fileset-reference-role 只作用于对照内核。另两个钩子分别受 UNIXNU_KERNEL_LD 和 XNU_EXTRA_ARCHIVE_DEPENDENCIES 控制，默认不替换开发内核链接器或追加归档。

### 2927be7 构建与严格预链接

在 Ubuntu 24.04 使用 LLVM 58c46ba 的 Clang 和 libLTO。cctools-port 的分支已经移动，构建前将其独立副本检出到 3e694ee7393af2a4ce8bd6e7dae28fe37450aa87，并用 `--source` 指向该目录。arm64e LTO 目标文件测试通过。静态认证空指针仍为 UNQUALIFIED，未验证硬件 PAC。

本次在相同的工作树分阶段运行，开发内核用 14 个作业，对照内核用 36 个作业。开发内核 23753920 字节，RELEASE LTO 对照内核 17278232 字节。第一次对照链接出现公开源码缺失的强制导出项。上游构建器在对照副本移除 67 项，重新链接成功。此处理只适用于对照构建。没有修改开发内核的导出列表。

准备固定版本的 core、diting 和 core/kits/XnuPrelink，以及同一机型固件中取出的清单和解压后的 kernelcache。在仓库外选择新的输出目录。

```sh
python scripts/entry/strict_fileset.py ../deps/core ../deps/diting /local/BuildManifest.plist /local/kernelcache.decompressed /local/dev.macho /local/ref.macho /local/strict
```

脚本从 Git 取出 XnuPrelink 0ac4483，临时应用 diting 的版本 14 匹配器。保留显式页大小和拆分 __TEXT 的头部空间计算。24B156 原厂 XNU 与开发内核源码版本不同，禁用依靠函数顺序及相邻数据偏移的推断。仅接受无缺失、无存根且完成映射的 16 KiB MH_FILESET。工具不会刷机。原厂组件和预链接产物只留在本地。

### 3af42b1 栈对齐

2927be7 的预链接器在处理原厂组件的栈余量检查时发现开发内核缺少 `_unixnu_kernel_stack_shift`，仅写出配对记录。根据 XNU stack_alloc_internal 使用的两个低端保护页和一个高端保护页，4 KiB 目标按整个分配范围对齐，再从对齐值计算偏移位数。保留保护页和原有检查。参考 [diting 的 4 KiB 适配](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/patches/xnu-ios27/ios27-4k-arm64e-userland.patch)。

3af42b1 清单按架构、SoC、系统和设备顺序共应用 104 个补丁。设备补丁通过新的 patches/xnu/series 选取，旧版 18 项移至同目录的 series-legacy。Windows 的全系列应用检查通过。Ubuntu 增量开发内核链接完成，nm 在 0xfffffff0071a9850 找到栈位数符号。对照构建有 XNU_FILESET_REFERENCE 定义，保留原始栈实现，沿用已经构建的 RELEASE 对照内核。

### F14 之后的通知回调实验

F14 的 PLATPM 位于 IOService::setPlatform 调用之前。该函数初始化 IOSystemStateNotification，后者调用 StateNotificationItemCreate。开发内核与预链接集合的对应指令一致。集合偏移 0x4316f10 落在 IOService::_Dispatch 分发到 StateNotificationItemCreate_Impl 的调用处，0x44b5600 是 panic_with_thread_kernel_state 对 panic 的调用，0x3bb1864 在 DebuggerTrapWithState 内。后两个位置不能用来确定首个异常的类型。尚无证据表明执行到了 PMInstantiatePowerDomains。

第 105 个补丁只改变开发内核的这一个分发点。[Linux IIG 生成器](https://github.com/Nyktis/iig-port/blob/ea6d147d668ca15d490da638012243fcd705f30d/iig.cpp#L3230-L3233)原先通过成员函数转换生成回调。这里用符合 Handler 声明的普通 C++ 函数调用原来的成员函数。保留 _Invoke、参数验证、返回处理和 RELEASE 对照分支。若生成点缺失或不唯一，构建立刻失败。未改动指针认证、签名策略或启动验证。

本地主机使用最小 C++ 模型验证了空值、非空值和错误返回，另验证了拒绝缺失、重复的生成点。该测试无法确认硬件异常的具体类型。新内核需重新进行严格预链接并按新符号布局重新定位诊断点。不能对新内核沿用 F14 固定偏移。下一项真机证据为 PMROOT 或更后的执行记录。

## 2026-12-27 构建记录

在 Ubuntu 24.04.5 x86_64 和 Python 3.12.3 下，以[设备提交 c94ea72](https://github.com/ikun514/K70U-UniXNU-Port/commit/c94ea7278c0257aaa2552c605efd46d8dc2d37ad)和已编译的工具链，从空的输出目录重新构建。使用下方环境变量后运行 `MAKEFLAGS=-j32 python3 scripts/build-iphone-linux.py ../deps ../full-b -j 48`。依赖版本见[源码检查记录](iphone-check.md)。

| 核对项 | 实测结果 |
| --- | --- |
| 候选配置 | iPhone18,2，24B156，目标三元组 `arm64e-apple-ios27.2` |
| 源码内核 | XNU 12377.121.6，Darwin 25.5.0，103 个补丁 |
| 组件 | K70U ArmCpu 和 ArmDTPlatform（`8491e98`）均通过 `-Werror` 编译和目标文件架构检查 |
| 页大小 | 解析值 4096，构建标志文件为 0，`startup.o.json` 和 `start.o.json` 均未启用 16 KiB 宏 |
| 最终链接 | `link.filelist` 有 1067 行，`nm -u` 无输出，可见 ArmCpu 的 prepareGic、startSecondary 和 startCPU 符号 |
| `kernel/kernel.macho` | 23,760,648 字节，arm64e MH_EXECUTE，NOUNDEFS 和 PIE，27 条加载命令，18 个段，含链式修正表 |
| SHA-256 | `104791f0e8298391a9d78870b59aa843572167153f606b190a8c35f3a1993347` |

哈希用于识别本次输出。此前增量构建为 23,752,800 字节。两次构建的路径、时间戳和代码段均有差异，尚未实现逐字节复现。最终链接仍有两个搜索路径警告，涉及临时 SDK 的内核库目录和系统 Frameworks 目录。

编译器通过了运行时空指针读写的代码生成检查和 C/C++ 聚合初始化与复制检查。静态认证空指针初始化仍为 `UNQUALIFIED`，硬件指针认证和内核运行时自检均未验证。接下来需独立核对预链接接口和 UEFI 保留内存布局。请勿将这个文件写入分区。

The clean build links a native arm64e XNU executable for the iPhone profile. The digest identifies this specific run. System prelink, hardware pointer authentication, UEFI handoff and device boot remain unverified.

## 环境与依赖

使用独立的 Ubuntu 24.04 x86_64 构建环境、Python 3.12 和 Git。先按[源码检查](iphone-check.md)准备 `../deps/core`、`../deps/soc` 和 `../deps/diting`。这些依赖请使用完整文件的固定版本检出。内核入口自行下载公开 XNU 源码，可以省略该文档中的裸仓库下载。

下列第一条命令会安装主机软件包、编译工具并在 `/usr/bin` 下安装工具。请在专用构建环境运行。第二条命令编译具备四参数 `__ptrauth` 支持的 Clang，使用固定版本的 [diting 工具链项目](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/scripts/build-diting-ios27-toolchain.py)。示例采用 8 个并行任务，可按内存和 CPU 调整。

```sh
sudo python3 ../deps/core/scripts/linux/setup-toolchain.py -j 8
python3 ../deps/diting/scripts/build-diting-ios27-toolchain.py --unixnu ../deps/core --out ../armtool --jobs 8
export UNIXNU_TOOLCHAIN="$(realpath ../armtool/toolchain)"
python3 scripts/build-iphone-linux.py ../deps ../build-k70u -j 8
```

Ubuntu 24.04 精简镜像复用编译好的工具链时也要安装主机依赖。F36 实测额外需要 cmake、unifdef 和提供 /bin/csh 的 tcsh。缺少 csh 时 XNU 会报告 SETUP/config/doconf 文件不存在。使用专用 Clang 的 llvm/bin/clang 可执行文件作为上游 shims 函数第三个参数。仅复制 CommandLineTools 目录不能恢复 /usr/bin 中的 xcrun 等工具。

```sh
sudo apt-get install cmake unifdef tcsh
MAKEFLAGS=-j28 python3 scripts/build-iphone-linux.py ../deps ../build-f36 --verified-media ../anchor.bin -j 30
```

F36 编译只需要介质签名身份的 395 字节公开锚点。可用 kits/VerifiedRoot/tools/manifest.py 的 public_anchor 从公钥生成。云端无需私钥、系统卷或签名包。内核编译记录见 kernel-bootstrap.log，最终归档和链接见 kernel.log。

只想检查配置时，准备好三个 Git 仓库后可直接执行以下命令，无需安装专用工具链。每次运行使用一个新目录。

```sh
python3 scripts/build-iphone-linux.py ../deps ../check-k70u --prepare-only
```

## F44 限时采样

仅供这台已验证可回退 A 的实验机。默认构建不启用主动复位。以下命令需要现有公开锚点、已固定的工具链以及 mkapfs 和 apfsck。

```sh
python3 scripts/build-iphone-linux.py ../deps ../build-f44-pilot \
  --trust-media ../anchor.bin --audit-crypto source --ram-var --fast-reset -j 32
```

- 该开关只适用于上述组合。沿用机内策略，原生内核仍需在本机严格预链接、打包和验签。只用本机签名的 `boot_b` 实验镜像，保留可启动的 Android A。
- 在校验 GPT 后，仅用 READ(10) 读取首个 misc 扇区中的槽位元数据。需 CRC 正确、A 已成功、B 优先级更高且未确认。剩 4 或 5 次时才允许首轮主动复位。LK 负责计数，实验代码没有槽位写入路径。
- 首轮遇到 panic、当前非影子 PID 1 退出或达到采样终点时（默认第 8,192 次及以后选中的系统调用返回），冻结采样与续期，校验整段 pmsg 并追加 16 字节校验行。F44m 使用 [PSCI SYSTEM_RESET](https://android.googlesource.com/kernel/common/+/refs/heads/android-mainline/drivers/firmware/psci/psci.c)，若调用返回则继续由现有硬件看门狗兜底。看门狗模式、时长和非复位寄存器均不改动。
- 重试在第一次写日志之前检查保留内容。一旦发现已有 F44 起点，本轮停止写日志。仅当结尾校验通过且 B 剩余次数低于首轮时才可跳过采样。没有申请额外保留页，也没有向 pstore 的日志区外写入标记。
- 回到 Android A 后，在仓库外保存 pmsg，使用 `python scripts/entry/boot_trace.py PMSG` 核对单一起点、SLOT 和 `RESET remaining=5 crc=ok trailing=0`。校验行不能单独证明复位耗时。需同时复查 A 成功、B 剩余次数归零和厂商启动时间。去掉 `--fast-reset` 可继续采集超过目标的日志。

### F44n 进程与服务快照

在上面的命令中追加 `--graphics-seconds 25`，允许范围为 5 到 30 秒。PID 1 第 4,096 次调用时分配延时回调。成功时以定时窗口替代 8,192 次终点，分配失败时回到默认终点。首次快照安排在第 2 秒，以后间隔最多 5 秒。时间为累计请求延时，调度或遍历可能使实际间隔更长。panic 和 PID 1 退出仍会提前结束。

- `WINDOW` 的 state 0、1、2 分别表示开始、到期、分配失败。`CENSUS` 统计当前进程与 xpcproxy，只展开最多三个代理样本。`LIVE` 记录首个枚举线程的状态及等待提示，线程总数 65535 表示无法取样。没有采样到某进程不能证明它从未启动。
- `APPCALL` 汇总 PID 小于 512 的指定进程的 BSD 调用，跨线程覆盖，未观察到同步返回时保留 0xffffffff。`APPERROR` 保留最近一次非零值。两者均不能单独定位阻塞调用。结合 `SPAWN`、`EXEC`、`CHILD` 和本地 `var_input.py --inspect --spawns PMSG` 解析的程序路径核对。
- `REGISTRY` 记录可见的类及枚举规模。`SERVICES` 仅对有效且非空的匹配集报告缺失。类已载入、服务已匹配和用户客户端可用是三个独立条件。使用同一版本的 `boot_trace.py` 解码。

### F44o 单帧显示检查

仅在这台 N12 36 实验机上给 F44n 追加 `--boot-frame`。使用同一套源码构建时选择的 XNU 自带 `pexpert/AppleBoot.h`。编译前无需复制图像。默认构建不开启此功能。

1. 在 Android A 回读实时 FDT，确认 `/chosen/atag,videolfb` 指定 `n12_36_02_0b_dsc_cmd_lcm_drv`、帧缓冲独立保留范围为 `[0xfd91f000, 0xfffff000)`，显示同步组、DSI0、叠加层寄存器页与 [b1720a](archive/rothko-lab-f01-f26.md#b1720a-刷新后的控制器状态) 一致。此项由上机前的主机检查完成。
2. F44o、F44p 在首次服务快照检查控制台。F44q 在存储校验后、发布卷前（DISPLAY 1）及首次服务快照（DISPLAY 2）分别检查，最多绘制一次。只允许 1220 × 2712、32 位、行距 4992、无旋转或偏移的首层。逐页核对地址，只在继承的同步组 0、寄存器组掩码 7、对应图层与 DSI 状态检查通过后写帧。F44o 至 F44q 还要求忙位为 0。从 F44q 起还要求单元 0 的次层为 `0xfe612000`，行距 4880，尺寸与格式同首层，逐页核对后按有效像素逐行复制。提交前重新检查，沿用已有时钟、路由和显示模式。
3. 解码时依次检查 `GOP`、`SCANOUT`、`FBMAP`、`FBPAGE`（仅映射不符时出现）和 `PANEL`。后者的 ink 和 readback 分别是绘制与读回的非黑像素数。pulse 为 0 表示没有提交，1 表示未观测到忙位上升，2 表示仅上升，3 表示看到忙位升起后回落。F44p 及以后的 DSIMODE 记录初始忙位，CHECKFB 给出等待轮询次数及是否通过。F44q 的 DSIEND 记录最终忙位与耗时计数，MIRROR 记录次层的复制和回读。以现场观察确认屏幕内容。单帧结果不能证明移动帧缓冲服务、用户态合成或 HID 事件已经可用。

在主机上运行 `clang++ -std=c++17 drivers/RothkoRamMedia/Test/test_panel.cpp -o /tmp/test_panel && /tmp/test_panel` 可检查模拟寄存器和帧缓冲边界。

### F44r 交接状态和命令触发

沿用 `--boot-frame`。先读 Android A 的 FDT，确认 MT6989 的 MMSYS0、MMSYS1、OVLSYS0 和 SPM 页分别在 `0x14000000`、`0x14200000`、`0x14400000`、`0x1c001000`。仅当实际机器和面板均匹配时使用。未启用单帧开关的构建不编入物理入口读数。

- `DSISNAP` 0 是首个 CPU 设置低异常向量后、MMU 开启前继承的状态。检查首层基址和内核数据标记，结果保存在已初始化内核数据中，首轮通过槽位检查后再写入日志。该位置晚于固件停止定时刷新，无法测量最后一次固件写入当拍的状态。1 和 2 分别为卷发布前、首次用户空间服务快照。3 或 4 为对应阶段唯一一次绘制尝试后的回读。
- `DSISTART`、`DSICON`、`DSICMD`、`DSIFSM` 记录触发、中断、模式、收发、命令及状态字段。`MODE_CTRL[1:0]=0` 表示 CMD_MODE。`TXRX[9]` 是外部 TE 使能，不能单凭该位推断正在等待 TE。OVLDMA 与 OVLDMAB 分别含首层和次层的 RDMA 控制值。DISPCG、DSICG、OVLCG、DISPPWR 和 DISPPWRB 是时钟及电源域寄存器原值。
- [Silicium-Rothko 966c370 的 PushFrame](https://github.com/ChallengeThePeak/Silicium-Rothko/blob/966c370097752f48c89a81fddd03138c43918fe6/Platforms/Xiaomi/rothkoPkg/Drivers/RothkoDisplayDxe/RothkoDisplayDxe.c#L699-L724) 记载多帧后高位可能常驻。[原板级命令路径](https://github.com/woaphone/UniXNU-rothko/blob/d5808a2aec900ff9b99c027e96f375a3bf120bf8/patches/xnu/0008-rothko-push-console-frames-to-the-command-mode-DSI-p.patch#L190-L216)、[MT6989 厂商驱动](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/gpu/drm/mediatek/mediatek_v2/mtk_dsi.c#L2580-L2595) 和 [Linux 主线](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/mediatek/mtk_dsi.c#L594-L609) 均采用 START 先 0 后 1。[Linux 的中断处理](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/mediatek/mtk_dsi.c#L645-L665) 有独立的接收确认和清状态流程，本实验不接管中断。时钟与域偏移参照 [MT6989 时钟检查表](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/clk/mediatek/clkchk-mt6989.c#L1682-L1770)。
- F44r 检查命令模式、控制器已启用、无复位或睡眠、继承的同步组与两个图层。如果忙位持续高，须经过 50 ms 且 START、CON、MODE_CTRL 的前后读数一致才可尝试一次固件同序提交。不写 INTSTA、RACK、TE、OVL 配置、时钟或电源域。新增 pulse 4 表示起始已忙且后来见低，5 表示起始已忙且未见低。两者都不足以证明出现可见画面。用 `python drivers/RothkoRamMedia/Test/test_handoff.py` 检查两套采样地址和解码字段。

### F44s 控制器使能

[固件 RELEASE 配置](https://github.com/ChallengeThePeak/Silicium-Rothko/blob/966c370097752f48c89a81fddd03138c43918fe6/Silicon/Silicium/SiliciumPkg/SiliciumPkg.dsc.inc#L163-L171) 使用空调试库和空串口库。切换 DEBUG 会改用帧缓冲串口。两者都不会自动把最后一次刷新写入 pmsg。保留原 FD 的物理入口采样不包含固件内部时间戳。

F44s 对照 [MTK 的使能函数](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/gpu/drm/mediatek/mediatek_v2/mtk_dsi.c#L1156-L1167)。仅在阶段 1、控制器关闭且匹配 F44r 交接特征、两层地址和 RDMA 状态均通过时，尝试 `START=0` 并回读。确认控制寄存器仍为 0 后仅置 DSI_EN。DSIEN 的 step 0 表示前置条件变化，1 表示停止后回读不符，2 表示使能回读不符，3 表示回读通过。阶段 5 为操作后采样。未完成回读不得继续绘制。保持命令队列、PHY、TE、中断、DSC、时钟与电源域不变。

### F44t 板级刷新路径

F44s 的 DSI_EN 写入没有读回，F44t 移除该写入。`FRAMEPATH firmware=1` 只在阶段 1、物理入口和已映射的交接特征匹配、忙位经过有界等待、两个 RDMA 均为 1 且双层几何和地址检查通过时出现。回读像素满足条件后再次检查，按 966c370 对应同步组的三个使能位、START 0、START 1 的顺序提交一次。仍不修改中断、模式、TE、PHY 或时钟。历史 F44s 的 DSIEN 字段继续可解码。PANEL 的 pulse 4 或 5 必须结合阶段 3 寄存器与现场观察解释。

### F44u 图形进程的 IOKit 请求

沿用 F44t 的单帧路径，将 `--graphics-seconds` 调到 30。启用限时采样时，补丁 0014 在 IOKit 用户接口返回路径上记录 SpringBoard、backboardd 和 WindowServer 的有限事件。每个角色最多 128 条查询、订阅和打开记录，另有 48 条方法记录。未识别的类只输出 `other`。不保存字典内容、端口、参数缓冲区或指针。

- `IOFIND` 记录单项匹配结果。`IOITER` 只表明是否取得迭代器，不遍历结果。`IONOTIFY` 只说明订阅是否已注册。
- `IOOPEN` 记录到达正常返回路径的连接类型和返回码。参数校验等提前返回不在其中。`IOMETHOD` 记录用户客户端的选择器和分派阶段返回码，后续复制结果仍可能失败。
- 目标名称仅按顶层 IOProviderClass、缺少该字符串时的 IONameMatch 或对象的元类归类。服务枚举仍由 `REGISTRY` 和 `SERVICES` 单独记录。打开 IOSurface 不能证明已向显示设备提交帧。

### F44v 显示发现和用户态断点

回到 `--graphics-seconds 25`。0015 在 SpringBoard 或 backboardd 进入 EL0 断点处理时记录 APPTRAP 和 APPESR，不读取用户缓冲区。若当前进程以 SIGTRAP 进入退出路径，使用 XNU backtrace_user 单独取至多 16 个返回地址。APPSTACK 的 error 与 APPFRAME 一起解读。共享缓存地址需结合该轮 SLIDE 和本机 24B156 文件定位。断点、调用栈和进程退出是不同阶段。

IOPATH 表明路径查询是否返回对象，IOCHILD 只说明子项迭代器是否创建，IOPROP 只检查直接属性读取结果（兼容回退前）。每个图形角色最多记录 96 次预设名称的发现事件。忽略其余路径，不输出属性值或原始地址到公开报告。

### F44w 内屏描述

使用 F44v 的严格预链接产物，在 fileset_volume.py 的 `--f44 --ram-var LAYOUT --window-mib 384` 后追加 `--display-node`。默认关闭。该选项只在原始 arm-io 子树仅有 GIC 时追加一个 disp0，属性为 `device_type=display-subsystem`、`compatible=xiaomi,rothko-display`。不提供 Apple DCP 兼容名、寄存器、时钟、中断或内存映射。回读全部节点，要求新增描述以外的内容一致，最终大小不得超过 16 KiB。该节点本身不会发布 IOMobileFramebuffer。

### F44x 原生移动帧缓冲与临时 Data 状态

在 F44t 参数上使用 `--trust-media ANCHOR --audit-crypto source --ram-var --fast-reset --graphics-seconds 25 --boot-frame --mobile-display`。不加 F44w 的静态节点。限定 iOS 27.2.1 24B156。构建器从固定的 [diting 54b7cd5](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/scripts/build-diting-ios27-drivers.py#L229-L398) 取布局清单和生成器。检查 0x1de0 字节父类与 379 个槽。参照 [diting 显示探测](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/drivers/DitingLegacyDisplayProbe27.cpp#L335-L459) 发布服务，保留板级 F44t 提交路径。

- 加载 IOSurface 并等待 IOSurfaceRoot。检查 IOMobileGraphicsFamily 的 IOMobileFramebufferLegacy 元类与实例大小。子类 NativeLegacyDisplay 必须同时匹配 IOMobileFramebuffer。IOService 提供者 NativeGOPFramebuffer 在 arm-io 下以 gop-display 发布 device_type=display-subsystem、dot-pitch=446、dot-pitch-float 约 445.614。IOMFBNumLayers 中 MaxNumLayers 为 1。默认 IOSurface 为 1220×2712、BGRA、每行 4992 字节。这些是本次实验的输入，尚未逐一证明为必要条件。
- 保留原生 `IOReturn newUserClient(task_t, void *, UInt32, IOUserClient **)`。覆写槽 313 的 `bool validateSwap(const OriginalLegacySwapRequest *)` 与槽 307 的 `void kickSwapQueue()`。仅处理单层无变换全屏且几何、像素格式和内存范围校验通过的请求。只读映射 IOSurface，逐行复制并镜像到两个缓冲，复核面板状态后提交，再从原生队列取出并调用槽 312 的 `completeCurrentSwap()`。不提供 GPU 加速或独立垂直同步时钟。
- MOBILE 1 是 AppleKeyStore 启动，3 至 7 检查 IOSurface、元类、实例、父节点和 probe，8 至 12 记录尺寸、默认表面、发布、供电和启动结果。另查 SERVICES 匹配、MCLIENT 打开、MSWAP 请求、MCOMMIT 序号与非黑像素数及硬件触发结果。MOBILE 14 代表调用了完成方法。开机图不计入换帧，触发也不能证明屏幕内容。各类别限 48 条。
- 复用 AppleKeyStoreState 的 AppleKeyStore 和原有用户客户端。实验室临时 Data 完成目录和用户记录初始化后才允许打开。F45m 及以前要求 `RAMVAR 8/0/31`，F45n 至 F46a 要求 `RAMVAR 8/0/32`。F46b 换用 VAR2 后旧检查导致拒绝打开，F46d 对应改为 `RAMVAR 8/0/197`。AKSSTATE 1 拒绝，2 打开，3 记录选择器和返回值。只提供 0、7、14、17、35 的握手及空白临时系统状态，锁状态取 0。KeyOperationsAvailable 为 false。不提供密钥、口令和持久化操作。未改 AUTH 或所有者信任。

主机用 `python drivers/RothkoRamMedia/Test/test_mobile.py DITING zig cc`、`test_trace.py zig cc`、`python3 drivers/NativeKeyStoreEvents/test_closed_boundary.py`。已准备的内核树中另跑 `UNIXNU_XNU_ARCH=arm64e UNIXNU_IOS_VERSION=27.2 CCC_OVERRIDE_OPTIONS=+-Wno-error=missing-designated-field-initializers python3 scripts/build-arm-driver.py AppleKeyStoreState`。Clang 24 的 XNU 分配器宏缺字段告警与集成构建同级处理。

### F44y 图形进程发送等待

在 F44x 的 `--mobile-display` 上使用 `--graphics-seconds 55`。仅在首次 B 启动剩余 5 次、WDT 模式和长度仍为 125/51200、窗口大于 30 秒时，将第 81 个缓存分卷后由 launchd 进展触发的续期上限从 3 次调整到 7 次，总时限从 45 秒调整到 85 秒。仍至少间隔 10 秒，采样定时器不续期。不改硬件超时设置。时限取决于进程调度，不能保证拿到尾标。

0016 在发送队列满且即将等待时，从持锁的端口提取接收进程 PID。仅对已由 BSD 入口识别的三个图形角色，每 PID 原子覆盖一条记录，下次进程枚举时才输出 MSEND。不收集端口名或消息正文。receiver 65535 表示未知或超过范围，队列深度和限制各在 255 饱和。seconds 对应读取快照时刻。消息编号为无符号 32 位。这个事件可能已经解除，需要和 LIVE 的线程数及等待提示一起看。AKSPID 记录打开时的进程，event 1 拒绝、2 成功。AKSSTATE 3 仍只报告选择器与结果。

### F44z 刷新通知

沿用 F44y 构建参数。参考 [NativeMobileDisplay](../drivers/NativeMobileDisplay/NativeLegacyDisplay.cpp) 的工作循环定时器，使用 [24B156 清单](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/configs/legacy-display-24B156.json) 的 `vsync_clients` 偏移 6840 和原生通知函数。保留原有 family 刷新属性。按 60 Hz 安排软件通知，不代表物理面板 VSYNC 中断或实际帧率。

- MREFRESH 0 记录定时器周期（Mach 时间单位）和初次调度结果。1 是空闲检查，detail 是供电请求状态。空闲时每 250 ms 检查一次，每 16 次抽样一条。2 是从队列触发的定时，3 是调用通知函数后累计次数与目标频率，4 是续排失败。只有上电且存在订阅者才通知，错过截止时间时重新排期。
- MKICK 分别记录订阅、待处理请求和供电状态。独立检查 MSWAP 和 MCOMMIT。即使 MKICK 进入多次也可能没有提交。给 IOFIND 和 IOOPEN 等的名称表追加 NativeLegacyDisplay 和 AppleKeyStoreUserClient，不改变旧编号。

### F45a 显示调用与信号量等待栈

继续使用 F44z 的参数和 F44 格式。补丁 0017 在 backboardd 首次调用原生移动显示用户客户端后，采样当前线程进入 BSD 334、Mach 36 和 37 的用户栈，另在该客户的 15、72、74、79 返回时采样。MSTACK 的 site 为系统调用号、Mach 陷阱编号或 1000 加显示选择器。MFRAME 以 sample 和 index 关联。每个样本最多 16 帧，BSD 与 Mach 等待分别只取第 1、2、4 至 128 次中的二次幂序号。显示方法最多 6 个样本，总计最多 374 条。APPTRAP 和 APPSTACK 另计。

用当轮 SLIDE 和本机 24B156 缓存核对所属镜像。只发布脱敏的模块及相对位置。调用入口的栈反映当前调用者，不能证明长时间睡眠，也不能代表进程内其他线程。未采集 IPC 消息或用户缓冲区内容。

### F45b 软件合成发现路径

F45a 的线程已从 IOServiceGetMatchingServices 返回，空枚举后在 QuartzCore 调用 usleep。等待来自用户态轮询。没有证据指向 IOServiceWaitQuiet。首轮保留 55 秒窗口，在 F45a 参数上加 `--cpu-compositor`。未选择时不编译此服务。

| 核对对象 | 可复用的部分及边界 |
|---|---|
| [UniXNU 988d8aff](https://github.com/UniXNU/UniXNU/blob/988d8affbe863b62a4101cef5164b8acfd1e555e/scripts/build-arm-driver.py#L17-L49) | NativeOfflineAccelerator 是辅助编译目标。[diting 中的离线实现](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/drivers/AdrenoMetal/NativeOfflineAccelerator.cpp) 只验证生命周期，没有发布服务。 |
| [diting 24B156](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/drivers/DitingAdreno/DitingAdrenoAccelerator.cpp#L25-L70) | 加载原生 IOGPUFamily，校验 IOAcceleratorES 父类。其 Adreno 730 后端有真实 Metal 插件。K70U 只复用 [ABI 清单](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/configs/diting-iogpu-24B156.json) 和构造、析构、元类绑定生成器。 |
| [YukinoXNU 03d8b58](https://github.com/Yukino-XNU/YukinoXNU/blob/03d8b58faea76a81ae85382e0aea0fddc2e0a37a/application/xnu/kernel_framebuffer.cpp#L26-L55) | CPU 合成，SwapEnd 后把 IOSurface 层复制到继承的面板缓冲。其 0x46c 请求结构不适用于本机的原生 24B156 队列。该文件没有给出解决 IOAcceleratorES 轮询的实现。 |
| [hakios 63fc2b4](https://github.com/oosexgang/hakios-xnu-kernel/blob/63fc2b4633bac3af8e57dadab9f5a8d4cb940438/xnu/files/iokit/Kernel/MiniIOMobileFramebuffer.cpp#L1998-L2035) | 默认发布 IOAcceleratorES，省略 Metal 和 OpenGL ES 驱动属性，让 CoreAnimation 继续软件渲染。本次验证这一发现行为在 24B156 是否成立。 |

只在显示启动成功后，单独延迟注册 RothkoCPUDisplay 子类。没有 GPU 寄存器访问、Metal/GL 插件名或 GPU 用户客户端。CPUDISP 1 记录框架加载结果和父类字节数，2 为元类注册结果，3 为 attach/start，4 为按基类查找及对象身份核对。IOITER 仅报告迭代器是否创建，不能证明取得了对象。通过重复枚举、等待栈及后续新调用判断是否前进。MSWAP 为请求校验，MCOMMIT 记录面板触发，MOBILE 14 代表执行了完成方法。开机图和定时通知均不计入换帧。

### F45c 区分查询与提交

在 F45b 的参数上改用 `--graphics-seconds 80`。仅 `--cpu-compositor` 支持超过 55 秒的窗口。首轮且快速复位条件满足时，最后一个缓存分卷头之后的进度续期上限由 7 次提高到 10 次，限时 115 秒。仍要求 PID 1 有进展，保持原硬件超时。

24B156 本轮选择器 82 的调用方是 IOMobileFramebufferGetProtectionOptions。F45b 的 48 条方法记录没有覆盖后续调用。本轮按选择器分别采样 backboardd 的 MFBOP、MSURFOP，保留首个错误，另对 82、5、4 采集有限调用栈。原生显示框架在注册前设置刷新属性，MOBILE 16 分别报告调用结果和 IOMFBDisplayRefresh 是否存在。MLAYER 和 MDIMS 只记录被拒请求的掩码和尺寸。不能凭一次查询或属性命中推断已产生合成帧。

### F45d 核对 IOSurface 初始化

沿用 F45c 参数。24B156 的 IOSurface +0x4fec 经 IOConnectCallMethod 选择器 13 请求 40 字节输出。成功后还要求偏移 34 的 16 位字段等于 1。MSABI 只在 backboardd 同步调用成功、使用内核内联回复时报告长度及该检查是否通过，不改返回值。匹配初始化响应也不能证明已分配 IOSurface。

MSTACK site 1201 对应 AGXAccelerator 查找，1213 对应 IOSurfaceRootUserClient 初始化，1200 对应方法 0，1004、1005、1082 为移动显示调用。各保留两份。F45c 对照中 52 至 77 秒每 5 秒约新增 600 次 BSD 调用，多次采到 madvise。第 4 次保护选项查询后，对该进程的 madvise（75）保留六份稀疏栈以确认来源，不能凭快照把它直接归给渲染线程。总计仍最多 22 份。

### F45e 首次分配前的更新状态

沿用 F45d 的 80 秒参数。24B156 的两处 AGX 查找在失败后各自有返回路径。第一处位于 CADeviceInfo 的对齐初始化。四次 madvise 经过 QuartzCore 的更新函数（+0x2e004 到 +0x33670），其中 +0x32154 在释放前一次更新的数据后。单凭这些调用无法判断有没有可画内容。

- MRENDER 仅针对当前 backboardd 线程。把四处返回地址与本机 24B156 的位置及同一个缓存偏移相核对，复核栈记录后读取三个定长整数。+0x2e030 与 +0x2e048 的栈布局给出 0x5430 的差值。status 是局部 +0x130 的低字节，entries 为 +0x1a8 的列表计数，updated 为 +0x11c 的标志。后两者都不能当成帧数。任何位置不匹配、超界或读取失败均跳过。不跟随帧中的对象指针。
- MSLIMIT 来自 F45d 已验证的 IOSurface 同步内联回复。按 24B156 IOSurfaceClientGetPropertyMaximum 中的键名和字段顺序，+8 为每行字节数上限，+16 为宽度上限，+24 为高度上限。与 1220 × 2712 的 BGRA 最低需求比较。上限符合不能代替实际分配证据。

### F45f 固定显示模式

F45e 的 0xf7 路径包含更新前的模式判断。参考 [hakios 的面板模式字典](https://github.com/oosexgang/hakios-xnu-kernel/blob/63fc2b4633bac3af8e57dadab9f5a8d4cb940438/xnu/files/iokit/Kernel/MiniIOMobileFramebuffer.cpp#L470-L560) 和 [diting 的请求和供电状态](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/scripts/build-diting-ios27-drivers.py#L780-L789)。24B156 客户端的 RequestPowerChange 通过分派偏移 0xcd0 调用 +0x67d0，对应选择器 12。79 是另一条分块查询路径。

仅在 CPU 模式且两个属性都缺失时，为已有的单层扫描缓冲发布 1220 × 2712、60 Hz（16.16）、8 位 RGB。两轴 Total 取逻辑像素数，未测量物理消隐或改动 DSI0。MOBILE 17 的两列为发布前后掩码，1 表示 TimingElements，2 表示 ColorElements。18 的第二列为状态请求返回码，第三列的低两位是 requested，接下来两位是 powered，值 2 表示跳过。MBLOCK 分别记录 12 和 79 的首个小整数参数及原始返回码。模式发布、模式被选中及实际提交要分开验证。

### F45g 显示电源回调和更新标志

F45f 的 RequestPowerChange(1) 成功只证明用户客户端请求已返回。参照[仓库的 NativeMobileDisplay 电源管理流程](../drivers/NativeMobileDisplay/NativeLegacyDisplay.cpp#L515-L548)，仅在 CPU 合成实验中，为已就绪的固件扫描缓冲注册两个逻辑状态。状态 1 仅声明 kIOPMDeviceUsable，无物理供电能力或父级供电要求。沿用 24B156 原生 setPowerState，保留其返回值。MOBILE 19 的 detail 为 0 表示初始化失败、1 表示已尝试注册、2 表示复用已有 PM。20 是请求状态 1，21 是回调返回，detail 为状态编号。注册或请求失败会撤销本次创建的 PM，保留 F45f 的显示路径。

在本机 24B156 的 QuartzCore 中，+0x2f98c 的虚调用返回 0 或 +0x2f9bc 返回真都会转入 +0x30024，后续判断可写入 0xf7。第二处调用传入栈帧内偏移 0x520 的对象。对应实现 +0x74d80 在显示标志满足条件时，测试该对象偏移 0x140 的字与 0x0a 的交集，并结合显示器保存的状态做判断。

沿用 F45e 四个返回地址和当前帧检查，仅在清理时读取一个额外字节，MUPDATE 只输出同一采样号和第 1、3 位，最低位编号 0。最多八条。不追踪对象指针，不改写用户态。该样本晚于分支，不能直接还原当时的全部显示状态，两个位也不能直接当作已提交的场景数量。

#### F45g 追加 SwapWait 关联采样

上机前改用 `a79be6e`。24B156 未滑动地址 0x1881503d0 跳到 0x22cda3298，即 IOMobileFramebuffer +0x1298 的 IOMobileFramebufferSwapWait。经 +0xc60 的分派槽、+0x6bcc 和后端表 +0x20。不要与 SwapWaitWithTimeout 的 +0xc68 混淆。+0x12b4 将两个参数按 32 位零扩展，第三个标量置零，+0x12fc 调用 IOConnectCallScalarMethod，选择器 6，三个输入，无标量输出。

在 UserClient 返回后，仅对 backboardd 的 IOMobileFramebufferUserClient 选择器 6 记录调用栈（site 1006）。仅当有三个输入且首尾为零时记录 MWAIT 的中间参数低 32 位和原始返回值。调用栈中的 IOMobileFramebuffer +0x1300、QuartzCore +0x2df28、+0x37c6c、+0x2f990 可用于确认调用者。

MPOWER 受相同的帧边界与返回地址校验约束。waiting=1 在上述 QuartzCore 调用栈内，驱动已经返回，用户态尚未执行 +0x37cd4 的写入。waiting=0 与 MRENDER 同号，对应清理阶段。+0x2e0a8 加载的显示对象由 +0x2e144 保存在帧偏移 0x70，仅接受同一滑移下与实测保护查询槽匹配的五张显示虚表。只读当前进程的 state[0..5]、+0x2c3、+0x75e0 和完整 64 位更新标志，最多八条，不记录对象地址。读数跨多个字段，不保证原子性。

CARenderUpdateGetFlags 在 +0x2bbaf8 从更新对象 +0x140 读取标志并转换位序。CARenderUpdateAddContext 和 AddContext3 均进入 +0x5eaf0，其 +0x5f964 和 +0x5f9a4 可分别写入内部第 1、3 位。栈上原始位序与导出接口的返回值不能直接混用。

### F45h 隔离逻辑显示 PM

`7f04779` 在 F45g 的基础上仅移除 NativeLegacyDisplay 的逻辑 PM 注册、状态请求、回调及清理，使该文件与 F45f（`b357a78`）逐字节相同。保留 `a79be6e` 的只读采样，沿用 80 秒窗口和同一组构建参数。执行下列命令可检查对照组的边界。

```sh
git diff --exit-code b357a78 7f04779 -- drivers/RothkoRamMedia/NativeLegacyDisplay.cpp
git diff --exit-code a79be6e 7f04779 -- drivers/RothkoRamMedia/BootTrace.cpp patches/xnu/ios27/0017-display-wait.patch scripts/entry/boot_trace.py
```

判读时先核对 site 1006 对应的返回地址，再检查 MWAIT 及前后 MPOWER。waiting=1 时的 s4 仍可能为 0。只有后续清理阶段的读数才能表明此次调用之后的状态。若没有匹配采样，保留未知，不改写选择器结果。

### F45i 跟踪合成上下文

沿用 F45h 构建参数和显示驱动。在 backboardd 的 82 号查询第 1、2、64、512、1024、1536、2048 次，检查两个镜像的调用位置、栈帧、虚表及 24B156 的五处指令。仅在开发模式、硬件支持至少三个执行断点且该线程未设置调试状态时，使用原生 ARM_DEBUG_STATE64 接口。每次最多取 12 个上下文样本和一次判断样本。移动当前断点后恢复原 PC，不改用户指令、显示返回值或电源请求。线程调试事件可能影响时序。未命中也不能推断没有场景。

| 记录 | 解读 |
|---|---|
| MARM | 1 表示开发模式、硬件数量或调试占用检查未通过，2 为指令不符，3 为设置返回值，4 和 5 为运行时校验失败。 |
| MCTX | 同一 query、hit 关联 MWORDS 和 MSEED。context 来自 +0x10。source=1 读取 +0xec 的 PID，2 对应本地上下文取当前 PID，0 代表未知。root 只报告根图层 ID 是否非零。 |
| MSEED | +0x28、+0x2c 为提交和变更种子。byte761d 从显示对象读，flags5f2 从更新对象读。种子不能直接当作绘制次数。 |
| MWORDS | sp170 与 spf0 均保留 64 位。+0x5eb40 处栈字段尚未准备，跳过。+0x5f1ac、+0x5f1b0 分别在遍历前后，+0x5f948 在最终汇总前。 |
| MGATE | 在 +0x74d80 入口读更新标志与两个字节。 |
| MLIST | 在 F45h 清理栈取更新对象 +0x360 的 AddContext 入口计数以及 +0x350、+0x354 的两项 PrepareLayer 计数。 |

本机 24B156 的 +0x5f1ac 对应指令字 0x97ff6740，直接目标为 +0x38eac。其 x3 指向 sp+0x110，sp+0x170 位于该区域内。+0x5ec84 将 sp+0xf0 初始化为零，+0x5ec94 至 +0x5efd8 中多条路径写 8。+0x5f198 将其按值装入 x4、x5。之后 +0x5f630 才将 sp+0xf0 的地址传给 +0x51394，后者保存 x4 并在 +0x52b08、+0x5cfac 有合并写回路径。

+0x34334 和 +0x3445c 操作的是 x21+0x61d。+0x33b90 保存第四个参数，+0x33f14 将它恢复到 x21，同一对象 +0x60 指向显示对象。不能单凭低位偏移将这两个写入归给显示对象 +0x761d。+0x74da4 明确以显示对象 +0x7000 为基址读取 +0x61d。

### F45i2 分支和接收等待对照

沿用 F45i 七个采样周期及三个线程断点。额外核对六条指令，每周期最多 16 次上下文采样。+0x5f948 在命中后暂时撤下，下一次 +0x5eb40 重新启用。根据寄存器选择下一个采样地址，不修改寄存器、条件或分支。分析时先按 query 和 hit 排序，再按 context 分组。

- 在 +0x5f548，x26 为零才会经过 +0x5f550。此处 x8 取自 x22+0x20，若为零则跳到 +0x5fabc，不执行最终合并。
- 从 +0x5f8c8 到 +0x5f8f4 必须满足 x26 非空、两项有符号尺寸的较小值不大于零、update+0x5f0 的 bit 1 和 update+0x143 的 bit 4 均清零。若 x22+0x1a 的 bit 6 也清零，直接跳到 +0x5fb80。只在观察到这个分支和目的地址时用此结论。
- MSBWAIT 仅在 SpringBoard 最先进入 BSD 系统调用的线程与普查首线程相同、且首线程处于 Mach 接收等待时输出。receive 为该线程带接收选项的调用序号，最多 4096 次，options 仅保留收发低两位。MSBFRAME 按序号去重，最多 24 帧。记录最近一次接收入口，不读取端口名或消息正文。重复的序号不能证明服务身份。
- 仅新增 /Applications/Setup.app/Setup 的精确路径散列。缺少事件不能排除采样窗口外启动。

### F45j 追踪 lsd 退出

在 F45i2 相同参数下，仅对进程名恰为 lsd 的实例采样。0018 补丁在 XNU 确认退出原因、释放进程锁之后读 os_reason。信号和文件查询路径只更新内存记录，未改变权限、返回值和信号处理。历史按 PID 分开，最多 16 个 PID。用户栈只在退出者是当前进程时采集，最多 12 帧。

| 记录 | 解读 |
|---|---|
| LSEXIT、LSFLAGS、LSMEM | 完整 namespace、64 位 code、原始 CS 标志、CS_VALID、CS_ENTITLEMENTS_VALIDATED、CS_KILLED、内存状态与 jetsam_flags。namespace 1 是 jetsam，2 是信号，3 是代码签名。单个 CS 位不能证明全部权限齐全。 |
| LSSEND | delivery 是第一次 SIGKILL 投递尝试时的当前进程，kill_caller 仅记录通过权限检查且直接指定 PID 的 kill 调用。LSFLAGS.sender 来自信号退出原因中的 KCDATA_TYPE_PID。-1 表示缺样，0 表示内核。 |
| LSLAST、LSFAIL | 进入次数、最近入口或返回，及最后 8 次失败返回。operation 只取 csops、csops_audittoken、__mac_syscall 的第二参数或 memorystatus_control 的第一参数低 16 位。 |
| LSPATH | namei 在内核完成路径复制后分类，在重试结束后记录最后 8 次失败。/private/var 归一为 /var。仅对白名单下的路径给出 FNV-1a 低 16 位，供匹配已知种子。其他路径的 key 为零。散列有碰撞，不能凭此断言具体文件。 |
| LSSTACK、LSFRAME、LSTRAP | 退出时用户栈及原有异常入口的 PC 和 ESR。未读取消息正文、签名或 entitlement 内容。 |

### F45k 定位 SIGKILL 投递来源

复用 F45j 参数和 0018 补丁。psignal_internal 确认目标是 lsd 且信号为 SIGKILL 后，使用 XNU backtrace_packed 的 BTP_KERN_OFFSET_32，最多取 20 帧。只保留首次投递，退出时输出 LSKERN。按 PID、index 排序，偏移相对于 vm_kernel_stext。用本轮严格预链接报告 segment_layout 中 __TEXT_EXEC 和 __TEXT 的重定位量之差校正偏移，再结合原生 kernel.macho 的 __TEXT 和 LC_SYMTAB 还原调用者，按返回位置前一条指令检查调用关系。不能拿上轮镜像的符号表套用。该记录和 LSFRAME 分别来自投递与退出时刻，可能是不同线程。

### F45l 导入 24B156 的 spawn 资源字段

0019 补丁限于当前 DEVELOPMENT 设备配置。仅当调用者为 64 位且 attr_size 为 0x100 时执行转换。一次 copyin 读取前 0xc8 字节，保留原 0xac 字节前缀。跳过新版额外的 8 字节，从 +0xb4、+0xb8、+0xbc、+0xc0、+0xc4 分别导入 crash count、throttle timeout、KQ soft、KQ hard 及 conclave 内存限制。其他尺寸保留原路径。未导入扩展指针，未更改安全策略、硬限制判断或信号处理。这里只适配了该版本的资源字段，未实现新版 task security policy 和 sanitizer 接口。

SPAWNLIM 记录传入长度和传给原生逻辑的各项数值。结合 SPAWN、EXEC 的 PID 识别经 xpcproxy 启动的服务。普查追加角色 lsd。主机单测从补丁提取实际 copyin 分支，用非零限制、节流值 1、旧布局、32 位分支、复制错误和指针边界核对。需要在真机独立验证服务存活和同步回复。

### F45m 观察仍存活的 LaunchServices

CPU 合成实验支持显式选择 110 秒图形窗口，保留 55 和 80 秒选择。喂狗上限仍为 10 次。LSWORK 和 LSWPC 在 lsd 的系统调用计数达到指定值时记录调用号和用户栈，采样点为 192、320、512、768、1024、1536、2048、4096、8192。LSLIVE 在第 77、97、110 秒输出最近的失败环形记录，关联其后的 LSFAIL 和 LSPATH。相邻快照可能重叠，同一事件不能重复计数。LSLIVE 与 LSEXIT 分开判读。

比较 MSBWAIT 的接收序号及 MSBFRAME 调用栈，同时按 MCTX 的 owner 区分提交方。进程存活或系统调用数增加均不能单独证明同步回复已返回。

### F45n 核对 LaunchServices 目录和查找结果

重新执行 `python scripts/entry/var_input.py DITING OS.dmg first-var.tar.gz --inspect --layout LAYOUT.json` 导出到新文件。24B156 的 23 项元数据比旧布局多 db/lsd（501:501、0755），打包仍固定校验导出文件，补齐原有 9 个目录后共 32 项。只在 RAM APFS 创建。未复制 LaunchServices 数据库，未改变机内策略包。

LSLIVE 在 32、62、77、97 和窗口结束时采样，以实际到达的标号为准。LSLOOK 是该 PID 在 namei 常规返回点的分类累计值。found 表示成功且有叶节点，noleaf 表示成功但没有叶节点，failed 是返回错误次数，last_error 保留最近错误。计数按字段独立读取。ATFD 特殊短路和无法取得初始路径的操作未覆盖。成功查找不能证明数据已读取或文件已成功写入。

组 18 为系统卷 CoreServices 下指定的 com.apple.launchservices.lsd.csdb，19 为 /var/db/lsd 本身及子项（含 /private 前缀），20 为其余以 .csstore 结尾的路径。其他组沿用 LSPATH。namei 内只更新内存，按进程普查输出，不记录路径原文。

### F45o 比较两个进程的 Mach 接收

LSWAIT 和 LSRECV 对应 lsd。SpringBoard 沿用 MSBWAIT 和 MSBFRAME。每个进程分别锁定首次 BSD 调用线程，仅在该线程自己进入带接收选项的 Mach 调用时保存用户栈。普查时首线程 ID 必须仍然一致，且提示值为 Mach 接收。每个进程独立编号，重复序号只报告等待状态。两个进程之间不能按序号配对。未记录消息正文或端口名。每个角色仅追踪第一个实例，最多 4,096 次接收。

SYSIO 统计 SystemOS 在设备锁内累计消耗的微秒数，含底层读取、验证和交付，未计入排队等待。前 16,384 次每 256 次采样，之后每 16,384 次采样。用两个 PROGRESS 同序号点的时间差作为区间长度。该比例描述系统卷总活动，不能直接归于 lsd。

### F45p 对照只读索引页的重复传输

只在分页、跟踪和 CPU 合成同时启用时使用。媒体初始探测完成后，设备发布前，尝试分配 256 个 4 KiB 页槽。分配失败时继续读盘。表只存在于本次启动内存中，由原 UFS 引擎锁串行保护。以页号直接映射，标签区分冲突，物理读取失败不填槽。未缓存文件数据或验证结果。

缓存内容仍为待校验字节。命中只替代一次对索引页的物理 READ(10)，调用方 VerifiedPair::transfer 仍校验该页摘要、核对驻留摘要、逐块验证数据并在整次传输通过后交付。介质必须在本次启动内保持只读。已命中的页不会探测介质在缓存期间是否发生外部改变。策略包、首次载入、引导认证和信任锚均未变更。

RAWIO 每 16,384 次索引页请求记录累计请求数、命中数和是否已分配。计数包括两个只读卷，不能与仅统计 SystemOS 的 SYSIO 按序号一一配对。主机用模拟传输调用实际缓存和取页函数，覆盖分配前回落、冲突、失败、上下界、重新初始化和页内容独立性。

### F45r 当前常规内存选项

当前可选 384 或 512 MiB。F45q 未获得 UFS 起点，768 MiB 仅作为历史实验保留在打包版本 `66d3c82`。F45r 使用 `--f44 --ram-var LAYOUT.json --window-mib 512` 对照 F45p。

### F45q 对照常规内存分配量

沿用 F45p 的原生内核、严格文件集、RAM 目录表和 85 秒窗口。本地打包使用 `--f44 --ram-var LAYOUT.json --window-mib 768`。仍可指定 384 重现 F45p。旧的 `--display-node` 实验仍限 384。两次解析 ADT 的所有条目，去掉 /chosen 的 darwinboot-memory-size 后必须完全相同。该字段是字节数的小端 64 位值。

仅向 DarwinBoot 请求当次 UEFI 分配连续常规内存。无固定基址或保留范围变化。以 MEMORY 的 max_bytes 确认 XNU 实际可见大小，按 LSEXIT 的 namespace/code 区分高水位与其他原因。没有改动进程限额、jetsam 逻辑或磁盘布局。

### F45s 高水位选择现场

恢复 F45p 的 384 MiB、85 秒组合。0020 补丁保留原判断、进程引用、清理和终止逻辑。LSFOOT 在普查时记录 lsd 的物理占用字节数、当前限额（MiB）和优先级。字段分开读取，可能遇到状态转换。

LSHIWAT 记录原高水位判断使用的两个字节数。LSBAND 记录优先级、活动和非活动限额（MiB）、比较时的可用页。LSPRESS 记录系统软阈值和临界阈值（页）。只在进程列表解锁后输出。进程被选中后内核还可能先回收内存，必须核对同一 PID 的 LSEXIT 和 CHILD 才能确认退出。

### F45t 降低 RAM Data 常驻占用（暂停）

仅完成主机验证，未刷机。F46a 从 `c3f1772` 起恢复 F45s 的整卷预分配，以便单独测量物理内存变化。

仍向 APFS 提供 8,192 个 4 KiB 块，逻辑容量 32 MiB。内存中保留 64 KiB 页表，初始化时只分配种子中非零的块。未分配页读零。写入时先为整个请求补齐缺页，分配在设备锁外完成，安装时重新检查槽位。分配失败时不复制请求数据，已安装的空页保留到设备释放。原有两个 UFS 提供者和 AppOS 继续只读。

VARPAGES 报告采样时已安装的页数和逻辑块数。字节成本还包括页表和分配器开销。对照 LSFOOT、LSHIWAT、LSEXIT 和 MEMORY，确认临时卷占用与进程退出的关系。没有调整系统压力阈值或进程限额。

### F46ag 按需分配的 512 MiB 易失 Data

F46ai 增加 `--ram-var-mib 1024`，逻辑容量 262144 个 4 KiB 块，指针表占 2 MiB。与 512 MiB 版共用稀疏分配和看门狗策略，重启后丢弃。用 window_summary.py 对照峰值与首次 NOSPACE 的启动时间。

在已有的 `--ram-var` 构建中加入 `--ram-var-mib 512` 即可启用。沿用 F45t 的缺页处理和读写规则，按生成的容量索引 131072 个块。128、192、256 MiB 配置仍为预分配。主机测试命令为 `python drivers/RothkoRamMedia/Test/test_vario.py clang++`。

`VARPAGES` 的 resident 乘以 4096 是已安装的块所占字节数，另计 1 MiB 指针表及分配器开销。释放文件后块仍可保留，不能据此直接推算 APFS 空闲空间。ACM 上三个数字依次是调用序号、已安装块数、启动毫秒数。内存分配失败记录为 BIOERR 的卷 4、阶段 5。

F46ah 在稀疏卷的 CPU 合成测试中允许 SystemOS 成功读取进度参与早期续期。分卷 81 之后的前 60 秒内，PID 1 达 4096 次调用后，SystemOS 从第 32768 次请求起每完成 16384 次可触发检查。与 launchd 共享原来的 10 秒最小间隔、总次数和截止时间。每次实际由读取触发的 ACTIVE 附带同序号的 IOFEED，记录请求数和时间。定时采样本身不续期。实时 ACM 为 VARPAGES 留出隔次 CPUS 的发送机会，pmsg 仍保留每组。

### F46a 跨空洞窗口

`966c370` 的 RELEASE 不含 RothkoHighMemDxe。MemoryMapLib 静态表中 24 段 Conv 合计约 1373 MiB，最大 Free 03a 为 [0x48a00000, 0x66f00000)，485 MiB。原 DarwinBoot `e27fa7b` 的 AllocateWindow 合并相邻常规段，然后从向上对齐 32 MiB 的起点加内核偏移。剩余长度不够就跳过，不调用 AllocatePages。若 GetMap 成功且没有候选，返回 EFI_OUT_OF_RESOURCES。F45q 的 768 MiB 和 F45r 的 512 MiB 都超过静态上限。两次旧启动没有记录 GetMemoryMap 或 EFI 状态码。

[Silicium-Rothko 板级说明](https://github.com/ikun514/Silicium-Rothko/tree/e759131/Platforms/Xiaomi/rothkoPkg) 给出构建步骤。先在 Android A 核对 12 GiB 机型的 FDT、保留表和含嵌套项的 /proc/iomem。独立固件在读完输入后复测原始常规内存段，再校验当次 LK FDT 和 GCD。仅发布 [0x16c000000, 0x1be000000) 与 [0x1c2000000, 0x220000000)，避开 0x1bfffe000 的 DRAMC 保留页。禁止直接套用原 24 GiB 地址表。

F46bn 的可选扩容配置使用独立固件仓库 k70u-ios27 分支 ae66897，按该版 README 在干净的 DarwinBoot 上应用板级补丁并构建 RELEASE。打包指定 `--window-mib 2816 --lab-dram-12g` 和 `SILICIUM_UEFI-ae66897-release.fd`。回退后运行 `python scripts/entry/check_memory_window.py PMSG --window-mib 2816`，同时检查 EFI 排除区与 XNU 上限。旧版 2560 MiB 沿用 e759131。两个版本各自仅接受对应的固定跨度。

F46bu、F46bw 和 F46bx 的板级匹配如下。保留 `--lab-dram-12g --cpus 8`、布局和签名校验。切换配置必须使用匹配版本的 DarwinBoot 补丁，重新生成独立的 RELEASE 输出，避免旧的 RothkoRamDiskDxe 残留。将打包、镜像回读和现场检查三个步骤的 `--window-mib` 设为同一值。

| 窗口 MiB | Silicium-Rothko 版本 | 第二段末地址（不含） | 扣除 DRAMC 后目标 MiB |
|---|---|---|---|
| 4160 | 13bc5be | 0x274000000 | 4096 |
| 6208 | aa80428 | 0x2f4000000 | 6144 |
| 7744 | 23052cf | 0x32a000000 | 7680 |

在已完成启动的 Android A 上，可用已信任的 UniXNU 检出目录执行只读核对。下例对应 F46bx。

```sh
python3 scripts/entry/check_android_banks.py "$CORE" --window-mib 7744
```

脚本先验证机型与槽位，再用现有 root 权限读取设备树与内存资源表，检查 mblock 空闲段和 rank、保留表、固定及动态池、两段 System RAM 及其中的嵌套保留区。输出只含汇总。此检查无法预测下次启动的 LK 分配，固件仍须对当次输入独立核验。

镜像回读还将解包两个 FFS 驱动，检查协议 GUID 和标记。设备重回 Android A 后，用 `check_memory_window.py` 验证最终内存图与 XNU 首次读数，再用 `check_smp.py PMSG --cpus 8 --core-sample` 检查运行证据。对独立的 Data 复开检查可用 `check_varstore.py --after PREVIOUS_XID --diting DITING --validate-plists`。需要逐文件对比时加 `--compare PRIVATE_BASELINE`，对象或内容变化仍会返回失败。指纹只存在本机。

对 12 GiB SMP 配置，可以在签名后使用固件独立构建时保存的 SHA-256 做回读。以下示例检查已封装的固件、稀疏 FAT、内存属性、空白 EFI 报告和核数。AVB 和设备端校验仍需分别执行。

```sh
python3 scripts/entry/check_window_image.py "$IMAGE" --window-mib 2816 --cpus 8 --fd-sha256 "$FD_SHA256"
```

复用 F45s 的内核选项。打包增加 `--window-mib 2560`，指定 `SILICIUM_UEFI-e759131-release.fd`。原 ADT 追加等价于 `owned_memory_excluded_ranges=3` 的全零表、起点下限和空报告，禁用自动扩窗。表值由 DarwinBoot 根据 ExitBootServices 接受的内存图填写。0021 原样取自 UniXNU `988d8aff` 的 `profiles/os/macos-27.3-26C5035r/patches/xnu-12377/window-memory-excluded-ranges.patch`。两段都可在同一窗口内使用，本轮不接收窗口外的页。

EFIRUN 是扩展前最大段起点、长度、各候选中最大的对齐后容量。EFISPAN 是选择的基址和跨度。EFIHOLE 是排除范围。核对 MEMORY 的 max_bytes 与扣除空洞后的字节数相等，并以此判断是否达到 2 GiB。再对照 LSFOOT、LSHIWAT、LSEXIT、SpringBoard 接收栈、MCTX 归属及 MSWAP / MCOMMIT。

### 24B156 定时低日志配置

在原有的 --trust-media、--ram-var、--fast-reset、--graphics-seconds、--boot-frame、--mobile-display、--cpu-compositor 配置上加 --lab-low-log，首次构建使用单独的新工作目录并去掉 --incremental。以后仅在同一配置目录内复用目标文件。封装脚本会拒绝跨 ROTHKO_24B156、ROTHKO_N12、ROTHKO_CACHE_TRACE 配置复用缓存。保留 DEVELOPMENT 与 ROTHKO_BOOT_TRACE，关闭 ROTHKO_CACHE_TRACE，媒体端设置 ROTHKO_LOW_LOG。原配置默认保留详细诊断。

0019 的 24B156 spawn 属性、0010 的 Data 挂载、0012 的只读状态接口、0028 与 0036 的副核交接和 0035 的 I/O 错误入口由 ROTHKO_24B156 控制。0033 和 0042 还需 ROTHKO_N12。0045 保留定时回退、看门狗进度、进程存活和终端故障，省去逐进程调用、接收栈和线程扫描。首 16 次 PID 1 调用与缺页后按里程碑配对。仍检查 81 个缓存头和进度续期。LIVE 的线程数未知，缺失的诊断项不能解释成事件数为零。

用 `--lab-meters --lab-core-sample` 在计时回退配置中采样。首次请求后每核在一个真实 IPI 中做一次固定值 PACIA/AUTIA 往返，CORECHECK 只报告值是否变化和是否恢复。PMU 未启用、分频、排除 EL1 或计数无效时 sample_mhz 为 unknown。有效值按短循环的 PMCCNTR_EL0 增量乘 CNTFRQ_EL0 再除以 CNTVCT_EL0 增量换算，表示采样期间的估值。采样不会开启计数器或写入频率。用 `python scripts/entry/boot_trace.py PMSG` 查看 CORECHECK 和 DSIWAIT，后者含 setLight 整段耗时（13 ticks/µs）。`--lab-backlight` 在 BUSY 未清时禁止提交 DCS，常规 submit 仍保留独立的 50 ms 上限。

启用逐核采样后运行 `python scripts/entry/check_smp.py PMSG --cpus 8 --core-sample`，要求每核有一次签名值变化和认证恢复，仍执行原有的严格计时器和 SGI 检查。用 `python scripts/entry/window_summary.py PMSG` 查看背光请求、忙位和处理耗时。若 DSILIGHT 与 DSIWAIT 的级别和结果不能逐条对应，耗时显示 unknown。

### 持久化增量编译

首次构建仍使用新工作目录。后续在同一台专用 Linux 主机上复用相同的 deps、工具链、公开锚点和工作目录。单次只运行一个构建，源码同步限于已提交的文件。保留 core、soc、diting、独立的 Silicium-Rothko 工作树和两套构建目录。签名密钥只在本机使用。示例沿用 F46a 配置。

```sh
export UNIXNU_TOOLCHAIN=/opt/unixnu-linux
export PATH="$HOME/apfs-lab/mkapfs:$HOME/apfs-lab/apfsck:$PATH"
flock -n "$HOME/k70u.lock" python3 scripts/build-iphone-linux.py "$HOME/deps" "$HOME/out44" \
  --incremental --trust-media "$HOME/anchor.bin" --audit-crypto source --ram-var \
  --fast-reset --graphics-seconds 85 --boot-frame --mobile-display --cpu-compositor -j 32
```

增量模式先在临时目录重建输入并校验目标、固定版本和旧文件，再用 rsync 校验内容，仅刷新变动文件。保留 out 中的编译记录、头文件、目标文件和依赖。UniXNU 根据补丁签名更新源码，内容相同的文件沿用旧时间戳。独立固件沿用相同 RELEASE 参数和已有 Build 目录。完成后停止专用实例并保留持久盘。

F46a 原生内核增量复编跳过 bootstrap，startup.o 时间戳不变，两次均为 24,097,504 字节。两份 Mach-O 有 106 字节不同，包括 LC_UUID 和新建空白 APFS 的元数据。没有宣称位级可复现。真机使用第一次严格预链接和本地签名的产物。

### F46b 目录与只读缓存

保持 F46a 的固件、2560 MiB 跨度和原版 jetsam。构建选项改为 `--graphics-seconds 105`。原始页缓存扩为 4096 个 4 KiB 槽（16 MiB），命中后仍校验签名策略和数据。独立易失 APFS 为 32,768 块（128 MiB），保持整卷预分配。OS、SystemOS 和 AppOS 的写保护不变。

在本机运行 `python scripts/entry/var_input.py DITING OS.dmg first-var.tar.gz --inspect --layout layout.json --all-dirs`。246 个种子条目中，189 个目录去掉挂载点后取 188 个，另补原有九项。目录按深度排序。56 个普通文件和一个链接不在目录导出中，原来的 recordStore.data 仍从只读系统复制。VAR2 按小端写入 197 条记录，每条为四个 16 位字段（uid、gid、权限、路径字节数）及相对路径。ADT 为 29,216 字节，按 DarwinBoot PlaceImage 规则占两个 16 KiB 单元。核对 RAMDIR2 和 RAMVAR 的实测结果。

在同一持久盘运行严格预链接和 fileset_volume.py，使用匹配的公开固件输入、恢复组件、设备树、公开锚点和目录元数据。仅取回最终 offline.bin 进行本地 AVB 签名和验证。增量构建保留原生工作目录，预链接使用本轮独立的新输出目录。系统调用栈采样扩展到 lsd 第 524,288 次调用。MSBWAIT 和 LSWAIT 报告最近一次接收，即使采样时线程已切换状态。结合 LIVE、序号变化和符号栈判断是否仍然阻塞。

## 单独检查公开设备树

准备固定提交的 `../deps/soc`，并安装 `device-tree-compiler` 和支持 C++17 的 `c++`。无需交叉编译器或内核输出。

```sh
python3 scripts/check-rothko-dts.py ../deps/soc
```

[检查脚本](../scripts/check-rothko-dts.py)用 dtc 编译板级 DTS 和 MT6989 公共定义，回读 CPU、PSCI、GICv3、13 MHz 定时器、显示和 UFS 属性。随后在主机执行启动策略头文件中的纯函数，核对八个核心的复位匹配与 SGI 目标。该检查不访问寄存器。DTC 1.7.0 与 GCC 13.3.0 下检查通过。另在临时副本中分别将时钟改为 19 MHz、把最后一个核心编号改为 0x800，两次均按预期被拒绝。

此测试只检查公开配置的一致性。实际生效的设备树、固件保留区、面板型号和触控绑定仍需单独核实。

## 核对范围

- 构建脚本将目标设备配置、DTS、设备专用 ArmCpu 和选定的系统配置放入独立设备目录，防止历史脚本覆盖新版内核流程。主线 ArmCpu 引用了当前系统未提供的七个休眠和显示符号。隔离目录选用 K70U 的 ArmCpuStartupPolicy.h 并移除旧版屏幕调试调用。ArmDTPlatform 沿用主线子模块。
- Linux 的两项目标修正选用 arm64e、iOS 27.2 部署目标和 24B156 的 SDK 标识。参考配置和链接器补丁也在隔离副本中应用。
- `status.json` 保存解析结果。`checks/compiler-check.json` 记录编译器自测。以初始化后 `submodules.txt` 中的 Git 版本核对实际编译的驱动。
- [页表配置](cpu-pages.md)保留 4 KiB。未验证 K70U 真机是否能在此版内核上完成 MMU 切换。
- 主线引导编译阶段会先获取编译记录和头文件，可能暂缺归档。核对最终阶段时使用输出目录下的 `logs/kernel.log`、`kernel/kernel.json` 和 `kernel/kernel.macho`。即使文件校验通过，仍需独立验证预链接和实机启动。

## Windows 通过 WLAN 并发取回云端产物

仅下载已经写完的普通文件。先准备这台云机的 SSH 私钥和已信任的 OpenSSH 主机记录。参数依次指定实例公网 IPv4、登录用户名、Linux 绝对路径和新的本地文件。默认八路，可用 `--jobs` 调整。以下 PowerShell 示例使用已有的本地变量。

```powershell
python scripts/download-cloud-rom.py $ip $login $remoteFile $outputFile --key $keyFile --known-hosts $knownHosts
```

脚本通过 Windows IP_UNICAST_IF 为每个 SSH 套接字指定物理 WLAN 接口。不会关闭 VPN、修改代理、改变默认路由或退回其他网卡。若网卡名称不同，用 `--interface` 指定。仅适用于可以直连实例 TCP 22 的 Windows 主机，远端需要 GNU stat 和 dd。

如需为本机到该实例的所有连接添加临时 /32 路由，在管理员 PowerShell 中使用以下入口。

```powershell
./scripts/Get-CloudRom.ps1 -InstanceIP $ip -Login $login -RemoteFile $remoteFile -OutputFile $outputFile -KeyFile $keyFile -KnownHosts $knownHosts
```

该入口仅在没有同目标主机路由时新增 ActiveStore 路由，核对系统实际选中的出站接口，退出时在 finally 中移除本次创建的路由。已有主机路由会保留。强制终止 PowerShell 进程可能使清理代码来不及执行。

各路按连续字节区间直接写入同一个临时文件的最终位置。下载结束后比对每段长度以及源文件大小、inode 和修改时间，成功后改名，拒绝覆盖已有文件。传输中断或短读会清除本次未完成的文件。实测用普通权限经 WLAN 八路下载 457,117 字节的构建报告。管理员路由入口只做了语法检查，尚未实测大型 ROM 的持续速度。

### F46c 双核对照

在 F46b 上使用 110 秒采样和可选的 `--dual-core`。该选项仅在已验证高窗口和 SMP 采样点同时存在时可用。启动参数 `cpus=2 sheng-smp=1 armcpu-self-ipi=1` 将拓扑限制为两核，使用原有 PSCI SMC 和 SGI 逻辑。ADT CPU1 的 reg 为 0x100。核对本轮架构的 start.o，复位入口在比较之前以 0xffffff 掩码提取 MPIDR，与 ml_get_cpu_number 的查找匹配。未修改 CPU 电源、频率或中断路由策略。

SMPSTEP 为 CPU1 启动阶段、故障点和无符号 PSCI 返回码。阶段 7 表示已进入运行态，仍需通过 SMPIRQ 检查 CPU1 定时器和 SGI 递增，SMPBOOT 核对调用接口和 CPU0 计数。CPUS 的定时器掩码应为 3。仅有请求标志不能证明副核工作。

### F46d 目录就绪与应用扫描

VAR2 完成 197 个目录和临时用户记录初始化才允许现有 AppleKeyStoreState 客户端打开。主机测试拒绝旧计数 32、少一项、阶段未完成或错误非零。未更改服务实现、密钥或认证策略。

在 lsd 每 32,768 次系统调用和 LSLIVE 时输出 LSAPPS。统计本次启动期间 namei 收到的 /Applications 下顶层 .app 路径数、不同包名的散列计数、直接 Info.plist 查询数和超出探测上限的次数。固定 1,024 槽、每个散列最多探测 16 次，不输出名称或散列。计数包含失败查询，也跨 lsd 实例累计。散列冲突和探测上限可能导致低估。应与 LSLOOK、LSWORK 和 SpringBoard 接收序号一起判读，不能据此单独认定注册完成。

CPU 合成采样上限扩展到 210 秒。超过 110 秒的窗口保留前 2,048 对密集调用、所有后续里程碑及末次调用，另留空间给延长的接收栈记录。仅首次有 5 次剩余重试且已具备快速复位条件，并持续观察到 launchd 进展时，才允许最多 20 次间隔至少 10 秒的喂狗。保留原硬件超时、复位和回退逻辑。

### F46e 副核首次启动

对照 [ArmCpu](https://github.com/UniXNU/ArmCpu/blob/main/ArmCpu.cpp) 与锁定的 diting 驱动后，再检查实际 24B156 内核。F46d 原生符号表中 processor_start 与 processor_start_from_kext 同址，指令为返回 5。ml_processor_register 内存在直接调用 processor_boot 的指令。旧版驱动在注册返回后重新设置未初始化状态并写阶段 2、3，因而无法用 F46c 的阶段 3 判断是否调用过 PSCI。

`--dual-core` 增加 `rothko-regboot=1`，先设置 CPU 编号和初始状态，再交由内核在注册时完成首次启动。此模式不启动旧辅助线程。未选用该参数时保留原流程。SMPRESET 的 call 值 0 表示未记录到 CPU_ON，1 表示即将调用，2 表示调用已返回，此时再解读 SMPSTEP 的 psci_u32。phase 1 表示复位向量，2 为查表前并记录实际低 24 位 MPIDR，3 为找到对应 cpu_data，4 为进入 start_cpu，9 为未能转入有效的复位处理程序或处理程序返回。0 仅表示启动核未观察到记录。标记使用内核内独立对齐数据，无新增设备映射。最终仍以 CPU1 进入运行态和持续的中断进展为准。

### F46e2 晚期合成采样

F46e 的 210 秒镜像仅在云端构建，未刷机。根据 F46d 的实际接收时序，将双核修复与晚期合成采样合并。额外在查询 6,144 到 24,576 之间每 1,024 次采样。超过 210 秒的 CPU 合成窗口保留前 1,024 对密集调用、后续里程碑、尾部和故障通道。首轮有 5 次剩余重试且满足快速复位、进展和间隔条件时，最多喂狗 30 次。采样上限 300 秒。接收序号变化和上下文所属进程分别判读。

### F46f 换帧队列

24B156 原始家族在 validateSwap 之后还会处理逐层状态。以 family_text 起点为基准，+0x18650 调用验证，+0x18c08 进入逐层处理，+0x18f28 和 +0x18f64 存在更新 disabled 掩码的路径，+0x18cc0 触发 kickSwapQueue。是否走过这些分支需要真机证据。

沿用 NativeMobileDisplay 的分阶段处理。验证时保留完整矩形、选项、背景、单层和 IOSurface 边界检查，最多记录八组请求与表面的身份。出队时从实际队首重取表面，必须与通过验证的同一请求和表面匹配，再查图层数、格式、平面、尺寸、步长及描述符边界。记录不持有对象，也不通过旧指针访问内存。复制提交成功后才调用家族的队列激活和完成逻辑。MQUEUE 分别报告表面掩码、身份匹配和二次完整头检查，MLAYER 报告队首掩码。MREAD 对前三帧核对两块帧缓冲并报告非黑像素及不一致数。MCOMMIT 的 pulse=5 只证明已触发且观察期间 BUSY 持续，不能独立证明面板显示完成。

### F46g 显示进程异常

F46f 的 backboardd 退出原因是 SIGBUS，旧的退出栈条件只覆盖 SIGTRAP。F46g 在 SpringBoard 和 backboardd 的用户态访问异常进入异常分发前记录 PC、LR、ESR 和 APPFAULT 的异常码与故障地址，PC 或 SP 对齐异常的 ESR 字段以 0 表示未采集。该路径不访问故障映射。退出时在原有条件下为 SIGBUS 和 SIGSEGV 追加至多 16 帧调用栈。原始地址仅用于本机符号化，实测记录保留模块和相对偏移。未更改信号处理或映射权限。

### F46h 触控身份和画面区域

仅对 N12 36 实验机选择 `--focal-probe`。上机前在 Android A 核对 spi6.0 绑定 focaltech_touch_rothko，驱动上报 0x3683、模式 0、15 MHz，设备树的 SPI6 为 0x11016000、pad-select 1、tickdly 2，GPIO 3 复位，GPIO 4 中断，231 至 234 的 SPI 功能号均为 2。驱动上报读取长度 2,176 字节，尚未证明实际触点格式。核对随系统提供的 mt6373-regulator 模块，iovdd_focal 为 VANT18，avdd_focal 为 VCN33_3。Android 下分别为 1.8 V、3.3 V。此结果不能推定 XNU 接管时也已开启。

FTBUS 记录时钟选择和门控，FTPINS 为 SPI 功能号、复位和中断功能号、两根输入电平。FTPOWER 的供电读值 0 为关、1 为开、2 为未读到可信状态。只读 PMIC 使能位。仅当两路均开、复位电平高、引脚和时钟满足条件时才通过短 FIFO 读取 A3 和 9F 两个 ID 字节。若临时打开 SPI6 外设时钟，读后恢复门控。无 DMA、触控固件写入、电压配置、重置或触点注入。FTID 状态每个半字节 0 成功、1 超时、2 设备状态错误、3 校验错误，首次失败不再读低字节。

运行 `zig c++ -std=c++17 -Wall -Werror kits/rothko/test_focal_spi.cpp -o TEST && TEST`。显示侧 MBOX 使用镜像读回，给出非黑像素闭区间及底部 128 行非黑像素数。前三帧和之后每 16 帧抽样一次，至第 256 帧为止。只记录计数和范围，不保留画面。

### F46i 触控冷启动

在 F46h 参数上显式追加 `--focal-start`。只适用于已核对 N12 36 的同一实验机。单用 `--focal-probe` 保留原只读检查。Android A 的设备树显示这两路电源仅有触控节点引用，每路使用计数均为 1。MT6373 驱动的 VANT18 表项 12 对应 1,800,000 µV，VCN33_3 表项 13 对应 3,300,000 µV。片选 GPIO232 由模式 0 切到 2。MT6989 pinctrl 第 13 组的输入使能位为 IRQ 的 bit 3 以及 SPI 的 bits 9..12。

仅在 F46h 断电交接条件下读取选择值。FTVOLT 的 vio、va 分别为 0x1e99、0x1e19 字节，低四位必须为 12、13。值 256 表示事务失败。状态 1 表示读失败或选择不符，2 表示电源状态变化，3/4 表示使能前核对失败，5/6 表示使能后回读不符。只有状态 0 才继续。复位保持低电平，按原机 FocalTech 的顺序为模拟和接口电源分别置使能位，不写电压选择。FTSTART 步骤 1 或 2 表示交接或引脚页条件不符，步骤 3 记录复用和电源状态，步骤 4 记录释放复位后的电平和输出锁存值。随后复用 FTID。不开 DMA，不发触控写命令。

普查增加固定进程名 Setup，编号 20。运行 F46h 的 SPI 测试可同时检查断电条件、选择不符、PMIF 超时、使能顺序和失败后停止。运行 `python scripts/resolve-iphone.py DEPS` 核对 130 个补丁。

### F46j 副核启动阶段

沿用 F46e 的双核参数、PSCI、时钟和 GIC 配置。0028 将原来保存在 BootFrame 的独立 128 字节对齐数组移至 arm_init.c。只用现有 SMPRESET 输出最后可见阶段和亲和性。阶段 1 至 4 及 9 保留原义。开启 MMU 前用物理地址，跳入虚拟地址的 trampoline 后才再次写入，不在地址转换过程中访问额外页面。

| 阶段 | 最后观测点 |
| --- | --- |
| 5、6、7 | 已设栈、即将装载 cpu_ttep、即将开启 MMU |
| 8、10 | 进入虚拟地址 trampoline、phystokv 返回 |
| 11、12、13 | arm_init_cpu 入口、清除 SleepState 前、设置当前线程前 |
| 14、15、16、17 | WFE 初始化前、清理用户页表前、空闲初始化前、cpu_init 前 |
| 18、19、20 | 初始化时基前、初始化 FIQ 上下文前、进入 secondary_cpu_main 前 |
| 21、22、23、24 | secondary_cpu_main 入口、装入空闲线程前、处理器启动线程入口、processor_cpu_reinit 前 |
| 25 | CPU1 将调用 PE_cpu_machine_init |

仅凭这些阶段不能证明副核可调度。继续核对 SMPSTEP、SMPIRQ、CPUS 的副核状态与中断增长。首次重复采样不变仅能界定最后写入位置。

### F46k–F46l2 触控 HID 与 DriverKit 成员函数指针转换

新增 `--focal-hid` 将 `NativeHidInput`（`IOHIDDevice` 子类，配合 `FocalTechStream.h`）链入内核，并引入 `0029-setup-wait.patch`（`SETWAIT`/`SETFRAME`）。接入 `IOHIDFamily` 后严格预链接的原生分支数从 214 增至 264（214 基础分支保持不变，新增 50 个 `com.apple.iokit.IOHIDFamily` 分支）。

`0030-iig-ptrauth-member-cast.patch` 在内核编译分支将 DriverKit `.iig.cpp` 的 `SimpleMemberFunctionCast` 从 `union` 回退改为 `OSMetaClassBase::_ptmf2ptf`，消除 Linux Clang 缺少 `__builtin_load_member_function_pointer` 时引起的 `pacia`/`blraa` 鉴权码不匹配。

- 注意增量构建陷阱：XNU `iokit/DriverKit/Makefile` 会重新生成 `ios-obj/.../iokit/DriverKit/*.iig.cpp`，但编译规则实际读取 `ios-obj/.../iokit/DEVELOPMENT/DriverKit/*.iig.cpp`。合入 `0030` 后若复用旧 `out` 目录，必须同步全部 18 个 `.iig.cpp` 副本并删除旧 `*.iig.cpo`，编译后务必反汇编 `IODispatchQueue::Dispatch` 确认已调用 `_ptmf2ptf` 且不再含 `0xe2c1`/`0xe4fe` 不匹配。
- 严格预链接需同时核对 214 个基础分支未变、新增分支仅归属 `com.apple.iokit.IOHIDFamily`，以及 0 未解析、0 存根。

### F46m Block 描述符鉴权

`0031-block-descriptor-pac.patch`（适配自固定版本 `UniXNU-diting`）补齐 Linux Clang 缺少 `ptrauth_signed_block_descriptors` 时 `__Block_copy` 对带签名描述符指针的 `autda`/重签与 `isa` 签名；`0032-action-block-trace.patch` 增加 `BLKCALL`/`BLKDONE` 采样。合入后共 135 个补丁，编译后核对 `__Block_copy` 的 `autda`/`xpacd` 指令与 `IODispatchQueue::Dispatch` 的 `_ptmf2ptf` → `0xe4fe` 调用。

### F46o 显示进程对齐故障对照

0033 在 DEVELOPMENT 的 ROTHKO_24B156 和 ROTHKO_N12 配置中，只对位于 N12 主层或第二层的 DRAM 页将 VM_WIMG_RT 映射到 CACHE_ATTRINDX_WRITECOMB，其他 RT 页保留原策略。使用普通非缓存内存，可供 CPU 合成器做非对齐向量写。保留非 DRAM 分支、外设类型与原有 NX/PXN。F46n 只有故障地址和指令，尚不能证明该地址属于 RT 映射。

SpringBoard 或 backboardd 遇到 EL0 数据对齐中止时，APPATTR 只记录 S1E0R 翻译的属性字节或失败状态。attr=256 时看 fsc，成功时 attr 为十进制，例如 68 对应 0x44。此采样不读取目标内容，不记录物理地址，也不改变异常投递。FTHEAD、FTGRID 单独限额共 40 条。对照时核对首笔 FTSEND、后续 MCOMMIT 和现场反馈，不能以 handleReport 成功代替界面验证。

### F46p 单核 420 秒实触

在 F46o 基础上包含 e1f1916 的 0034。保持单核、--fast-reset、--boot-frame、--mobile-display、--cpu-compositor、--focal-probe、--focal-start 和 --focal-hid，将 --graphics-seconds 设为 420。首轮须满足 resetReady() 且 armedTries=5。末个缓存头之后，每隔至少 10 秒且 PID 1 有有效进展才可续期，最多 42 次，续期截止于末个缓存头后 435 秒。其它尝试仍最多 3 次。硬件超时值不变。窗口从 PID 1 第 4096 次调用起计，独立于末个缓存头，须核对 WINDOW 末标与 RESET CRC。

超过 300 秒的窗口保留前 512 次密集调用，原普查预算用尽后另留 96 条 LIVE 给 SpringBoard、backboardd 和 Setup。FTHID 第 4 步结果保留低三位，增加 0x8 表示轮询时在触摸设备子树见到 IOHIDEventServiceUserClient，不能单独证明 backboardd 消费了事件。

### F46q 失败现场

保留 F46p 配置及 9838ebd。主机运行 python drivers/RothkoRamMedia/Test/test_utp.py clang++ 和 python drivers/RothkoRamMedia/Test/test_trace.py clang++。前者截取实际轮询代码并注入截止时序，后者回放限额、旧十六进制字段及新记录。0035 在 DEVELOPMENT 和 ROTHKO_24B156 下记录失败。不在正常路径查询 PID、空闲页或时间，不读取文件名、密钥、缓冲内容或物理页号。

- UFSERR、VRERR、BIOERR、VMERR 按类各限 32 条。us32 是启动微秒低 32 位，pid 是当前执行者，available_pages 是 memorystatus_available_pages 快照。存储块按逻辑卷或 policy 起点计，每块 4096 字节。VMERR 只记录虚拟页号、保护位、缺页类型和返回码。异步工作线程 PID 不一定等于应用 PID，不能据最近一次块读取伪造归属。
- UFSERR 阶段 1 为前置检查（错误 1 越界、2 未就绪、3 DMA 已停），2 为 UTP，3 为 OCS，4 为 UPIU 头，5 为 sense/response/status，6 为残量。UTPEND 是已过原截止时间的最终门铃、OCS 和迟到微秒。UTPREG 为失败时 IS、HCS、UTRLRSR。
- VRERR 阶段 1、2 为清单与固定表页摘要，3 为请求边界，4 为数据读取，5 为摘要位置，6 为策略页读取，7、8 为策略页计算和比对，9 为 vr_verify_block 返回值，10 为短复制。4、6、10 使用 EIO，其余使用 vr_status。BIOERR 记录 IOReturn，阶段 1..4 为参数、未就绪、RAM 短复制和 UFS 分块失败。

### F46r 双核交接

在 F46q 构建参数中改用 `--fast-reset --graphics-seconds 80`，打包阶段给 fileset_volume.py 增加 `--dual-core`。核对最终配置含 `cpus=2 sheng-smp=1 armcpu-self-ipi=1 rothko-regboot=1`。保留 0028 的阶段标记和 0035 的失败采样。

0036 只在 DEVELOPMENT、ROTHKO_24B156 且关闭 SPTM 的副核启动路径执行。反汇编 cpu.o，确认调用 PE_cpu_start_internal 前有以下操作。

- 按 CTR_EL0.DminLine 逐行 dc cvac，覆盖 cpu_ttep 变量本身和 BOOTSTRAP_TABLE_SIZE 指定的启动页表。24B156 原生 4 KiB 配置为 34 页。
- 对 128 字节独占的 rothkoSecondaryHandoff 执行 dc civac，最后 dsb sy 和 isb。
- 实机按 SMPRESET、SMPSTEP、SMPIRQ 和 CPUS 分别判断副核执行位置、初始化、定时器与 SGI。CPU_ON 成功只表示固件接受了请求。

初版 F46r（7b4e9a6，未刷机）的 Darwin arm64 汇编把分号后的指令当作注释。用 llvm-objdump -d 检查 tree/build/armcpu/ArmCpu.o，确认 signalCPU 及单发自测各有连续的 dsb ishst、msr ICC_SGI1R_EL1、isb，计时轮询能读 CNTVCT_EL0。检查 cpu.o 中 dc civac 循环后连续出现 dsb sy 和 isb。只检查源码字符串会漏掉这个问题。

### F46s 双核 240 秒测量

保持 F46r 的 `--dual-core` 与 `--fast-reset`，改用 `--graphics-seconds 240`。核对 0037 已应用，运行 `python3 scripts/check-secondary-objects.py TREE` 和 `python3 drivers/RothkoRamMedia/Test/test_trace.py gcc`。以 WINDOW state=0 的 us32 为起点，按无符号 32 位微秒差计算首次成功提交、首次非黑提交、Setup 首次系统调用及 SpringBoard 终止记录。CHILD 按 PID 关联，namespace=10 且 reason32=0x8badf00d 才归为该看门狗。进程存活至窗口结束只能给出观测下界。

MAIR 记录首个缓存头时的 MAIR_EL1。0037 在用户对齐错误且 AT 成功时追加 APPMAP，记录 MAIR_EL1、DRAM 范围、受管页标志和 pmap_cache_attributes 的低 8 位。不保存物理地址、页表项或页内容。APPATTR 是 PAR_EL1 返回的有效属性字节。page_wimg 是异常时物理页策略快照，映射时的显式标志可以覆盖它。

### F46s 后的 DRAM 描述对照

仅供已核对实机内存的 12 GiB K70U。使用 F46s 构建参数，给 fileset_volume.py 的 `--dual-core --f44 --window-mib 2560 --ram-var LAYOUT` 增加 `--lab-dram-12g`。默认保留原始描述。该选项只把 ADT /chosen 的 dram-size 改为 0x300000000，dram-base 仍为 0x40000000。此处描述物理 DRAM 的范围。DarwinBoot 仍从最终 EFI 图选择 2560 MiB 跨度并写入排除区，不把额外容量交给 XNU 分配。

用原版 F46s 卷中的 Payloads/kernel.macho.adt 运行 `python3 scripts/entry/check_lab_dram.py PATH`。实测离线重放前后均为 29216 字节，逐节点比较只有 dram-size 改变。错误基址、下限、窗口大小、排除区和重复改写均拒绝。尚未上机。此改动会影响原上界到新上界之间全部地址的 is_dram_addr 分类。复测应核对 EFISPAN、EFIHOLE、可用容量、存储和双核中断，再判读首次非黑帧、Setup 退出原因及 APPMAP。

### MT6989 实时进度与多核短测

只在隔离测试机上使用。USB 采用 [pid.codes 私测标识 1209:0001](https://pid.codes/1209/0001/)，不保证唯一，不得用于分发、量产或销售。保留 F44 的 trust-media、RAM Data、fast-reset、显示及 HID 参数。在 Windows 仅接一台测试机，重启前运行 `./scripts/entry/acm_monitor.ps1 -Timeout 300`。监听器只打开新出现且匹配的唯一串口并设置 DTR。数据为允许列表内的数值摘要，不接收调试命令。

- `--lab-transport-probe` 在介质检查后测量当前 G1、两端能力和 USB 时钟，随即请求 CRC 复位。加 `--lab-acm` 后测试 USB0 高速 CDC-ACM 约 12 秒。
- 再加 `--live-acm` 后最多等待 3 秒枚举并继续进入计时窗口。每行依次为主机相对秒、K70U、事件名、两个十进制计数、内核毫秒。RELOAD 为分卷号和 WDT 模式，SYSIO 为请求数和块数，CPUS 为请求和已启动的副核数，ACTIVE 为续期序号和调用数，WINDOW 的第一个值 0 开始、1 结束。USB 忙时可丢样，仍按 CRC 日志验收。
- `--lab-g3` 在单通道 G1 Rate A 读回和两端能力检查后请求 G3。保持 Rate A、端接、通道和时钟。切换失败直接结束该次试验。只有明确启用时才会请求 G3。实时串口与 G3 支持最长 300 秒的图形窗口。长窗使用 `--graphics-seconds 300`。实时 MREAD 输出帧号与差异像素数，FTSCAN 输出轮询与成功报告数，FTSEND 输出事件与返回码。MCOMMIT 在前 48 帧之后每 128 帧采样一次，至第 16384 帧。
- 打包使用 `--f44 --window-mib 2560 --ram-var LAYOUT --lab-dram-12g --cpus 8`。亦可指定 4 或 2。原 `--dual-core` 对应 2。四核和八核要求镜像中存在 SMPCORE 与 SMPHAND。短测保持 `--graphics-seconds 80`。目前没有调频温控。

在准备好的构建树内核对 `python3 scripts/check-secondary-objects.py TREE` 的十个复位写入点与 34 页 PoC 清理，再检查 SMPCORE 各核 step、failure、timer、sgi 的首尾样本，核对 SMPHAND phase、affinity 和 PSCI 返回值。CPUS 的 timers 是位图，不能单凭位图判定各核中断是否持续增长。

### 八核长窗与易失 Data 容量对照

沿用 F46t 的触控和 CPU 合成选项，内核构建使用以下参数。打包时仍用 `--lab-dram-12g --cpus 8` 和原来的 `--ram-var LAYOUT`。容量选项只交给内核构建器。

```sh
--ram-var --ram-var-mib 256 --fast-reset --graphics-seconds 300 \
  --boot-frame --mobile-display --cpu-compositor --focal-probe --focal-start --focal-hid \
  --lab-transport-probe --lab-acm --live-acm --lab-g3 --small-reads
```

F46z 使用默认 128 MiB，F46aa 选择 256 MiB。F46ab 使用 `--ram-var-mib 192`，移除 `--small-reads`，将两项合计预分配恢复为 192 MiB。构建器通过 mkapfs 创建新卷，运行 apfsck，检查 NXSB 逻辑块数，将卷容量写到 UfsConfig.h，只把非零种子页打入内核。设备端整卷预分配，重启后不保留。通过 RAMDIR2 的 capacity_mib 确认实机容量。小块缓存另占 64 MiB，位于 SystemOS 校验层下方。

回 A 后用 `python scripts/entry/window_summary.py PMSG` 汇总显示、Setup、触控和异常，再运行 `python scripts/entry/check_smp.py PMSG --cpus 8` 核对 CRC、开始和结束标记及各核计数。以 WINDOW 起点计首帧，检查 MCOMMIT 的 nonblack 与 pulse、MREAD 的 different，按 PID 对照 Setup 的 APPSTART、LIVE 与 CHILD。FTSEND 返回 0 表示 HID 接收报告，控件级响应仍须与操作者观察对应。

### G4 双通道实验

在 F46ai 的 300 秒配置下将 `--lab-g3` 换成 `--lab-g4-x2`。先按原流程验证 G3 Rate A x1，再读取 PA_CONNECTEDRXDATALANES 与 PA_CONNECTEDTXDATALANES，分别记作 CRX 和 CTX。两端连接通道均为 2 且主机及对端接收档位支持 G4 时才请求 G4 Rate A x2。任一方向只连通一条通道时记录 G4SKIP 并沿用 G3。保持时钟、供电、终端和 Rate A 不变。

属性编号见 [Linux UniPro 定义](https://github.com/torvalds/linux/blob/master/include/ufs/unipro.h)。G4 的 PA_INITIAL_ADAPT 取值和使用条件参照 [UFS 核心](https://github.com/torvalds/linux/blob/master/drivers/ufs/core/ufshcd.c)与 [MediaTek 主机驱动](https://github.com/torvalds/linux/blob/master/drivers/ufs/host/ufs-mediatek.c)。仅在模式切换完成并回读收发档位、通道数、终端和速率系列匹配后记录 G4GOOD。切换或回读失败记录 G4FAIL，停止本次尝试。用策略吞吐量和 81 个分卷头的首末间隔评估实际收益。

### ACM 日志和 ECM 双向调试

在 F46aj 构建参数上增加 `--lab-ecm`。保持 `--lab-transport-probe --lab-acm --live-acm` 和 CPU 显示路径。默认配置不开放截屏。组合设备用 [pid.codes 共享测试 ID](https://pid.codes/1209/0002/)，仅限内部实验，禁止随产品分发。接口 0/1 保留 ACM，接口 2/3 使用 CDC-ECM。通过 [Microsoft OS 描述符](https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/automatic-installation-of-winusb) 为 ECM 指定 WinUSB。客户端从控制接口获取关联的数据接口，选择备用设置 1，使用 EP4 OUT 和 IN。

Windows 只需 Python 标准库。将手机接到可信主机，按需运行以下命令。单次命令与 watch 共用接口，同一时间只开一个客户端。ACM 监视器可另开终端并行运行。

```powershell
python scripts/entry/usb_debug.py ping --wait 120
python scripts/entry/usb_debug.py status
python scripts/entry/usb_debug.py screen --output "$env:TEMP/k70u.png"
python scripts/entry/usb_debug.py watch --wait 120 --seconds 300 --output "$env:TEMP"
```

watch 每 4 秒查询一次，提供输出目录时尝试在第 1、4、20、36 帧后各保存一张。status 返回设备启动毫秒数、最近一次成功取样的帧号以及最近上报的 Data 驻留块数、ACTIVE 续期序号、触控成功报告数和轮询次数。F46ed 及之前的这两个触控计数来自有上限的 FTSCAN，最多到第 10000 轮。后续版本每轮扫描后以一个 64 位原子快照发布这两个 32 位计数，常驻期间继续更新，不增加 pmsg。只有触控设备会更新这两个字段，侧键另计。截屏使用提交成功且仍由调用方持有的 BGRA 表面，横纵各隔一个像素取样，冻结一份 RGB565 副本后传输，主机转为 610 × 1356 PNG。图像用于检查提交内容，不能证明面板物理显示。窗口结束会断开 USB。

协议使用以太类型 0x88B5 与 K70D 标记。F46ak 的 60 字节请求包含 ping、status、screen 三种操作。返回帧携带请求编号、提交序号、偏移、有效长度、总长度和设备毫秒数。客户端只保存完整且同序号的帧。此通道没有登录鉴权，接入的主机可读屏。只连接受信任的主机，截图保存在仓库外。F46ak 尚无 IP 网络或 SSH。后续版本的 IPv4 与只读查询见下文。

在有 C++17 编译器的主机上可运行 `python drivers/RothkoRamMedia/Test/test_usb_debug.py clang++`。该测试通过标准输入输出连接实际 C++ 报文生成器和 Python 客户端，检查请求、状态、整帧和 PNG。端点与 USB 描述符测试另见 `drivers/RothkoRamMedia/Test/ecm.cpp`。

### XNU USB IPv4 和持久 Data

在 F46ak 的组合设备上增加 `--lab-ip`。BSD 以太网接口 kue0 与截图共享 EP4，队列上限为 31 帧，MTU 为 1500。设备和主机选择由各自测试 MAC 派生的链路本地地址。主机客户端直接处理测试帧，Windows 不会因此新增系统网卡或默认路由。只把设备连接到受信任的调试主机。

```powershell
python scripts/entry/usb_debug.py ipcheck --wait 120
python scripts/entry/usb_debug.py console
```

ipcheck 要求收到对应 ARP 响应，再验证 32、900、1472 字节 ICMP 回显的数据和校验和。console 复用同一 USB 会话，可输入 ping、status、screen FILE.png、ipcheck 或 quit。ping 仍是原来的诊断报文。console 没有 shell 权限。SSH 需要设备端的受信任用户态服务与主机 TCP 接入，不能把回显成功当成 SSH 登录。

只有在指定实验机上将 F46ak 的 `--ram-var-mib 1024` 改为 `--ram-var-mib 2048 --lab-varstore` 才启用持久写入。沿用原启动认证、八核、G4 x2 及 300 秒窗口。系统卷到 16121 MiB，策略包从 16128 MiB 开始，以下偏移均相对 sdc93。

| 范围 | 用途 |
| --- | --- |
| 17408 MiB 开始的一个 4 KiB 块 | 初始化标记，应用层不可寻址 |
| 标记之后至 17409 MiB | 未用间隔 |
| [17409, 19457) MiB | 2 GiB APFS Data，524288 个 4 KiB 块 |

首次引导检查标记和整个卷区均为空，按编译时生成的空卷逐页写入和回读，最后写入标记。若标记缺失且卷区已有内容，驱动拒绝自动重建。重开时验证标记、NXSB、容器 UUID 和容量，挂载路径核对卷 UUID 以及介质父对象。0041 在目录已存在时检查类型和挂载点，保留已有目录属性与 DarwinDirectory 记录。每次 WRITE(10) 都带 FUA，批次最多 32 块，失败后停止该次引导的后续卷传输。未启用格式化、UNMAP 或通用 LU 写入。

用 boot_trace.py 查看 VARSTORE。VST=1 为首次建卷，VST=2 为重开，VRD、VWR 是累计读写块数，包含首次初始化，VFL 为打开失败。status 的 pages 只统计易失卷驻留页，在此模式下为零。验收需要跨重启观察 VST=2、VARMNT 成功、RAMVAR 完成及用户进程恢复。定时复位可能丢失尚在文件系统缓存中的修改。

回到 Android A 后运行 `python scripts/entry/check_varstore.py`。工具只读 sdc93 的初始化标记、容器头与描述符环。记录最大事务号，下一次回 A 后用 `python scripts/entry/check_varstore.py --after 1176` 比较，参数换成上次实测值。校验覆盖 Fletcher 校验和、容器 UUID 和几何参数。事务号增加只能确认有新检查点落盘，需结合上述挂载记录和具体设置的读回确认持久化范围。离线测试见 `python drivers/RothkoRamMedia/Test/test_varstore.py`。

要比较重启前后的文件，可在回到 Android A 后以本地私有目录保存一份基线。DITING 为 `iphone-reference.toml` 固定版本所在的本地仓库。以下命令只读取 Data 上的固定偏好文件和 DarwinDirectory 记录，基线只包含已有文件的对象号、创建时间和摘要。不要把该文件放入源码库。

```sh
python scripts/entry/check_varstore.py --diting DITING --save PRIVATE/settings.json
python scripts/entry/check_varstore.py --diting DITING --compare PRIVATE/settings.json --after 1497
```

将第二条命令的事务号改为首次命令输出的值。对象或内容发生变化时需要结合系统正常写回判断，不能单凭变化认定数据丢失。

F46al 之后新增 6 条只读 `console` 命令，需要包含新回包逻辑的 boot_b。以下命令返回最近一次已有采样，USB 线程不会因查询触发进程遍历或读盘。

| 命令 | 返回值 |
| --- | --- |
| spring、backboard、lsd、setup | 最近一次 LIVE 的窗口秒数、PID、线程数和等待数 |
| setupwait | SETWAIT 的 PID、窗口秒数、接收序号与采样错误 |
| data | 初始化标记模式、RAMVAR 阶段、错误和目录计数 |

全零表示还没有采样，旧 PID 的最近一次记录不代表进程当前存活。对比窗口秒数判断样本是否更新。可用 `python drivers/RothkoRamMedia/Test/test_usb_debug.py` 回放 6 条命令与完整截图。

### MT6989 GPU 与板级设备清单

在 Android A 读取设备树和驱动公开的设备属性。`python scripts/entry/csf_inventory.py FILE` 可在主机解析自有的 mali_csffw.bin，也可把二进制输入直接送入标准输入并将 FILE 换成 `-`。工具仅输出记录和虚拟地址范围。格式参考 [Linux Panthor 固件读取器](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/panthor/panthor_fw.c)。不要将固件或设备树原始副本加入仓库。

| 实机项目 | 已核实内容 |
| --- | --- |
| GPU | Android gpuinfo 报告 Immortalis-G720，12 核 r0p0，产品 0xC870，可用掩码 0x7700BB。寄存器从 0x13000000 开始，跨度 0x480000。JOB、MMU、GPU、EVENT、PWR 和 GPUEB_MBOX1 对应设备树 SPI 667、666、665、668、669、673 |
| GPUEB | SRAM 0x13c00000，mbox0 0x13c4fd80，send 0x13c62000，recv 0x13c62078。MFG RPC 0x13f90000，MFG SMMU 0x13a00000。双供电域，GPU 与 STACK 各有 43 个工作档位 |
| CSF | 303104 字节，格式 0.3，27 个记录，9 个映射共 244 页。可执行区 [0x00800000,0x00820000)，共享区 [0x04000000,0x0400c000)，另有受保护映射。这里是固件虚拟地址 |
| CPU | performance-domain0/1/2 分别在 0x0c0dd360、0x0c0dd480、0x0c0dd5a0，跨度均为 0x120。Android policy0/4/7 的最高档为 2000、2850、3400 MHz |
| LVTS | 四段各 4 KiB，基址 0x10315000、0x10316000、0x19004000、0x13ff0000。需核对本机标定和各域供电 |
| 按键和背光 | mtk-kpd 在 0x1c00e000，另有 mtk-pmic-keys。lcd-backlight 报告模式 4，硬件亮度 1 到 16383 |
| 音频 | MT6681，两个 AW882xx 节点地址 0x34 与 0x35。设备带 aw882xx_acf.bin，尚未加载校准配置或驱动扬声器。功放保持原有保护 |

#### G720 固件分页回放

`kits/rothko/CsfLayout.h` 从 CSF 0.3 记录按页复制普通段，短页尾部补零。记录的 VA 为 GPU 地址，不能作为 CPU 物理地址使用。受保护的地址范围保留且不复制。工具没有加载固件到设备，不分配硬件页表。

同一测试还用 CsfTables.h 在主机内存构造四级、4 KiB 页的地址转换表，使用 F46au 的 48 位 VA 和 40 位 PA 上限。模拟基址高于 4 GiB，便于发现地址截断。普通页逐一检查起止地址、读写和执行权限、有效载荷与补零区域，受保护范围保持空洞。AttrIndx 只用于测试。F46aw 已在 XNU 验证 CPU 装载。GPU 侧地址可达性、AS_MEMATTR、SMMU 及缓存维护仍需确认。

按 [Panthor 固件记录定义](https://codebrowser.dev/linux/linux/drivers/gpu/drm/panthor/panthor_fw.c.html) 解码 flags 的第 4 至 3 位。本机 164 页请求 cached，4 页请求 none，12 个共享页请求 cached-coherent，另有 64 页属于受保护范围。主机回放把四种请求分别编入不同的测试槽，逐页检查索引。F46aw 设备试验统一使用测试槽 5。两者都不能确定 GPU 实际缓存配置。

```sh
c++ -std=c++17 -Wall -Wextra -Werror kits/rothko/test_csf.cpp -o test-csf
./test-csf stdin < PRIVATE/mali_csffw.bin
```

用 Android A 机内固件经管道输入，实测 9 个映射。逐字节核对了 180 页，包括 12 个共享页。其余 64 个受保护页保持隔离。CsfArena.h 统计页表需要的各级节点数，按 XNU 的 16 KiB 粒度一次性规划连续空间。测试把 4 KiB 暂存页逐页对照连续空间，并回查共享区的偏移、长度和末尾填充。

设备树中 GPUEB_SHARED 位于 [0x7fe70000,0x7fff0000)，长度 1536 KiB，低于当前 DarwinBoot 窗口下限 0x16c000000。该资源供 GPUEB 使用，不能把固件接口的 GPU 虚拟地址直接映射到这段内存。还需确认固件保留范围和供电时序，再测试 GPU 初始化。

[参考 G610 的 GPU 路径](https://github.com/lizi600jin/hakios-xaga/blob/main/docs/GPU.md)可用于划分 CSF、用户客户端、PanVK 和 Metal 测试。另见 [UniXNU 图形移植说明](https://github.com/UniXNU/LLM-Docs)。需在本机独立验证供电、GPU 地址空间、固件握手、队列完成和像素回读。以上 Android 清单不代表 XNU 已接管这些外设。

F46an 起，`boot` 返回启动控制块确认的剩余次数、pmsg 环状态、快速复位使用的剩余次数和 WDT 模式匹配结果。ring=0 表示初始化时有可追加日志，1 为映射失败，2 为签名不符，3 为起点与长度不等，4 为超长，5 为已有未确认的 F44 记录，6 为已有通过 CRC 的复位记录。wdt_ready=0 也可能表示尚未映射 WDT。

首次启动经已有控制块校验确认 B 槽未标成功、A 槽可恢复且剩余 5 次时，ECM 与 ACM 可以独立于 pmsg 状态启动。F46an 与 F46ao 保留此前的 pmsg 写保护、链路提速、WDT 续期与复位条件。早于介质发现的故障仍可能没有 USB 记录。

F46ap 仅对已确认是第一次 B 启动、ring=2、没有先前复位记录且 WDT 模式和长度均匹配的实验环境放开 G3/G4 协商和原有定时窗口。签名不符的 pmsg 区域保持原样。没有合法日志时，armed 仍为 0，不签发 CRC，不触发快速复位。后续尝试保留原回退行为。

在 `console` 中用 `progress` 核对实际完成协商的档位、是否具有完整窗口额度，以及 MREAD 总数与不一致数。用 `faults` 读取 KSTATE、APPFAULT、APPTRAP、VMERR 累计数。用 `ioerrors` 读取 UFSERR、VRERR、BIOERR、NOSPACE 累计数。计数先于日志限额判断。最后一次主机查询之后仍有未覆盖的时间，USB 采样不能替代完整 CRC。

### MT6989 只读板级查询

构建时追加 `--lab-meters` 与 `--lab-ecm`，可在 USB 控制台按需读取以下固定字段。测试程序为 `kits/rothko/test_meters.cpp`。未启用板级查询的旧镜像不会响应这些命令。

- `mfg` 读取 SPM 的 MFG0_PWR_CON，输出两位供电确认、两位请求、隔离与时钟禁止位。[MT6989 寄存器表](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/gpu/mediatek/gpufreq/v2/include/gpufreq_reg_mt6989.h)给出基址。未读 GPU 或 MFG RPC 域。
- `cpu0`、`cpu4`、`cpu7` 查询三个固件域的首档、使能、请求和状态。请求值不能用于推断实际运行频率。
- `lvts0` 至 `lvts3` 各返回一个 MCU 控制器的四组 MSR 低 17 位，保留有效位。未设置传感器、时钟或温度阈值。

F46ao 的 `gpupath` 在 MFG0 两个请求和两个确认有效且未隔离、未关钟时读取 MFG1、睡眠保护和两组 EMI 保护。只有 MFG1 也满足上述条件、[MT6989 电源时序](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/gpu/mediatek/gpufreq/v2/gpufreq_mt6989.c)中的保护位均清零时，`gpu` 才读取 GPU ID。产品号匹配后才读 shader、tiler 和 L2 就绪掩码。`volup` 只读 GPIO196 的复用模式、方向及电平。上述查询均不发送电源、复位或时钟请求。

F46an 可用下列命令每四秒观察进程及持久卷状态。进入 console 后可按需执行 `mfg`、`cpu0` 或 `lvts0` 等命令。不要同时运行两个占用 WinUSB 接口的客户端。

```powershell
python scripts/entry/usb_debug.py watch --processes --health --wait 120 --seconds 400
python scripts/entry/usb_debug.py console --lvts-cal PRIVATE/lvts.txt
```

从 F46ap 起，watch 加 --health 每四秒轮询 boot、data、progress、faults 和 ioerrors。与 --processes 一起使用时每轮只读一次公共项。旧版本请去掉 --health。console 遇到尚无提交帧或板级寄存器不可读时可继续输入下一条命令。

可选的 `--lvts-cal` 读取本机 Android 驱动报告的 `10315000.lvts` 标定行，包含 `g_golden_temp` 和 16 个 MCU 通道的 `mt6989_update_coef_data`。只在本机私有目录保存这些行。输出的 mC 为主机按对应芯片系数换算的毫摄氏度。有效位为 0 或读数为 0 时显示 invalid。此功能不改变温控策略。

### MT6989 LVTS 标定回放

`kits/rothko/Lvts.h` 按实机设备树的 AP、MCU、APU、GPU 顺序返回资源索引和测量偏移。参考 [MT6989 LVTS 驱动](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/thermal/mediatek/soc_temp_lvts.c) 的传感器顺序及 v2 公式。9 个控制器与 32 个通道的顺序不同，AP 校准索引为 24–31，APU 第二控制器仅启用通道 1。高温标定模式只影响前两个 MCU 控制器。换算要求有效位、非零采样和标定参数，返回毫摄氏度。

```sh
c++ -std=c++17 -Wall -Wextra -Werror kits/rothko/test_lvts.cpp -o test-lvts
./test-lvts
```

在 Android A 本地取驱动的 count_r 与 coeff.a，按传感器编号提供 32 个十进制计数，再提供 32 行控制器编号、通道号、系数，空格分隔，送入 `./test-lvts replay`。K70U 实测输入回放 32 项全部匹配。标定输入留在本地。此检查未启用 XNU 寄存器访问、频率请求或温度控制。

Android 输入能力位同时将音量加映射到 GPIO 键和 KPD 的第 0 位。设备树 GPIO 196 低电平有效。PMIC 提供电源与音量减。接入 HID 时需避免重复上报音量加。

### Android A 的双功放配置和面板识别

本机 `panel_info` 返回 `n12_36_02_0b_dsc_cmd`。设备树中另一块 N12 42 面板未被选中。显示控制器为 DSI0，基址 0x1420a000。亮度通道是 `mediatek,disp-leds` 的 lcd-backlight，led-mode=4，逻辑和硬件上限均为 16383。音量加可走 GPIO196。MT6363 位于 SPMI 0x1cc04000 的 SID 4，power 子节点对应 Linux 键值 116，home 为 114，即音量减。参考 [MT6363 寄存器表](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/include/linux/mfd/mt6363/registers.h) 和 [PMIC 按键驱动](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/input/keyboard/mtk-pmic-keys.c)。此型号有独立的松开中断，尚未校验 XNU 中的按下与松开配对。

`python scripts/entry/aw_acf.py PRIVATE/aw882xx_acf.bin` 只在内存中检查配置，亦可将文件名替换为 `-` 读取二进制标准输入。布局及分段 CRC8 参考 [AW 数据结构](https://github.com/torvalds/linux/blob/master/sound/soc/codecs/aw88395/aw88395_data_type.h) 和 [AW 校验逻辑](https://github.com/torvalds/linux/blob/master/sound/soc/codecs/aw88395/aw88395_lib.c)。使用机内配置回放得到 ACF 版本 1，共 3368 字节，10 段全部通过 CRC8。索引 0 和 1 各有 4 个带头寄存器配置和 1 个监测段。描述符使用默认设备匹配方式，物理地址来自本机设备树。

| I²C0 地址 | 声道索引 | 驱动公布的 Re 允许范围 | Android 监测 |
| --- | --- | --- | --- |
| 0x34 | 0 | 5000–7500 mΩ | 开启 |
| 0x35 | 1 | 6000–8000 mΩ | 开启 |

两路 `monitor` 均为 1，但启动日志同时报告两路 DC 保护关闭。当前 XNU 未驱动功放、未切换 GPIO106 或写入 ACF。上述范围是校准约束，不能代替实测阻抗。输出前仍需核实每路阻抗、DC 保护、DSP 监控、温度和限幅行为。

### WinUSB 上的 OpenSSH 传输测试

`python drivers/RothkoRamMedia/Test/test_usb_ssh.py` 在本地模拟 USB 对端，检查握手、重传、重复包、窗口、序号回绕和连接终止。`scripts/entry/usb_ssh.py` 是独占 WinUSB 数据接口的实验性 OpenSSH ProxyCommand，只连接本机实验链路的固定 SSH 端口。其小型 TCP 客户端用于短距离直连，按序接收，最多四个在途分段，无窗口扩展，不提供路由。认证、主机密钥验证和加密由本机 OpenSSH 负责，客户端不接受密钥内容或密码参数。

仅在设备端有可信 SSH 服务、已配置用户公钥并通过独立途径确认主机密钥后，才可进行以下登录验收。F46al 未随附该用户态服务。先关闭占用 ECM 的 watch 或 console，ACM 可继续监听。

```powershell
ssh -o "ProxyCommand=python -B scripts/entry/usb_ssh.py --wait 120" -o StrictHostKeyChecking=yes k70u-lab
```

### 离线交叉编译 USB 调试用的 Dropbear

这一步只生成待测试的用户态程序。F46bg 没有安装 SSH 服务。24B156 的现有挂载流程没有引入参考项目的扩展包，当前还缺少登录 shell 和已配置的用户入口。构建不会修改设备、系统卷、信任缓存或账户。程序带有链接器生成的临时签名，检查签名容器的结构不能证明系统会接受它。

在仓库外准备 [Dropbear 2026.95 发布包](https://matt.ucc.asn.au/dropbear/releases/dropbear-2026.95.tar.bz2)、Zig 0.13、带 Darwin 支持的 LLVM lld、私有 SDK 根目录和一份可信的交叉配置。构建脚本核对发布包的 SHA-256。实测在 Windows 上使用 Git Bash、Zig 的 Darwin 头文件和本地 24B156 的 libSystem 导出表生成的链接桩。SDK 根下需要 usr/lib/libSystem.tbd。脚本不下载工具链或系统文件。

先在解压出的独立源码目录运行 configure。以下环境变量 ZIG 和 SDK 分别指向 Zig 可执行文件与 SDK 根目录，选择无空格路径。其他主机需调整 build 三元组。若 Git Bash 缺少 chmod，确认 configure 已经写完 config.status，再执行 sh config.status 生成 config.h。

```sh
export CC="$ZIG cc -target aarch64-ios -isystem $(dirname "$ZIG")/lib/libc/include/any-macos-any -isysroot $SDK -L $SDK/usr/lib"
export AR="$ZIG ar"
export RANLIB="$ZIG ranlib"
export CFLAGS="-Os -fno-common"
export CONFIG_SHELL=/usr/bin/sh
sh ./configure --host=aarch64-apple-darwin --build=x86_64-pc-mingw32 \
  --disable-zlib --disable-syslog --enable-bundled-libtom \
  --disable-lastlog --disable-utmp --disable-utmpx --disable-wtmp --disable-wtmpx
```

回到移植仓库，用 Python 3.12 或更新版本指定压缩包、刚生成的配置、lld 驱动和全新的私有输出目录。不要把系统导出表、二进制或任何密钥加入版本控制。

```sh
python -B kits/rothko/ssh/build_server.py --archive "$ARCHIVE" --config "$CONFIG" \
  --zig "$ZIG" --lld "$LLD" --sdk "$SDK" --output "$OUT"
```

产物位于输出目录下的 dropbear-2026.95/obj/dropbear。实测 630 个目标文件，链接得到 318496 字节的 arm64 iOS PIE，仅依赖 libSystem。localoptions.h 只开公钥认证，关闭密码、PAM、TCP 与 Unix 套接字转发、代理转发、X11 和 SFTP。后续实机服务应仅监听 kue0 的设备地址，禁用 root 登录，在持久 Data 上由设备创建独立主机密钥，授权指定用户公钥，并从独立途径核对主机指纹。

### GPUEB 与 USB 故障定位

F46aq 的实验镜像增加三个查询。使用 console 的 firstio 查看首次 UFS 失败的卷号、64 位相对块号、阶段和错误码，卷号 255 表示原始 LBA。core0 到 core7 返回各核采样号、核数、step、fail、timer 和 SGI。watch 加 --smp 可连续采集。比较时以同一核心的不同采样号为准，八个独立请求可能跨过采样边界。

gpueb 仅在 MFG0 上电、退出隔离且未关钟时，检查 GPUEB GPR13 是否有非空值、两次读取是否一致，以及 GPUFREQ 的收发状态位。不会输出或清除 GPR13 的内容，不发 IPI，不更改电源状态。即使存在交接值，也需单独验证固件是否应答。

主机运行 python scripts/entry/gpueb_inventory.py CORE，从标准输入传入 Android A 的 /sys/firmware/fdt 原始字节。CORE 指向匹配版本的 UniXNU 仓库。只输出保留范围、表长及通道位置。按[同平台邮箱驱动](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/gpu/mediatek/gpueb/gpueb_ipi.c#L274-L298)的顺序计算发送和接收槽位。[GPUFREQ 初始化](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/gpu/mediatek/gpufreq/v2/gpufreq_v2.c#L1809-L1911)使用保留区开头的第一块作为共享状态。参考驱动在发送初始化消息前读取并清除 GPR13，需与 K70U 的实际固件核对后再接管。

主机可运行以下测试核对 GPUEB 的首条消息。测试使用模拟邮箱，检查 8 个字的布局、通道忙时的行为、应答确认和超时，未在 XNU 上绑定写操作。

    c++ -std=c++17 -Wall -Wextra -Werror kits/rothko/test_gpueb.cpp -o test-gpueb
    ./test-gpueb

K70U 的收、发缓冲相对 SRAM 页分别为 0xe68、0xd90，GPR13 位于 0xd50。[参考消息结构](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/gpu/mediatek/gpufreq/v2/include/gpufreq_ipi.h)中，状态区基址从第 16 字节开始，长度位于偏移 24。只使用 0x7fe70000 起的 16 KiB。MT6991 示例的 GPR13 与接收缓冲偏移不同。F46aq 的设备端仅执行只读查询。

### 无 pmsg 时的窗口复盘

分别在两个 PowerShell 终端启动 ACM 和 WinUSB 监听，输出放在仓库之外。以下命令用于 F46aq 及更新的实验镜像。仅在启用板级查询的镜像上使用 --sample gpueb。

    ./scripts/entry/acm_monitor.ps1 -Timeout 510 | Tee-Object "$env:TEMP/k70u-acm.txt"
    python -B -u scripts/entry/usb_debug.py watch --wait 145 --seconds 400 --processes --health --smp --sample firstio --sample gpueb | Tee-Object "$env:TEMP/k70u-watch.txt"

窗口结束后用同一轮的两个文件汇总。

    python -B scripts/entry/usb_summary.py "$env:TEMP/k70u-acm.txt" "$env:TEMP/k70u-watch.txt"

每一项标出最后一次采样时间或已观测数量。末段增量取同一核心最后两个不同采样号之差。ACM 的 MCOMMIT 携带非黑像素数，没有 pulse 字段，缺包时首条记录也可能晚于实际首帧。USB 复盘不验证 pmsg CRC。

### GPUEB 共享状态初始化

F46ar 在 --lab-meters 上另加 --lab-gpueb。单独的 --lab-meters 保持只读。独立于 USB 输入，首次 B 启动中 ECM 线程运行 45 秒后尝试一次。确认 MFG0 已开启、MFG1 仍处于实测初始状态、GPR13 有值且 GPUFREQ 位空闲后，将首个 16 KiB 共享状态区清零，消费 GPR13，发送命令 0。限时轮询应答 100 ms，不重试，不接管 GPUEB 日志区，不发电源或调频命令。此实验依赖 K70U 当前固件的固定保留布局。

通过 console 查询 gpustatus 和 gpuclock，或在 watch 中加 --sample gpustatus --sample gpuclock。phase 的 0、1、2、3、4、5 分别表示未开始、跳过、等待、命令号匹配、超时、应答命令不符。result_zero 只反映返回槽偏移 16 的值。需要另核对共享状态的 power_control、shaders 和频率字段。收到应答不能证明 GPU 已经上电或执行任务。

### GPUEB 单次身份采样

--lab-gpu-id 依赖 --lab-gpueb。在 ECM 工作线程启动满 60 秒后，仅当初始化已应答、共享状态与本机一致、初始引用数为 0 且 MFG1 保持关断时，发一次命令 6 请求上电。收到成功应答后复查电源、RPC 和 EMI 隔离。通过检查时只读 GPU_ID，产品号匹配才读着色器、tiler 和 L2 的 READY 掩码（偏移 0x140、0x150、0x160）。这些值表示当时的就绪状态。gpustatus 的 shaders 表示共享区的 shader_present，描述硬件配置，两者不要求相同。无论身份检查是否通过，都会请求归还已取得的电源引用。不会修改 OPP、寄存器供电时序或发起 GPU 任务。如果应答超时，不在未完成的 IPI 上叠发请求，需核对共享计数和实际电源域状态。

console 中的 gpupower、gpuid、gpuisolation 查询保存的试验结果，不触发请求。gpupower 的状态 0 至 7 依次为未开始、等待上电、待释放、等待释放、结束、前提不符、超时、应答异常。gpuisolation 返回采样时的 MFG1 和总线保护状态，gpupath 返回查询当时的状态。确认关电需要同时看到释放完成、power_count 归零和实时 MFG1 再次隔离。

从 F46at 起，--lab-gpu-id 在共享状态允许 active-sleep、power_count 为 1 且 active_count 为 0 时，嵌套申请一次运行时激活。由 GPUEB 选取当前工作点。等待至少 5 ms 后再检查 RPC/EMI 和身份寄存器，随后先退出激活再归还电源引用。gpupower 状态 8 至 11 表示等待激活、等待采样、待退出激活、等待空闲。gpuactive 返回固件的激活开关、激活与空闲应答及当前 active_count。gpupeak 保存采样当时的 GPU/STACK 频率、DVFS 标志和 active_count，频率来自共享区，不是频率计测量。未发送的命令返回值保留为 0xffffffff。

F46au 只在同次激活期间取得匹配的 GPU_ID 后，保存两组只读寄存器。gpupresent 返回 shader、tiler、L2 的 PRESENT 低位和支持的一致性协议。gpummu 返回 MMU_FEATURES、VA/PA 位数、AS_PRESENT、CSF_ID 和 MCU_STATUS。主机查询只读取缓存的结果，即使电源已经归还也可使用。未建立 GPU 页表、未启动 MCU，不能据此断定 SMMU 允许访问任何物理地址。寄存器定义可对照 [Linux Panthor](https://codebrowser.dev/linux/linux/drivers/gpu/drm/panthor/panthor_regs.h.html)。

F46av 在同一激活窗口内检查 MMU_FEATURES、AS_PRESENT 的第 0 位、CSF_ID 和 MCU_STATUS。匹配后保存 AS0 与 MFG SMMU 的只读快照。gpuas0 的 sampled 为 1 才表示已读，table_set 仅表示表基址寄存器有非零位，不暴露地址。gpusmmu 返回 IDR0、CR0、CR0ACK、GBPA。先用 gpueb_inventory.py 核对本机设备树中 Mali 与 mfg_smmu 的范围。快照不能证明 DMA 可达性。查询不改页表、隔离或故障状态。

### K70U 实体键映射

将 Android 当前生效的二进制 FDT 通过标准输入传给 `python scripts/entry/key_inventory.py CORE`，CORE 指向 UniXNU 源码目录。脚本检查 SPMI 控制器、SID、Linux 键值、GPIO 控制器和键盘矩阵。不要在会转换二进制编码的终端中转存 FDT。

实机的 mtk-pmic-keys 能力位包含 116 和 114，对应 MT6363 的 power 和 home。K70U 的 home 是音量减。gpio_keys 和 mtk-kpd 均声明 115，分别来自低有效的 GPIO196（去抖 32 ms）和键盘矩阵槽 0。这两路只应产生一份音量加事件。启动时 GPIO196 的 mode=1，对应 [KPCOL0](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/pinctrl/mediatek/pinctrl-mtk-mt6989.h#L1638-L1641)。[MT6989 引脚表](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/pinctrl/mediatek/pinctrl-mt6989.c#L66-L83)中 DIR 和 DIN 每组 32 脚，GPIO196 使用 0x60 和 0x260 的 bit 4。F46ao 的 volup 查询误用了 0xc0 和 0x2c0，该次方向和电平读数作废。复用为 KPCOL0 时应从键盘矩阵槽 0 读取。尚未在 24B156 验证实体键的按下和松开。

### CSF 内存装载与定时器采样

--lab-csf PRIVATE/mali_csffw.bin 依赖 --lab-gpu-id，使用本机 CSF 0.3。构建目录、目标文件、内核与镜像含有机内固件，均应留在私有环境，不能提交。未启用此选项的构建不需要固件。

在电源试验结束且 AS0 快照未发现页表后，USB 工作线程分配一块连续内存。只在 CPU 上生成页表和装载普通页，复查 12 个共享页的地址及读写和禁止执行属性，再清零并归还内存。不会安装页表或启动 MCU。csfstage 返回阶段、分配字节数、共享区相对偏移和长度。阶段 0 表示未执行，1 表示布局未匹配，2 表示分配失败，3 表示连续范围或装载检查失败，4 表示共享映射核对失败，5 表示检查通过。

--lab-meters 首次采集多核快照后，SMPTICK 记录各核最近一次处理 IPI 后的 CNTV_CTL_EL0 低三位及 CNTV_TVAL_EL0 有符号剩余计数。按 CPU 和 sgi 判断采样是否更新。禁用时不解释剩余值。快照仅描述采样瞬间，不能证明两次 IPI 之间的状态。check_smp.py 继续严格检查末两组计数。

### AS0 空闲绑定试验

--lab-as0 依赖 --lab-csf。启用后在激活 GPU 前准备连续内存，采用 [Panthor 的地址空间配置](https://codebrowser.dev/linux/linux/drivers/gpu/drm/panthor/panthor_mmu.c.html) 中的 48 位 VA、4 KiB 页和非一致性设备路径。参考 [固件段映射](https://codebrowser.dev/linux/linux/drivers/gpu/drm/panthor/panthor_fw.c.html)，仅 cached 使用 WB 槽 0，其余普通页含共享区先用 NC 槽 1。CPU 逐行执行 DC CVAC，再执行 DSB SY。没有调整 MFG SMMU、时钟或中断。

在固件激活期间且 MCU 关闭时，用 AS0 的 UPDATE 命令临时绑定页表并读回，然后恢复原来未映射的状态。这个流程只适用于没有 GPU 客户端的首次上电。若不能确认解绑，内存保留至重启。不能用于正在运行的 MCU 或已有 GPU 作业的页表切换。

USB 的 as0trial 返回 phase、pinned、checks、transcfg 和 faults。phase 的 0 至 8 依次为未执行、初态不符、更新中、更新超时、读回不符、恢复中、恢复失败、完成、采到故障。checks 位 0 至 3 依次表示页表地址匹配、内存属性匹配、转换配置匹配、原状态恢复。寄存器回读不能证明 GPU 读取了页表。主机测试见 kits/rothko/test_as0.cpp 和 test_csf.cpp。

### CSF MCU 启动握手

--lab-mcu 依赖 --lab-as0。使用本机固件和已验证的共享内存布局。在 GPUEB 激活窗口内请求 L2，绑定 AS0 后执行缓存清理，核对初始版本为 0、输入偏移 0x2000、输出偏移 0x6000、组数 8、步长 0xa0。MCU_CONTROL=AUTO 后轮询版本和状态。只对已识别的 3.x 接口翻转 GLB_PING 并通知门铃 0，观察输出确认位变化。随后请求 HALT，再禁用 MCU、清理缓存、恢复 AS0、关闭 L2 并归还 GPUEB 引用。参考 [Panthor 寄存器定义](https://codebrowser.dev/linux/linux/drivers/gpu/drm/panthor/panthor_regs.h.html) 和 [固件接口](https://codebrowser.dev/linux/linux/drivers/gpu/drm/panthor/panthor_fw.h.html)。未配置作业队列。

csfmcu 返回 phase、flags、version、status。阶段 0 至 7 分别为未执行、布局不符、等待、故障、启动超时、版本不符、PING 未确认、PING 应答。flags 低四位依次表示已取得版本、PING 成功、已停止、已禁用。csfpower 的 steps 低六位依次表示请求 L2、L2 就绪、启动前清理、MCU 已关闭、停止后清理和 L2 关闭。另有 GPU 和 MMU 原始中断快照以及 MCU 终态。失败时核对 as0trial 的 pinned。未确认 MCU 关闭和缓存清理前不能重用这块内存。

若 USB 工作线程在一次请求中停住，ACM 可独立留下 MCUSTEP。相同的步号和值写入保留日志 MGS、MGV。每条记录只尝试有限次，最后收到的步号只能界定进度。步号 0–4 表示进入试验、检查 L2、发出上电前、上电命令后及就绪。5、6 是 AS0 绑定后及第一次缓存清理后。7、8 位于 MCU 启动命令两侧。9 记录版本，10、11 对应 PING 和 HALT 的门铃。12、13 位于禁用命令两侧，14 汇总阶段和标志，15 为 MMU 中断，16 表示退出前缓存清理完成。19 记录 AS0 处理结果，然后才是 17、18 的 L2 关电阶段，20 为退出点。未收到的标记不可推断成功。

从 F46ba 起，6 同时采样启动前的 MMU 原始中断，21、22 是结束时累计的 GPU 中断和当前 AS0 故障状态，23 仅在 GPU 故障时记录 GPU 故障状态。取得版本且 MCU 已关闭时，24、25 记录组 0 的普通和受保护挂起区大小，26 为流 0 的特性。按 [Panthor 的 MMU 中断定义](https://codebrowser.dev/linux/linux/drivers/gpu/drm/panthor/panthor_mmu.c.html#654)，低 16 位表示故障，高 16 位表示请求完成。两组都保留在诊断数据中。30 加 GpuIdTrial 状态值表示 GPUEB 状态变化，其中 41、33 分别等待退出激活和关电应答，34 表示两次归还已完成。

### 首个计算任务的主机回放

test_csf 还会在独立的主机分配中准备一个固定的单线程 Valhall 存储测试。按本机固件布局共需 11 个页表页，连续分配 933888 字节。只读命令环有 168 字节命令，着色器页只读可执行，结果页可写且禁止执行。地址与数据均固定，USB 不接受指令或地址。着色器按推送常量写 64 位校验值，命令流等待后单独更新完成计数。实机需同时观察输出、完成计数和队列消费位置。主机阶段仅核对页表和编码，不能证明执行。指令字段与描述符布局对照本地 mtk-dimensity-ios-xnu 的 mali.c 中 Valhall 存储测试。

### 单次离屏计算

`--lab-compute` 依赖 `--lab-mcu`，仅用于独占 GPU 的首次启动。用本机 CSF 3.6 接口核对组 0、流 0、两份 0x6c00 字节挂起区和特性。总计 11 页页表、214 页映射、933888 字节连续分配，仍跳过 64 个受保护页。PING 确认后配置进度计时、核心和掉电计时，只申请一个计算端点。流中 168 字节指令调用固定着色器，输出和同步计数起始为零。主机不能指定命令或地址。

MCUSTEP 50 表示 PING 返回。51 报告队列阶段，52–54 为全局、组和流应答，55 为取出位置，56 为观察到的 shader 就绪掩码，57 为组终止确认。停机清理缓存后，58、59 为写回值低、高字，60 为同步计数低字，61 为最终阶段。阶段 0–7 对应未尝试、布局检查、全局配置、组启动、流执行、取出完成、计算通过和错误。只有实际取出 168 字节、组终止、64 位同步计数等于 1 且读回 0x4b37305543534631，才能进入阶段 6。参考 [Panthor 固件接口](https://codebrowser.dev/linux/linux/drivers/gpu/drm/panthor/panthor_fw.h.html) 和 mtk-dimensity-ios-xnu 的 mali.c。

MCU 试验退出时，27、28 记录 GPU 状态和剩余 shader、tiler 电源状态。关闭这些单元和 L2、确认 AS0 恢复后，42–45 记录软复位前状态、复位中断、复位后状态和 AS0 配置。46 记录返回 GPUEB 之前的调度间隔结束。从 F46bc 起，退出激活和关电分别留出 500 毫秒供 USB 继续工作。41 表示已请求退出激活，47 是收到回复时的命令号，32 表示已核对退出应答和激活计数，33 才发送关电请求，34 表示电源计数归零。继续检查完整窗口。

```sh
c++ -std=c++17 -Wall -Wextra -Werror kits/rothko/test_csf_submit.cpp -o /tmp/test_csf_submit
/tmp/test_csf_submit
```

可选的 --lab-gpu-hold 仅用于 --lab-compute 和限时快速复位。MCU 运行后仍执行 HALT、禁用、缓存清理、AS0 恢复和 GPU 软复位。暂时保留 GPUEB 电源和激活引用直到整机复位，跳过已观测到中断的退出激活命令。MCUSTEP 48、gpupower state=12 表示保留，两份归还结果仍为 0xffffffff。功耗可能增加，不能计作正常关电。未启用时沿用配对归还路径。


### G720 离屏渐变与回读

在上述单次计算配置上加 `--lab-offscreen`。保留 `--lab-gpu-hold` 和限时快速复位。省略离屏选项时仍提交 168 字节。启用后，先执行同一标记写回，再用第二个 Valhall 程序把列分量与行分量相加，给相邻像素的红色通道增加 16。96 次双像素写入与原标记共用一个队列，最后执行独立的同步计数更新。地址均来自原有映射，无外部指令输入。两个加法编码可用 [Mesa 466b755b 的汇编器](https://github.com/chaotic-cx/mesa-mirror/tree/466b755bf3dfa5470c7de5b6abd4579567d7ff31/src/panfrost/compiler/bifrost/valhall) 复核。

```text
IADD.u32 r2, r2, r3
IADD_IMM.i32 r3, r2, #0x100000
```

目标是 16 × 12 BGRA8，行距 80 字节。每行前后各有一个 64 位保护字。停机清理缓存后验证 2480 字节队列、终止应答、原标记、同步计数和所有行。MCUSTEP 62、63 的行掩码分别对应像素和保护字，期望均为 0xfff。仅在全部匹配后将实际读到的像素写入 48 条 GPIXEL。主机独立复核单次启动、CRC、GQUEUE、GRESULT、顺序和全部色值，再从回读数据导出 PNG。默认原尺寸，`--scale 32` 仅重复像素方便观察。测试不连接系统 IOSurface。

```sh
python scripts/entry/test_offscreen.py
python scripts/entry/check_offscreen.py PMSG --png gradient.png
```

[rothko_gradient.metal](../scripts/entry/fixtures/rothko_gradient.metal) 是后续 NativeMetal AIR → NIR → Mesa Valhall 的最小计算对照。只使用 buffer(0)、二维全局线程号、整数运算和双像素存储。先在主机上对齐以下约定，再考虑连接 IOSurface。

1. 在独立的 960 字节缓冲区中把每行 80 字节的有效载荷清零，在行内偏移 0 和 72 写小端 64 位保护字 `0x5a96c33c6996a55a`。从缓冲区首字节绑定，基址按 8 字节对齐。板上固定任务的对应起点是结果页偏移 0x200。
2. 对入口 `rothko_gradient` 分派 8 × 12 × 1 个线程。检查 NIR 中的全局调用编号、无符号位运算、目标偏移 `80*y+8+8*x` 和两个连续 32 位分量。每个线程写两个像素，右侧像素的红色分量增加 16。目标后端负责实际 Valhall 描述符、寄存器和 CSF 编码。
3. 等待队列完成、同步和缓存交接，再导出完整 960 字节。运行 `python scripts/entry/check_offscreen.py PMSG --compare-bgra CANDIDATE`，与一次完整的板上回读逐行比较。主机生成的候选只能验证布局与数学结果，不能证明 Metal 编译或执行。
4. F46bw 起可同时指定 `--power held` 或 `--power released`。后者还要求空闲和关电的应答后计数均归零。对接 IOSurface 前需独立验证资源寿命、实际行距、访问权限、同步和失败回退。当前命令通道不接受外部着色器、地址或缓冲区。

启用 `--lab-backlight` 时，`window_summary.py` 给出亮度命令前、返回后及下一次送帧后的 DSIPATH 和 DSIGATE 快照。MT6989 命令模式看 DBG6 低 16 位。0x8 表示等待 RDMA 提供帧数据。DSIPULSE 覆盖整个 submit 调用，包含寄存器检查和轮询，650000 ticks 只限制其中的轮询时间。电源、时钟门控和互斥器读数均为采样值。

### mobile 的登录 shell

24B156 的 mobile 账户使用 /bin/sh，原始 /bin 只有 df 和 ps。用 [Debian 发布的 mksh R59c 源码包](https://deb.debian.org/debian/pool/main/m/mksh/mksh_59c.orig.tar.gz) 单独构建。先在仓库外解压，在 mksh 目录内用与 Dropbear 相同的 ZIG 和 SDK 变量运行 Darwin 配置探测。

```sh
export PATH=/usr/bin:$PATH
export TARGET_OS=Darwin TARGET_OSREV=26
export CC="$ZIG cc -target aarch64-ios -isystem $(dirname "$ZIG")/lib/libc/include/any-macos-any -isysroot $SDK"
export CFLAGS="-Os" CPPFLAGS="-DMKSH_SMALL -DMKSH_ASSUME_UTF8"
export LDFLAGS="-L$SDK/usr/lib"
sh Build.sh -r -M
```

在仓库根目录使用生成的 Makefrag.inc、原始 tar.gz、sh 可执行文件路径和新输出目录。两个脚本均需使用自己生成的可信配置。

```sh
python -B kits/rothko/ssh/build_shell.py --archive "$MKSH_ARCHIVE" --config "$MAKEFRAG" \
  --zig "$ZIG" --lld "$LLD" --sdk "$SDK" --output "$SHELL_OUT" --sh "$SH"
```

产物为 mksh/sh。WinUSB 传输保留端口 22，增加 --port 2222 供无特权服务使用。端口选项只选择同一 USB 对端。服务端和 shell 均需另行通过设备端验收。

### 显示双缓冲分段计时

正常连续提交直接从仍由调用方持有的只读 IOSurface 复制到两个缓冲区，分别使用 4992 和 4880 字节行距。两次复制都成功才计数和提交。非黑像素从源图按实际行距统计。默认不做全屏 MREAD。启动标志仍单独绘制并校验一次。

在定时 CPU 合成实验加 --lab-display-ab。前 24 帧交替使用旧路径和双路直写，第 25 帧起只直写。第 1、2、17、18 帧回读两层做逐像素核对。用 window_summary.py 查看最多 48 帧的分段中位数。MCPY 记录主复制、第二层复制、单独统计非黑像素和 DSI 提交的微秒数。旧路径第二层已含统计。MTAIL 记录离开上一次提交到进入本次提交的间隔、回读阶段及提交后的跟踪与 USB 预览。间隔还含等待、排队和映射，不能用来单独表示用户态渲染时间。未开回读时没有双缓冲一致性的测量结果。

开启 --lab-display-ab 和 ECM 后，使用 usb_debug.py present 读取当前已完成的前 48 份分段计时。设备只返回固定序号的计数，不读取帧缓冲。把输出保存在本地 WinUSB 记录里，用 usb_summary.py ACM文件 WinUSB文件 --display-ab 汇总。仅在该实验模式下使用此参数，按到达帧的路径统计相邻非黑帧的间隔，排除校验帧和漏采间隔，单列第 25 帧起的直写结果。

0042 在 24B156 的 DEVELOPMENT N12 构建中匹配 N12 主层的物理起点、尺寸、深度、零偏移、行距和映射长度。它在 initialize_screen 的原始映射处请求 VM_WIMG_WCOMB，复用控制台虚拟地址。第二层继续走 ml_io_map_wcomb。驱动不为同一物理主层建立不同属性的别名。

开启 --lab-display-ab 后，FBATTR 在画启动标志前各查一次两层起始页。console=1 表示沿用控制台映射。primary 和 packed 是 AT S1E1R 返回的 PAR_EL1.Attr 十进制数值，256 表示翻译失败。这里不记录地址。window_summary.py 按实际 MCPY 标志归类相邻成功非黑提交，排除到达帧执行 MREAD 的间隔，直写从第 25 帧起单列 steady。中位数四舍五入到微秒。pulse=5 仅表示发出启动脉冲后轮询至上限仍忙，不能由此推断物理刷新率。

### 24B156 USB 登录服务实验

在仓库外生成专用 Ed25519 客户端密钥。下面的打包命令只读取公钥。原始缓存取自本机 24B156 的 /System/Library/xpc/launchd.plist，输出目录也放在仓库外。

```sh
python kits/rothko/ssh/package.py --server "$SERVER" --shell "$SHELL_BIN" \
  --public-key "$CLIENT_PUB" --cache "$LAUNCHD_CACHE" --output "$USB_PACKAGE"
```

在启用 --lab-ip、--lab-varstore 和 --fast-reset 的定时实验中，内核构建和 fileset_volume.py 都需传同一份 --lab-ssh "$USB_PACKAGE"。工具检查原有任务集、服务参数和签名页，向实验信任缓存追加独立模块。原始三个模块和系统卷保持不变。0043 将六个文件放在 Data 的 ngpu 下，创建四个只读联合挂载。从 F46bl 开始，须用新版 package.py 重新打包，Program 和首参数均为 /usr/libexec/dropbear。原服务端、shell 和客户端公钥可以复用。服务使用 mobile 身份、USB 专用地址和端口 2222，禁用密码、root 登录和转发。主机密钥保留在 Data 的 db/rothko-ssh/keys。首次连接需独立核对设备主机公钥，连接时保持严格校验。切换 WinUSB 客户端前先释放原会话。

SSHLOAD 第 2 步的 detail 为本次写入文件数，复用现有文件时可以为零。F46bl 起第 3–6 步依次检查 /bin、/usr/libexec、LaunchDaemons 和 xpc。第 4 步要求原有 launchd_cache_loader 与新增 dropbear 同时可见，失败时不发布新任务缓存。SSHLOOK 的 1、2、3 分别表示 PID 1 查找服务、日志和任务缓存。SSHSTART 记录 posix_spawn 返回时到达的阶段，1 为匹配路径，2 为取得子进程，3 为尝试激活映像，4 为映像激活返回零。从 0045 所在版本起，5 为进入 process_signature，6 为该函数返回零。SSHPOL 只记录 PID、已有的 MAC 返回值及代码签名标志。结合 error、SSHEXIT 和实际 SSH 握手判断登录结果。不会记录用户参数或密钥。

### N12 实体键

定时 FT3683 HID 构建可选 --lab-keys。电源和音量减读取 MT6363 SID 4 的 PSC 状态，只确认这两键的四种边沿。音量加根据 GPIO196 复用模式选一路，模式 1 读取已使能的 KPCOL0，模式 0 仅在输入方向读取 GPIO。首次观察到松开后才启用音量加，五个一致样本覆盖至少四个 8 毫秒轮询间隔。独立 HID 设备的 Consumer 报告 2 使用掩码 2、4、8 分别代表电源、音量加、音量减，无按键时为零。

KEYHID 第 3 步记录设备启动，第 4 步记录绑定，第 5 步记录 PSC 设置结果。KEYSCAN 的 volume_state 为 0 时不可用、1 为松开、2 为按下。KEYSEND 记录上报掩码和返回码。用 kits/rothko/test_keys.cpp 检查边沿合并、去重与去抖，实机还需核对每次按下和松开的事件对。

### N12 36 亮度试验

在已启用 --cpu-compositor、--lab-ecm 和 --fast-reset 的实验构建中增加 --lab-backlight。USB 客户端的 backlight 查询仅读取状态。dim、medium、bright 分别请求 512、1500、3000，不能用于 watch 的 --sample。每次只接受一个待执行请求，在下一次复制完源图后处理。没有新提交时请求保持 pending。

N12 36 的普通亮度命令为 0x51 加高字节、低字节。对照 [MT6989 DSI 寄存器](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/gpu/drm/mediatek/mediatek_v2/mtk_dsi.c#L12569-L12578)，在同一显示锁内检查现有帧命令，等待空闲，发送两字队列并恢复原始帧队列。不涉及峰值 HDR 或关屏。

DSILIGHT 和 backlight 的 result 为 1 时交接不匹配，2 为原始帧命令不匹配，3 为清除 START 后仍忙，4 为命令状态未清，5 为看到新的 CMD_DONE 且空闲，6 为等待完成超时。只有 5 提供控制器完成证据。USB 截屏来自源图，无法验证实际亮度。

### F46by 大内存回读

在 F46bx 的 7744 MiB 窗口、120 秒、低日志、ECM 和逐核采样配置上增加 `--lab-ram-sweep`。关闭此选项时没有工作线程入口。ECM 工作线程启动后第 10–15 秒内只尝试启动一次独立内核线程。必须有 7680 MiB 的 XNU 上限及 4096 字节页。只使用普通分配器按 1024 页一批以 KMA_NOPAGEWAIT 取得的页，不扫描原始物理地址。目标同时持有 1,310,720 页。先写入与每个 64 位字的物理地址相关的固定值，再整链回读、比对并清零。每批检查空闲页和已用时间。低于 393,216 页或达到 26 秒就停止继续取页或读写，仍执行整链释放。并发用页可能使两次采样之间的空闲页更低。该时间预算不包含最终归还耗时。

```sh
python3 drivers/RothkoRamMedia/Test/test_ram_sweep.py cc
python3 scripts/entry/check_memory_window.py PMSG --window-mib 7744 --sweep
```

RAMBEGIN 给出目标、起始空闲页和起始时间。RAMCHECK 依次为获得、写完、回读通过的页数。RAMBANK 按 DRAMC 空洞前后分别计数，并给出批次检查的最低空闲页。RAMEND 在归还后给出错误码、空闲页和总微秒数。错误码 1–8 依次为配置、取页预算、分配、读写预算、物理页、内容、计数、线程启动。检查器要求单次启动、正确 CRC、完整窗口和排除区、四条依次出现的记录、完整校验与合理的空闲页恢复量。空闲页差值会受系统并发活动影响。测试不强制页来自特定一侧，覆盖情况以 RAMBANK 为准。

### F46bz 叠加 G720 图层

在 F46by 参数上添加 `--lab-gpu-tile`，保留 `--lab-offscreen --lab-gpu-hold`。普通离屏路径仍为 16×12。新路径在 32×24 渐变的每行两端各放置 8 字节保护值，总计 3456 字节。Metal 参考入口为 `rothko_tile`，网格 16×24，每个线程写一个 uint2。主机 C++ 模拟仅用于比对计算和布局。

```sh
c++ -std=c++17 -DROTHKO_LAB_GPU_TILE=1 kits/rothko/test_csf.cpp -o /tmp/test_tile && /tmp/test_tile
c++ -std=c++17 -DROTHKO_LAB_GPU_TILE=1 kits/rothko/test_csf_submit.cpp -o /tmp/test_submit && /tmp/test_submit
c++ -std=c++17 kits/rothko/test_scanout_tile.cpp -o /tmp/test_scanout && /tmp/test_scanout
python3 scripts/entry/check_offscreen.py PMSG --tile --power held
python3 scripts/entry/check_offscreen.py PMSG --scanout --power held --compare-bgra BUFFER --png OUTPUT.png --scale 16
```

`--tile` 验收队列、独立同步与 GPU 结果。`--scanout` 还要求 GQUIET、MSWAP、MQUEUE、GTILE、MCOMMIT、GSCAN 有序出现。PNG 只包含 GPU 图层，显示提交的证据来自保留日志。电源引用另用 `--power held` 或 `--power released` 验证。

### F46ca–ce 固定 AIR 程序、三组调频和退出试验

在 bz 的参数上添加 `--lab-gpu-air`。按[编译说明](../kits/rothko/metal/README.md)生成主机参考 tile.bgra 并逐字节复核 CsfAir.h。固定程序只向原结果页写入。队列总长 224 字节，两种 32×24 路径的行掩码均应为 0xffffff。加上 `--lab-cpu-all` 时仍需 `--lab-cpu-step`，在原温控和观测窗口内同时核对三组策略。下列命令中的 PMSG、ACM、WATCH 均指同一轮的本地私有文件。

```sh
c++ -std=c++17 -DROTHKO_LAB_GPU_TILE=1 -DROTHKO_LAB_GPU_AIR=1 kits/rothko/test_csf.cpp -o /tmp/test_air && /tmp/test_air
c++ -std=c++17 kits/rothko/test_cpu_all.cpp -o /tmp/test_all && /tmp/test_all
c++ -std=c++17 kits/rothko/test_csf_shutdown.cpp -o /tmp/test_shutdown && /tmp/test_shutdown
python3 scripts/entry/check_smp.py PMSG --cpus 8 --core-sample --all-votes
python3 scripts/entry/check_offscreen.py PMSG --air --scanout --compare-bgra tile.bgra --power held
```

cc 试验将 `--lab-gpu-hold` 替换为 `--lab-gpu-release`，限定 120 秒快速复位、低日志和 ECM。曾观察到固件收到退出请求后 USB 中断，不能假定命令成功。保存独立的 ACM 与 WinUSB 观测，按带 CRC 的保留日志验收。MCUSTEP 47 只表示邮箱出现了回复命令号。32 表示工作线程已核对命令 7 的返回和引用计数，33 和 34 对应发送和确认关电。ACM 缺项时摘要不确认完整归还，最终检查仍要求 GREF 逐步核对并在末尾两个计数均为零。

```sh
python3 scripts/entry/usb_summary.py ACM WATCH
python3 scripts/entry/check_offscreen.py PMSG --air --scanout --compare-bgra tile.bgra --power released
```

F46ce 的 MFG2 时序仅启用于上述 `--lab-gpu-release` 组合。旧版单独启用 `--lab-mcu` 的路径缺少预休眠通知，曾导致 USB 中断，勿用于关电验收。参考驱动的配置命令不返回引用计数。用步骤 69、74 核对 L2 仍就绪时的固件进度和活动计数，70、71 核对命令 17 与匹配应答，72、73、75 核对进度 0x87、PRE_SLEEP 置位和活动计数 2。L2 关停后才应看到 GREF 40 的 1/1，图层提交后再等 GREF 32 的 1/0 和 GREF 34 的 0/0。USB 可通过 gpupower、gpuactive、gpuclock 复读固件共享页。不要在 IDLE 之后采样 GPU 寄存器。

复测使用同一已验签的 boot_b，分别保留两轮独立记录。检查器拒绝逐字节相同的输入。镜像身份由设备端全量回读另行确认。

```sh
c++ -std=c++17 -DROTHKO_LAB_GPU_RELEASE=1 -DROTHKO_LAB_MCU=1 kits/rothko/test_gpueb.cpp -o /tmp/test_gpueb && /tmp/test_gpueb
c++ -std=c++17 -DROTHKO_LAB_GPU_RELEASE=1 kits/rothko/test_csf_shutdown.cpp -o /tmp/test_release && /tmp/test_release
python3 scripts/entry/check_offscreen.py FIRST --repeat SECOND --air --scanout --power released --compare-bgra tile.bgra
```

### F46cf 独立的 GPU 提交与关电记录

仅在 `--lab-gpu-release` 试验使用。保持同一个 WinUSB 会话，在 ACM 步骤 34 之后、WINDOW 结束之前用控制台命令 `gpucheck FIRST.gpu` 取回设备冻结的记录。没有其他会话时也可用下列命令。输出文件必须尚不存在。若尚未完成关电则报告忙，不修改引用。每轮保留独立的主机文件和 boot_b 回读摘要。

```sh
python scripts/entry/usb_debug.py gpucheck --output FIRST.gpu
python scripts/entry/check_offscreen.py FIRST.gpu --air --scanout --power released --compare-bgra tile.bgra
python scripts/entry/check_offscreen.py FIRST.gpu --repeat SECOND.gpu --air --scanout --power released --timing
python scripts/entry/check_offscreen.py PMSG --match-usb FIRST.gpu --air --scanout --power released
```

可选的 `--timing` 要求开头连续记录第 1–48 次提交，每次都有递增的时间戳和完整的 DSI BUSY 周期。逐轮报告首次提交、首个非黑帧和 47 个相邻间隔的中位数。后续稀疏采样不计入，结果不能直接换算成持续帧率。

GPU1 采用小端序。四字节标识和 32 位条数后，每条包含两个 32 位字段（事件编号和 ticket）及三个 64 位数值。最后四字节为设备计算的 CRC32。捕获从本次启动开始，到首次 GREF 34 的 0/0 为止。文件只含固定事件，不能提供 SMP、内存、整机窗口或复位证明。若有同一轮带 CRC 的 pmsg，`--match-usb` 要求两路所有 GPU 和显示事件逐项一致，包括提交时间。双轮检查仅接受同一种格式。真实的两次启动需同时核对独立的启动和回读记录。

### F46cg 中间组调档对照

在 USB 采样中记录 cpu0、cpu4、cpu7 和 lvts0–3，使用本机的 `--lvts-cal` 校准数据。`python scripts/entry/usb_summary.py ACM WATCH` 按请求值分段显示首末观测时间和样本数，分列温度有效值、无效值和未校准行。USB 采样无法确定两次读取之间的退档时刻。全程验收仍需下列 pmsg 检查。

在同一 120 秒低日志配置下，同时启用 `--lab-cpu-step --lab-cpu-all`。默认试验请求 43/39/54 票。单独加 `--lab-cpu-mid-900` 选择 CPU4–6 的 900 MHz 表项，向上取整为 35 票，即 910 MHz 请求。保留 16 路 LVTS 保护和原有工作线程截止时间。实际 PMU 短采样与请求票数分列。

```sh
c++ -std=c++17 -DROTHKO_LAB_CPU_MID_900=1 kits/rothko/test_cpu_all.cpp -o /tmp/test_mid && /tmp/test_mid
python3 scripts/entry/check_smp.py PMSG --cpus 8 --core-sample --all-votes --mid-900
```

不加 `--mid-900` 时仍要求原 39 票。主机同时检查实际调档时长和 8 票恢复，即使提前退档后完整恢复，150 秒资格检查仍会失败。提前退档时用 window_summary.py 查 CPUVOTE、VOTELVT 和 VOTERAW，VALID=0 的原始计数只用于判断保护动作，不换算成温度。

### F46ci 同一 CS0 的两次提交

在上面的 120 秒 `--lab-gpu-air --lab-gpu-release` 配置追加 `--lab-gpu-pair`。默认配置仍为单次提交。主机可独立检查命令布局、队列状态机、故障和日志格式。

```sh
for t in csf csf_submit gpu_capture; do
  c++ -std=c++17 -Wall -Wextra -Werror -DROTHKO_LAB_GPU_TILE=1 \
    -DROTHKO_LAB_GPU_AIR=1 -DROTHKO_LAB_GPU_PAIR=1 \
    kits/rothko/test_$t.cpp -o /tmp/test_$t && /tmp/test_$t || exit 1
done
python3 -m unittest discover -s scripts/entry -p test_offscreen.py
```

在 AS0 发布前写好两段命令和两组独立的输出地址。先把 INSERT 设为 168，观察到 EXTRACT=168 才在原组上将 INSERT 推进到 480。中间 88 字节为 NOP，第二段沿用 224 字节的 AIR 图块。256 字节起点参考 [GT7 的 G925 预取记录](https://github.com/songyingqi12321/mtk-dimensity-ios-xnu/blob/6ddd719/patches/xnu-12377/added/bsd/dev/board/mali.c#L2027-L2041)，本实验不能确定 G720 的预取宽度。两次提交之间不重写命令、描述符或结果，也不重新上电。

EXTRACT 只判定命令消费位置。终止队列组、停止 MCU 并清理缓存后，要求 GFIRST 的标记为 `0x4b37305543534630`，GRESULT 的标记为 `0x4b37305543534631`，各自的同步计数均为 1。任何一项异常都不发布图块。GFIRST 使用单独的日志配额和 GPU1 事件号 14，保留原有 192 条 GPIXEL。验收仍包括显示回读、AS0 恢复和关电。

```sh
python3 scripts/entry/check_offscreen.py PMSG --pair --air --scanout --power released --timing --match-usb FIRST.gpu --compare-bgra tile.bgra
```

缺少 USB 文件时去掉 `--match-usb FIRST.gpu`，单独注明证据来源。`--pair` 检查一次启动内的两次提交，`--repeat` 需要第二次独立启动。

### K70U 双系统与 256 GiB Data 容量核对

参考 [K90 annibale](https://github.com/iola1999/hackios-redmi-k90-annibale) 的启动选择与独立数据卷设计。本机 Android A 用作回退，B 运行定时实验，尚无日常开机选择菜单。仅从 Android A 运行以下只读检查。

~~~sh
python scripts/entry/dual_boot_budget.py --data-gib 256
python drivers/RothkoRamMedia/Test/test_dual_boot_budget.py
~~~

F46ci 回到 A 后实测，4096 字节逻辑块，两个 F2FS 超级块一致，单个映射覆盖整块 userdata，可用 457.302 GiB。按下表估算，Android 分区从 461.365234 GiB 变为 205.363281 GiB。256 GiB 指 APFS 容器容量，实际可用量需扣除文件系统开销。区间均含起点、不含终点。

| 预计用途 | LU2 起点 | 终点 |
| --- | ---: | ---: |
| 保留 Android userdata | 2963712 | 56798464 |
| 新 Data 预留 2 MiB | 56798464 | 56798976 |
| 新 Data 256 GiB | 56798976 | 123907840 |
| 原 unixnu，含 OS、SystemOS、策略和旧 Data | 123907840 | 129150968 |
| 原 flashinfo | 129150968 | 129155064 |

[上游双系统分区工具](https://unixnu.com/zh/porting/dual-system-partition)要求 userdata 位于末尾、无现存 unixnu，且主备表一致。本机已有 unixnu 与 flashinfo，磁盘 GUID 全零，盘尾 8 块全零，misc 早于声明的首可用块，符合[原有布局](handover-f27-f34.md)。检查器核对主表和表项 CRC 并拒绝意外布局。它只输出估算，无写盘功能。

落地前仍需核实 Recovery 的 F2FS 缩容与恢复能力，验证独立卷的 64 位容量、写入边界及 APFS 迁移。在旧 Data 可独立回退的前提下，先验证新卷重开、设置与应用持久化，再接入启动选择。当前内核只允许旧的 2 GiB 写入范围。

### CS0 运行中同步

在 F46ci 之后的同队列实验中，沿用 --lab-gpu-pair。首次 EXTRACT 达到 168 后，CPU 每次使对应缓存行失效，最多观察 5000 次完成计数，并复核 EXTRACT。只有计数为 1 且位置仍为 168 才更新第二次 INSERT。GFENCE 记录这一观察，GFIRST 继续报告停止并清缓存后的结果。若 GFENCE 超时，先检查运行期间的内存可见性，不能从事后读值推断提前完成。

~~~sh
python scripts/entry/check_offscreen.py PMSG --pair --fence --air --scanout --power released --timing --match-usb GPU1 --compare-bgra fixture.bgra
~~~

F46ci 的旧记录没有 GFENCE，应省略 --fence。主机模型另测延迟、计数高位、超时、位置回退与停机后计数变化。

### 五个系统应用的暂存实验

在 F46ci 配置的 fileset_volume.py 命令加 --lab-staged-apps。打包器只接受八核 7744 MiB 的 USB 实验配置，默认不启用。内核补丁 0049 使用上游遍历器，读取 Data 挂载点下方的只读 OS 目录。范围为 Calculator.app、Contacts.app、Files.app、MobileCal.app 和 MobileTimer.app。

24B156 全部暂存内容有 1243458174 逻辑字节，超过本机旧 Data 剩余空间。五个包共 595 个目录、126 个普通文件、17818063 字节。要求 Data 块大小为 4096、至少 128 MiB 可用。临时目录独占创建，每个文件同步后关闭，全部计数匹配才以 RENAME_EXCL 发布到 /private/var/staged_system_apps，再创建独立完成标记。遇到已有目标、未完成临时目录、低空间或复制失败均停止暂存并保留诊断，系统启动继续。不要自动删除已有内容。

~~~sh
python scripts/entry/test_staged_apps.py
python scripts/entry/check_staged_apps.py PMSG
~~~

APPSEED 阶段 1 检查源与空间，4 准备临时目录，10 到 14 对应上面五个包，5 检查总量并发布，6 写标记。2 表示首次成功，3 表示已有标记。已有 Data 可能已经走完首次迁移，需另查系统安装容器、桌面注册和应用启动。暂存成功不能证明应用可用。

### 稀疏 APFS 种子验证

在 Linux 上将实验构建使用的 mkapfs 与 apfsck 加入 PATH，选择支持稀疏文件和 SEEK_DATA、SEEK_HOLE 的临时目录。

~~~sh
ROTHKO_SPARSE_APFS_TEST=1 python3 drivers/RothkoRamMedia/Test/test_stage.py
~~~

空卷 2 GiB 提取 18 个非零页，最大页号 2277，索引和内容与全卷顺序扫描完全相同。空卷 256 GiB 通过 apfsck，提取 35 个非零页，最大页号 27997。两者均验证 NXSB、容器和卷 UUID。测试只创建临时文件。Linux 工具和生成器验证通过，当前手机内核仍使用 2 GiB，尚未验证 256 GiB 卷在设备上的挂载或读写。

从 Android A 只读检查五个包在检查点中的位置，用以下命令验证版本标记、应用标识、主程序名称、长度及 SHA-256。结果 staged 表示仍在暂存目录，container 表示找到应用容器。两者都需要独立的桌面与进程证据。工具不输出其他应用名或容器 UUID。

~~~sh
python scripts/entry/check_varstore.py --diting DITING --staged-apps --validate-plists
~~~

### CS0 运行中追加命令

F46cj 之后的双提交实验把第二段指令保留在 CPU 侧。第一次完成计数为 1 且 EXTRACT 保持 168 才开始写入。先确认环中 [256,480) 全零，写入 28 个固定指令字，清理 CPU 缓存并逐字回读。再次检查 CS0 状态和读取位置，通过后才推进 INSERT。GAPPEND 报告偏移量、校验通过的字节数和目标位置。GPU 是否看到了新内容需由第二个标记、像素和完成计数共同确认。

~~~sh
python scripts/entry/check_offscreen.py PMSG --pair --append --air --scanout --power released --timing --match-usb GPU1 --compare-bgra fixture.bgra
~~~

主机模型通过 27 个提交用例和实际固件布局检查。F46cj 旧 USB 记录可通过 --fence，按预期被 --append 拒绝。实验仍只允许内置程序与固定输出。

### 已暂存应用的一次性迁移请求

参照 [diting 24B156](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/patches/xnu-ios27/ios27-data-init-from-os.patch) 的安装目录和 DataMigration 触发文件。仅在上一轮已完成五个包的复制和程序校验后，给 fileset_volume.py 同时传 --lab-staged-apps --lab-app-migration。缺少旧标记时不请求迁移。

0050 核对 Data 挂载点、目录、现有偏好的类型、属主与长度。创建 containers/Bundle/Application，将 mobile 的 com.apple.migration.plist 独占改名至 db/.rothko-24B156-migration-v1.plist，然后独占创建空的 datamigrator/migrate。触发文件创建失败时尝试恢复原偏好。保留 LaunchServices、安装缓存、同意记录和桌面布局。若已存在保留文件则不再触发。中途断电可能留下保留文件，须检查后再决定下一步。

~~~sh
python scripts/entry/check_staged_apps.py PMSG --migration
python scripts/entry/check_varstore.py --diting DITING --staged-apps --validate-plists
~~~

APPMIG 2/0/0 表示已请求，3/0/0 表示已有保留文件。阶段 4 至 9 依次为检查触发文件、检查偏好、准备安装目录、保留偏好、创建触发文件和关闭，10 至 21 核对目录。失败时另报错误码和恢复错误码。即使请求成功也应复查容器、桌面、启动和交互。

### 256 GiB 持久卷接口与 F46ck 复验

[191cafd](https://github.com/ikun514/K70U-UniXNU-Port/commit/191cafd6395443259cfd5cd97e014c7ee7c73e96) 在 F46ck 打包后修改了容量查询。原先返回 unsigned 字节数，整 4 GiB 的倍数会被截断为零，影响启动时的 Data 检测和块设备容量。现在生成的常量、XNU 声明、运行时返回值及块设备容量都采用 64 位，RAM 分配和单次传输仍有独立上限。

~~~sh
python drivers/RothkoRamMedia/Test/test_vario.py clang++
python drivers/RothkoRamMedia/Test/test_varstore.py
~~~

Windows 上使用 Zig c++ 执行真实的 configureVar、reportMaxValidBlock 和 doAsyncReadWrite，模拟底层传输。2、4 和 256 GiB 的卷首、跨中点和卷尾各 33 块按 32+1 读写，最后一块与预期相同。短缓冲、零长度、越界和溢出请求在传输前被拒绝。该测试未发出 UFS 命令，实际 VarStore 仍锁定旧 2 GiB。新分区的写入授权、迁移、恢复与真机挂载仍需验证。

补充验证 UFS 命令编码。运行 `zig c++ -std=c++17 -O0 -UNDEBUG -Wall -Wextra -Werror drivers/RothkoRamMedia/Test/varstore.cpp -o varstore-test`，再运行生成的程序。Windows 上已逐块遍历原 2 GiB 和预计 256 GiB 的所有起始地址，分别检查读、带 FUA 的写、最大合法批次和多一块的非法批次。新 Data 的最后一个逻辑块是 123907839，预留区只允许通过独立的单块元数据请求访问 56798464。测试程序只组装 10 字节命令，不连接设备。256 GiB 参数只出现在测试程序，手机驱动没有新地址入口。

F46ck 的内核日志与独立 USB 记录按下列方式检查。Android A 恢复后再只读核对 APFS。最后一项使用已固定版本的 diting 解析器，只输出选定应用的位置、校验结果、迁移文件是否存在与缓存数量。

~~~sh
python scripts/entry/check_offscreen.py PMSG --pair --append --air --scanout --power released --timing --match-usb GPU1 --compare-bgra fixture.bgra
python scripts/entry/check_staged_apps.py PMSG --migration
python scripts/entry/check_varstore.py --diting ../UniXNU-diting --after 11862 --staged-apps --migration-state --validate-plists
~~~

### Android A 的 F2FS 文件缩容实验

F46ck 回到 Android A 后，只读检查该机的启动镜像。按 [AOSP vendor boot v4 布局](https://source.android.com/docs/core/architecture/partitions/vendor-boot-partitions)解析 vendor_boot_a。页大小为 4096，平台和恢复片段分别为 41094598 与 14593882 字节。平台片段内有两处 resize.f2fs 链接，均指向同目录 302624 字节的 fsck.f2fs，含 safe resize 帮助文本。启动到恢复环境后的工具可用性、解密和卸载仍待验证。

Android A 运行时的 /system/bin/resize.f2fs 指向 349992 字节的 fsck.f2fs，版本为 1.16.0。实验在 /data/local/tmp 的新临时目录中进行，目标仅为常规稀疏文件。make_f2fs 创建 2 GiB 文件系统，sload_f2fs 写入一个测试文件，fsck.f2fs 检查后用安全缩容模式将目标设为 2097152 个 512 字节扇区。两个超级块的 4 KiB 块数均为 262144，原始值 524288。随后截短临时文件到 1 GiB，再次检查通过。临时文件已清理，未挂载镜像，未单独校验种子文件内容。实验没有改变 GPT、userdata 边界或 iOS Data，无法由此推断现有加密卷可直接缩容。

[K90 双系统](https://github.com/iola1999/hackios-redmi-k90-annibale)把开机选择、只读系统和独立可写数据卷分开。K70U 的 256 GiB 目标沿用这个划分。后续需要在本机恢复环境验证真实几何下的离线缩容与恢复，在镜像中验证 GPT 特例和 Data 回退，再在独立 UEFI 仓库测试开机选择。

### 离线分区表差异检查

`python scripts/entry/dual_boot_budget.py --compare-tables ORIGINAL PROPOSED --data-gib 256` 只比较本地文件，不调用 ADB。每份输入由 LU2 的 LBA 1 至 5 和盘尾八个 4096 字节块依次拼接。文件包含设备标识，请保留在仓库外。检查器不生成分区镜像。

候选方案暂定第 94 项名为 `unixnu_data`，类型与现有 `unixnu` 相同，属性为零，使用独立 GUID。原表只允许变化两项 CRC、userdata 末块和原先空白的第 94 项。其他分区和表头填充必须逐字节保持原样，盘尾保留区仍需全零。

`python drivers/RothkoRamMedia/Test/test_dual_boot_budget.py` 使用内存中的模拟表检查 1、64、128、256 GiB 方案，并验证即使重算 CRC，也会拒绝边界偏移、无关 GUID 或属性改变。通过检查不代表 F2FS 已缩容、数据已迁移或断电后能恢复。真机驱动仍只访问原有 2 GiB Data。

### F46cr 后的等容量 F2FS 往返测试

在 Android A 上从本机 vendor_boot_a 的平台 ramdisk 取出 302624 字节的 fsck.f2fs。两份工具相同。它通过 resize.f2fs 和 dump.f2fs 链接分别调整文件系统、导出文件。这次使用 Android 运行时和系统的 make_f2fs、sload_f2fs，没有启动 Recovery。

实验使用单独的常规稀疏文件。块大小 4096 字节，每段 512 块，每节一段，每区一节，初始 236218 段，主区 235634 段。按 [Linux F2FS 功能位](https://github.com/torvalds/linux/blob/master/fs/f2fs/f2fs.h) 核对 0x1499。启用加密功能并不意味着测试数据已加密。新建文件系统后写入 77824 字节随机文件。缩容采用工具的 safe resize 模式，核对两份超级块后才截短临时文件。恢复时先扩展临时文件，再扩大文件系统。每个阶段均检查文件系统，并重新导出种子文件与原件逐字节比较。

| 临时文件阶段 | 4 KiB 块数 | 主区段数 | 导出文件 |
| --- | ---: | ---: | --- |
| 原始 | 120944128 | 235634 | 一致 |
| 预留 256 GiB 和 2 MiB 后 | 53834752 | 104561 | 一致 |
| 扩回 | 120944128 | 235634 | 一致 |

取三个阶段各自开头的 8192 字节作为离线输入，保存在仓库外。工具比对每个阶段的两个超级块，要求缩小后仅块数、节数、总段数和主区段数发生相应变化，恢复后超级块与原件完全一致。命令中的扇区大小必须来自独立测量。此检查只验证元数据，不能代替文件导出和内容比对。

~~~sh
python scripts/entry/dual_boot_budget.py --check-roundtrip ORIGINAL REDUCED RESTORED --data-gib 256 --sector-bytes 512
python drivers/RothkoRamMedia/Test/test_dual_boot_budget.py
~~~

**扇区差异仍待解决。** 普通文件按 512 字节逻辑扇区处理。真机 LU2、userdata 映射和 F2FS 报告 4096 字节，不能沿用普通文件的扇区数。只读探测已校验三处以及原始段布局。将临时文件记录标为 4096 字节会被拒绝。

另用自动释放的 4096 字节扇区回环设备，分别以新建临时文件和匿名内存文件作后端。两次均在创建文件系统时遇到 I/O 错误。内核有对应 SELinux 拒绝记录。回环已解绑，临时文件已清理，保持 Enforcing。后续需在支持此测试的环境中核实 4096 字节扇区、靠近末尾的已用段、加密卷恢复与断电恢复。扩回空闲空间不能还原被覆盖的数据。没有更改 GPT 或真实 userdata 的大小，iOS Data 依旧是原来的 2 GiB。

### 观察 LaunchServices 缓存改名结果

0058 在 24B156 的 DEVELOPMENT 跟踪构建中增加 LSRENAME。用 `python scripts/entry/check_staged_apps.py PMSG --view --services` 对照 APPLOOK 和 APPEXEC。每类最多 16 条，时间单位为微秒。只读取已成功解析的目标末级名称，匹配普通或带 SystemDataOnly 前缀的缓存格式。不会额外查询路径，日志不含原名、目录名和缓存内容。相同文件名可能来自其他目录，需要对照进程及绝对路径查找。

attempts 表示最后一轮重试中调用 vn_rename 的次数。零次且返回零可能是无操作成功。error 是 renameat_internal 的最终返回值。未到达目标解析、事件缺失或超出配额时不能推断操作结果。改名成功也无法证明缓存包含相应应用或桌面注册完成。

## 4 GiB Data 与 24B156 全量应用

此配置只适用于已核实的 K70U 实验机 sdc93。相对 unixnu 起点，标记位于 16383 MiB，APFS 使用 [16384, 20480) MiB。**两种布局重叠，不能共存**。它不会调整 GPT，也无法原地扩容。若新标记为空，驱动必须先确认整个新范围为零，再写入并回读稀疏种子页，最后提交标记。旧 Data 存在时应拒绝初始化。

在 F46dw 内核构建参数中将容量改为 `--lab-varstore --ram-var-mib 4096`。打包时去掉 `--lab-app-view`，改用 `--lab-full-apps`。不要同时指定 `--lab-staged-apps`、迁移覆盖或 LS 重建开关。此模式在首次 Data 挂载后、launchd 启动前通过上游遍历器复制整个只读暂存目录。每个文件同步后才累计进度。首次有效 B 试启动期间依据文件进度最多续看门狗 180 秒。临时目录、目标目录或标记异常时不会自动清理或覆盖。

24B156 原始树含 52 个 .app 目录，合计 14692 个目录、6016 个普通文件、零符号链接、1243458174 逻辑字节。要求至少 1536 MiB 空闲。完整发布标记为 /private/var/db/.rothko-24B156-apps-full。F46da 记录的 50 个差异项是另一项统计。以下检查分别验证发布与剩余空间，迁移和桌面可用性另测。

~~~sh
python scripts/entry/check_staged_apps.py PMSG --full
python scripts/entry/check_varstore.py --data-mib 4096 --space
python scripts/entry/check_varstore.py --data-mib 4096 --diting DITING --staged-apps
~~~

最后一项在 Android A 只读核对 52 个 bundle 的位置、标识、可执行文件大小和 SHA256，汇总暂存和已进入容器的数量。缺失、重复或二进制不符均报错。

## 常驻启动配置

在 F46dw 的低日志参数上加 `--resident`，保留 `--graphics-seconds 180`。默认构建仍在采样结束后复位。常驻配置只允许首次 B 试启动，不确认 B 槽，不改硬件看门狗超时。Data 挂载、触控绑定、非黑帧与面板脉冲、末次 SpringBoard 和 backboardd 枚举以及最近 20 秒内的 launchd 续期必须全部通过。触控停止、暂存错误、校验失败、块 I/O 错误或空间耗尽会阻止切换。

通过检查后写入 RESIDE，关闭采样窗口与高频系统调用日志，保留 USB、背光和触控工作线程。之后仅有 PID 1 成功派生进程或有效事件返回才能每隔至少 10 秒续看门狗，磁盘活动不能续期。PID 1 退出与 panic 仍走原复位路径。健康运行期间不会生成定时复位的 CRC 尾部。触控失效或桌面进程在切换后卡死但 PID 1 仍活跃时，可能需要人工重启。尚未验证长期温控、休眠、充电或真实待机。

## F46dx 组合构建

版本 328e2a894ced12b2140bea6e6bc9b806edbf5366。在 F46dw 的低日志配置下将容量替换为 4096 MiB 并追加 `--resident`，打包用 `--lab-full-apps` 取代 `--lab-app-view`。保留 8 核、7744 MiB 固定窗口和 7 项私有 USB 测试包。原始系统的 52 个暂存目录各有同名 AppPlaceholders 目录，均与 /Applications 下的 .app 目录不重名。

严格预链接 0 缺失、0 存根。214 个基准分支和 50 个 IOHIDFamily 分支均匹配。内核和预链接输出均检查到 RESIDE 和 APPSTEP。F46dx.offline.bin 为 50790400 字节，SHA256 `c420352270829366830d155c85c18d84be7ae3edc2ba9191146dfe0a7d4f1646`。K70U-F46dx/boot.lab.bin 为 67108864 字节，SHA256 `21eda06921698fb11f4fbd1ffe6b0a6d76e32eefd97c7ba49894b3f1f164b5ad`。AVB 页脚、签名、哈希与 b17201 父布局通过离线检查。

本轮未刷写。真机仍为 F46dw 的 2 GiB Data。主机模拟 24 小时只验证了进度续期和日志抑制。下一次实测需核对实际容量、首次发布、原生迁移、桌面交互和跨过启动窗口后的存活情况。常驻运行时应从在线通道观察，封存 pmsg 的检查脚本仅适用于有完整 CRC 的复位记录。

### 常驻运行检查

从补丁 0066 起，低日志内核进入常驻后复用原有定时器，每 10 秒检查一次 SpringBoard 和 backboardd 的 PID。仅覆盖 USB 内存中的两项读数，进程缺失则写 0，不读取线程或栈，不输出周期日志，不参与看门狗续期。只有启动时的 180 秒检查会决定是否进入常驻。F46dx 镜像只提供静态末次读数，无法通过下面的新版检查。

使用同一次 WinUSB 连接，在目标启动后运行。不要与 USB SSH 同时占用该接口。

~~~sh
python -B scripts/entry/usb_debug.py watch --wait 180 --seconds 600 --processes --health > WATCH.log
python -B scripts/entry/check_resident.py WATCH.log
~~~

检查器要求两个进程的采样都达到 180 秒，之后至少 90 秒持续收到同一次启动的完整状态，两个采样计数各自至少再推进 80 秒。PID 变化、消失或采样停滞超过 20 秒均失败。进程存在不能说明主线程仍能响应。应另测触摸到画面更新的延迟。

## F46ea 常驻与全量应用构建

基于 d7b63faf6ef498fe45c815efc333461b1360eea2，沿用 F46dx 构建参数。与 F46dz 相比，内核改为 `--ram-var-mib 4096 --resident --lab-varstore`，保留 `--graphics-seconds 180`。打包用 `--lab-full-apps` 替换 `--lab-app-view`。无需 LS 重建选项。包含 F46dz 的显示复用、增量预览和 G720 离屏客户端。

第一次在解析阶段因独立清单缺少 0066 而停止。修复后主机在固定 XNU 上应用全部 169 个补丁，新增清单顺序和文件存在性检查。Linux 构建的 systemcalls.o 引用了 rothkoResidentPolling 与 rothkoResidentSample。内核及预链接产物均含 RESIDE 和 APPSTEP。严格预链接无缺失、无存根，214 条基准分支及 50 条 IOHIDFamily 分支均匹配。

| 产物 | 字节数 | SHA256 |
|---|---:|---|
| F46ea.offline.bin | 50794496 | `a5a16a4f333c3ccbc75072364b587cecbd3b4048c60d1e0d8f52f490c19eeaa6` |
| K70U-F46ea/boot.lab.bin | 67108864 | `eefeb19953656a16be969671d1a06fd98165be96e90d8ce8cd5c44a7f93bd8a4` |

已校验本地 AVB 页脚、签名、镜像哈希和 b17201 父布局。仅为离线结果。原始 Data 仍为 2 GiB，旧布局与新容器重叠，禁止直接覆盖。全量应用实际发布、原生迁移、桌面图标数量和常驻运行均待实测。常驻成功时不生成复位 CRC，先用在线检查，返回 Android 后再核对 APFS 和 52 个应用。

## F46ee 触控构建

源码 `1acadbf26289423600335f81cc8bcde349bf4393`，沿用 F46ed 常驻、2 GiB 持久 Data 和 180 秒启动检查。按每次扫描开始时间安排下一个 8 ms 截止时间，超期不追赶。连续 8 次传输失败后发出原有启动错误标记，读错期间每次退避 250 ms。成功后恢复正常节拍。USB status 中 polls 和 reports 独立于 FTSCAN 上限。键盘报告不纳入这组数字。

严格预链接 0 缺失、0 存根，214 + 50 个分支匹配。在 native kernel 中检查到 NativeHidInput::tick 和 _rothkoTouchCounts。F46ee.offline.bin 共 50794496 字节，SHA-256 `5bf2cb32c57beda79164d3b8bf58fbf61210121fdc555b50293876f98956380a`。本地签名 K70U-F46ee/boot.lab.bin 共 67108864 字节，SHA-256 `810284b4ae34f4afd6146fa8aafc30f6aca388b932107ec4ef9466ef281d7050`，AVB 和 b17201 父布局离线通过。未刷入。未包含后续的常驻退出计数或 NativeMaliMetal 0006。

沿用 F46ed 的 watch 与 check_resident.py。两个界面进程的采样时间都超过 180 秒才统计触控节拍。分别报告平均轮询间隔、未推进的区间、成功 HID 报告数与帧号增量。不可从累计增量推算单次触摸响应延迟。

## 常驻应用异常计数

0067 从进程退出路径检查 Preferences、SpringBoard 和 backboardd。仅在成功切换常驻且尚未冻结时，信号原因的 SIGTRAP 增加 USB apptrap，SIGBUS 或 SIGSEGV 增加 appfault。它不抓取栈、地址或进程号，不写入 pmsg，也不续看门狗。启动检查阶段沿用原有异常计数。USB watch 加 --health，check_resident.py 分别报告首末值。计数为三个进程的合计，不能据此识别进程或故障点。F46ee 及更早版本须另查设备的系统报告。

主机用补丁中的 C 代码重放进程名、启动状态、OS_REASON_SIGNAL 和信号选择，再验证计数仅在常驻期间更新。没有用这个测试证明真机异常已修复。

### 256 GiB 独立 Data 的驱动入口

--lab-dedicated-data 和 --ram-var-mib 互斥。此选项配合 --ram-var、
--lab-varstore 和打包时的 --lab-full-apps 使用。它只重开已准备好的独立卷。
构建过程不创建 256 GiB 内存盘，不生成 RamVar.h。XNU 不修改 GPT、
不调整 Android 文件系统，也不自动格式化或回退到 sdc93。

只接受与 dual_boot_budget.py 一致的 K70U 规划边界。第 94 项从 4 KiB
LBA 56798464 开始，前 512 块保留。第一块的标记为
K70U-VAR-3/unixnu_data/512/262144/24B156，后补零至 4096 字节。
APFS 范围为 [56798976,123907840)，必须有预期的 NXSB 容量、UUID 和校验和。
实际手机仍为原始 93 项。没有经过离线加密卷迁移和恢复验证之前，此构建
不能在当前分区表上挂载 Data。主机验证可用 C++17 编译和运行
drivers/RothkoRamMedia/Test/dedicated_data.cpp，另运行 test_vario.py。

### F46ej 的启动参数与独立卷验收

已有 F46ei 4 GiB 卷的 52 个应用均已暂存。携带 0069 的原内核可以直接用
`--lab-app-view --lab-ca-sync --lab-ls-rebuild` 打包，要求实测旧用户
csstore 恰为 10108928 字节并满足 0056 的全部元数据条件。该选项只适用于
一次性保留该缓存。后续视图启动省略重建选项。仅 10158080 字节的相应旧
缓存可选 `--lab-ls-v2`。若其他条件或长度不匹配，先保留原状查证。

针对已离线准备好的 256 GiB v3 新卷，构建阶段使用
`--lab-dedicated-data --ram-var --lab-varstore --fast-reset`。
在原 7744 MiB、8 核、常驻实验配置下，首次发布与视图同启需编入 0070，
打包阶段使用 `--lab-full-apps --lab-app-view --lab-ca-sync`。
禁止同时要求 LS 重建。该组合目前仅通过主机验证。
详见 [F46ej 实机记录](rothko-lab.md#f46ej-从双图标恢复到两页桌面)。

原表的 Android A 预检与本地候选比较可用以下命令。原件和候选均为
LBA 1 至 5 后接末八块的只读片段，严禁当作整盘镜像使用。

```sh
python scripts/entry/dual_boot_budget.py --segments
python scripts/entry/dual_boot_budget.py --compare-tables "$ORIGINAL_GPT" "$PROJECTION"
python scripts/entry/check_varstore.py --data-mib 4096 --space --diting "$DITING" --app-paths
```

只在完成迁移、初始化和重新读取分区表后，才应期待下列检查成功。
必须提供同一设备的原始 93 项 GPT 片段。未分区的实机会在读取 v3 前退出。

```sh
python scripts/entry/check_varstore.py --data-mib 262144 --original-gpt "$ORIGINAL_GPT" --space
```

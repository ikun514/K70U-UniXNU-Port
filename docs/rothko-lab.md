# K70U 实验机记录 · 2026-12-27

早期测试覆盖 Android 用户空间和引导加载程序的命令接口。尚无 iPhone 系统、UEFI 或 XNU 的实际启动记录。实验机使用 A 槽，最初未刷写分区。后续已在 init_boot_a 安装 KernelSU，见运行时内存表。

## 一次性启动在命令阶段被拒绝

Android 属性显示 locked。重启到引导加载程序后，fastboot 直接报告 `product=rothko`、`unlocked=yes`、`is-userspace=no`。boot A/B 各 64 MiB。两种环境的锁状态报告不一致，没有执行解锁操作。

测试对象为 [BootShimEntryProbe.S](https://github.com/ChallengeThePeak/Silicium-Rothko/blob/1042eec40697720087cd0955090766112b243cd0/BootShim/BootShimEntryProbe.S)，用 Zig 0.13.0 交叉汇编，关闭 pstore 和立即复位，延时 15 秒。使用 [v4 打包工具](../scripts/build-entry-probe.py)生成 8192 字节的 `test.ram-only.img`。它只用于临时加载，**禁止刷入任何分区**，持久启动可能陷入复位循环。

fastboot 28.0.1 传输成功，设备在执行 `boot` 命令时返回 `FAILED (remote: 'unknown command')`。探针没有执行。发送正常重启命令后约 33 秒确认 Android 启动完成。相同环境不再重试这个命令，换内核也无法验证被拒绝的入口。

下一步先确认这台设备上可用的非 LK 引导和恢复路径。上游 [高内存驱动](https://github.com/ChallengeThePeak/Silicium-Rothko/blob/1042eec40697720087cd0955090766112b243cd0/Platforms/Xiaomi/rothkoPkg/Drivers/RothkoHighMemDxe/RothkoHighMemDxe.c#L33-L38) 使用固定的大内存布局。本机 Android 可用内存约 10.9 GiB，无法照搬该布局。普通 shell 不能读取保留区和显示缓冲区的地址。未核实地址前，不运行依赖这些地址的早期写入代码。

## Android 硬件基线

| 观测对象 | 本机结果 | 对适配的影响 |
| --- | --- | --- |
| 显示 | 1220 × 2712，DSI0 的 panel2@1 绑定 n12_36_02_0b_dsc_cmd | 以该面板为本机候选。还需核实缓冲区基址、跨度及刷新接口 |
| 触控 | SPI6.0 绑定 focaltech_ts，10 个槽位，X 为 0–121999，Y 为 0–271199 | 旧 Goodix 初始化不适用。Android 轴范围不能直接当作 SPI 报文格式 |
| UFS | 平台驱动绑定 112b0000.ufshci | 只证明控制器地址，继续停用 XNU 存储 |
| CPU | 八个在线，频率策略分为 4+3+1。CPU0–7 分次实测 CNTFRQ 为 13 MHz 且计数递增 | 未验证 XNU 中断投递 |
| 用户空间 | Android 页大小为 4096，内核公布 PACA 和 PACG | 未验证新 XNU 的 MMU 交接和指针认证 |

Android 的 CPU 节点名称依次为 `0,1,2,3,100,101,102,200`，公共 DTS 的 reg 序列为 `0,100,200,300,400,500,600,700`（十六进制）。节点名与 reg 是不同信息。随后从对应版本 vendor_boot 的基础 DTB 读出，各节点 reg 依次为 0x000、0x100 至 0x700，与 ADT 一致。Android 普通 shell 仍不能读取运行时 reg。

[计时程序](../scripts/android-cpu-check.c)用 `zig cc -target aarch64-linux-musl -O2 -static -s -Wall -Werror scripts/android-cpu-check.c -o ../cpu-check` 编译。该程序只变更自己的线程亲和性，默认检查八核，也可用参数 0–7 单测指定核心。退出状态非零表示没有覆盖全部指定核心。报告的结果仅代表这一台手机。

CPU7 首次跟随全核测试时未能绑定。新增定向检查后，在 Android Dozing 状态运行 taskset 80 ./cpu-check 7，允许掩码只有 CPU7，实际采样却落在 CPU6 和 CPU0。将设备唤醒后用相同参数观察，初始和等待后的 CPU 均为 7，CNTFRQ 为 13,000,000，20 ms 等待期间计数增加 260,828。已恢复息屏状态。两次状态不同，具体调度策略尚未确认。

## 离线 ADT

准备[固定依赖](iphone-check.md)后即可单独从公开 DTS 生成并回读测试 ADT。

```sh
dtc -i ../deps/soc/dts -I dts -O dtb -o ../rothko.dtb dts/rothko.dts
python3 scripts/check-iphone-adt.py ../deps ../rothko.dtb
```

本轮生成 13,960 字节、20 个节点，识别为 iPhone18,2、phone、arm64e。核对了 GIC 地址转换、PSCI、八个 CPU、256 字节随机种子与空的启动内存映射。板级覆盖项移除参考配置的根卷匹配请求，保留系统构建元数据。测试采用合成标识和公开 DTS 的 7 GiB 窗口，禁止部署。

## 本地固件与 ADT 对照

将同版设备的 vendor_boot.img 和 dtbo.img 放在仓库之外，使用单条命令对照。仅支持该机 v4 vendor_boot 和单条目 v0 DT 表。脚本只读取表和设备树，默认不输出任何文件。

```sh
python3 scripts/check-iphone-adt.py ../deps ../rothko.dtb --android-images ../images
```

本次对照通过八个 CPU 的 reg、PSCI 调用方式、GICv3 分发器与重分发器窗口、13 MHz 时钟和定时器中断参数。UFS 寄存器窗口在 0x112b0000，长度 0x2a00。脚本通过符号表解析 DTBO 中的 DSI0 和 SPI6 片段，未模拟引导时的动态修改。

SPI6.0 的设备树时钟上限为 15 MHz，FocalTech 支持 10 个触点，每像素 100 个单位。两轴上界加一后分别除以 100，得到 1220 和 2712。最大坐标超过 16 位，不能直接套用旧设备的 16 位报文解码。仍需确认实际 SPI 数据包的编码。

静态内存声明不同。基础 DTB 仅描述从 0x40000000 开始的 1 GiB，公开板级 DTS 描述同一起点的 7 GiB。程序单独报告这项差异。CPU 和中断检查通过不表示可部署。

## A/B 状态

引导加载程序报告 A 槽 successful=yes、unbootable=no，B 槽 successful=no、unbootable=yes、retry-count=0。B 槽存在启动分区，但无法作为已验证的回退系统。未切换槽位或写入分区，手机仍从 A 槽正常启动。

## 在 Android 进程中检查 DarwinBoot 加载布局

本次将 [DarwinBoot 的固定版本](https://github.com/UniXNU/DarwinBoot/tree/e27fa7b0708023282b7bc9850e2b913efe96b51c/DarwinBootPkg/Driver) 中的 ParseKernel、AdtNode、AdtWindowConsistent 和 PlaceImage 编译成 ARM64 用户空间程序。使用 Linux C 库适配只读解析所需的基础类型和内存操作。在同一台实验机上输入 [c94ea72 的原生内核](linux-build.md)和 13,960 字节的合成测试 ADT。程序只在进程堆上排列段，未执行内核指令、申请固件物理页或调用 ExitBootServices。

| 结果 | 实测值 |
| --- | --- |
| 解析程序退出状态 | 0 |
| 非空映射段 | 10 个，Mach-O 另有 8 个零长度段 |
| 入口相对内核基址的偏移 | 0x54a490 |
| 启动参数、设备树相对偏移 | 0x17b8000、0x17bc000 |
| 本次布局占用 | 0x17c0000，即 23.75 MiB |
| 缺省连续窗口、32 MiB 对齐后的偏移 | 256 MiB、0x1004000 |

按上游 [AllocateWindow](https://github.com/UniXNU/DarwinBoot/blob/e27fa7b0708023282b7bc9850e2b913efe96b51c/DarwinBootPkg/Driver/DarwinBoot.c#L565-L604) 的对齐规则检查[旧固件静态表](https://github.com/ChallengeThePeak/Silicium-Rothko/blob/1042eec40697720087cd0955090766112b243cd0/Platforms/Xiaomi/rothkoPkg/Library/MemoryMapLib/MemoryMapLib.c)，Free 03a 和 Free 16 的大小在纸面上满足要求。这两段仅作为离线对照，不能硬编码为实机地址。下一步需取得启动当次的 UEFI 内存描述符、保留区及固件输入范围，排除交叠。

### 构建和输入格式

使用 Zig 0.13.0 和上述固定提交的可信 DarwinBoot 源码。输出在仓库外。

```sh
python3 scripts/build-loader-check.py ../DarwinBoot/DarwinBootPkg/Driver ../load-check
```

只对无 ramdisk、无额外组件的测试组合使用。向程序标准输入依次发送两个 32 位小端长度值、Mach-O 数据和 ADT 数据。以下命令用于已放置这三个文件的 Android 临时目录。完成后清理本次生成的临时文件。

```sh
set -o pipefail
emit_size() {
  n=$(wc -c < "$1")
  for shift_bits in 0 8 16 24; do
    printf "\\$(printf '%03o' "$(( (n >> shift_bits) & 255 ))")"
  done
}
(emit_size macho.data && emit_size adt.data && cat macho.data adt.data) | ./load-check
```

退出状态 2–3 表示输入长度或传输异常，4 表示内核解析失败，5–6 表示 ADT 解析失败或包含不支持的组件，7–10 表示内存窗口或布局检查失败。本轮旧版 Windows adb 的直接二进制标准输入传输中断，改用手机本地管道后完成解析。手机上的三个临时文件已删除。

## B 槽与独立测试卷

在目标机执行 `lpdump --slot=1`，10 个 B 槽逻辑分区的 Extents 均为空。fastbootd 报告快照状态 none，system_b 与 vendor_b 大小为 0。vendor_boot_b 容量为 64 MiB，未得到可用的 max-fetch-size，无法判定分区内容。退出 fastbootd 后 Android 从 A 槽正常启动。

依据 [AOSP 的 A/B 说明](https://source.android.com/docs/core/ota/ab/ab_implement)，设置活动槽会清除该槽的不可启动标记并重置重试计数。[Virtual A/B](https://source.android.com/docs/core/ota/virtual_ab) 中的动态分区可以依赖快照。修改标记不会创建缺失的系统数据。当前没有经过验证的独立 B 槽启动载荷，保留 A 槽活动状态。

### 生成离线 FAT32 测试卷

使用 Python 3.12。先按本页 ADT 流程加上 `--output ../rothko.test.adt` 生成合成测试树。原生内核可取自[主机构建](linux-build.md)。可选的 `--android-images` 仅读取同版 boot、init_boot 和 vendor_boot 的 v4 头部。

```sh
python -m pip install pyfatfs==1.0.5 "setuptools<81"
python scripts/build-test-volume.py ../kernel.macho ../rothko.test.adt ../rothko.test.fat --android-images ../images
```

卷内的 EFI/UniXNU/unixnu.toml 指向 Payloads/kernel.macho，旁边放置 kernel.macho.adt。已回读目录、菜单路径与文件大小。测试卷不含 UEFI、系统预链接结果或 Android 启动头，不能写入分区。

| 计算项 | 字节 |
| --- | ---: |
| FAT32 测试卷 | 41,943,040 |
| 三个 ramdisk 各自向上对齐到 4096 后的合计 | 100,425,728 |
| 旧 113 MiB initrd 窗口的理论余量，未计 bootconfig | 18,063,360 |
| 64 MiB boot 扣除一页头部与测试卷后的余量，未计压缩固件与尾部 | 25,161,728 |

以上为静态估算。实际拼接顺序、对齐、保留区和启动当次可用容量还需分别验证。

### 模拟拼接后的卷定位

```sh
python scripts/locate-test-volume.py ../images ../rothko.test.fat
```

本项独立测试在电脑内存中按 vendor ramdisk、测试卷、init_boot ramdisk 的顺序直接拼接，不增加填充，不生成含厂商内容的磁盘文件。模拟总长度为 100,421,969 字节。扫描器依据测试卷标、FAT32 参数、映射范围与 EFI 根目录项定位唯一卷，随后从卷内打开菜单、内核头和 ADT。它不要求 FAT32 卷起点与外层 ramdisk 的扇区对齐。

本次测试卷位于字节偏移 55,688,480，除以 512 余 288。该结果只适用于本次模拟输入。按 512 字节步长从外层起点扫描会漏掉这个卷。后续固件应在已确认的 initrd 边界内定位候选卷，并且只发布定位到的那段只读数据。不得用模拟偏移代替实时测量。

[K70U 的原始固件配置](https://github.com/ChallengeThePeak/Silicium-Rothko/blob/1042eec40697720087cd0955090766112b243cd0/Platforms/Xiaomi/rothkoPkg/UniXNUConfig.dsc.inc)描述零偏移和零长度下的自动查找行为。本轮固定的 [UniXNU 内存盘驱动](https://github.com/UniXNU/UniXNU/blob/988d8affbe863b62a4101cef5164b8acfd1e555e/package/UniXNUPkg/Driver/UniXNURamDiskDxe/UniXNURamDiskDxe.c)普通路径使用 initrd 的起点。主机定位器不改变该驱动，尚无实机 UEFI 取卷结果。

### 固件只读内存盘驱动

[独立固件分支](https://github.com/ikun514/Silicium-Rothko/tree/0f08addbe74752854511cfe7159b5d698ee232a5/Platforms/Xiaomi/rothkoPkg)在 `iphone-reference.toml` 的 `firmware_lab` 中固定。独立构建时使用这份源码和同级目录 UniXNU 核心仓库。`board.toml` 中的上游地址仍是历史基线，不会自动切换分支。固件清单选用 RothkoRamDiskDxe 和独立 DarwinBootPkg，去掉了 UFS、SCSI 和针对 24 GiB 机型的内存扩展驱动。

驱动读取 x0 交接的设备树及 chosen 中的 initrd 边界，只有在既有保留窗口内找到唯一的 K70UTEST 卷时才发布只读 Block I/O。Zig 0.13 独立编译出了 AArch64 目标文件。Android 实验机上执行 `rothko-dxe-check K70U-iPhone27-native.test.fat`，用模拟的 HOB、设备树和启动服务调用同一驱动入口。卷起点为 55,688,480 字节，读到 81,920 个扇区，首尾读取正常。截断、重复卷、越界和写请求均被拒绝。

这次运行没有进入 UEFI。真实保留区、initrd 位置和显示缓冲区仍需确认。早期 SEC 会向预设 pstore 地址写入，调试配置还会清屏。不能用该结果推断镜像可刷。没有改动槽位或 LK。

### UEFI RELEASE 构建

[固件源码 db63110](https://github.com/ikun514/Silicium-Rothko/tree/db6311053464bbd1dbbfe313ce7b8d14eb68eed7) 在 Ubuntu 24.04、Clang 18.1.3、Python 3.12.3 环境下完成了 [AArch64 RELEASE 构建](https://github.com/ikun514/Silicium-Rothko/blob/e6d3b1e/Platforms/Xiaomi/rothkoPkg/README.md)。输出 `SILICIUM_UEFI.fd` 为 2,097,152 字节。构建工具检查了 54 个模块。RELEASE 的 SEC 使用 MDEPKG_NDEBUG 和空调试库，跳过原有早期 pstore 与清屏操作。显示驱动要求实时设备树提供完整缓冲区信息，并检查扫描层。

解开实际 FD 的 LZMA 引导区段后，在内层 FV 的下列文件偏移找到了对应模块。构建报告也列出了 DiskIoDxe、PartitionDxe 和 Fat。未选入 MtkUfsDxe、UFS 直通、SCSI 和 RothkoHighMemDxe。

| 内层偏移 | 模块 |
| --- | --- |
| `0x263C20` | RothkoRamDiskDxe |
| `0x268C80` | DarwinBoot |
| `0x2FDF50` | UniXNU |

本次没有封装 Android boot 镜像，没有在手机上运行 SEC 或跳转内核。栈、堆和实际保留区的对应关系仍未确认。请勿将 FD 写入任一手机分区。

### v4 离线样本与 DXE 仿真

[独立引导页与指令仿真器](https://github.com/ikun514/Silicium-Rothko/tree/48c5c0c8e14e55abd0dd564f724ab4ef44ee3163/Platforms/Xiaomi/rothkoPkg/BootShim)使用同版本 Android 镜像的头部字段。原通用引导页把固件基址填入了 [ARM64 Image 加载偏移](https://docs.kernel.org/arch/arm64/booting.html)。实验机配套内核的偏移为 0，标志为 0xA。新引导页仅接受 0x40000000 的源地址，将紧随其后的 FD 复制到 0x40400000。任何其他源地址或未通过边界检查的交接都会进入等待循环。不能拿它试刷。

使用 Zig 0.13、Python 3.12、Unicorn 2.1.4 和 lz4 4.4.5，先按固件仓库的说明编译引导页和执行仿真，再从设备仓库执行下列命令。将本地配套镜像目录、引导页、db63110 固件以及 40 MiB 测试卷路径传入脚本。

```sh
python scripts/build-uefi-lab.py "$IMAGES" "$SHIM" "$FD" "$FAT" ../K70U-48c5c0c.offline-v4.bin
```

样本采用原机 legacy LZ4 格式，压缩内核区为 338,158 字节，FAT 偏移 344,064，样本总长 42,287,104 字节。回读解包已验证。样本不包含厂商组件，内含合成 ADT 和未做系统预链接的内核。尚未确认本机是否传递 boot 内附加的 ramdisk，实际 initrd 的位置、组成和保留区未知。

仿真从引导页开始，读取配套 vendor_boot 的基础设备树。七种无效输入在第一次写入前停止。有效输入保留 x0，完成固件搬移和清栈，到达 SecEntry 0x40402404。按非安全 AArch64 EL1 状态初始化后，固件启用了 MMU，并在 0x40681688 建立记录设备树地址的 HOB。ArmGicDxe 执行至 0x40AEADBC，读取 0x0C400004 的 GICD_TYPER 时因缺少硬件模型停止。没有模拟寄存器返回值，也没有执行 XNU。

实机 Android 的 `/proc/interrupts` 显示 GICv3 上的 arch_timer 为 27、SPI6 为 303、ufshcd 包含 313，触控走 mtk-eint 4。观察到的最大 GICv3 编号为 982，不能由此推定完整的 GICD_TYPER 值。设备仍在 Android A 槽。

## 运行时内存表

在 12 GiB 实验机上用机主提供的 KernelSU v3.3.1 和同版本 Android 的 init_boot 生成 LKM 镜像，写入 `init_boot_a` 后 A 槽正常启动。Root 读取实时 FDT，SELinux 仍为 Enforcing。未改动 LK。读取 B 槽发现 boot、init_boot、vendor_boot、dtbo 有相应头部，逻辑分区为空的结论不变。

```sh
adb exec-out su -c 'cat /sys/firmware/fdt' | python scripts/check-live-map.py ../UniXNU ../Silicium-Rothko/Platforms/Xiaomi/rothkoPkg/Library/MemoryMapLib/MemoryMapLib.c
```

命令需要保留二进制管道。设备树为 544,513 字节，DRAM 范围为 [0x40000000, 0x340000000)。本次 initrd 范围为 [0x66F00000, 0x6A73EBBC)，显示缓冲区为 [0xFD91F000, 0xFFFFF000)。Linux 报告 GICv3 有 960 个 SPI、224 个扩展 SPI，CPU0 至 CPU7 的重分发器从 0x0C440000 起，步长 0x20000。

**禁止刷入 db63110 FD 和基于它的旧样本。** 实测固定保留区与旧分配表存在以下交集。

| 旧范围 | 使用者 | 冲突区间，右端不含 |
| --- | --- | --- |
| Free 05 | ADSP | 0x7C000000–0x7D000000 |
| Free 14 | SSPM | 0x9BEF0000–0x9C000000 |
| Free 15 | MET | 0x9F17F000–0x9FC6F000 |

[固件修正 4dffe3f](https://github.com/ikun514/Silicium-Rothko/commit/4dffe3f422f856a3cfbe9d183fc0dc051ea57dd7)截短三个范围。对照本次开机的 57 个固定保留区和 FDT 保留表，26 个系统内存范围均无交集。检查不涵盖后续动态分配，其他固件或其他启动时的保留区可能变化。

### XNU 入口返回测试

该实验单独测试 c94ea72 构建的原生内核。使用 Zig 0.13 汇编 `scripts/entry/return.S`，由 `scripts/entry/pack.py` 将十个非空 Mach-O 段装入实验窗口，并将 K70U 配套 Linux 的入口分支指向诊断页。原生 XNU 的 LC_UNIXTHREAD 入口为 0x4294E490，分支到 0x4295005C。原始代码在这里读取 boot_args、计算页地址，随后 0x4295008C 的一条指令被替换成诊断返回分支。测试在切换 XNU 页表之前结束，保留 Linux 的设备树指针和原始入口 0x41BFA460。

`scripts/entry/emulate.py` 用 Unicorn 2.1.4 验证 EL1 和 EL2 下的路径。对于无标记或重复标记的设备树，诊断页直接交回 Linux。存在唯一标记时，原始入口和后续 12 条原生指令执行完毕，诊断页检查启动参数寄存器，把 x25 的页地址与异常级别组合为 8 个十六进制字符，写入替代 pending! 的字段。该值只在返回路径动态产生。仿真本身不证明实机执行。

本测试不依赖 UEFI、B 槽逻辑分区或 XNU 的外设驱动。它不会启动 iOS 用户空间。测试样本含本地系统镜像和合成 ADT，仅供本机实验，不发布。

### 入口样本首次上机

**撤回实机使用。** [842a7f6](https://github.com/ikun514/K70U-UniXNU-Port/commit/842a7f6845c577320e87c4dadeca1376fc4059f8) 生成的 `xnu-return-02.img` 使用标记 c94ea7，文件大小 32,014,336 字节。内核区解压后大小 0x03BC0000。测试前确认 boot_a 的头部和原始压缩内核与本地配套 boot.img 一致。A 槽 Android 和 KernelSU 正常，未命中标记。

硬件 Fastboot 对 boot_a 的写入与重启均返回 OKAY。观察窗口内没有检测到同一设备的 ADB 或 Fastboot 接口。没有取得预期的启动参数标记，尚不能判断内核是否解压、是否到达诊断页或 XNU 入口，也不能定位到具体指令。仿真只覆盖到交回 Linux 的第一条指令，未包含启动加载程序及后续 Linux 初始化。此次测试不含 UEFI。未写 LK、vbmeta、B 槽或分区表。

#### 超时后的 USB 记录

Windows 设备到达记录显示 MediaTek USB Port 在相对时间 0、57、115、172 秒出现，分别停留约 5、5、5、4 秒。该窗口没有新的 Android Bootloader Interface 连接记录。普通 Fastboot 无法通过这种短暂的串口执行恢复。未向串口写入数据。端口出现不能证明到达 XNU 或判定具体复位原因。

恢复目标为原先核对过的同版本 Android `boot.img` 和当前设备的 `boot_a`，保留 KernelSU 所用的 `init_boot_a`。恢复完成后先核对 A 槽启动状态及上一次启动的 pstore 标记。禁用整包恢复和任何可能改写 LK 的流程。

### A 槽恢复与故障定位

机主通过实体按键进入硬件 Fastboot 后，核对型号 rothko、当前槽 A、boot_a 64 MiB，仅写回此前与在用内核及头部匹配的配套 Android boot.img。重启后 sys.boot_completed 为 1，槽位为 _a，内核为 6.1.162-android14-11-gddab21e1a7ae。KernelSU 仍返回 uid 0，SELinux 为 Enforcing。没有改写 init_boot_a、LK、vbmeta 或 B 槽。

恢复后读取厂商启动记录，发现六处 boot_a 的 vbmeta 头无效错误和六处 g_boot_info.hdr_loaded 断言失败。正常启动记录则加载了三个启动头部，随后解压并跳转 Linux。此前测试输出只有 Android v4 主体，缺少配套镜像尾部的 GKI 证书区与 AVB 元数据。失败发生在加载阶段的解释与现有记录一致。记录没有测试版本标记，不能逐一归因。pstore 中也没有读到 c94ea7 的返回标记，不能声称执行了 XNU。

### 离线检查启动镜像

```sh
python scripts/entry/boot_layout.py /path/to/boot.img /path/to/vbmeta.img
```

仅用于本次配套的 64 MiB K70U Android 镜像。v4 签名长度字段为 0，按页对齐的 Android 主体在 16,650,240 字节处结束。接下来 16,384 字节包含 boot 与 generic_kernel 两份证书。外层元数据位于 16,666,624，长度 1,728 字节。AVB 页脚位于分区末尾。上级元数据中的 boot 链公钥字段与配套镜像一致。

实测使用内存中读取的 vbmeta_a 进行结构对照，原镜像通过。32,014,336 字节的撤回样本、将它补零到分区长度的内存样本及 42,287,104 字节的旧 UEFI 离线样本均未通过。检查器只读格式和长度，不验证签名有效性，也不赋予刷入许可。任何更新后的启动镜像都需要由配套 ROM 的正常签名流程重新生成并验证。原镜像的证书不能直接用于修改后的载体。参考 [AOSP AVB](https://android.googlesource.com/platform/external/avb/+/master/README.md)。

### 独立工程签名样本 0a4875

保留已恢复的 A 槽。实验使用 c94ea72 原生内核、0a4875b 的入口打包器和新标记 0a4875。三把独立私钥存放在仓库外的受限目录。文件名为 boot.pem、gki.pem 和 root.pem，分别使用 RSA 2048、4096、4096 位。需要 AOSP avbtool 1.3.0 和 PATH 中的 OpenSSL。输出目录必须尚不存在。

```sh
python scripts/entry/lab_sign.py /local/0a4875.offline.bin /local/lab-keys /local/avbtool.py /local/rothko-0a4875-offline
```

生成的 boot.lab.bin 为 67,108,864 字节。主体长 32,014,336 字节，两份工程证书共 4,736 字节，补齐到 16 KiB 后在 32,030,720 处写入 1,408 字节的外层元数据。工程镜像只声明实验标记，不继承系统构建指纹。boot-parent.lab.bin 只含 boot 的链描述符，索引为 3，供主机检查。两份文件均不可直接刷写。没有发布私钥、系统镜像或设备原始日志。

本次只检查结构与公钥字段。两槽现有 boot 链公钥字段均不同于工程密钥。启动参数记录为 unlocked 和 orange，与先前硬件 Fastboot 的解锁状态一致。Android 属性显示 locked 和 green。B 槽 vendor_boot v4 的第二个片段为 14,593,882 字节的 recovery。该片段的存在不能证明 recovery 能独立启动。没有切槽或写入分区。

### B 槽原镜像与切槽读数

本轮没有下载或写入任何手机分区镜像。B 槽原 boot 的压缩内核为 16,645,194 字节，完整 v4 主体为 16,650,240 字节。vendor_boot 含 41,094,836 字节 type 1 和 14,593,882 字节 type 2。与 init_boot 的内容合并检查，找到 238 个内核模块、recovery、adbd、fastbootd 和 shell。仅凭这些文件不能确认 recovery 可以启动。

硬件 Fastboot 对选择 B 返回 OKAY，当前会话仍显示 A、B 不可启动、0 次重试。脚本误把旧读数当成已恢复 A，执行了普通重启。重新连接硬件 Fastboot 后实际显示 B、B 可启动、剩余 2 次。没有验证 fastbootd。已明确选择 A，重启回硬件 Fastboot 重新读取到 A 可启动，再正常重启。A 槽 sys.boot_completed 为 1，KernelSU 返回 uid 0，SELinux 为 Enforcing。A 已标记成功，B 优先级较低且未标记成功。未刷写 LK 或任何启动分区。

保留的 console-ramoops-0 在 1.927092 秒处显示 init 退出，exitcode=0x00007f00，随即 panic。缺少槽位和实验版本标记，不能锁定到某一轮，也不能证明具体缺失的依赖。后续切槽需在单独的硬件 Fastboot 会话确认实际结果。不要直接启动空逻辑分区的 B 槽 Android。

可选的 Linux 日志读取器 scripts/entry/init.c 只服务于返回路径。将 LAB_TAG 定义为六位十六进制字符串。Zig 0.13 以 aarch64-linux-musl、静态、无 libc 编译生成 2,224 字节 ELF。Unicorn 模拟系统调用分别注入同版本完成值、pending! 和其他版本，输出对应完成值、pending!、missing! 并请求 bootloader。未作为 PID 1 上机。只有 XNU 中发出的标记才能支持入口归因。

### 对照上游原生入口日志

本机 FDT 保留的 pstore 与 4dffe3f 固件表均为 [0x48090000, 0x48170000)。启动参数显示 console_size 为 0x40000，pmsg_size 为 0x80000。按该布局推算 pmsg 为 [0x480f0000, 0x48170000)。只读脚本 scripts/check-live-map.py 已接受真实 FDT，并拒绝内存中改小 pmsg 或移除 pstore 名称的两个样本。没有读写物理环形缓冲区。头部状态、跨重启保留及 24B156 入口记录仍需实测。详见[参考方案差异](mt6989.md#把可复现的步骤和实机记录分开)。

### 可选的 M01 外部菜单

主仓库最小菜单不要求 FAT 卷。本次按 K70U 固件作者的早期分卷实验另做可选的配置读取测试。使用 pyfatfs 1.0.5 运行以下命令。

```sh
python scripts/entry/menu_volume.py ../K70U-M01-v1.menu.fat
```

卷内只有 EFI/UniXNU/unixnu.toml 菜单配置，包含工具、重启和关机入口，标题 K70U M01。输出是 1 MiB FAT12 原始卷，无 Android 头部、UEFI 或 XNU，不得直接刷写。

[固件 68e275f](https://github.com/ikun514/Silicium-Rothko/tree/68e275f1858886268703cbc23c3fdeaac8a2ad6f/Platforms/Xiaomi/rothkoPkg/Drivers/RothkoRamDiskDxe) 的驱动通过独立编译。用 Zig 0.13 构建 AndroidHarness.c，在目标机 Android 进程上执行，以 B 槽普通片段的长度构造前缀。驱动定位到偏移 41,094,836，暴露 2,048 个只读扇区，拒绝截断、重复卷、非法读和写入。此处使用模拟固件服务，未引导该固件，未替换 init_boot。

### b17201 入口与取证

以 c94ea72 的 arm64e 原生 XNU 为输入。新诊断页从实时 FDT 的 linux,initrd-start 和 linux,initrd-end 读取 32 位边界，要求与 K70U 的内存盘保留区相符。只在最后 64 KiB 中存在唯一的本次标记时进入 XNU。内核进入 0x4294E490，跳转到 0x4295005C，读取启动参数后从 0x4295008C 交回诊断页。在这里检查寄存器并把 x25 和实际异常级别合并，替换 8 字节 pending!。未切换 XNU 页表。

lab_ramdisk.py 将两个文件装入 newc，用仅含原文字节的单个 legacy LZ4 块封装。PID 1 读取 /k70u-entry，向内核日志和通过 sysfs 获取设备号的 pmsg 输出结果，随后请求重启至 bootloader。不挂载持久化文件系统，不改槽位。日志缺失、pending! 或 missing! 都不能证明 XNU 入口执行。

Unicorn 用本机 FDT 和合成内存盘分别执行 EL1 与 EL2 入口。唯一标记时观察到 14 个 XNU 程序计数器，内存盘解压后仅有标记改变。无标记和重复标记直接交回 Linux。2,584 字节的 PID 1 在模拟系统调用下验证了双日志和重启请求。此处没有验证真实的解压、日志留存或复位。

### b17201 工程镜像

源码 9bd5974。Zig 0.13 以 aarch64-freestanding-none 汇编 return.S 并导出 .text，使用 aarch64-linux-musl、-nostdlib、-static、-ffreestanding、-fno-stack-protector、-fno-sanitize=all、-Oz、-s 和字符串 LAB_TAG 编译 init.c。入口载体用 pack.py 和 b17201 标记生成。工程打包器 lab_set.py 接受该主体、PID 1、独立工程密钥目录、AOSP avbtool.py 1.3.0 和新输出目录。标准输入为本机原 B 槽的前 64 KiB vbmeta 数据，按需直接传输，不保存或上传设备材料。

输出 K70U-b17201/boot.img 为 67,108,864 字节，压缩内核 32,008,282 字节。init_boot.img 为 8,388,608 字节，内存盘为 3,093 字节。vbmeta.img 为 10,304 字节。独立签名保留其他组件的 35 个描述符，含八个逻辑分区树，三条链的索引保持不变。工程根独立签发，未修改设备信任设置。只做结构和描述符对照。最终镜像在主机仿真中到达返回点。实测前两份 pstore 均无 b17201 标记。

### b17201 首次实机结果

入口 9bd5974，独立签名构建器 98f06ae。只写 boot_b、init_boot_b、vbmeta_b。重新进入硬件 Fastboot 确认 B 为活动槽，A 标记成功且可启动。没有写 A 或 LK。厂商记录中的工程公钥未被设备信任，本次解锁环境继续加载，未更改信任设置。kernel_sz 为 0x01e8685a，装载地址 0x40000000，DTB 在 0x47c80000。内存盘在 0x66f00000，长度 55,691,811，正好等于 vendor_boot 全部片段长度 55,688,718 加上 3,093 字节的实验内存盘。

Linux 控制台报告 EL1，并在 0.271614 秒报告 initramfs 解码失败。0.295580 秒已执行 /init，0.295897 秒输出 K70U-ENTRY b17201 pending!。pmsg 和 console 均为 pending!，命令行没有本次标记。无法证明是否到达 XNU。1.297609 秒 Linux 请求重启至 bootloader，但 USB 没有重新枚举 Fastboot。厂商环中出现六组匹配的长度和跳转记录。A/B 机制耗尽 B 重试次数后自动恢复 A，启动完成，Root 和 SELinux 正常，B 优先级和重试次数回到 0。下一步要区分入口守卫提前返回和执行后写回失败。

### b17202 独立的内核日志标记

b17201 的控制台保留了启动时的完整 Linux 版本行。以 -DLAB_BANNER 重新编译 return.S，使用标记 b17202。pack.py 严格检查实验内核版本行末的 28 字节构建时间，再替换成 K70U-XNU b17202:0:pending! 和两个空格。加载后只在确认位置和完整占位内容一致时向内存写入。此方案不访问实验内存盘。阶段 D 检查传入 DTB 地址，E 检查异常级别，M 检查 MMU，J 即将跳转到 XNU，R 已通过诊断返回分支，X 表示启动参数寄存器全部匹配并输出由实际 x25 和 CurrentEL 组成的值。静态样本只含 0 和 pending!。日志必须来自启动时 Linux 版本行。b17201 的旧 PID 1 消息不属于此测试指标。

K70U-b17202/boot.lab.bin 长 67,108,864 字节，压缩内核 32,007,866 字节。用现有 B 槽的独立工程父级和 init_boot 做配套检查。主机仿真只开放时间戳所在的单页写权限，EL1、EL2 均得到 X 标记。损坏占位符时没有执行 XNU。此记录仅证明主机结果。

### b17202 真机确认

[本轮证据与恢复记录](entry-b17202.md)包含镜像、Git 提交、读回的指令、脱敏控制台摘录及停点。B 槽的原生 XNU 执行到启动参数读取，返回阶段为 X，记录值 425b7001。设备自动恢复 A。

### b17203 原生页表构建

本次保持 c94ea72 的 4 KiB 内核和 b17201 配套的工程 init_boot、vbmeta。用 Zig 0.13 和 -DLAB_BANNER -DLAB_TABLES 汇编 return.S，使用 pack.py 的 b17203 标记。原生代码把 memSize 右移 21 位，原来的 0x17bc000 只生成 11 个完整块。将映像补齐到足够表示 12 个块，memSize 为 0x1800000，topOfKernelData 仍指向测试 ADT 后的第一个可用页。

诊断分支从 0x4295008C 后移到 0x42950294。原生 XNU 执行完 dsb ish，在写 TCR_EL1 前返回。实验页只接受 EL1h。保存并还原两套栈指针、线程寄存器、VBAR_EL1 和 DAIF。物理映射与高地址映射的首级表位于 0x425b7000 和 0x425b8000。检查两个表指针、各 12 个块和紧随其后的空项，通过才把最后一个高地址块描述符的低 32 位写入版本行。

主机检查命令为 python scripts/entry/table_probe.py /local/boot.lab.bin /local/clean-native.macho。Unicorn 预填 34 页非零数据，只开放表页、状态暂存页、版本行所在页写入。原生清零循环执行 17,408 次，两套映射各写入 12 个 2 MiB 块，表内容与独立计算结果一致。成功标记为 T:43a00601。人为破坏第六个高地址块时只出现 B:pending!。这一步没有打开 MMU。

### b17203 真机结果

[设备提交 622293d](https://github.com/ikun514/K70U-UniXNU-Port/commit/622293df7b1751afc1961a3370450947baf517bd)，Redmi K70 至尊版 12 GiB。iPhone 27.2.1 原生内核来源 c94ea72。仅向 boot_b 写入 K70U-b17203/boot.lab.bin，保留 b17201 的 init_boot_b 与 vbmeta_b、原有 vendor_boot_b 及其余分区。写入后在全新 Fastboot 会话确认 B。实机读回的 Android 头部压缩内核长度为 32,009,174 字节（0x01e86bd6），厂商环中有六组对应长度。B 镜像内版本行初值为 b17203:0:pending!，A 的 /proc/version 没有该标记。

恢复后从 42,418 字节 console-ramoops-0 取得以下脱敏字段。

```text
[0.000000] Linux version 6.1.162-android14-11-gddab21e1a7ae […] K70U-XNU b17203:T:43a00601
[0.040568] CPU: All CPU(s) started at EL1
[0.251552] rootfs image is not initramfs (Decoding failed); looks like an initrd
[1.278238] reboot: Restarting system with command 'bootloader'
```

实机已越过 b17202 停点。T 代表两个根表指针、两组对应块与下一项都通过诊断页检查。最后一块完整描述符预期为 0x0040000043a00601。实测返回其中低 32 位。只核对指定表项，整张表内容的检查在主机完成。XNU 主动止于 0x42950294，尚未装入 TCR 或打开 MMU。无 XNU 异常证据。Linux 侧仍见内存盘解码警告和旧 b17201 取证程序输出。Fastboot 未自动枚举。B 重试耗尽，A 自动恢复，启动成功标志为 1，Root 为 uid 0，SELinux Enforcing。没有刷写 A 或 LK。

### b17204 高虚拟地址取指实验

使用 622293d 的页表布局。新增 -DLAB_TRANSLATE，保留 -DLAB_TABLES 和 -DLAB_BANNER。pack.py 标记为 b17204。XNU 原始路径执行 TCR_EL1、TTBR0_EL1、TTBR1_EL1 和 MAIR_EL1 的设置。0x42950348 写入高地址 VBAR 之前跳回独立实验页。诊断页仅在入口为 EL1h、MMU 和数据缓存关闭、WXN 未置位时继续。测试不更改设备密钥或启动信任设置。

两套表项、转换寄存器及内存属性检查通过后，在恒等映射内设置临时异常向量。仅置位 SCTLR_EL1.M 并执行 ISB，跳往 0xfffffff007000680。在该高地址上执行 ADR、读取 SCTLR_EL1、从内核高虚拟地址加载 Mach-O 首字，再回到恒等映射。还原 SCTLR，核对 ADR 结果、实际 M 位和内核头部，随后恢复转换寄存器、异常向量与中断掩码。H 返回高地址 PC 低 32 位与 M 位的组合。F 为临时异常向量捕获的 ESR 低位。本检查不执行 XNU 后续的完整 SCTLR 初始化或虚拟地址 C 入口。

主机仿真最初缺少 AArch64 EL1 启动环境，在设置 M 后出现 CPU 异常。对齐原入口仿真器的 SCR_EL3 和 HCR_EL2 配置后，用 Unicorn 的实际 CPU 地址转换在高地址观察到连续五条指令，执行时 M 为 1、两个 TTBR 分别为 0x425b7000 和 0x425b8000。结果为 H:07000681，返回时寄存器检查通过。破坏高地址表后，诊断停于 B:pending!，没有发生高地址取指。

### b17204 真机结果

[ca41c42](https://github.com/ikun514/K70U-UniXNU-Port/commit/ca41c4274d9a9fadfd60dcab500728a41598e557) 的 K70U-b17204/boot.lab.bin，沿用 b17201 的 init_boot_b、vbmeta_b 和 c94ea72 的 XNU。指定的 12 GiB 机型只更新 boot_b。确认切到 B 后从硬件 Fastboot 启动。实机读回的压缩内核为 32,009,554 字节（0x01e86d52），厂商记录出现六组对应长度。启动前控制台无此标记，恢复后的 A 内核也不含该标记。

```text
[0.000000] Linux version 6.1.162-android14-11-gddab21e1a7ae […] K70U-XNU b17204:H:07000681
[0.040334] CPU: All CPU(s) started at EL1
[0.266041] rootfs image is not initramfs (Decoding failed); looks like an initrd
[1.292798] reboot: Restarting system with command 'bootloader'
```

读取 boot_b 的 Android 主体和上次启动的 42,418 字节 console-ramoops-0，使用 scripts/entry/banner_evidence.py 对照原内核。镜像版本行初值为 b17204:0:pending!。实测 H:07000681 对应高地址 PC 0xfffffff007000680 低 32 位与 SCTLR.M 的组合。检查器还核对高地址的五条指令，拒绝把 M 改成 0 或把阶段改成 V:pending! 的样本。运行时比较的是完整 64 位 PC，实际日志只保存低位。没有实机逐指令跟踪。

原生 XNU 在 0x42950348 主动交回诊断页。高地址读和取指由诊断代码完成，原生 XNU 的 SCTLR 写入与后续 C 入口尚未执行。未观察到 XNU 故障。Linux 的内存盘解码警告、旧 b17201 日志和自动返回 Fastboot 问题仍在。A/B 重试耗尽后自动恢复 A，启动完成，Root 返回 uid 0，SELinux Enforcing。B 优先级和重试次数为 0，未写 A 或 LK。

### b17205 高地址同步异常

开启 LAB_BANNER、LAB_TABLES、LAB_TRANSLATE 和 LAB_VECTOR。与 b17204 使用同一个原生停点。诊断页在高虚拟地址配置 VBAR_EL1 为 0xfffffff007000800，执行 SVC #0x7205。EL1h 同步向量偏移 0x200，分支到 0xfffffff007000700。处理程序读取 ESR_EL1、ELR_EL1、SPSR_EL1 和 VBAR_EL1，检查返回地址 0xfffffff0070006a0、EL1h 和高地址向量基址。执行 ERET 后再检查综合征，成功时由低地址返回路径转录 S 和实际读到的 ESR 低 32 位。

Unicorn 将 SVC 送到主机中断钩子，因此模拟器由钩子填入异常入口状态。向量指令、处理程序、ERET 和恢复地址的指令在仿真器中执行。模拟结果单独不能证明硬件异常投递。检查器按实机载体中的 SVC 立即数推算预期值，另检查向量分支、ESR 读取与 ERET。

### b17205 真机结果

[源码 e2909f9](https://github.com/ikun514/K70U-UniXNU-Port/commit/e2909f9a35fa5960fff73129f357995fa4b4110e)，Redmi K70 至尊版 12 GiB，iPhone 27.2.1 原生内核 c94ea72。K70U-b17205/boot.lab.bin 为 67,108,864 字节。只更新 boot_b，保留 b17201 配套 init_boot_b 和 vbmeta_b，保留原有 vendor_boot_b、A 系统与 LK。新的硬件 Fastboot 会话报告 B 为活动槽、A 可启动。

实机读回的 boot_b 主体含 32,009,651 字节压缩内核（0x01e86db3），静态版本行以 b17205:0:pending! 开始，厂商日志中出现六组匹配长度。恢复后的 console-ramoops-0 有 42,418 字节，以下仅摘录诊断字段。

```text
[0.000000] Linux version 6.1.162-android14-11-gddab21e1a7ae […] K70U-XNU b17205:S:56007205
[0.040344] CPU: All CPU(s) started at EL1
[0.261038] rootfs image is not initramfs (Decoding failed); looks like an initrd
[1.287252] reboot: Restarting system with command 'bootloader'
```

S 只在经过高地址处理程序、ERET 以及恢复后的综合征检查后产生。ESR_EL1 低 32 位 0x56007205 的 EC 为 0x15，IL 为 1，立即数为 0x7205。检测前控制台没有此版本，恢复后的 A 内核也不含此标记。原检查器入口漏登记 b17205，修正后直接核对本轮实机 boot_b 的主体、原生 Mach-O 和控制台，结果通过。把实验立即数改成 0x7204 或模拟 V:pending! 的日志均被拒绝，无需再次启动。

```sh
adb exec-out su -c 'cat /sys/fs/pstore/console-ramoops-0' | python scripts/entry/banner_evidence.py /local/K70U-b17205/boot.lab.bin /local/clean-native.macho
```

XNU 在写入原生向量基址前的 0x42950348 主动返回。这里确认的是诊断页的同步异常处理，没有执行 XNU 自身的异常处理程序和虚拟地址 C 入口。未观察到异常中断试验流程。Linux 仍报告内存盘解码警告和旧 b17201 的 pending!。设备请求重启至 bootloader 后没有枚举 Fastboot，B 重试耗尽后回到 A，sys.boot_completed 为 1，A 标记成功，B 优先级与剩余重试均为 0，KernelSU 返回 uid 0，SELinux Enforcing。B 上仍为本实验版本。

### b17206 原生启动和同步异常探针

沿用 b17205 的引导载体、4 KiB 页表和合成 ADT。编译 return.S 时使用 LAB_BANNER、LAB_TABLES、LAB_TRANSLATE 和 LAB_NATIVE，去掉 LAB_VECTOR。打包时核对 c94ea72 的 Mach-O 符号表、原生指令和两个诊断分支。原生代码在 0x42950348 设置 VBAR_EL1，在 0x42950418 设置 SCTLR_EL1，随后进入 0xfffffff007c23608 的 `_arm_init`。

在函数前 19 条指令完成、读取 Mach-O flags 后，0xfffffff007c23654 转到探针。探针检查 boot_args、内核头、帧指针、栈和向量基址，发出 SVC 0x7206。EL1t 同步异常入口 0xfffffff007549000 转入原生保存、读取 ESR、分支和恢复寄存器的路径。0xfffffff00754a0e8 在切换栈之前转入诊断处理程序，核对 ELR、SPSR 和异常栈指针后执行 ERET。恢复点检查 ESR，再取 x29 低 32 位和 SCTLR.M 的按位或。C 表示前置条件未满足，F 表示异常路径失败。

`table_probe.py` 在主机上运行实际指令，仅由模型提供 SVC 异常进入时的寄存器切换。正常输出 N:07e53ff1，注入错误异常编号后输出 F:56007207。两条路径均回到 Linux 入口，检查了传参、两套栈、翻译寄存器、线程指针、CPACR 和中断屏蔽状态。此实验不覆盖完整 XNU 异常处理和后续平台初始化。

### b17206 真机结果

[源码 475afaa](https://github.com/ikun514/K70U-UniXNU-Port/commit/475afaa8e5f57e9a7351ba9686fb845625d5a580)，K70U-b17206/boot.lab.bin，64 MiB。仅写 boot_b，沿用 b17201 的 init_boot_b 和 vbmeta_b，保留 A 系统和 LK。硬件 Fastboot 重新枚举后确认活动槽 B，A 可启动。实验前控制台无此标签。读回 boot_b 主体，核对了两条返回分支和全部已装载内核段，静态版本行为 b17206:0:pending!，压缩长度 32,009,435 字节（0x01e86cdb），厂商日志中有六条匹配记录。

恢复后从 42,418 字节 console-ramoops-0 摘录诊断字段。

```text
[0.000000] Linux version 6.1.162-android14-11-gddab21e1a7ae […] K70U-XNU b17206:N:07e53ff1
[0.040323] CPU: All CPU(s) started at EL1
[0.263830] rootfs image is not initramfs (Decoding failed); looks like an initrd
[0.288319] K70U-ENTRY b17201 pending!
[1.289967] reboot: Restarting system with command 'bootloader'
```

原生 XNU 启用 MMU，进入 arm_init，帧指针 0xfffffff007e53ff0 和 SCTLR.M 位组合得到 N:07e53ff1。同步异常向量前段来自 XNU，ERET 来自诊断代码。banner_evidence.py 接受实机记录，拒绝低位清零和阶段改为 C 的样本。尚未执行后续平台初始化。B 重试耗尽后自动回 A，A 已标记成功，sys.boot_completed 为 1，内核版本不含实验标签，KernelSU uid 0，SELinux Enforcing。B 优先级和剩余重试均为 0。

### b17207 启动参数与平台初始化

主机运行原始 c94ea72 时，arm_init 取到相同的 __thread_starts 起止地址。static_if_init 在 0x42774c54 读取未重定位的条目时产生异常。Mach-O 的 LC_DYLD_CHAINED_FIXUPS 含 4 KiB 页的格式 7 记录，没有外部导入。对照 xnu-12377.121.6 的 osfmk/arm/arm_init.c 和 osfmk/mach/dyld_kernel_fixups.h，新增仅供这份构建使用的加载适配。

编译参数为 LAB_BANNER、LAB_TABLES、LAB_TRANSLATE、LAB_PLATFORM。thread_starts.py 在 0x42402000 放置 369 条链的起点及步长头，共 1480 字节。转换 72766 个普通偏移到分段编码的链接地址，30562 条认证记录保持原样。引导时由 XNU 原有代码完成重定位和指针认证相关初始化。只修改装载副本中引用表首尾的两对指令及一个诊断出口。原生向量未插入分支。

原生代码复制 0x480 字节 boot_args，执行 cpu_data_init 和第一次 PE_init_platform，包含 SecureDTInit。0xfffffff007c23c90 在平台调用返回后转入探针，比较 BootArgs 指针与完整副本，核对 PE_state 初始化标志、参数指针、设备树地址和长度，以及 SecureDT 的根、长度、末尾和初始化标志。主机正常回执 P:087bc001。清空 SecureDT 末尾后得到 D:087bc000。返回前按 CTR_EL0 的数据缓存行大小清理本轮内核映射。此实验仍使用 13960 字节合成 ADT，没有验证真实外设驱动。

### b17207 真机结果

[源码 13e5c84](https://github.com/ikun514/K70U-UniXNU-Port/commit/13e5c840465f733cf2a9e068ba4f7119230e98a5)，K70U-b17207/boot.lab.bin，64 MiB。沿用独立的 B 槽签名环境，只写 boot_b。新的硬件 Fastboot 会话确认 B 已激活、剩余 6 次、A 可启动。保留 A 系统、init_boot_b、vbmeta_b 和 LK。

实验前控制台无此标签。恢复后读回 32,018,432 字节 boot_b 主体，核对原生 Mach-O 经装载适配后的所有段、369 个链起点以及诊断分支。压缩内核长 32,010,997 字节（0x01e872f5），厂商日志中有六条匹配记录。静态版本行只含 b17207:0:pending!。以下内容摘自 42,418 字节的上一轮控制台。

```text
[0.000000] Linux version 6.1.162-android14-11-gddab21e1a7ae […] K70U-XNU b17207:P:087bc001
[0.040157] CPU: All CPU(s) started at EL1
[0.248885] rootfs image is not initramfs (Decoding failed); looks like an initrd
[0.273556] K70U-ENTRY b17201 pending!
[1.275189] reboot: Restarting system with command 'bootloader'
```

回执取自 SecureDT 根地址 0xfffffff0087bc000 低 32 位与其初始化标志 1。它表明原生 XNU 在第一次 PE_init_platform 返回后通过了参数复制和 ADT 边界检查。banner_evidence.py 接受实机记录，拒绝初始化标志清零和阶段为 D 的对照样本。Linux 的内存盘告警和旧 PID 1 标记仍在。设备重试耗尽后回到原 A，A 已标记成功且 sys.boot_completed 为 1，当前内核没有实验标记，KernelSU 返回 uid 0，SELinux Enforcing。B 保留本版镜像，优先级和重试数均为 0。

#### 后续主机观察

只在模拟器内将 0x43023c90 还原为原指令 0x97e4cc05，继续运行并跟踪后续调用。ml_parse_cpu_topology 和 ml_get_boot_cpu_number 均返回。跟踪进入 cpu_init 后从 kern_timeout_try_panic 到达 panic，诊断为 preemption disable timeout exceeded，一次记录为 26.961 ms 对 9.230 ms。逐指令跟踪会影响耗时，尚无设备端同类故障证据。下一处真机停点选在 0x43023d68，读取已解析的 CPU、簇和启动核编号，先于这段计时路径。

### b17208 启动画面实验

设备树的 videolfb 和独立保留区给出 [0xfd91f000, 0xfffff000)，面板为 n12_36_02_0b_dsc_cmd。A 上的 mtk_ovl_replace_bootup_mva 记录 0xfd91f000 与 0xfe612000，相差 0xcf3000，和启动日志的单帧分配大小相同。结合 1220×2712 可见分辨率，推定每行 1248 像素、每帧 2720 行、每像素 4 字节。命令模式面板的实际刷新需要另行观察。

本地取 xnu-12377.121.6 的 pexpert/pexpert/AppleBoot.h 作为输入。仓库不分发该图。编译 return.S 使用 LAB_BANNER、LAB_TABLES、LAB_TRANSLATE、LAB_LOGO。辅助程序使用 Zig 0.13，进入 scripts/entry 后执行以下命令，输出留在仓库外。

```sh
zig cc -target aarch64-freestanding-none -mgeneral-regs-only -mstrict-align -ffreestanding -fno-stack-protector -O2 -nostdlib -Wl,-e,render -T boot_logo.ld boot_logo.c -o /local/logo.elf
zig objcopy -O binary -j .text /local/logo.elf /local/logo.bin
python pack.py /local/boot.img /local/return.bin /local/clean-native.macho /local/rothko.test.adt /local/b17208.offline.bin --tag b17208 --logo /local/logo.bin --apple-boot /local/AppleBoot.h
adb exec-out su -c 'cat /sys/firmware/fdt' | python table_probe.py /local/b17208.offline.bin /local/clean-native.macho
```

沿用 b17207 的原生平台回执条件，加入 Boot_Video 参数。成功返回物理地址后，辅助程序再次检查该副本、FDT 中的面板和显存保留区，向前两层写入黑底白色启动图，按 3 倍步长采样回读，等待约 3 秒。无面板寄存器操作。L 记录两个缓冲区采到的非黑像素总数。F 表示参数或保留区检查失败。该回执无法证明屏幕亮起。主机模拟只省略最后的延时，使用真机 FDT 后逐像素验证两层均符合预期，L:00002d02。注入 SecureDT 末尾错误后得到 D:087bc000，未修改显示缓冲区。

### b17208 真机结果

[源码 d6e442e](https://github.com/ikun514/K70U-UniXNU-Port/commit/d6e442e4c9bd14dd87409272fab6bac5c3d0ca3b)，K70U-b17208/boot.lab.bin，只更新 boot_b。硬件 Fastboot 重进后 B 活动、A 可启动。读回的压缩长度 32013767，厂商日志中有六条匹配记录。上一轮控制台的 Linux 版本行含 `K70U-XNU b17208:L:00002d02`，两层共 11522 个非黑采样点。检查器拒绝少一个采样点和 F 状态的对照样本。

**机主观察到屏幕没有出现苹果。** 该阶段只说明 XNU 平台初始化返回后，显示缓冲区有预期数量的非黑像素。面板处于命令模式，本次没有请求刷新。后续需显式提交画面。B 保留此版本，重试耗尽已自动回到 A，A 标记成功、系统完成启动、KernelSU uid 0、SELinux Enforcing。旧 PID 1 仍报告 b17201 pending!。

### b17208-d01 显示交接

继续使用已实测的 K70U-b17208/boot.lab.bin。原生平台返回和显存回读完成后，由最小 Linux PID 1 读取 /proc/version，仅在匹配 b17208:L:00002d02 时请求模块。使用配套 vendor_boot 的 modules.dep 和显示相关加载顺序，限定 96 个模组，排除存储模块。程序不挂载持久分区，不运行 Android 服务。子进程请求 DSI 1220×2712 模式，按驱动给出的行距绘制同一张图，使用 DRM SETCRTC 请求刷新，随后通过 GETCRTC 读取当前帧。PID 1 限时等待后重启。显示驱动运行在 Linux 返回阶段，此测试不能证明 XNU 原生显示驱动工作。

display_inputs.py 从本地配套 vendor_boot.img 和 b17208 提取生成 display_inputs.h，留在仓库外。Zig 0.13 以 aarch64-linux-musl、静态、无 libc、-Oz 编译 display_init.c，使用 Zig 附带的 Linux UAPI 头。得到 24928 字节 ELF。主机模拟系统调用，成功标记引出 96 次模块请求，pending 状态下为零。lab_set.py --reuse-b17208 读取原实验父描述符，使用同一工程签名，仅生成 init_boot.img 和 vbmeta.img，保留 boot 链和 35 项无关描述符。

### b17208-d01 真机结果与 d02 修正

[源码 2721d92](https://github.com/ikun514/K70U-UniXNU-Port/commit/2721d92f5466f7ef875ff758e516b07ea991cb25)。仅更新 init_boot_b、vbmeta_b，未改 boot_b。机主记录黑屏重启。42456 字节控制台中仍有 b17208:L:00002d02，随后 0.294969 秒出现 `K70U-DRM d01 gate 0`，未请求模块，0.796573 秒请求重启。B 重试耗尽，A 已正常完成启动，Root 正常，SELinux Enforcing。

解包发现 0x12dee72 的版本横幅与 0x21b3af3 的 UTS 版本副本不同。原先在 /proc/version 中查找早期横幅的假设错误。d02 改用非阻塞只读 kmsg，在同一条记录中匹配内核版本和完成标记，分别记录内存盘、横幅和最终条件。主机模拟读取正确记录触发 96 次模块请求，pending 记录没有触发。没有放宽回执要求。

### b17208-d02 真机结果

[源码 2e7987d](https://github.com/ikun514/K70U-UniXNU-Port/commit/2e7987d5176c428c06225151b5e0d55605a90ae6)。核对 init_boot_b、vbmeta_b 与 d02 产物相符。A 已恢复，回读启动原因 kernel_panic。对应的厂商故障记录指向 __pi_strcmp+0xf0/0x140。未保留 console-ramoops-0，无法归因到某个具体模块，也无法证明成功提交画面。停止使用 d02。

### b17209 单帧刷新

截图中显示的 UniXNU 菜单来自上游 [Menu.c](https://github.com/UniXNU/UniXNU/blob/988d8affbe863b62a4101cef5164b8acfd1e555e/package/UniXNUPkg/Library/UniXNULib/Menu.c#L135) 和 [AdvancedLogDxe](https://github.com/UniXNU/UniXNU/blob/988d8affbe863b62a4101cef5164b8acfd1e555e/package/UniXNUPkg/Driver/AdvancedLogDxe/AdvancedLogDxe.c#L383)。当前 B 实验直接进入原生内核，跳过 UEFI 菜单。借鉴独立固件仓库的 [RothkoDisplayDxe](https://github.com/ChallengeThePeak/Silicium-Rothko/blob/68e275f1858886268703cbc23c3fdeaac8a2ad6f/Platforms/Xiaomi/rothkoPkg/Drivers/RothkoDisplayDxe/RothkoDisplayDxe.c#L578)，在 b17208 的 boot_logo.c 编译命令中加 -DLAB_REFRESH，保持相同的入口页和本地 AppleBoot.h，打包标签为 b17209。

确认 ADT、Boot_Video、N12 36 面板、保留区和实时 FDT 中的显示地址后，核对已配置的命令模式、唯一显示同步组、图层格式和内存范围。仅对确认的现有组写使能位，然后把 DSI0 START 从 0 置 1。保留原路由、时钟、DSC 和面板配置。回执高位 8 表示已发出刷新请求，其后依次为组号、寄存器组掩码、图层掩码，低 16 位为非黑采样点数。主机以实机 FDT 配合模拟寄存器运行，返回 L:80632d02。双候选组 L:20000000 和损坏的 SecureDT 末尾 D:087bc000 均未写显示寄存器。回执不能取代屏幕观察。

### b17209 真机结果

[源码 d1ac638](https://github.com/ikun514/K70U-UniXNU-Port/commit/d1ac6384006c4b15634774698d3aceb6adc076c4)，K70U-b17209/boot.lab.bin。恢复配套 b17201 的 init_boot_b、vbmeta_b，仅另写 boot_b。硬件 Fastboot 重新枚举后确认 B 活动且 A 仍标记成功、可启动。没有刷写或擦除 LK。

读回 boot_b 的 32022528 字节主体，内核压缩长度 32015598，厂商日志含 6 条相应长度记录。静态版本行含 b17209:0:pending!。上一轮 42418 字节控制台显示 `K70U-XNU b17209:L:80712d02`。0 号同步组、掩码 7、图层地址掩码 1 对应 0xfd91f000，非黑采样总数 11522。检查器拒绝仅回读显存、像素数错误和多个同步组的对照记录。

XNU 在第一次 PE_init_platform 返回后进入诊断代码。诊断代码核对平台状态、绘制本地 AppleBoot 图并发出一次 DSI 帧请求，随后交还 Linux。控制台未记录面板显示内容，实屏效果待机主确认。

旧 b17201 内存盘解码警告及 PID 1 的 pending! 仍然存在。Linux 在 1.295375 秒请求重启。B 重试耗尽后回到 A，系统启动完成，A 标为成功，KernelSU uid 0、SELinux Enforcing。B 优先级和剩余重试为零，保留本版实验镜像。

### b1720a 刷新后的控制器状态

在 b17209 的编译参数上为 boot_logo.c 增加 -DLAB_ACTIVITY。延用同一 XNU 平台停点、Boot_Video、图层检查和触发方式。仅当已有显示同步组为 0 时才触发。在写使能位之前和 DSI START 脉冲之后采样 DSI0 INTSTA 的 BUSY 位，既不清除状态也不改寄存器配置。最多读取 250000 次，13 MHz 计时器给出约 50 毫秒上限。提交后在进入 Linux 前保留约 6 秒观察窗口。

状态码最高位十六进制 A 表示已发出请求，其后四位二进制从高到低依次为触发前忙、观察到上升沿、随后观察到下降沿、末次采样忙。低 24 位沿用 b17209 的寄存器组掩码、图层掩码和像素数。只有 A6 或 AE 才代表观察到新的完整忙脉冲。它不能证明面板实际发光。使用实机 FDT 及模拟寄存器验证了新脉冲、忙位卡高、错误 ADT、同步组不唯一四种情况。模拟器检查两层完整像素和所有显示寄存器写入。

### b1720a 真机结果

[源码 78d24ed](https://github.com/ikun514/K70U-UniXNU-Port/commit/78d24eda668ca6f8017dcdf64a14f7c8dd4e4b24)，K70U-b1720a/boot.lab.bin。仅写入 boot_b，保留 b17201 配套 init_boot_b 和 vbmeta_b。原生 XNU 执行到首次 PE_init_platform 返回，随后的诊断代码核对平台参数、绘制 AppleBoot 画面并发出显示请求。

读取 boot_b 主体 32022528 字节，压缩内核长 32015788 字节。静态标记为 b1720a:0:pending!，厂商日志有 6 条匹配长度的记录。上一轮控制台长 42418 字节，Linux 版本行含 `K70U-XNU b1720a:L:a6712d02`。A6 中的 6 表示触发前空闲，触发后出现 BUSY 上升沿，随后出现下降沿，结束时空闲。同步组为 0，寄存器组掩码 7，图层掩码 1，共读回 11522 个非黑采样点。检查器拒绝忙位持续为高、像素数少一个、仅发出刷新指令三种对照记录。

控制器活动已实测，白苹果是否可见仍待现场确认。没有启动 UEFI 菜单或 iOS 用户空间。Linux 仍报告内存盘解码告警，旧 PID 1 报告 b17201 pending!，1.294304 秒后请求重启。B 重试耗尽后回到 A，系统启动完成，A 标记成功，KernelSU uid 0、SELinux Enforcing。没有写入或擦除 LK。

### iPhone 27.2.1 系统输入检查

从板级配置指向的 Apple 更新服务器按需读取固件 ZIP 目录、BuildManifest.plist 和五个指定组件。Customer Erase Install 对应 iPhone18,2、V54AP、24B156。原厂 kernelcache.release.v54 解包后为 78512128 字节、301 个条目的 MH_FILESET，内核标识为 XNU 13432.42.3。本地 c94ea72 来自 XNU 12377.121.6，报告 Darwin 25.5.0。二者需要预链接兼容性验证。

在仓库外准备固定的 UniXNU 988d8af、XnuPrelink 0ac4483、iPhone 配置和本地构建产物后运行以下检查。

```sh
python scripts/entry/fileset_inputs.py /local/core /local/iphone.toml /local/BuildManifest.plist /local/kernelcache.decompressed /local/clean-native.macho
```

15 个根扩展全部存在，依赖闭包内有 31 个可执行成员和 7 个内核接口条目。上游 Layout.validate 在 4 KiB 下通过，规划大小为 0x592c000，超过当前入口探针 0x1800000 的窗口。还未验证 RELEASE LTO 对照构建、符号绑定、真实物理装载或用户空间。OS 与 Cryptex1,SystemOS 分别指向 141-10103-223.dmg.aea 和 141-10617-235.dmg.aea。尚未取得可挂载的系统卷。固件及其内容均未提交。

### b1720b 启动线程和早期时钟

在 b17207 的构建参数中以 LAB_CLOCK 代替 LAB_PLATFORM。保留 4 KiB 的原生 c94ea72 内核和合成 ADT，将唯一诊断出口从平台初始化返回点延至 0xfffffff007c23e04，紧接 rtclock_early_init。沿途执行 ml_parse_cpu_topology、ml_get_boot_cpu_number、thread_bootstrap、machine_set_current_thread 和早期时钟初始化。本版无显示代码。

诊断代码读取 topology_info 的版本、逻辑核数、簇数与启动核记录，交叉核对 BootCpuData、CpuDataEntries、TPIDR_EL1 与线程指针，检查 gPEClockFrequencyInfo 里的 13 MHz 时基。返回值的四个字节分别为 CPU 数、簇数、启动核号和以 MHz 计的配置频率。主机运行得到 K:0802000d。把时基字段改成 24 MHz 后得到 R:08020018。两次均检查了 Linux 入口参数及 CONTEXTIDR_EL1 等寄存器的恢复。尚未证明其他 CPU 启动、定时中断或 cpu_init 完成。

### b1720b 真机结果

使用提交 6a049de3b9a0f66b83b2ef50a7e96c6ebfdebf09 的 K70U-b1720b/boot.lab.bin，仅写 boot_b，沿用 b17201 的 init_boot_b 和 vbmeta_b。回读主体 32018432 字节，压缩内核长 32011044 字节，静态标记仍为 pending，厂商日志有六条匹配长度的记录。上一轮 console-ramoops-0 共 42418 字节，版本行含 `K70U-XNU b1720b:K:0802000d`。banner_evidence.py 接受实测值并拒绝 K:0801000d、K:0802010d 和 R:08020018。

早期时钟初始化后检查了启动 CPU 数据与首线程指针。8 个逻辑核、2 个簇、启动核 0 和 13 MHz 来自合成设备树。此处结束入口探针实验。24 MiB 页表未覆盖实际 DRAM。尚无 XNU 多核启动、中断、cpu_init、arm_vm_init、BSD 或系统卷挂载证据。

随后主动返回 Linux。控制台中的全核 EL1 消息属于 Linux。0.276445 秒出现内存盘告警，0.299961 秒旧 PID 1 报告 b17201 pending，1.301855 秒请求重启。B 重试耗尽后 A 启动完成、标记成功、KernelSU uid 0、SELinux Enforcing。未改写 LK。

### 68e275f 内置菜单构建

按 [Rothko 的 RELEASE 配置](https://github.com/ikun514/Silicium-Rothko/tree/68e275f1858886268703cbc23c3fdeaac8a2ad6f/Platforms/Xiaomi/rothkoPkg) 使用 UniXNU 988d8af、DarwinBoot e27fa7b，在 Ubuntu 24.04 构建 2097152 字节的 SILICIUM_UEFI-68e275f-release.fd。报告含 54 个模块，含 UniXNU、UniXNUDxe、DarwinBoot、RothkoDisplayDxe 和 RothkoRamDiskDxe。没有 UFS、SCSI、高内存扩展和 AdvancedLogDxe。根据上游 Config.c，找不到外部卷时可以显示内置菜单，无需改变 init_boot_b。

使用 BootShim/check_handoff.py 和实验机配套 vendor_boot.img 仿真。七个拒绝分支均在写入前停止。SEC 入口 0x40402404，栈顶 0x40640000，DTB 0x47c80000 对应 HOB 0x40681688。MMU 已开启，ArmGicDxe 在 0x40aeadbc 尝试读取 GICD_TYPER。没有模拟 GIC 返回值。A 槽最新 544509 字节 FDT 的 57 个固定保留区不与 26 个系统范围重叠。动态分配与 B 启动时的实际状态仍需验证。

```sh
python scripts/build-uefi-lab.py --builtin-menu /local/images /local/rothko-shim.bin /local/SILICIUM_UEFI-68e275f-release.fd /local/uefi-68e275f-boot.offline.bin
```

实验机专用 boot 容器长 344064 字节，LZ4 内核字段长 338373，独立实验签名后元数据位于 360448。回读封装内容与 FD 和引导页一致。仅沿用 b17201 已有配套完整父描述和内存盘。签名工具输出的简化父描述不可写入设备。此路径没有 Linux 返回桩、XNU 或系统卷。

### 68e275f 真机结果

设备仓库 6903f2f21b0a39ba433518d9bd9af687202d6d71，固件 68e275f1858886268703cbc23c3fdeaac8a2ad6f，产物 K70U-uefi-68e275f/boot.lab.bin。检查 b17201 配套父描述、内存盘和实际分区路径后，仅写 boot_b。Fastboot 报告发送与写入均成功，切到 B 并重新进入硬件 Fastboot，B 剩余六次尝试，A 标记成功且可启动。没有写入 A 或 LK。

机主看到 UEFI 界面。这是首次确认此版固件在这台 K70U 上有可见输出。尚不能识别具体菜单，也没有证据说明 DarwinBoot 已收到内核。当前镜像未带 XNU、外部菜单卷或 iOS 系统卷。下一步要验证 UniXNU 是否实际选中内存卷上的配置，并让 DarwinBoot 读取配套载荷。

随后手机自动回到 A。启动完成、KernelSU uid 0、SELinux Enforcing，A 标记成功，B 无剩余尝试。回读 boot_b 的 344064 字节与菜单主体一致。expdb 中有三条 kernel_sz=0x000529c5 记录。两份 ramoops 没有可识别的 UEFI、UniXNU 或 DarwinBoot 文本。

### 96 MiB 只读卷

固件 [3e0d77d](https://github.com/ikun514/Silicium-Rothko/commit/3e0d77d62667c730785db3692c39c295efa38396) 支持将卷放在解压 Image 的最后 96 MiB，起点 0x41800000。启动日志显示 mb_kernel 位于 0x40000000，长度 0x7c80000。扩展 Image 结束于 0x47800000，距 DTB 还有 0x480000。check-live-map.py 检查整个解压区域，最新 57 个固定保留区均无交集。AndroidHarness 在实验机的进程私有映射中通过末扇区读取、拒绝写入、越界读取、错误标记及错误卷长度检查。

Ubuntu 24.04 已构建 SILICIUM_UEFI-3e0d77d-release.fd，共 2097152 字节，报告含 54 个模块，仍无 UFS 和 SCSI。使用 ROTHKO_FILESET 引导页仿真时，SEC 为 0x40402404，保存的 DTB 在 HOB 0x40681718，ArmGicDxe 首次读取 GICD_TYPER 时 PC 为 0x40ae8dbc。该仿真只映射引导页和 FD，未加载 FAT 内容。尚无实机扩展 Image 交接证据。

### F01 封装与 DarwinBoot 解析

scripts/entry/fileset_volume.py 只接受带有完整映射报告的严格预链接结果。只读卷的 EFI/UniXNU/unixnu.toml 选择类型 xnu，默认条目为 K70U F01 - DarwinBoot 24B156，等待 8 秒。内核和 .adt、.trustcache 同名文件位于 Payloads。ADT 继续使用实验标识，加上 TrustCache 地址和长度的占位字段。三个原厂信任缓存按清单顺序打包，共 97432 字节。当前未设置根卷选择器，无 OS、SystemOS 或 Data 卷。

构建 scripts/build-loader-check.py 的 Android 检查程序时使用 DarwinBoot e27fa7b 的源文件目录。以 --fileset 运行检查程序时，标准输入为三个小端 32 位长度，后接完整 MH_FILESET、ADT 和信任缓存。直接使用上游 ParseKernel、AdtNode、ValidTrustCaches 和 PlaceImage。检查程序只在进程中解析和复制这些数据。

### F01 严格预链接

使用 3af42b1 的 23770408 字节开发内核和 2927be7 的 RELEASE 对照。首次重建仅余 AppleARMWatchdogTimer 一个未解析引用。24B156 中该引用从槽 0xfffffe0007f90990 指向 0xfffffe000b442cd8。对照 XNU 的 pexpert/gen/device_tree.c 和 pexpert/pexpert/device_tree.h，三份代码均检查 DTInitialized、选择 startEntry 或 DTRootNode，填充两个作用域，清空其余三个字段并按相同约定返回。iterator_24b156.py 用 Capstone 检查两种存储顺序和目标变量，拒绝冲突映射。依赖 capstone 5.0.9。若已存在同输入同策略的配对结果，可以传入 --pairing 并选择新输出目录。

重新发射后 kernel.macho 为 93487104 字节的 4 KiB MH_FILESET。所选闭包含 31 个可执行扩展及 7 个 KPI，未解析引用 0，存根 0。此结果仅涵盖所选闭包。F01 以 3e0d77d 固件、14012 字节 ADT 和 97432 字节原厂信任缓存构建。Android 上运行的 DarwinBoot 解析检查接受 10 个段，入口偏移 0x3ddf490，占用 0x5948000 字节，默认窗口 0x10000000。该程序未跳转内核。

K70U-F01/boot.lab.bin 仅用于当前实验机已有的 B 父描述。v4 主体 40050688 字节，压缩 Image 40045406 字节。解包十五个块后从只读 FAT32 重读配置及内核，装载前未改写任何代码或信任缓存。UFS 驱动未启用，系统卷缺失。

### F01 真机结果

设备仓库 [776f922](https://github.com/ikun514/K70U-UniXNU-Port/commit/776f9227a8b31d32a5f00e0fefc54dd2a8c8874c)，固件 3e0d77d，产物 K70U-F01/boot.lab.bin。仅写 boot_b，沿用原有实验 init_boot_b 和 vbmeta_b。重新进入硬件 Fastboot 确认 B 活跃且剩余六次尝试，A 成功且可启动。未改写 A 槽分区或 LK。

机主提供的真机照片显示 UniXNU 0.1.0、K70U F01、配置路径 `\EFI\UniXNU\unixnu.toml`、默认 xnu 条目及 24B156 倒计时。画面上叠加了独立的 `DARWINBOOT: ARM64` 和 `DARWINBOOT: video` 输出。可辨认的窗口为 0x10000000，屏幕为 1220 × 2712、每行 4992 字节、32 位。按 [DarwinBoot 的调用顺序](https://github.com/UniXNU/DarwinBoot/blob/e27fa7b0708023282b7bc9850e2b913efe96b51c/DarwinBootPkg/Driver/DarwinBoot.c#L1220-L1370)，此时加载器已复制内核段、构造参数并获取内存映射。保留的倒计时文字不能用于判断菜单是否卡住。未拍到退出启动服务的结果，也没有 F01 内核代码执行回执。照片只用于本次判读。

设备自行回到 Android A，启动完成，KernelSU uid 0，SELinux Enforcing。A 标记成功，B 剩余尝试为零。回读 boot_b 的 40050688 字节与 F01 主体相同，expdb 中有三条 kernel_sz=0x02630b5e。console-ramoops-0 和 pmsg-ramoops-0 分别有 259060 和 96 字节，未找到 F01 的引导日志。SiliciumPkg.dsc.inc 在 RELEASE 下选用 BaseSerialPortLibNull 和 BaseDebugLibNull。需要单独记录 ExitBootServices 后的实际入口执行。

### F02 内核记录

在与 F01 相同的预链接输入上，为项目自行构建的开发内核增加两个临时诊断点。fileset_volume.py 的可选参数 `--f02 NATIVE ZIG` 传入 3af42b1 的本地内核及 Zig 0.13.0 路径。默认仍生成 F01。F02 的倒计时为两秒。f02_trace.py 核对入口、原始启动指令和五条 ADRP 重定位，限定改动范围为自编内核的两条分支和 512 字节空白。未改动原厂扩展及信任缓存。

在 EL1 关闭 MMU 和数据缓存时，代码仅向已识别且有连续空间的 pmsg 环形缓冲区追加 16 字节。第一个标记 `K70U-F02:STACK!` 位于启动栈设置之后，第二个 `K70U-F02:TABLES` 在完成两套引导页表并执行屏障之后、配置 TCR_EL1 之前。两处均返回后续代码。仅适用于本机 FDT 与 3e0d77d 描述符核对通过的布局。未见标记时无法区分执行未到达、缓冲区不适用或跨重启丢失。

`python scripts/entry/check_f02.py KERNEL_FILESET NATIVE ZIG` 在 Unicorn 中运行主核冷启动到 TCR_EL1 写入前，验证已有内容保留、两个标记有序追加及四种无写入情形。真实 A 槽 FDT 有 57 个固定保留区，pmsg 范围为 [0x480f0000, 0x48170000)。F02 主体 40050688 字节，压缩 Image 40045621 字节。不得把工具生成的简化父描述写入设备。

### F02 真机结果

[93818f0](https://github.com/ikun514/K70U-UniXNU-Port/commit/93818f02f74dc3f34da99fbeee1ec841218b909e)，固件 3e0d77d，K70U-F02/boot.lab.bin。核对 b17201 的完整 vbmeta_b 和 init_boot_b、实验工程签名链的公钥字段、物理分区与前一版 F01 标记。仅向 boot_b 写入 65536 KiB。硬件 Fastboot 新会话确认 B 活跃且有六次尝试，A 标记成功且可启动。未写 A 槽分区或 LK。

手机自动回到 A 并完成 Android 启动，Root uid 0、SELinux Enforcing。A 成功，B 尝试归零。boot_b 头为 k70u.uefi=3e0d77d:f02，压缩 Image 长 40045621 字节，expdb 中有三条 kernel_sz=0x02630c35。pmsg-ramoops-0 共 128 字节，按出现顺序仅摘录本实验的两个标记。

```text
K70U-F02:STACK!
K70U-F02:TABLES
```

对照 [F02 代码](../scripts/entry/f02_trace.py)和 [DarwinBoot 的退出与跳转](https://github.com/UniXNU/DarwinBoot/blob/e27fa7b0708023282b7bc9850e2b913efe96b51c/DarwinBootPkg/Driver/DarwinBoot.c#L1452-L1466)，证实固件交接后自编 XNU 在 EL1 运行，并执行到建立启动页表之后。第二个记录点位于 TCR_EL1 写入之前。不能从这两条记录推断 MMU 已启用或故障就发生在 TCR。此次没有 console-ramoops-0。下一步需要在此路径采集开启 MMU 后的执行证据，独立入口 b1720b 的回执不能替代它。

### 本机 LU2 与旧版 unixnu 布局

F02 回到 A 后，只读查询 Android 的 /sys/class/block、/sys/class/scsi_host 和分区名称链接。112b0000.ufshci 绑定 ufshcd-mtk。sda、sdb、sdc 分别是 0:0:0:0、0:0:0:1、0:0:0:2，逻辑块和物理块均为 4096 字节。LU2 上限为 129155072 个 4 KiB 块。sysfs 的 start 和 size 以 512 字节为单位，检查能被 8 整除后才换算。sdc 有 92 个分区，按起点排序后均不交叠，无 unixnu 条目。

| 分区 | 节点 | 起始块 | 结束块（不含） |
| --- | --- | ---: | ---: |
| lk_a（禁止写入） | sdc36 | 255232 | 259328 |
| boot_a（保留） | sdc37 | 259328 | 275712 |
| lk_b（禁止写入） | sdc69 | 441600 | 445696 |
| boot_b | sdc70 | 445696 | 462080 |
| super | sdc81 | 505856 | 2865152 |
| userdata | sdc91 | 2963712 | 129150968 |

[旧版 NativeMtkUfs](../drivers/NativeMtkUfs/NativeMtkUfs.cpp) 的固定区间 [81964800, 129150720) 完全位于本机 userdata 内。旧驱动要求独立 GPT 条目，失败时存在 raw LU2 回退。禁止拿这些常量直接定位系统卷。继续关闭该驱动。只读适配需要在缺少目标分区时停止发布介质，并限制所有请求的起止块。没有重分区、挂载卷或发出控制器命令。

本地 24B156 BuildManifest 与 ZIP64 目录给出的 OS 和 Cryptex1,SystemOS 归档成员分别为 9261023232 与 2415919104 字节。它们是 AEA 容器，大小不能当作解包后 APFS 的几何参数。两个容器均无法放入 96 MiB 引导卷。

### F02 启动映射检查

check_f02.py 使用 0x4b004000 的模拟物理基址，将启动参数从早期的合成位置改为按 DarwinBoot PlaceImage 计算的 __BOOTDATA 结束位置 0x5092c000。运行到 TCR_EL1 写入前，读取自编内核在仿真内存中生成的两张一级表。TCR 输入为 0x80022a51a251a，T0SZ 和 T1SZ 均为 26，38 位地址的第一级索引只有 8 位。两套地址都检查了内核入口、开启 MMU 后的第一条屏障、arm_init、栈、启动参数及 ADT。高地址 arm_init 为 0xfffffff00b4b8608，指向 0x4f4b8608。

下半地址空间未映射 0x480f0000。不能把 F02 的物理日志代码直接移到启用 MMU 之后。若能到达 arm_vm_init 返回点，可在内核映射可用后单独申请日志映射。这次仿真只检查地址转换所需的数据结构，不执行 TCR_EL1 写入，不证明实机已进入 arm_init。

### F03 早期虚拟地址记录

fileset_volume.py 增加互斥选项 `--f03 NATIVE ZIG`。沿用 F01 预链接输入，诊断代码限定于匹配的 3af42b1 自编启动代码。首次建立页表后，核对启动核、页表用量、空闲页和目标槽。临时在 TTBR0 下映射 pmsg 首个 4 KiB 页，EL1 读写、不可执行、非全局、普通非缓存内存。仅对未回绕且首个页面可容纳记录的缓冲区追加。开启 MMU 后先确认根表并通过 AT S1E1W 核对物理地址。进入 arm_vm_init 前匹配并撤销临时映射，后续代码不再依赖此页。

`python scripts/entry/check_f03.py FILESET NATIVE ZIG` 仿真至 TCR_EL1 写入前并比较完整的 34 页。后半段用独立别名和模拟系统寄存器逐个运行记录点，检查 14 条标记、参数和目标地址、两种转换失败及移除映射。未执行平台函数或实际开启 MMU。记录点列表在 [f03_trace.py](../scripts/entry/f03_trace.py)，调用前的记录只能证明到达该位置，不能证明被调函数返回。F03 主体 40050688 字节，压缩 Image 40046162 字节。

### F03 真机结果

[97e8d22](https://github.com/ikun514/K70U-UniXNU-Port/commit/97e8d2275c8fb344b9a9e56b984161d5c0ecb2f1)，固件 3e0d77d，K70U-F03/boot.lab.bin。核对物理分区、B 槽原有 F02 标记、父描述和配套 init_boot_b 后仅写 boot_b。硬件 Fastboot 新会话确认 B 有六次尝试，A 保持成功可启动。未写 A 或 LK。

自动回到 A 后确认 Android 启动完成，uid 0、SELinux Enforcing，B 尝试归零。boot_b 头为 k70u.uefi=3e0d77d:f03，expdb 有三条 kernel_sz=0x02630e52。320 字节 pmsg-ramoops-0 中按顺序读到下列 14 条 K70U-F03 记录，省略公共前缀。console-ramoops-0 未见实验标记。

```text
MAPPED MMU-ON HIGHVA HEADER SIGNIN KCDONE PEINIT PEDONE
TOPOIN CPUSET CLOCKD CPUINI CPUDON VMINIT
```

MMU-ON 和 HIGHVA 确认开启地址转换并进入高地址 arm_init。PEDONE、CLOCKD 和 CPUDON 分别在首次 PE_init_platform、rtclock_early_init、cpu_init 返回之后。VMINIT 发生在撤销临时映射和调用 arm_vm_init 之前。不能据此定位复位点或声称虚拟内存初始化完成。下一版在正式内核映射可用时采集新记录。

### F04 虚拟内存切换

fileset_volume.py 的 `--f04 NATIVE ZIG` 使用 F03 的受限日志页和 24 个新记录点。VMINIT 和 VMENTR 分别在 arm_vm_init 调用前和函数内部。SWITCH 位于首次调用 set_mmu_ttb_alternate 前，先撤销本次新增的页表项。VMDONE 要求 arm_vm_init 已返回、ml_io_map 成功且检查了新地址。若缺少 VMDONE，也可能是日志映射未建立。

根据当前开发内核的 arm_init 尾段及 machine_startup 反汇编，这段不返回的路径未直接使用 x28。F04 在调用 PE_consistent_debug_inherit 前保存参数，使用 XNU ml_io_map 获取单页日志映射，在 x28 保留地址。该调用使用 XNU 的早期 IO 映射，启动期间保留。不调用尚需 kernel_map 的 ml_io_unmap。之后按函数调用顺序观察串口、控制台、平台初始化、时钟和 machine_startup。

`python scripts/entry/check_f03.py FILESET NATIVE ZIG --f04` 核对启动页表、临时页移除、24 个诊断点和返回目标。模拟 ml_io_map 破坏临时寄存器，检查空映射、错误物理地址和转换失败时均不写日志。测试后半段只执行诊断代码，不实际调用内核映射和平台函数。F04 主体 40050688 字节，压缩 Image 40046490 字节。

### F04 真机结果

[da1379d](https://github.com/ikun514/K70U-UniXNU-Port/commit/da1379db3fb52b230e4dca562c206a2c41129dd1)，固件 3e0d77d，K70U-F04/boot.lab.bin。核对已有配套父描述、init_boot_b 和 F03 标识后仅写 boot_b。确认 B 活跃且有六次尝试，A 标记成功且可启动。没有写 A 或 LK。

手机自行回到 A。Android 启动完成，Root uid 0，SELinux Enforcing，B 尝试归零。boot_b 的标识为 k70u.uefi=3e0d77d:f04，expdb 有三条 kernel_sz=0x02630f9a。480 字节 pmsg-ramoops-0 中有如下 24 条记录，省略共同的 K70U-F04 前缀。

```text
MAPPED VMINIT VMENTR VMPHYS VMSEGS VMFILE VMPAGE VMPROT
VMSORT SWITCH VMDONE SERIAL SEREND KPRINT CONSOL CONEND
PEPOST CPUPIO TIMER! FIQINI FIQEND MACHIN CONFIG KSTART
```

VMDONE 证实 arm_vm_init 已返回，使用 XNU ml_io_map 的新日志映射可以正常工作。CONEND、FIQEND 和 KSTART 分别确认 PE_create_console、fiq_context_init、machine_conf 的返回。创建控制台不证明面板有新输出。KSTART 位于 machine_startup 跳转到 kernel_bootstrap 前，不代表已进入首个内核线程。复位原因未知。

### 12 GiB 机型高地址内存

F04 回到 A 后只读核对 FDT 与 /proc/iomem。物理内存总区间 [0x40000000, 0x340000000)，4 GiB 以上有 8 个固定保留区，另有 4 个未提供 reg 的设备树保留节点。Android 的 System RAM 列表包含 [0x12fdf0000, 0x1bfffe000) 和 [0x1c0000000, 0x33d600000)。旧版 24 GiB 高内存驱动的第一个区间跨过 [0x1bfffe000, 0x1c0000000) 的 dramc-rk0，第二个区间侵入顶部保留区，后两个超出物理内存。继续禁用。Android 观测值不能直接作为固件分配表，需检查实际启动时的保留区和动态分配。

### F05 内核主初始化与首线程

fileset_volume.py 使用 `--f05 NATIVE ZIG` 时，启动页表保持原样。在自编内核的 kernel_bootstrap、vm_mem_bootstrap 和 kernel_bootstrap_thread 选择 50 处调用前记录点。检查原始调用、局部填充和 x28 使用情况。两段不返回的启动上下文各自调用一次 ml_io_map，避免假定线程切换保留该寄存器。每次追加前验证地址转换指向 pmsg 首个物理页。该配置不包含 F03 和 F04 的早期标记。

`python scripts/entry/check_f03.py FILESET NATIVE ZIG --f05` 对比未修改的启动页表，模拟 IO 映射、错误返回和线程切换时 x28 丢失，执行 50 个记录点，核对参数保留和各自的调用目标。并未在仿真中运行调度器或启动 IOKit。F05 主体 40050688 字节，压缩 Image 40046521 字节。

### F05 真机结果

[26c1db6](https://github.com/ikun514/K70U-UniXNU-Port/commit/26c1db68cdffe464fc327308889791c4a646b3b6)，固件 3e0d77d，K70U-F05/boot.lab.bin。沿用配套 init_boot_b 和完整 vbmeta_b，仅写 boot_b，硬件 Fastboot 确认 A 成功可启动、B 活跃且有六次尝试。未写 A 槽分区或 LK。

手机自行回到 Android A，启动完成，uid 0、SELinux Enforcing，B 尝试归零。boot_b 标记 k70u.uefi=3e0d77d:f05，expdb 中三条 kernel_sz=0x02630fb9。752 字节 pmsg-ramoops-0 中有 41 条 K70U-F05 记录，无 console-ramoops-0。

```text
KBEGIN SCALE! MEMINI VMPAGE ZONEIN OBJECT RETIRE MAPINI KMEMIN
KMSUB! FAULT! VMSUB! MEMEND OSLOG! CONSIN SHOTIN MACINI IPCINI
MAPPRM MCHINI THRTPL CLOCK! GROUP! CSINIT TASKIN THRINI WORKQ!
PAGEWK EXCEPT CREATE THROK! CONTXT THREAD IDLETH SCHED! DAEMON
THRCAL ADJUST CLKSVC SYSCTL IOKIT!
```

MEMEND 证实 vm_mem_bootstrap 返回，THROK! 在 kernel_thread_create 成功分支，THREAD 在 kernel_bootstrap_thread 内。IOKIT! 位于 PE_init_iokit 调用前。下一条 IONEXT 位于 PE_init_iokit 返回并检查中断状态后，没有读到。PE_init_iokit 包含 InitIOKit 和 ConfigureIOKit，需单独定位。也没有 SCREEN 和 COMMPG。当前启动参数只有 -v，显示驱动关闭，控制台和 UniXNU 上的图标不能用作 XNU 显示成功的证据。

### F06 IOKit 调用区间

fileset_volume.py 的 `--f06 NATIVE ZIG` 只在 kernel_bootstrap_thread 入口附近申请日志映射。沿 PE_init_iokit、InitIOKit、IOLibInit、OSlibkernInit、平台根设备和 ConfigureIOKit 选择 40 个调用点。三个使用 x28 的嵌套函数从已验证的寄存器保存槽读取父级映射，转换结果仍须指向 pmsg 首个物理页。不会写入寄存器保存槽。RETURN 位于中断状态检查前，IONEXT 位于该检查后。分支不同会跳过部分标记。

`python scripts/entry/check_f03.py FILESET NATIVE ZIG --f06` 对比原始启动页表，执行 40 条记录路径，模拟日志地址错误、无映射和嵌套函数占用 x28，检查参数和返回地址。未在仿真中运行 IOKit。F06 主体 40050688 字节，压缩 Image 40046541 字节。

### F06 真机结果

[8896f74](https://github.com/ikun514/K70U-UniXNU-Port/commit/8896f7456ab6bf75a8cf9579602fb5c97091e186)，固件 3e0d77d，K70U-F06/boot.lab.bin。沿用配套 init_boot_b 和完整 vbmeta_b，仅写 boot_b，硬件 Fastboot 确认 A 成功可启动、B 活跃且有六次尝试。未写 A 槽分区或 LK。

手机自行回到 Android A，启动完成，uid 0、SELinux Enforcing，B 尝试归零。boot_b 标记 k70u.uefi=3e0d77d:f06，expdb 中三条 kernel_sz=0x02630fcd。496 字节 pmsg-ramoops-0 中有 25 条 K70U-F06 记录，console-ramoops-0 没有项目记录。

```text
THREAD IOKIT! PEIOTR PRINTF DTLOOK BOOTAR INITIO IOLIB! IOTRCK MUTEX!
OSLIB! METAIN CPPINI PREMOD SEGONE POSTMD IOPORT KEYSYM KEYSET IRQACC
NUBNEW NUBCTR DTINIT PLANE! DTDATA
```

IOLibInit 和 C++ 运行时初始化已返回。创建 IOPlatformExpertDevice 时进入 IODeviceTreeAlloc，DTDATA 位于 0x432bc2c 调用 OSData::withBytesNoCopy 之前。未读到 NUBPAN、CONFIG、RETURN 或 SCREEN。尚不能确认设备树有误，CONFIG 前还包括节点遍历、中断映射及启动扩展登记。

### F07 设备树与启动扩展

fileset_volume.py 的 `--f07 NATIVE ZIG` 覆盖 50 个调用点，沿 IODeviceTreeAlloc、KLDBootstrap、ConfigureIOKit 追踪。THREAD 申请日志映射，嵌套函数从保存 x28 的栈槽读取地址，写入前核对物理页。子节点和扩展遍历可多次经过同一调用点。首个 4096 字节日志页空间用尽时不再追加，判断末条记录时需结合日志长度。

`python scripts/entry/check_f03.py FILESET NATIVE ZIG --f07` 验证了 50 个调用点的跳转、参数、返回地址、日志和映射失败分支。未在仿真中运行设备树或扩展初始化。F07 主体 40050688 字节，压缩 Image 40046549 字节。使用既有 b17201 完整实验链时必须单独核对设备上的父元数据和 init_boot，离线工具生成的 boot-parent.lab.bin 不能部署。

### F07 真机结果

[58d8399](https://github.com/ikun514/K70U-UniXNU-Port/commit/58d83995424452d4465ffd2c46e9945812ac2e5b)，固件 3e0d77d，K70U-F07/boot.lab.bin。沿用配套 init_boot_b 和完整 vbmeta_b，仅写 boot_b，硬件 Fastboot 确认 A 成功可启动、B 活跃且有六次尝试。未写 A 槽分区或 LK。

251 秒后 Android A 启动完成，uid 0、SELinux Enforcing。boot_b 标记 k70u.uefi=3e0d77d:f07，压缩长度 40046549。1280 字节 pmsg-ramoops-0 中有 68 条 K70U-F07 记录，console-ramoops-0 没有项目记录。下列括号表示重复次数。

THREAD NUBCTR DTINIT DTDATA ARRAYS RESOLV DTLOCK DTMAPS DTROOT STACK! DTITER (CHILD! ENTER!) × 19 ATTACH INTRS! ITERAT (IRQMAP) × 16

按 [UniXNU 内核入口检查表](https://unixnu.com/porting/bring-up) 复查卷内 ADT，20 个节点，含 cpus、arm-io、defaults、options 和 chosen 下的 8192 字节 NVRAM 代理。IRQMAP 在 IODTMapInterruptsSharing 调用前记录。按树的先序遍历，第 16 个节点是 /arm-io/intc，也是唯一带 interrupts 的节点。未观测到 KLDIN! 或 CONFIG，尚无 panic 堆栈。

该节点有 phandle 和 interrupt-parent，二者均为 1。缺少 AAPL,phandle。自编内核 0x432bc78 处加载的键为 AAPL,phandle。XNU 12377.121.6 的 iokit/Kernel/IODeviceTreeSupport.cpp 用它登记中断控制器。查不到父节点时，IODTMapOneInterrupt 仍向 IODTGetICellCounts 传入查找结果。下一步保留 phandle 并补齐同值的 AAPL,phandle。

### F08 补齐 GIC 的 XNU 句柄

F08 沿用 F07 的 50 个调用点，只更新记录标识和 ADT。设备侧打包步骤用 scripts/check-iphone-adt.py 的 gic_handle 保留 /arm-io/intc 原有 phandle，添加同值的 AAPL,phandle。既有 F01 至 F07 命令仍可还原旧输入。未修改核心仓库或控制器寄存器。此修复只用于本设备脚本产生的树，通用上游打包流程尚未包含它。

从 F08 卷读回的 14052 字节 ADT 有 20 个节点，三个句柄值均为 1，重复应用不改变输出。分别将 AAPL,phandle 或 interrupt-parent 改为 2，检查器都拒绝。压缩 Image 长 40046564，主体 40050688 字节。

### F08 真机结果

[83bad2b](https://github.com/ikun514/K70U-UniXNU-Port/commit/83bad2b0c4a6223f7275338a0cdfc4f4592ffb94)，固件 3e0d77d，K70U-F08/boot.lab.bin。沿用配套 init_boot_b 和完整 vbmeta_b，仅写 boot_b，硬件 Fastboot 确认 A 成功可启动、B 活跃且有六次尝试。未写 A 槽分区或 LK。

251 秒后 Android A 启动完成，uid 0、SELinux Enforcing。boot_b 标记 k70u.uefi=3e0d77d:f08，压缩长度 40046564。1968 字节 pmsg-ramoops-0 中有 117 条 K70U-F08 记录，console-ramoops-0 没有项目记录。下列括号表示重复次数。

THREAD NUBCTR DTINIT DTDATA ARRAYS RESOLV DTLOCK DTMAPS DTROOT STACK! DTITER (CHILD! ENTER!) × 19 ATTACH INTRS! ITERAT (IRQMAP) × 20

KLDIN! FORMAT PRELNK SECTIN XMLIN! XMLOUT ADDKXT ADDALL LISTIN VMAPOK AUXKCH KCOMP! LOOKUP LOOKUP LOADCP LOOKUP LOADCP LOOKUP LOADCP LOOKUP LOOKUP LOOKUP LOADCP LOOKUP LOADCP LOOKUP LOADCP LOOKUP LOADCP LOOKUP LOOKUP LOOKUP LOOKUP EXTINI EXTCOP LOADXT LOADXT BUILTN GETSEC CATLOG CONFIG RETURN IONEXT SCREEN COMMPG

补齐 AAPL,phandle 后，IRQMAP 从 16 次增至 20 次。启动扩展登记已返回，PE_init_iokit 及中断状态检查通过。COMMPG 位于 initialize_screen(NULL, kPEAcquireScreen) 返回后、vm_commpage_init 调用前。此处是本次最后一个记录点，不能据此判定复位位置。未验证面板刷新、驱动匹配、根挂载或用户空间。

### F09 驱动匹配和 BSD 初始化

F09 沿用 F08 的 GIC 句柄和 -v 参数。记录点覆盖 initialize_screen、启动扩展收尾、PE_lockdown_iokit、服务匹配、bsd_init、IOKitBSDInit、IOFindBSDRoot、vfs_mountroot 和 bsd_utaskbootstrap 的调用位置。BSD 帧中的 x28 会改变，记录器从保存槽读回父级映射。ROOTIN 只表明即将查找根设备，MOUNT! 只表明即将调用挂载函数。无 OS、SystemOS 和 Data 卷。

check_f03.py 的 --f09 模式通过 49 处仿真，检查分支、寄存器和无效映射处理。压缩 Image 长 40046602，主体 40054784 字节，签名元数据偏移 40071168。

### F09 真机结果

[3c5b6e9](https://github.com/ikun514/K70U-UniXNU-Port/commit/3c5b6e9653fa78a49237f722d1b5900c8566e2a6)，固件 3e0d77d，K70U-F09/boot.lab.bin。沿用配套 init_boot_b 和完整 vbmeta_b，仅写 boot_b，硬件 Fastboot 确认 A 成功可启动、B 活跃且有六次尝试。未写 A 槽分区或 LK。

251 秒后 Android A 启动完成，uid 0、SELinux Enforcing。boot_b 标记 k70u.uefi=3e0d77d:f09，压缩长度 40046602。352 字节 pmsg-ramoops-0 中有 16 条 K70U-F09 记录，console-ramoops-0 没有项目记录。

THREAD CONFIG RETURN INTENA SCREEN COMMPG COMTXT MACINI VNGUAR DTRACE TCRUN! TCLOAD KSTART KLDEND MBUTAG LOCKIN

已越过 vm_commpage_init、load_static_trust_cache 和 OSKextRemoveKextBootstrap 调用。LOCKIN 位于 machine_lockdown 调用前，LOCKOK 在返回后的下一条调用。未见 LOCKOK、PELOCK、MATCH!、BSDINI 或 ROOTIN。需要确认内存权限收尾、启动栈切换和延迟释放的进度，没有证据表明根设备等待导致了此次重启。

### F10 启动栈与延迟释放

F10 保留 F08 的 GIC 句柄。38 个位置覆盖 arm_vm_prot_finalize 内的内存释放、段权限收尾、cpu_stack_alloc、arm64_replace_bootstack、延迟释放及后续服务匹配。MFPAN! 和 VMPAN! 分别只覆盖 ml_static_mfree 的 panic 分支与页表辅助函数中的栈检查失败分支。DEFER! 位于 vm_page_free_list 调用前。未更改系统保护或异常处理行为。

check_f03.py 的 --f10 模式通过 38 处调用仿真。压缩 Image 长 40046402，主体 40050688 字节，签名元数据偏移 40067072。

### F10 真机结果

[9bd1d07](https://github.com/ikun514/K70U-UniXNU-Port/commit/9bd1d072d8d0c69a5dad4a6119ce0a6af43d2596)，固件 3e0d77d，K70U-F10/boot.lab.bin。沿用配套 init_boot_b 和完整 vbmeta_b，仅写 boot_b，硬件 Fastboot 确认 A 成功可启动、B 活跃且有六次尝试。未写 A 槽分区或 LK。

251 秒后 Android A 启动完成，uid 0、SELinux Enforcing。boot_b 标记 k70u.uefi=3e0d77d:f10，压缩长度 40046402。224 字节 pmsg-ramoops-0 中有 8 条 K70U-F10 记录，console-ramoops-0 没有项目记录。

THREAD COMMPG KLDEND LOCKIN VMFNL! PHYSKV LOWMEM PLKTXT

PLKTXT 是 arm_vm_prot_finalize 更新 __PRELINK_TEXT 映射前的调用位置。未见 PLKDAT，尚未进入本轮的启动栈分配记录点。未捕获具体断言。

### F11 连续页提示一致性

F11 沿用 F10 的 38 个位置和 F08 的 ADT。启动参数为 `-v use_contiguous_hint=0`。自编内核的 arm_vm_init 在 0x3dd5670 调用 PE_parse_boot_argn，默认值为 1。4 KiB 页对应的连续页提示以 64 KiB 为一组。

本机 fileset 的外层 __PRELINK_TEXT 从基址偏移 0x8000 到 0xde0000，包含内核 __TEXT 的 0x184000 至 0x320000。外层段在启动初期和最终都不请求连续页提示，内层 __TEXT 的早期映射允许该提示。按当前虚拟基址 0xfffffff007004000 计算，第一个 2 MiB 区间内存在 7 组重叠的完整 64 KiB 区域。XNU 在 arm_vm_page_granular_helper 中要求活动映射保持该位一致。这里只改变性能提示，保持段权限、断言、签名策略和大小页配置不变。尚未捕获具体异常或断言。

压缩 Image 40046461 字节，主体 40050688 字节。

### F11 真机结果

[3029c49](https://github.com/ikun514/K70U-UniXNU-Port/commit/3029c4975e4b45090a674621cffaf4f20adfbe65)，固件 3e0d77d，K70U-F11/boot.lab.bin。沿用配套 init_boot_b 和完整 vbmeta_b，仅写 boot_b，硬件 Fastboot 确认 A 成功可启动、B 活跃且有六次尝试。未写 A 槽分区或 LK。

251 秒后 Android A 启动完成，uid 0、SELinux Enforcing。boot_b 标记 k70u.uefi=3e0d77d:f11，压缩长度 40046461。640 字节 pmsg-ramoops-0 中有 25 条 K70U-F11 记录，console-ramoops-0 没有项目记录。

THREAD COMMPG KLDEND LOCKIN VMFNL! PHYSKV LOWMEM PLKTXT PLKDAT STKALL ALLOC1 ALLOC2 SWSTK! NEWSTK FREEDT RODATA DEFER! LOCKOK POSTIN PELOCK START! MATCH! WKLOOP MATCHD VMLIM!

F11 通过了 F10 的 PLKTXT 区间，完成栈切换和 machine_lockdown。启动 IOKit 服务匹配的调用返回成功，尚未确认平台驱动和 CPU 驱动实际启动。VMLIM! 和 BSDINI 之间有 vm_set_restrictions 和 kperf_init_early，后者调用 ml_wait_max_cpus。需要区分 CPU 资源等待和平台匹配失败。

### F12 平台与 CPU 驱动

F12 沿用 F11 启动参数和 GIC 修正。THREAD 映射 pmsg 后，使用自编内核 __DATA 的 __lock_grp 与 __percpu 之间已核对的 8 字节对齐空隙保存映射。访问前仍须检查物理地址，启动线程和工作线程都不依赖 x28。日志写入为尽力记录，抢占可能丢失单条标记，不能把缺少某条记录当作异常证据。

MAXCPU 在 kperf_init_early 调用 ml_wait_max_cpus 前，CPUSLP 在等待方休眠前，CPUSET、CPUWAK 在登记方获取锁、唤醒前，CPUGOT 在等待方退出循环后。NOPLAT 是 IOPanicPlatform 的 panic 调用前。DTNVRM、NVRMOK、DTFAIL 标识平台驱动的不同分支，CPUINI 和 CPUREG 位于 ArmCpu::start 内。

check_f03.py 的 --f12 模式对 46 个位置执行仿真，逐个改变 x28，核对共享映射、寄存器和分支。未模拟调度或并发。压缩 Image 40046537 字节，主体 40050688 字节。

### F12 真机结果

[fd93b12](https://github.com/ikun514/K70U-UniXNU-Port/commit/fd93b12a53842ece37ed0156a9f86edc50d071de)，固件 3e0d77d，K70U-F12/boot.lab.bin。沿用配套 init_boot_b 和完整 vbmeta_b，仅写 boot_b，硬件 Fastboot 确认 A 成功可启动、B 活跃且有六次尝试。未写 A 槽分区或 LK。

251 秒后 Android A 启动完成，uid 0、SELinux Enforcing。boot_b 标记 k70u.uefi=3e0d77d:f12，压缩长度 40046537。272 字节 pmsg-ramoops-0 中有 11 条 K70U-F12 记录，console-ramoops-0 没有项目记录。

THREAD LOCKOK PELOCK MATCH! MATCHD VMLIM! LIMITS KPERF! MAXCPU CPULCK CPUSLP

KPERF! 证实 vm_set_restrictions 返回。启动线程进入 ml_wait_max_cpus，在 lck_mtx_sleep 调用前写出 CPUSLP。没有 CPUSET、CPUWAK、CPUGOT，也没有 DTNVRM、CPUINI、NOPLAT。无法仅凭缺失记录判断匹配线程是否有运行机会。

### F13 平台同步匹配对照

自编内核 IOPlatformExpertDevice::startIOServiceMatching 在 0x43a8f58 给 registerService 传入零。仅 F13 在核对开发内核和 fileset 中的相同调用序列后传入 kIOServiceSynchronous（IOService.h 中为 2）。IOService::startMatching 在同步状态下可以直接调用 doServiceMatch，子服务可继承该状态。此轮为定位 CPU 等待的对照，未改变常规源码构建或取消等待。

SYNCH! 在直接匹配前，SEARCH、PROBES 和 STARTD 分别表示查找驱动、探测和尝试启动候选。SYWAIT 表示同步匹配进入等待分支。check_f03.py 的 --f13 模式验证 51 个位置和调用参数，不运行驱动。压缩 Image 40046601 字节，主体 40054784 字节。

### F13 真机结果

[6ffd898](https://github.com/ikun514/K70U-UniXNU-Port/commit/6ffd8982f892d0f9b0bc0d4dd20f9640bcb67107)，固件 3e0d77d，K70U-F13/boot.lab.bin。沿用配套 init_boot_b 和完整 vbmeta_b，仅写 boot_b，硬件 Fastboot 确认 A 成功可启动、B 活跃且有六次尝试。未写 A 槽分区或 LK。

251 秒后 Android A 启动完成，uid 0、SELinux Enforcing。boot_b 标记 k70u.uefi=3e0d77d:f13，压缩长度 40046601。224 字节 pmsg-ramoops-0 中有 8 条 K70U-F13 记录，console-ramoops-0 没有项目记录。

THREAD LOCKOK PELOCK MATCH! SYNCH! SEARCH PROBES STARTD

SYNCH! 证实进入同步匹配。已调用 IOCatalogue::findDrivers 并到达 IOService::startCandidate 的调用前。没有观察到 DTNVRM、NOPLAT、MATCHD 或 CPUSET。不能从 STARTD 单独确定候选驱动或具体异常。

### F14 候选驱动定位

沿用 F13 的同步调用，记录资源检查、平台启动、电源域和 CPU 登记。使用原有 panic 与 sleh_synchronous 中的函数调用作为观测点。仅在日志页已建立时记录，K70U14P 是 panic 调用者的指令偏移，K70U14S 是内核同步异常现场的 PC 偏移。两者只输出自编内核 __TEXT_EXEC 范围内的 fileset 偏移，范围外只记标签。不会输出内存数据、物理地址或用户态位置。保留原有异常处理。

check_f03.py 的 --f14 模式仿真 41 个位置和两类合成记录。压缩 Image 长 40046652，主体 40054784 字节。

### F14 真机结果

[4ba2aea](https://github.com/ikun514/K70U-UniXNU-Port/commit/4ba2aea92046db319326aeb556fca29a248ce1ef)，固件 3e0d77d，K70U-F14/boot.lab.bin。沿用配套 init_boot_b 和完整 vbmeta_b，仅写 boot_b，硬件 Fastboot 确认 A 成功可启动、B 活跃且有六次尝试。未写 A 槽分区或 LK。

251 秒后 Android A 启动完成，uid 0、SELinux Enforcing。boot_b 标记 k70u.uefi=3e0d77d:f14，压缩长度 40046652。1600 字节 pmsg-ramoops-0 中有 14 条 K70U-F14 记录，console-ramoops-0 没有项目记录。

THREAD MATCH! SYNCH! SEARCH PROBES STARTD NUBRES DRVRES RESOK! PLATIN MAPPER BUSCLK RANGES PLATPM

上述 14 条为阶段记录。另有同步异常和 panic 的内核相对偏移。PLATPM 后依次为 K70U14S:4316f10、K70U14P:44b5600、K70U14S:3bb1864。较早的同步异常后仍有正常执行记录，不能把每个异常都视为停机原因。已进入 IOPlatformExpert::start，未见 PMROOT 或 CPUSET。需将异常上下文与本次内核集合的实际调用位置对应。

### F15 系统状态通知

按 283db29 的 105 项清单构建 4 KiB arm64e 开发内核，23773752 字节。使用 2927be7 的 RELEASE 对照内核和 24B156 原厂输入，严格预链接输出 93503488 字节，未解析依赖和存根均为零。新版 __LINKEDIT 增大 16 KiB，__BOOTDATA 末端变为 0x592c000。按符号重新定位 36 个调用，另在新生成的 IOService::_Dispatch 到 StateNotificationItemCreate_Impl 的调用处记录 INVOKE。平台启动和电源域调用较 F14 前移 24 字节。

NOTIFY 对应 IOSystemStateNotification::initialize 的调用。ITEM01 到 ITEM04 跟踪首尾两次创建，INIMPL 表示已经进入处理函数，ITEMOK 在首次创建返回之后。NTDONE 在状态通知服务注册之后。同步异常记录 F15:Sxx: 后跟内核相对偏移，xx 为 ESR 的 EC 字段。panic 仍只记录内核内的调用偏移。主机 check_f03.py --f15 已验证冷启动页表、无效映射处理、合成异常和 37 个诊断点。压缩 Image 长 40046860。未加入存储驱动或系统卷。

### F15 真机结果

[e29b289](https://github.com/ikun514/K70U-UniXNU-Port/commit/e29b2898f6e2be75ef4a431fab0976e460c9d326)，内核 283db29，固件 3e0d77d，K70U-F15/boot.lab.bin。硬件 Fastboot 仅写 boot_b，重新进入后 B 剩余六次尝试，A 可启动且标记成功。未写 A 槽分区或 LK。250 秒后 Android A 完成启动，uid 0，SELinux Enforcing。pmsg-ramoops-0 长 2000 字节，含 42 条阶段记录和 77 条内核异常偏移。console-ramoops-0 长 259060 字节，未见项目记录。

THREAD MATCH! STARTD PLATIN PLATPM NOTIFY ITEM01 INVOKE INIMPL ITEMOK INVOKE INIMPL INVOKE INIMPL ITEM04 INVOKE INIMPL NTDONE PMROOT PMINIT PMSYMS STARTD PMDONE SERIAL DTNVRM NVRMOK CPUCHK STARTD CPUINI GICMAP INTCNW CPUSET CPUREG CPUDRN CPUCHK CPUCHK CPUCHK CPUCHK CPUCHK CPUCHK CPUCHK STARTD

末段有四组 INVOKE 和 INIMPL，平台通知注册已返回。PMDONE 在 PMInstantiatePowerDomains 返回之后。NVRMOK 表明结构和 NVRAM 代理检查通过。CPUDRN 位于启动核 ml_processor_register 成功、initCPU 和 registerService 之后，证实启动核登记成功。八次 CPUCHK 只代表八次 probe。当前未启用次级核。偏移 0x44bbe80 和 0x44bbea8 在 _bzero 中，早于 ITEMOK。未见 F15 的 panic 标记。最终 STARTD 只表明有另一个候选驱动进入启动流程。还需确认 IODTPlatformExpert::configure 返回、DTNUBS、PLATOK 和 BSDINI。

### F16 顶层设备和 IOKit 等待

沿用 F15 的严格预链接内核与同步平台注册设置。删除已经验证的通知创建跟踪，补充 processTopLevel、createNubs、startCandidate 和资源等待调用。TOPLST 出现在 CPU 节点发布后，NEWNUB 是创建顶层或 CPU 设备的分配调用。NUBRES 和 DRVRES 表示将检查资源，RESOK! 是执行完检查或不需要检查后共用的路径。DRVYES 位于驱动 start 成功返回后。SLEEP! 和 TIMED! 分别是无限等待和有截止时间的等待，UNLOCK 是匹配处理完成后的解锁位置。RTCNOW 是缺少 RTC 节点时发布 IORTC 的调用。仅记录诊断标签，无设备数据。主机 --f16 仿真通过 40 处，压缩 Image 长 40046954。

### F16 真机结果

[9e92121](https://github.com/ikun514/K70U-UniXNU-Port/commit/9e92121a4507e7b0a8b76792543c9ba8b7167c7d)，内核 283db29，固件 3e0d77d，K70U-F16/boot.lab.bin。压缩长度 40046954，只写 boot_b。硬件 Fastboot 重新确认 B 可启动、剩余六次尝试，A 成功可启动。未写 A 槽分区或 LK。约 254 秒后 Android A 启动完成，uid 0，SELinux Enforcing。pmsg-ramoops-0 长 2176 字节，含 53 条阶段标记。

THREAD NVBOOT NVDIAG NVNOTE NVVARS STARTD NUBRES DRVRES RESOK! STARTD RESOK! DRVYES DTCFG! DTLIST NVPUBL CPULST NEWNUB NUBTYP STARTD NUBRES DRVRES RESOK! CPUDRN DRVYES NEWNUB NUBTYP NEWNUB NUBTYP NEWNUB NUBTYP NEWNUB NUBTYP NEWNUB NUBTYP NEWNUB NUBTYP NEWNUB NUBTYP TOPLST NEWNUB NEWNUB NEWNUB NEWNUB NUBTYP NEWNUB STARTD NUBRES DRVRES RESOK! MATCHW SVCGET SUBSCR SLEEP!

CPU 登记返回后进入 TOPLST，第五次 NEWNUB 后有驱动开始启动。待匹配服务查询进入 copyExistingServices、setNotification，随后在 waitForMatchingServiceWithToken 中到达 IORecursiveLockSleep 调用前。未见 TIMED!、UNLOCK、RTCNOW 或 DTNUBS。该分支没有截止时间。现有记录没有给出匹配条件，不能据此断定具体驱动。

### F17 匹配名称

保持 F15 内核和现有匹配流程。只在 pmsg 已出现本轮 TOPLST 后记录 IOService 公共匹配参数，C17、N17、R17 分别表示服务类、设备名、资源名。W17 读取开发内核为当前等待生成的名称。仅保留开头最多 27 个字母、数字、下划线、点或连字符，不记录指针或设备数据。合成匹配输入与冷启动共 24 个位置通过 --f17 检查。压缩 Image 长 40047157。

### F17 真机结果

[6f83805](https://github.com/ikun514/K70U-UniXNU-Port/commit/6f83805afd37012055c4cc675190a9f922330715)，内核 283db29，固件 3e0d77d，K70U-F17/boot.lab.bin。压缩长度 40047157，只写 boot_b。硬件 Fastboot 重新确认 B 可启动、剩余六次尝试，A 成功可启动。未写 A 槽分区或 LK。约 254 秒后 Android A 启动完成，uid 0，SELinux Enforcing。pmsg-ramoops-0 长 1664 字节，含 17 条阶段标记。

THREAD STARTD RESOK! STARTD RESOK! DRVYES STARTD RESOK! CPUDRN DRVYES TOPLST STARTD RESOK! MATCHW SVCGET SUBSCR SLEEP!

另有两条匹配名称记录 C17:IOAESAccelerator 和 W17:IOAESAccelerator。前者来自服务类匹配参数，后者来自开发内核为当前等待设置的线程名。服务查询后进入订阅和无截止时间等待，没有观察到 UNLOCK。两个记录指向同一项等待，未确定调用方身份，也没有证据表明服务已发布。尚未到 BSD 或根挂载。

### F17 服务依赖核对

在项目目录执行下列只读检查，参数为固定版本的主线和本次内核集合。

```sh
python scripts/entry/service_inventory.py /local/core /local/f15/kernel.macho
```

F15 到 F17 共用的预链接集合含 IOCryptoAcceleratorFamily 1.0.1。其扩展清单没有 IOClass 精确等于 IOAESAccelerator 的声明。该检查没有枚举子类或运行时动态注册，不能单独证明服务是否可用。F17 真机记录补充了实际等待证据。

board.toml 选择 ArmDTPlatform、ArmCpu、XnuPrelink 和 DarwinBoot。[主线 988d8af 的组件目录](https://github.com/UniXNU/UniXNU/blob/988d8affbe863b62a4101cef5164b8acfd1e555e/components.toml#L234-L249)未在 SoftwareAES 的 os_abi 列出 ios-27.2.1-24B156。目录中列出的平板和桌面目标都没有在本机使用。后续验证要区分组件被选中、接口与 iPhone 目标匹配、实际发布服务及等待返回这四件事。当前实验不修改系统签名和设备密钥策略。

### F17 之后的只读存储边界

本次使用 Android A 的只读查询核对 rothko、2407FRK8EC、启动完成状态以及 userdata 所在的 sdc。LU2 容量 129155072 个 4096 字节逻辑块。主 GPT 可用范围为 34 至 129155063，条目从 LBA 2 开始，128 项，每项 128 字节。将 4 个块的条目直接通过内存传给主机测试程序，未落盘。92 项在用，没有 unixnu，旧参考范围 81964800 至 129150719 整段属于 userdata。未读取分区内容，未修改 GPT、A、B 或 LK。

NativeMtkUfs 不再退回整盘，也没有 WRITE(10) 和整盘缓存同步命令。未指定专用区间时 start 在映射寄存器前返回失败。未来如有独立确认的分区，主 GPT 必须与该区间精确相符且没有其他分区与之重叠。发现阶段逐次限定可读元数据范围。沿用主 GPT 和清单的完整性检查。只接受主线 988d8af 的 scripts/unixnu/userdata.py 所定义的 SHNGROOT v1 双只读窗口子集，OS 和 SystemOS 的块设备扇区为 512 字节，内容必须是 4 KiB 块的 APFS 容器。以各自 NXSB 的块数限制读取。禁止额外对象、Data 和 Log。检查或注册失败时不报告可用扇区。SystemOS UUID 仅来自 diting 54b7cd5 的 iPhone 24B156 配置，尚未用实际卷确认。

主机复现命令如下。

```sh
c++ -std=c++17 -Wall -Wextra -Werror drivers/NativeMtkUfs/Test/read-window.cpp -o read-window
./read-window
```

测试覆盖空授权、越界、重叠、重复或缺少条目、清单类型和块大小、镜像总长度、容器越界和末块读取。可选参数 `--stdin` 仅用于上述特定设备的 16384 字节主 GPT 条目流，预期拒绝历史区间。Windows Zig Clang 主机测试通过，边界头文件也单独编译为 ARM64 freestanding 目标文件。未编译完整 XNU UFS 驱动，未验证备用 GPT、控制器移植、DMA 所有权、实际卷或挂载。board.toml 仍未启用存储。此项工作不改变 F17 的 IOKit 等待。

### MT6989 存储资源复核

从同一台 rothko 的 Android A 只读查询 /sys/class/block/sdc/device、平台设备 112b0000.ufshci 和 /proc/device-tree。sdc 对应 host0 的 LUN 2。实机树中 soc/ufshci@112b0000 的 compatible 为 mediatek,mt8183-ufshci。reg 长度 0x2a00。TOPCKGEN、UFSCFG_AO、UFSCFG_PDN 的基址依次为 0x10000000、0x112b8000、0x112bb000，长度均为 0x1000。时钟引用分别有 6、6、4 项。0x10001000 是另一个 INFRACFG_AO 节点，已从计划映射中去掉。

同芯片公开资料仅用于交叉核对。[OnePlus MT6989 TOPCKGEN](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/e7320c9131c8fa539dc0e3899e7c81eba901da21/kernel/kernel_device_modules-6.1/drivers/clk/mediatek/clk-mt6989.c#L3053-L3064) 使用 CLK_CFG_11，偏移 0xc0 和 0xc8。原有偏移相符，修正变量名。[UFSCFG 资源](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/e7320c9131c8fa539dc0e3899e7c81eba901da21/kernel/kernel_device_modules-6.1/drivers/clk/mediatek/clk-mt6989-peri.c#L349-L407) 给出的门位与现有 AO 和 PDN 掩码相符。没有执行寄存器读写，也没有在本机验证这些时钟操作。

Android 的 UFS 节点未列出 iommus 属性，平台设备目录也未看到 iommu 或 iommu_group 链接。无法据此确认 UEFI 交接后 UFS 可以直接访问 XNU 分配的物理地址。新增独立的 DMA 启动条件，未确认时在映射寄存器前停止。抽取源码中的地址范围常量和 DMA 函数，用 Zig Clang 编译为 AArch64 freestanding 对象。32 位最后一页、越界一字节、64 位高地址和地址回绕的编译期断言通过。完整驱动和硬件 DMA 仍未验证。

### F18 默认平台注册与配置线程

F12 使用旧通知回调，F13 至 F17 强制同步匹配，F15 起修正通知回调。本次让带修正的内核首次按 XNU 默认参数进行平台注册。内核 283db29 和固件 3e0d77d 保持不变。没有改动服务条件、等待时限、驱动选择和存储策略。目标是分清启动线程和配置工作线程各自能走到哪里。

PINGCF、CONFIG、NEWTHR 分别在提交任务、配置线程和启动内核线程前。THRNAM 在命名工作线程前。WKRUN! 位于配置线程入口，JOBSLP、JOBAWK、DOJOB! 分别在信号量等待、获取任务锁和执行匹配前。不同线程的记录可以交错，缺少某一标记不单独作为失败依据。CPUGOT 和 PERFOK 关注启动核计数等待返回，BSDINI、IOTIME、VFSINI、IOBSD! 和 ROOTIN 观察 BSD 初始化。既有服务等待仍保留。

check_f03.py --f18 检查了默认注册参数 0、启动页表、映射失败以及 41 个独立记录点的参数和调用目标。主机仿真不运行调度器。K70U-F18/boot.lab.bin 的主体 40054784 字节，压缩 Image 40046980 字节。

### F18 真机结果

[7083ad3](https://github.com/ikun514/K70U-UniXNU-Port/commit/7083ad36cf1debe671590d8d18b1d68151904832)，K70U-F18/boot.lab.bin，压缩 Image 40046980 字节。仅写 boot_b，重新进入硬件 Fastboot 后 B 活跃且有六次机会。A 成功可启动，未写 A 或 LK。253 秒后回到 Android A，uid 0、SELinux Enforcing。核对了 B 镜像头。pmsg 长 4080 字节，含 249 条完整的 F18 记录，已耗尽本次记录空间。

筛掉重复的线程调度及异常记录后，关键顺序如下。

THREAD MATCH! MATCHD MAXCPU CPUSLP STARTD PLATIN NTDONE DTNVRM TOPLST DTNUBS PLATOK STARTD STARTD CPUINI CPUSET CPUWAK CPUGOT PERFOK BSDINI IOTIME MATCHW UNLOCK VFSINI

有 9 组配置线程进入匹配。默认注册允许配置线程和启动线程独立运行。CPU 数量等待已返回，首次确认到达 bsd_init、IOKitInitializeTime 及 vfsinit 的调用位置。尚不能由这次 UNLOCK 判断 F17 所需服务是否已发布，IOKitInitializeTime 自身也会等 IORTC。VFSINI 后还有一组配置线程创建记录。不能从日志截断推断 vfsinit 停滞。下一次不再记录高频调度和同步异常。

### F19 追踪 BSD 和根设备

沿用 F18 默认注册。去掉配置工作线程和同步异常的高频记录，保留 panic 及 TOPLST 后的公开服务名称。VFSOPV、VNODE! 和 NSPACE 位于 vfsinit 内。VFSOUT 在 vfsinit 返回后。PTHINI、DOMAIN 和 KMINIT 分别在 pthread_init、domaininit 和 kminit 调用前。IOBPUB 是 IOKitBSDInit 内的发布调用，BSDOUT 是其返回后的调用。ROOTIN、IOBWAI、RDARGS、RDWAIT、NOROOT 和 ROOTOK 依次关注 IOFindBSDRoot、IOBSD 资源等待、准备启动参数空间、根服务等待、缺失根设备提示及设置根设备。MOUNT! 位于调用 vfs_mountroot 前。各标记只证明其所在分支被执行。此版本没有指定根卷或改变任何等待条件。

check_f03.py --f19 通过 33 个位置的仿真，含 4 种合成服务名称及默认注册参数。K70U-F19/boot.lab.bin 主体 40054784 字节，压缩 Image 40047257 字节。

### 24B156 的整盘 APFS 匹配

使用 service_inventory.py 读取 F15 至 F19 共用的 kernel.macho。IOStorageFamily 2.1 的 IOBlockStorageDriver 匹配 device-type 为 Generic 的 IOBlockStorageDevice。APFS 3288.42.1 的 AppleAPFSContainerSchemeWholeDisk 匹配 Whole 为真的 IOMedia。AppleAPFSVolumeBSDClient 匹配 AppleAPFSVolume，要求 IOBSD 资源。将 Whole 改为假、移除存储家族、改变资源名的内存负样本分别返回假。

每个已验证的 APFS 容器应独立呈现为只读整盘。删除从 Android GPT 合成分区的遗留代码、按容量改写 IOMedia 属性、终止存量客户端和强制重新匹配的路径。SystemOS 诊断只统计设备提供者属于该实例的介质。未启用 UFS。现有旧版派发表不构成可用的 24B156 存储驱动，仍需匹配的原生 IOBlockStorageDevice 接口、经验证的 DMA 和实际卷。此处只验证了匹配声明，未证明介质已发布、APFS 已加载或挂载。

### F19 真机结果

[f272c74](https://github.com/ikun514/K70U-UniXNU-Port/commit/f272c74836842514503aecab2890dda73131c676)，K70U-F19/boot.lab.bin，内核 283db29，固件 3e0d77d，压缩 Image 40047257 字节。沿用 B 槽配套的 init_boot 和 vbmeta，仅写 boot_b。硬件 Fastboot 重新确认 B 活跃、有六次机会，A 成功可启动。未写 A 或 LK。253 秒后 Android A 启动完成，uid 0，SELinux Enforcing。核对 B 镜像头。pmsg 长 1072 字节，47 条记录。以下为保留顺序的诊断标签。

THREAD TOPLST PLATOK CPUGOT BSDINI IOTIME R19:IORTC W19:IORTC UNLOCK VFSINI VFSOPV VNODE! NSPACE VFSOUT PTHINI C19:IOAESAccelerator W19:IOAESAccelerator SLEEP! DOMAIN CPUGOT CPUGOT KMINIT CPUGOT IOBSD! IOBPUB BSDOUT TIMEDR ROOTIN IOBWAI W19:IOResources TIMED! W19:AKSKernelServices SLEEP! C19:CoreAnalyticsHub C19:CoreAnalyticsHub N19:sep-endpoint W19:sep-endpoint SLEEP! C19:AppleCredentialManager W19:AppleCredentialManager SLEEP! UNLOCK RDARGS C19:IOMedia RDWAIT W19:IOMedia TIMED!

首次确认 vfsinit 返回、IOKitBSDInit 返回和 IOFindBSDRoot 的根设备等待。跨线程记录可以交错。IOAESAccelerator 等服务的等待仍存在，没有证据说明它们已满足。恢复默认配置线程后，等待期间 BSD 可以继续执行。没有 ROOTOK 或 MOUNT!，也没有用户空间启动记录。主线第六阶段的存储和挂载仍未完成。

F19 的 ADT 不含 root-matching，启动参数中没有 rd 或 rootdev。XNU 的 iokit/bsddev/IOKitBSDInit.cpp 在无匹配信息时请求 Content 为 Apple_HFS 的 IOMedia。IOMedia 类名本身不能确认实际筛选条件。接下来先验证设备树能否传入 24B156 候选卷的明确匹配条件。

### F20 传递候选系统卷的匹配字典

仅 fileset_volume.py --f20 取固定 iPhone 配置的 OS 卷 UUID，主线 devicetree.py 在 /chosen 写入 root-matching，要求 IOProviderClass 为 IOMedia，IOPropertyMatch 的 UUID 为 2913A3C9-CACD-44DB-A47E-90F19C3610A5。保持 board.toml 默认不带选择器。check-iphone-adt.py 回读 XML、终止符、OS 标识和 GIC 等，拒绝在默认模式带选择器、错用 SystemOS UUID、错误提供者类三个负样本。只测传递，尚未从实际卷验证 UUID。

开发内核中 CHOSEN 位于读取节点前，RDXML!、RDCAST 分别在 OSUnserializeXML 和字典转换前。若退回默认匹配，RDFALL 和 HFSTYP 分别标记默认 IOMedia 匹配与 Apple_HFS 字符串构造调用。RDWAIT 表示调用 waitForService，ROOTOK 和 MOUNT! 才分别指示将设置根介质和尝试挂载。保留默认调度、信任缓存和设备策略，无 UFS。21 个诊断位置通过主机仿真。K70U-F20/boot.lab.bin 主体 40054784 字节，压缩 Image 40046775 字节，ADT 14260 字节。

### MT6989 存储类接口

以 iPhone 配置指定的 [IOStorageFamily-337.100.1](https://github.com/apple-oss-distributions/IOStorageFamily/blob/7edb88fbae296fb7c8ce2f64e115e116e566d51c/IOBlockStorageDevice.h) 为源接口。NativeMtkUfs 直接继承 IOBlockStorageDevice，移除旧版固定偏移的元类写入和 190 项手工派发表。两个实例都使用 Generic 类型，启动失败不注册。只接受读请求，拒绝格式化和释放块。

从该版本公开头文件保留块设备类及其声明，设 TARGET_OS_OSX 为零，在最小类型和基类声明上编译驱动的 22 个存储方法声明或内联实现。Zig Clang 的 AArch64 C++17 编译通过 override 和非抽象类检查。此测试未编译整个驱动，没有验证二进制布局、继承符号链接、运行时加载顺序、I/O 或硬件。原生存储接口仍需在实际 iPhone 目标构建中集成。

### F20 真机结果

[10a94c9](https://github.com/ikun514/K70U-UniXNU-Port/commit/10a94c94c5192703779c57169b150182e558082e)，K70U-F20/boot.lab.bin，内核 283db29，固件 3e0d77d。压缩 Image 40046775 字节。核对了 B 的父描述和 init_boot，硬件 Fastboot 只写 boot_b 后重新进入，B 活跃且剩余六次，A 标记成功可启动。没有写 A 或 LK。253 秒后 Android A 启动完成，uid 0、SELinux Enforcing。回读 B 镜像头，pmsg 长 368 字节，17 条 F20 记录。

THREAD PLATOK BSDINI UNLOCK VFSOUT IOBPUB BSDOUT ROOTIN IOBWAI TIMED! UNLOCK RDARGS CHOSEN RDXML! RDCAST RDWAIT TIMED!

已到读取 /chosen、解析 XML、尝试字典转换以及开始等待根服务的调用点。没有记录 RDFALL 和 HFSTYP。结合主机回读，符合走显式匹配路径的预期。RDCAST 记录在转换前，没有直接记录返回对象。TIMED! 在定时等待调用前，不能推断已经超时。没有 ROOTOK 或 MOUNT!，没有证据表明目标卷存在。保持默认注册和显式 OS 选择器，后续优先解决只读介质发布。

### F20 的 UFS 驱动目标文件

在 Linux 上使用 scripts/build-iphone-linux.py 生成 iPhone 内核编译记录。将 Apple IOStorageFamily 固定在 7edb88fbae296fb7c8ce2f64e115e116e566d51c。沿用上游的 compile_command 和该树的 TargetConditionals.h。以下命令中的 TREE 指向 out/rothko/ios-27.2.1-24B156/rothko/tree，STORAGE 为 IOStorageFamily 检出目录，OUT 为仓库外的产物目录。

```sh
python3 drivers/NativeMtkUfs/Test/build-object.py "$TREE" "$STORAGE" "$OUT"
```

编译整个 NativeMtkUfs.cpp，保留 XNU 头文件的指定初始化器警告，检查 Mach-O 类型和 arm64e 子类型后才发布 NativeMtkUfs.o。此次独立编译发现仍引用其他设备的 yunluo_log_position。目标文件不代表链接成功、加载驱动或访问闪存。

### 移除旧机型的分区写入接口

删除未使用的 expdb 日志线程、崩溃日志写入、持久化 Data 接口及其旧分区常量。两个只读窗口保留原有 UTP 锁的读串行化，移除等待日志写入的代码。保留 k70u_pmsg 和设备侧只读范围限制。独立编译后不再依赖 yunluo_log_position。

### 通过 IOKit 记录 UFS 诊断

iPhone 开发树的基础 XNU 目标文件没有导出旧版独立 k70u_pmsg 接口。改为直接调用 IOLog，移除局部格式化缓冲区和旧宏。该改动只影响尚未启用的存储驱动，没有修改 F20 的启动标记或刷写镜像。IOLog 能否持久化仍需真机确认。

### 24B156 原始组件与 UFS 目标文件实测

按 board.toml 的 Apple 恢复包和 BuildManifest.plist 的 v54ap Customer Erase Install 身份取回 OS 141-10103-223.dmg.aea（9261023232 字节）与 Cryptex1,SystemOS 141-10617-235.dmg.aea（2415919104 字节）。二者均为 AEA1 封装，未挂载，不能把容器大小用作 APFS 卷大小或分区布局依据。没有实测卷 UUID，没有把系统镜像写入手机或仓库。

在 e46e374 的驱动上运行前述目标文件构建。Linux Clang 24 使用 24B156 的 4K 开发内核编译记录，生成 376608 字节的 arm64e NativeMtkUfs.o，保留 9 个指定初始化器警告。主机构建的独立 XNU kernel.macho 成功完成。另用相同的编译参数单独编译公开 IOStorageFamily 的 IOBlockStorageDevice.cpp，该文件额外保留过时 API 警告而不提升为错误。用下列命令比较驱动导入和两个文件中的外部定义，文件均放在仓库外。

```sh
export LC_ALL=C
llvm-nm -j -u "$OUT/NativeMtkUfs.o" | sort -u > "$OUT/required"
llvm-nm -j --extern-only --defined-only "$TREE/../kernel/kernel.macho" | sort -u > "$OUT/kernel-def"
llvm-nm -j --extern-only --defined-only "$OUT/IOBlockStorageDevice.o" | sort -u > "$OUT/family-def"
comm -23 "$OUT/required" "$OUT/kernel-def" > "$OUT/remaining"
comm -23 "$OUT/remaining" "$OUT/family-def"
```

197 个导入中，独立内核定义 190 个同名符号。剩余 7 个均为 IOBlockStorageDevice 的成员、元类和虚表，公开源码目标文件含有这些定义。最后的差集为空。原始 24B156 内核集合中 IOStorageFamily 子映像的 LC_SYMTAB 符号数为零，不能据此确认原版二进制接口。未完成驱动链接、设备枚举、DMA 或只读 I/O 验证。专用分区范围保持空，直接 DMA 保持禁用。

### 24B156 目标机 UFS 队列模式

在 Android A，内核 6.1.162-android14-11-gddab21e1a7ae，从 /proc/ufs_debug 只取控制器摘要。CAP 为 0x55c7051f，MCQ 支持且已启用，8 个硬件队列，nutrs 和设备队列深度均为 64。112b0000.ufshci 的 device_descriptor/specification_version 为 0x0400。/proc/pl_lk 只读启动日志显示 LU2 为 129155072 个 4096 字节块，出现固定格式 sense 70 00 06、ASC 29、ASCQ 02。没有获取交接时的队列模式、地址转换或所有权信息。

按 [Linux UFSHCI 定义](https://github.com/torvalds/linux/blob/master/include/ufs/ufshci.h)、[能力判定](https://github.com/torvalds/linux/blob/master/drivers/ufs/core/ufshcd.c)和 [MCQ 模式选择](https://github.com/torvalds/linux/blob/master/drivers/ufs/core/ufs-mcq.c)，本机 CAP 声明支持 64 位寻址且保留单门铃接口。单门铃布局取低 5 位加一，得到 32 个传输槽和独立的 8 个任务槽。沿用单门铃轮询实现，不套用 Android 多队列的深度。复位前及写入请求列表基址前，拒绝 CAP 改变、单门铃不可用、选中 MCQ 或队列仍运行和门铃未清的情况。没有切换模式。检查不能代替 DMA 验证。

Zig 0.13.0 的 zig c++ -target aarch64-freestanding-none -ffreestanding -nostdinc++ -std=c++17 -Wall -Wextra -Werror -c drivers/NativeMtkUfs/Test/transport.cpp -o /tmp/transport.o 使用模拟寄存器做编译期判定。存储仍未接入启动镜像。

### UTP 完成与 DMA 内存生命周期

使用单门铃时，先等当前标签的门铃位清除，再检查失效缓存后的 OCS。即使收到了完成中断也不提前读数据。READ(10) 的 UPIU 出现溢出、下溢或非零残余字节时不交付缓冲区。超时或致命错误后禁用本次传输，后续 NOP 和 Query 在访问命令内存前退出。

驱动只允许一个主控制器实例。释放时对已启动的请求列表检查门铃、停止列表并回读。超时或无法确认停止时，保留两块 DMA 内存的引用与控制器占用标志直至重启。这会在异常路径上占用内存，避免未完成的 DMA 落到已重新分配的页面。仍无硬件恢复逻辑。

Test/transport.cpp 新增门铃未清、标签 31 和 32、无效 OCS、有效错误状态、两种长度标志和残余字节用例。AArch64 编译期断言通过，尚未运行于控制器。

### 两个只读磁盘共用一次传输

去掉旧设备的全量二次读取和第三次裁决。主盘和次盘在同一个 UTP 锁内确定控制器、读取并复制，失败时只报告已经完整交付的字节。次盘不再单独申请 128 KiB 连续缓冲区。完成回调放在最后，防止回调释放请求后再次访问。限于 LBA 0 初次探测的 UNIT ATTENTION 条件重试仍保留。

python3 drivers/NativeMtkUfs/Test/async-read.py 取驱动实际的 doAsyncReadWrite 方法并在主机编译运行。模拟控制器、目标缓冲区、锁和完成回调。33 块主盘请求执行 2 次读，99 块次盘请求执行 4 次读。第二段传输失败、首次复制不足、主盘失联、越界和写请求均按预期返回。校验锁内复制、锁外回调及回调之后不再访问请求。未验证实际并发、硬件或 APFS。

### 从实机总线与 XNU 内存范围限制 DMA

Android A 上 /proc/device-tree 根节点和 /soc 的 #address-cells、#size-cells 都是 2。/soc/dma-ranges 只有 24 字节，按[设备树规范](https://devicetree-specification.readthedocs.io/en/stable/devicetree-basics.html#dma-ranges)解得总线起点和父地址均为零，长度 0x1000000000。UFS 节点没有单独指定 iommus。/sys/class/iommu 列出四个 SMMUv3，/sys/kernel/iommu_groups 有 20 个组，未见 112b0000.ufshci 成员。上述证据不能确定固件交接后的地址翻译。

memory@40000000 的长度为 0x300000000。目标板 DTS 向 XNU 声明的长度更小，只有 0x1c0000000。驱动要求主机列表和数据缓冲区同时满足控制器、36 位总线、目标 XNU 物理内存范围和页对齐限制，拒绝两个缓冲区相交，拒绝进入本机 dramc-rk0 保留页。仍由内存分配器保证其他保留区和动态占用，未证明设备可以直接 DMA。kDirectDmaVerified 保持 false。

Test/transport.cpp 新增 19 个编译期断言，覆盖 32 位及 36 位末页、回绕、目标内存首尾、保留页、两个地址顺序下的相邻与重叠。AArch64 编译通过。

### F21 在 XNU 入口观察存储时钟

保留 F20 的内核、调度、OS 卷选择器和后续观察点。在自编开发内核 283db29 的冷启动清表前，确认 EL1、MMU 和数据缓存关闭、pmsg 头有效且留有空间，再读取 TOPCKGEN 的 CLK_CFG_11（0x100000c0），记录 F21:TOP 及 8 位十六进制数。仅在位 31、23 都为零时读取 UFSCFG_AO 状态（0x112b8004）并记录 F21:AO_。不访问 UFSCFG_PDN、UFS 控制器或时钟写寄存器。pmsg 是原有保留 RAM 日志。没有将新 UFS 驱动接入镜像。

python scripts/entry/check_f21.py FILESET NATIVE ZIG 在 Unicorn 中启动至 TCR 前，6 个样本覆盖双读取、两个门控位、错误签名、不一致计数和空间不足。观察到预期 MMIO 读取且没有 MMIO 写入，核对原启动参数和 pmsg 字节。fileset_volume.py --f21 构建的 LZ4 负载为 40047014 字节。仅使用实验机已有完整的 b17201 父描述和 init_boot，禁止使用签名脚本生成的简化父描述刷机。

### MT6989 时钟源和门控

同 SoC 的[时钟源表和更新位](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/e7320c9131c8fa539dc0e3899e7c81eba901da21/kernel/kernel_device_modules-6.1/drivers/clk/mediatek/clk-mt6989.c)中，ufs_sel 有 8 个输入，编号 7 对应 univpll_d5，aes_ufsfde_sel 只有 6 个输入。旧驱动错误地将两者的 7 都标成保留，还忽略了后者的 6。现在对于未知选择值在写入前退出。保留固件选择的时钟源，只请求清除被关闭的门位并更新对应字段。回读若发现源变化或仍有门控则停止。同样按[UFSAO 和 UFSPDN 表](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/e7320c9131c8fa539dc0e3899e7c81eba901da21/kernel/kernel_device_modules-6.1/drivers/clk/mediatek/clk-mt6989-peri.c)保留已打开的门位。AArch64 编译期测试覆盖时钟源边界与独立更新位，未在设备执行门控写入。

### F21 真机结果

[a530be0](https://github.com/ikun514/K70U-UniXNU-Port/commit/a530be010bf694746aaf3044a67c503979e3dd2f)，K70U-F21/boot.lab.bin，内核 283db29，固件 3e0d77d。硬件 Fastboot 只写 boot_b，重新进入后确认 B 剩余 6 次，A 成功可启动。253 秒时 Android A 完成启动，uid 0、SELinux Enforcing。回读启动头与目标一致，pmsg 为 400 字节。

F21:TOP07050202 F21:AO_00000000 THREAD PLATOK BSDINI UNLOCK VFSOUT IOBPUB BSDOUT ROOTIN IOBWAI TIMED! UNLOCK RDARGS CHOSEN RDXML! RDCAST RDWAIT TIMED!

首次直接观察到 XNU 入口的两个顶层门位均已打开，ufs_sel 为 7，aes_ufsfde_sel 为 5。UFSCFG_AO 状态为零，掩码 0x30f 内的 6 个门位均打开。这与修正后的时钟表相符，不能推断频率、供电、PDN 门控、控制器运行模式或 DMA 所有权。未写时钟、UFS 或其他控制寄存器。仍在匹配根服务，未见 ROOTOK 或 MOUNT!。

### F22 观察冷启动交接时的供电与控制器

实机设备树 /power-controller@1c001000 和 /syscon@112bb000 的长度均为 0x1000。[同 SoC 时钟检查表](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/e7320c9131c8fa539dc0e3899e7c81eba901da21/kernel/kernel_device_modules-6.1/drivers/clk/mediatek/clkchk-mt6989.c)列出 UFS0_PWR_CON、UFS0_PHY_PWR_CON、UFS_PDN_CG_0 及通用供电应答掩码。沿用 F21 的启动入口、系统卷选择器和后续标记，仅在自编内核的空白区域增加有条件的 32 位读取。

依次检查 TOP、AO、两组供电应答高位和 PDN 门位 0x2b。若有条件未满足，记录已取得的数值后返回。控制器 CAP 与本机 Android 的 0x55c7051f 完全相同时才继续读取版本和 HCE，HCE 位 0 为零时不继续查看列表。MCQ 模式下不读取旧式队列。只记录寄存器状态，不取地址、数据或密钥。没有寄存器写入、SMC、存储命令和 DMA。

python scripts/entry/check_f21.py FILESET NATIVE ZIG --f22 覆盖 11 个仿真场景，逐个核对 MMIO 读取序列、零 MMIO 写入、pmsg 内容和 TCR 前启动参数。LZ4 为 40047282 字节。

### 在参考时钟与复位操作前检查当前控制器

原顺序在检查请求列表前已调用固件电源接口。新增 checkHandoff，先读取顶层、AO、UFS 主机和 PHY 供电状态，再按条件读取 PDN 与控制器状态。映射失败或状态不允许时停止。即使 DMA 和分区条件将来满足，也不能仅凭一次启动的记录执行后续例程。HCE 关闭时不读 MEM_CFG。对于运行中的请求列表或 MCQ，在写时钟和调用电源管理固件之前退出。AArch64 判定测试验证各停止位置和后续读取次数。没有加载驱动。

### F22 真机结果

[ad14ae7](https://github.com/ikun514/K70U-UniXNU-Port/commit/ad14ae795d862b4ccef46222512e9f9b3d8a87c7)，K70U-F22/boot.lab.bin，内核 283db29，固件 3e0d77d。核对 b17201 完整父描述和 init_boot_b 后，硬件 Fastboot 只写 boot_b。重入后 B 剩余 6 次，A 已标记成功且可启动。236 秒出现 ADB，249 秒 Android A 完成启动，uid 0、SELinux Enforcing。回读 B 启动头一致，pmsg 496 字节，25 个记录。

F22:TOP07050202 F22:AO_00000000 F22:PWRe2f3000d F22:PHYe2f3000d F22:PDN00000000 F22:CAP55c7051f F22:VER00000400 F22:HCE00000000

THREAD PLATOK BSDINI UNLOCK VFSOUT IOBPUB BSDOUT ROOTIN IOBWAI TIMED! UNLOCK RDARGS CHOSEN RDXML! RDCAST RDWAIT TIMED!

冷启动实测主机和 PHY 的两位供电应答均为 1，PDN 门位均已打开，CAP 与 Android 一致，UFSHCI 版本 4.0，HCE 为零。设备在此时没有正在运行的主机控制器可直接沿用。按设计没有继续读取 HCS、MEM_CFG 或请求列表。Android 运行中的 MCQ 选择不代表本次交接状态。尚未观察控制器启用后的模式、DMA 地址转换和链路，未写任何 UFS 寄存器，未执行存储命令。没有选中根设备或挂载。

### 限定为 F22 观测到的冷启动状态

驱动在改动时钟与供电之前、在参考时钟操作之后分别确认当前供电和门控可读，并要求 CAP 0x55c7051f、VER 0x400、HCE 全零。即使请求列表空闲，也不对已启用的主机执行冷复位。参考时钟与供电流程仍须根据本机固件验证。[MT6989 同 SoC 的 Linux 实现](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/e7320c9131c8fa539dc0e3899e7c81eba901da21/kernel/kernel_device_modules-6.1/drivers/ufs/ufs-mediatek.c)只能作为顺序参考。AArch64 测试用 F22 捕获值、不同控制器版本、异常 CAP 和两种非零 HCE 检查是否允许进入冷启动及实际读取次数。实机未启用驱动或重新编译完整 iPhone 目标。

### F23 观察 MT6989 参考时钟

F22 已证实 HCE 为零。现在在前六项门控、供电、CAP 检查之后，再要求 VER 等于 0x400 且 HCE 整字为零。此时读取 REFCLK_CTRL、XOUFS_CTRL、MTK_IP_VER。三个偏移 0x144、0x140、0x2240 均落在本机 112b0000.ufshci 设备树的 0x2a00 窗口内，见[同 SoC 寄存器表](https://raw.githubusercontent.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/e7320c9131c8fa539dc0e3899e7c81eba901da21/kernel/kernel_device_modules-6.1/drivers/ufs/ufs-mediatek.h)。跳过队列和主机操作，不调用固件或写寄存器。保留 F20 根匹配逻辑。未加入 UFS 驱动和系统卷。

python scripts/entry/check_f21.py FILESET NATIVE ZIG --f23 覆盖 12 个样本，检查 TCR 前启动参数、读取边界、零 MMIO 写和精确 pmsg 内容。LZ4 为 40047244 字节。与设备已有 b17201 完整父描述及 init_boot 配合，禁止刷入离线生成的简化父描述。

### UFS 驱动和公开存储基类的部分链接

在 Linux 生成 24B156 的 IOPlatformExpert 编译记录后，可指定 Apple ld64 进行主机测试。第三个位置参数为外部输出目录。未指定 --test-ld64 时仍只生成原驱动目标文件。

```sh
python3 drivers/NativeMtkUfs/Test/build-object.py "$TREE" "$STORAGE" "$OUT" \
  --test-ld64 "$UNIXNU_TOOLCHAIN/CommandLineTools/usr/bin/ld"
```

测试在同一配置下编译公开的 IOBlockStorageDevice.cpp，以 ld64 -r 生成 UfsHostLinkTest.o。检查架构、文件类型及驱动原来需要的基类符号是否已在部分链接中解析。该对象包含额外的存储基类实现，只能在构建机测试，禁止放入内核集合。

### F23 真机结果

[cbd2572](https://github.com/ikun514/K70U-UniXNU-Port/commit/cbd2572fcf7783af8cfa88bb789f8139fb89b2fb)，K70U-F23/boot.lab.bin，内核 283db29，固件 3e0d77d。硬件 Fastboot 只写 boot_b，重入时 B 剩余 6 次，A 成功可启动。236 秒时出现 ADB，253 秒时 Android A 完成启动，uid 0、SELinux Enforcing。回读 B 头匹配，pmsg 544 字节，28 条记录。

F23:TOP07050202 F23:AO_00000000 F23:PWRe2f3000d F23:PHYe2f3000d F23:PDN00000000 F23:CAP55c7051f F23:VER00000400 F23:HCE00000000 F23:REF00000003 F23:XOU00000102 F23:IPV01450000

THREAD PLATOK BSDINI UNLOCK VFSOUT IOBPUB BSDOUT ROOTIN IOBWAI TIMED! UNLOCK RDARGS CHOSEN RDXML! RDCAST RDWAIT TIMED!

参考时钟请求和应答位都已置位，XOUFS bit 7 未置位，HCE 仍为零。按[同 SoC 驱动的 IP 版本转换](https://raw.githubusercontent.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/e7320c9131c8fa539dc0e3899e7c81eba901da21/kernel/kernel_device_modules-6.1/drivers/ufs/ufs-mediatek.c)，原始 0x01450000 对应 MT6989 的 0x10450000。测量仅代表进入内核时的状态，无法单凭时钟应答确认固件资源归属或 DMA 路径。未改写控制器，没有看到 ROOTOK 或 MOUNT!。

### 存储基类部分链接实测

6515998 的测试脚本和 61c275d 的驱动，IOStorageFamily 7edb88f，Linux Clang 24，ld64-956.6。独立 24B156 XNU 构建完成。NativeMtkUfs.o 为 383640 字节，193 项导入，公开基类参与部分链接后 UfsHostLinkTest.o 为 76360 字节，202 项导入，基类未解析项从 7 降为 0。符号表仍包含 checkHandoff、allocateHostMemory、runUtp、readDeviceBlocksLocked 等函数。

按前文 llvm-nm 方法与独立 XNU 比较，并从设备所用 93503488 字节 MH_FILESET 的 com.apple.kernel 子映像读取 LC_SYMTAB，收集非调试且外部已定义的 24522 个名称。两个目标的差集相同。驱动单独缺 7 个基类名称，部分链接后差集为空。原集合的 IOStorageFamily 子映像仍没有符号表。这只证明链接测试的名称覆盖，不证明私有 ABI、加载、运行时注册或存储访问成立。

### 按 F23 保留固件已打开的时钟

驱动只接受门控和电源检查通过、CAP 和版本正确、HCE 全零、REFCLK=3、XOUFS=0x102、IP 原始值 0x01450000 的交接状态。取消原有的门控写入、RTFF 电源切换和参考时钟请求及通知。遇到不同状态时不执行冷启动流程。既不推测固件已授权接管，也不把应答等同于 DMA 可用。后续复位与链路代码仍未实测，专用分区和 DMA 条件继续阻止驱动启用。

AArch64 C++17 编译期样本核对 6 次读取成功及各项异常的停止位置，包括缺少参考时钟请求或应答、异常高位、XOUFS bit 7 已置位、不同 IP 版本。

### F23 实测值适配后的驱动构建

22f40b7 在同一 24B156 编译记录下生成 374288 字节的 NativeMtkUfs.o，ld64 部分链接后 UfsHostLinkTest.o 为 73752 字节。驱动单独导入 193 个名称，独立 XNU 未定义的仍是 7 个存储基类名称。公开基类参与链接后 202 个导入名称均可在独立 XNU 找到。F23 实机使用的仍是 cbd2572 的启动镜像，不含此次驱动。

### 通过块设备回调读取 iPhone 原始 APFS

24B156 的 v54ap Customer Erase Install 身份中，Cryptex1,AppOS 对应 141-08824-252.dmg。按 Apple 原包 ZIP 目录只取该成员，解包后为 16777216 字节的原始 APFS。其用途是独立验证存储读取，不代替 OS 和 SystemOS。仍保留原有两个窗口的布局。

```sh
python drivers/NativeMtkUfs/Test/replay-apfs.py DITING AppOS IMAGE zig cc -x c++
```

DITING 为本地参考仓库，脚本从 iphone-reference.toml 锁定的提交读取 tools/apfs/apfs.py 和 migration/ios27/target.toml。IMAGE 为仓库外的原始卷文件。文件模拟 UTP 传输，驱动的 container 和 doAsyncReadWrite 处理几何、窗口基址、分段及回调。读取器的每次取数均与源文件相同区间直接比较。检查卷 UUID、跨 128 KiB 的 33 块请求及最后一块。可在 DITING 之前增加 --directory 尝试列出根目录，原样保留解析错误。没有设备访问、控制器启用或挂载。

### AppCryptex 读取结果

e19e0ef，Windows 上的 Zig C++17 和参考读取器 54b7cd5。15 次请求读到 AppCryptex，卷 UUID 为 3A8063C9-676F-44A3-B140-FE3C61DD90AE，容器检查点 XID 为 15，卷标记为 sealed。分段及末块数据都一致。加 --directory 后共 19 次读请求逐字节符合原文件，参考程序在读取文件系统树的第 21 块时报 bad Fletcher-64 checksum。该块的前 32 字节均为零，节点标志为 0x19。保留失败结果，没有改变读取器的校验行为。上述结果不能证明文件树可遍历、手机已读盘或系统已挂载。

### F24 将完整 AppOS 交给 XNU

[966c370 固件](https://github.com/ikun514/Silicium-Rothko/commit/966c370097752f48c89a81fddd03138c43918fe6)的 RothkoRamDiskDxe 在固定 96 MiB 预留区识别 112 MiB 逻辑 FAT32。复用 120 MiB Image 和原有内存表，不移动 DTB。前 2 MiB 连续保存，其余全零页在读取时补零，非零页依次存放。本次 RELEASE 由 54 个 EFI 模块构建，不含 UFS 或 SCSI。实验机在 Android 用户进程中运行源自该驱动的 AndroidHarness，输入 F24 解包的实际卷和引导页。页号异常、物理范围、根目录范围、跨空洞、末扇区、越界和拒绝写入测试通过。

fileset_volume.py --f24 NATIVE ZIG 使用 24B156 原始 AppOS 作为 UniXNU initrd，DarwinBoot 填写 /chosen/memory-map/RAMDisk。OS 根匹配与 F20 相同，不指定 md0 为根设备。保留固件对内存盘的正常分配，未追加 UFS、OS、SystemOS 或 Data。ADT 14352 字节，卷占用 98914304 字节，LZ4 49743824 字节。实际使用 b17201 完整父描述与 init_boot，禁止使用独立签名工具的简化父描述。

check_f03.py FILESET NATIVE ZIG --f24 在 Unicorn 检查 21 个诊断位置。MDPATH、MDADDR 和 MDADD! 在开发内核 IOFindBSDRoot 的内存映射查找、地址转换和 mdevadd 调用前。MDFAIL 记录 mdevadd 失败路径。MDGOOD 位于设备创建成功的 printf 调用前。只有当页数为 4096、当前地址转换成功、物理页差符合 DarwinBoot PlaceImage 的布局、容器头为 NXSB 且块大小和块数均为 4096 时，才改为 MDNXSB。该标记仅说明注册和内存中的容器头读取结果。

### F24 真机结果

[4257008](https://github.com/ikun514/K70U-UniXNU-Port/commit/425700832c9835cdd3ca47f4348a28fa4b7fd085)，K70U-F24/boot.lab.bin，内核 283db29，固件 [966c370](https://github.com/ikun514/Silicium-Rothko/commit/966c370097752f48c89a81fddd03138c43918fe6)。实机核对 b17201 完整父描述、init_boot_b 和原 F23 启动头。硬件 Fastboot 只写 boot_b 并设置 B 启动。重入时 B 剩余 6 次，A 成功可启动。237 秒时 ADB 上线，253 秒时 Android A 完成启动，uid 0、SELinux Enforcing。读取 B 启动头一致，pmsg 352 字节，16 条本版记录。

THREAD PLATOK BSDINI VFSOUT IOBPUB BSDOUT ROOTIN RDARGS CHOSEN RDXML! RDCAST MDPATH MDADDR MDADD! MDNXSB RDWAIT

F24 首次在这台 K70U 的 XNU 实例中观察到内存盘注册成功路径，同时在该盘开头读到 NXSB 和预期的 4096 字节块、4096 块几何。它来自本次唯一传入的 16 MiB AppOS。没有通过 UFS 读盘，未证明 XNU 文件系统已解析卷 UUID 或列出目录。OS 根选择没有改成 AppOS，仍在等候根服务，未见 ROOTOK 或 MOUNT!。

### F25 观察存储类注册

F24 的内存盘走 XNU BSD 的 mdevadd。它本身不能证明 IOStorageFamily 已提供 IOMedia 或 APFS 服务。沿用 966c370、完整 AppOS 内存盘和真实 OS 选择器，观察自编 XNU 的 OSMetaClass::postModLoad 中提交给 OSSymbol::withCStringNoCopy 的模块标识和类名，只将命中的固定名称记为 6 字符标记。位置在插入类字典之前，不能据此断言注册最终完成或设备服务已匹配。对原有调用者无返回值改写，无 UFS 或文件系统写操作。

STORAG 为 IOStorageFamily，APFSLD 为 com.apple.filesystems.apfs。BLOCKD、BLOCKR、IMEDIA、MEDBSD 分别代表 IOBlockStorageDevice、IOBlockStorageDriver、IOMedia、IOMediaBSDClient。SCHEME、APCONT、APVOLM、VOLBSD 分别为 AppleAPFSContainerScheme、AppleAPFSContainer、AppleAPFSVolume、AppleAPFSVolumeBSDClient。另用 IOHIDFamily 和 IOReportFamily 作对照。MDGOOD 表示内存盘创建成功路径。

check_f03.py FILESET NATIVE ZIG --f25 在 Unicorn 验证 16 个位置，遍历 14 个标识和空串、前缀、扩展名等不匹配输入，字符串终止符在映射末字节。验证返回调用位置、寄存器保护和日志内容。LZ4 为 49744019 字节。

### F25 真机结果

[e99d90a](https://github.com/ikun514/K70U-UniXNU-Port/commit/e99d90ab3f92bce1416a2027bde175364f2ce253)，K70U-F25/boot.lab.bin，内核 283db29，固件 [966c370](https://github.com/ikun514/Silicium-Rothko/commit/966c370097752f48c89a81fddd03138c43918fe6)。核对 b17201 配套父描述及 init_boot_b。硬件 Fastboot 仅刷 boot_b，设置 B 并重入确认 B 剩余 6 次、A 成功可启动。237 秒时 ADB 上线，250 秒时 Android A 完成启动。机型、槽位、uid 0、SELinux Enforcing 和 B 启动头均符合预期。pmsg 共 464 字节，23 条 F25 记录，按读取顺序列出。

```text
THREAD REPORT RPHUB! STORAG BLOCKD BLOCKR IMEDIA MEDBSD PLATOK BSDINI
VFSOUT IOBPUB BSDOUT ROOTIN HIDMOD HIDEVT APFSLD APCONT APVOLM VOLBSD
SCHEME MDGOOD RDWAIT
```

两组对照和全部十个存储标记均出现。IOStorageFamily 与四个类名在 PLATOK 前已出现，APFS 与四个类名出现在 ROOTIN 和 MDGOOD 之间。并发日志只能说明观察顺序。两组都走到了 postModLoad 的名称处理，无法单凭这些记录确认类已成功插入字典、IOMedia 实例发布或 APFS 挂载。MDGOOD 仍为 BSD 内存设备创建成功路径。RDWAIT 是调用等待根服务，未观察到 ROOTOK 或 MOUNT!。

[diting 的 iPhone 存储实现](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/scripts/build-diting-ios27-drivers.py#L51-L83)在 vfsinit 后请求加载 IOStorageFamily，再查询 IOBlockStorageDevice 元类并检查类大小。K70U 已在更早的记录中看到该模块处理类名，下一步直接验证元类和布局，再为只读内存介质准备提供者。保留真实 OS UUID，禁止将 AppOS 用作根。没有启用 UFS 或写入系统卷。

### F25 存储类大小对照

`python scripts/entry/service_inventory.py CORE FILESET --compare-storage ORIGINAL_KC` 从原始 24B156 解压集合和 F25 所用 f15/kernel.macho 中分别定位 IOStorageFamily。按 arm64e 的 64 字节 kalloc_type_view 记录，取 zone_view 中的名称和 kt_size。两边 IOBlockStorageDevice、IOBlockStorageDriver、IOMedia、IOMediaBSDClient 的分配大小依次为 144、344、208、176 字节。仅在主机进程内将开发集合的基类大小模拟为 152 后，读回值偏离原始集合，未修改镜像文件。

NativeMtkUfs 新增编译期 sizeof 检查，基类须为 144 字节。尚未在 Linux 重新编译此断言。对照仅覆盖静态分配大小，不能证明虚表、字段位置、运行时元类或只读介质可用。驱动仍禁用。

### F26 只读 AppOS 传输驱动

`scripts/build-iphone-linux.py DEPS WORK --appos-media -j 30` 只在开发内核启用附加驱动。默认关闭，补丁顺序共 106 项。启用时 IOFindBSDRoot 的 didRam 分支将现有内存盘交给 RothkoRamMedia，不再同时创建可写的 BSD 设备。验证 16 MiB 长度、4 KiB 对齐、NXSB 几何和容器 UUID 9C3669B5-6DE7-43AC-8B4A-034966B4E557。拒绝其他容器，不覆盖 OS 根匹配。

参照 [diting 54b7cd5](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/scripts/build-diting-ios27-drivers.py#L735-L752) 的延迟注册方式，以本机型自己的 RothkoBlockBase 跨接公开的 IOBlockStorageDevice 源码与系统元类。先按系统接口请求 IOStorageFamily，验证基类大小 144、postModLoad 返回值及两级父类关系。通过后才尝试在 IOResources 下注册 Generic 类型的只读块设备。Ubuntu 24.04 自带 llvm-objcopy 不支持参考脚本的 Mach-O 操作，构建器只在新编译的两个源文件的汇编中移除各自唯一的自动初始化入口，导出对应构造函数，检查三个目标文件均无提前初始化。没有修改系统扩展，未启用 UFS 或 DMA。

在 Ubuntu 24.04 的 iPhone arm64e 配置上，基线内核 23771504 字节，NativeMtkUfs.o 374296 字节，144 字节断言通过。libRothkoRamMedia.a 单独编译成功。Windows 上运行 `python drivers/RothkoRamMedia/test-read.py APPOS zig cc -x c++`，使用真实 141-08824-252.dmg 及模拟 IOMemoryDescriptor 验证完整读取、尾块、越界与溢出、短目标、拒绝写入、短拷贝和回调次数。尚未验证真机运行、子介质发布或 APFS 挂载。

### F26 诊断与打包

[69349dd](https://github.com/ikun514/K70U-UniXNU-Port/commit/69349dd81e8d099b81debdc799e75bb045495606) 的 106 个补丁通过本地重放。云端的 IOKitBSDInit.cpo 以 C 链接名引用入口，驱动已改用相同的 _rothkoStartRamMedia。四个目标文件组成的驱动归档没有提前初始化节。fileset_volume.py --f26 要求内核集合含本版本驱动标识和固定日志标记，不使用旧版调用地址。沿用 966c370、真实 AppOS 和 OS 选择器。

只向本机预留 pmsg 首页追加固定 16 字节标记。主机用模拟页和空屏障替代硬件映射与 dsb，核对签名不符、首尾不一致、最后一个可容纳记录和页满四种情形。并发记录可能丢弃。RAMIN! 为入口，APPHDR 为容器头和几何通过，FAMILY 为加载请求成功，BASEOK 为元类大小一致，CTOROK 为两个构造函数返回，CLASOK 为类注册和父类链检查通过。LISTEN 为通知安装成功，SUBMIT 为提交注册，FAILED 为设备创建或启动失败。READOK 为首次完整读请求。WHOLER 和 APPUUI 仅对该设备的后代 IOMedia 记录，分别表示 Whole 且只读、UUID 与 AppCryptex 卷相同。均不代表 OS 挂载或启动用户空间。

### F26 链接和镜像

[356faa9](https://github.com/ikun514/K70U-UniXNU-Port/commit/356faa9d1799e1870215eca70a07c1500f51c7eb)，Ubuntu 24.04，Clang 58c46ba。启用了 --appos-media，使用 106 项补丁和 IOKit 的 arm64e 编译参数。编译期间更新了外部驱动源文件，最终归档包含 LabLog.cpp 与修正后的 C 链接入口。开发内核为 23787464 字节，包含 12 种本版标记。严格预链接使用 24B156 原始 kernelcache 与 2927be7 的 RELEASE 对照，选择 15 个根扩展、31 个可执行成员和 7 个 KPI，未解析闭包引用及存根均为 0。最终 MH_FILESET 大小 93503488 字节。

F26 使用 [966c370](https://github.com/ikun514/Silicium-Rothko/commit/966c370097752f48c89a81fddd03138c43918fe6) 的稀疏内存卷。实占 98934784 字节，ADT 14352 字节，原厂信任缓存 97432 字节，LZ4 49752964 字节，boot 主体 49758208 字节。机上沿用 b17201 完整父描述及 init_boot，独立工具生成的简化父描述不用于上机。

### F26 真机结果

[356faa9](https://github.com/ikun514/K70U-UniXNU-Port/commit/356faa9d1799e1870215eca70a07c1500f51c7eb)，K70U-F26/boot.lab.bin，固件 966c370。Android A 上读取 b17201 配套的完整 vbmeta_b 和 init_boot_b 以及 F25 启动头。硬件 Fastboot 只写 boot_b，激活 B 后重入确认 A 成功且可启动、B 未标记成功且剩余 6 次。236 秒 ADB 上线，251 秒 Android A 完成启动，机型、槽位、uid 0、SELinux Enforcing 和 F26 启动头均符合预期。pmsg 共 288 字节，12 条本版本记录。

```text
RAMIN! APPHDR FAMILY BASEOK CTOROK CLASOK LISTEN SUBMIT WHOLER READOK WHOLER APPUUI
```

本次在 K70U 上确认系统 IOStorageFamily 加载请求成功，IOBlockStorageDevice 的运行时类大小与编译期 144 字节一致，两个延迟构造函数返回，类注册和两级父类关系通过。IOKit 发布了驱动下游的只读整盘介质，至少一次读请求完整传输。随后在本驱动下游 IOMedia 的 UUID 属性中匹配到 3A8063C9-676F-44A3-B140-FE3C61DD90AE。该值是主机先前读到的 AppCryptex 卷 UUID。驱动只在通知中比较此属性，未向介质设置 UUID。两条 WHOLER 不足以区分具体的介质实例或重复发布。

这次启动用的仍是内存中的 16 MiB AppOS，未接入 UFS。OS 选择器仍为 2913A3C9-CACD-44DB-A47E-90F19C3610A5。F26 仅记录此次传输层和介质发布过程，不含 F25 的根等待标记。不能从 APPUUI 推断卷已挂载、根服务已匹配或已进入 iOS。下一步需取得与目标身份匹配、可挂载的 OS 和 SystemOS，核实实际卷 UUID 与容量，并安排独立的只读存储。下载的两个 AEA1 容器仍无法直接交给该驱动。

### 在 Android A 上回放 iPhone 恢复盘的文件读取

在 24B156 的 v54ap 清单中，Customer Erase Install 和 Customer Upgrade Install 指向相同的 OS、SystemOS AEA 容器。Recovery Customer Install 的 OS 也是 AEA。按 board.toml 的 Apple 恢复包地址和 ZIP 目录只取 141-10399-248.dmg，即 Customer Erase Install 的 RestoreRamDisk。压缩成员 187654923 字节，解包 245366811 字节。27 字节 IM4P rdsk 头之后为 APFS，59904 个 4 KiB 块，容器 UUID B54A5155-AA9A-489D-B27C-FB21C431C607。卷名 ramdisk，UUID 41676158-FC39-48C0-B858-0A3A58807025，XID 9，未封印。没有把该盘放入启动镜像。

```sh
python drivers/NativeMtkUfs/Test/replay-apfs.py --android SERIAL --directory --boot-files DITING RestoreRamDisk 141-10399-248.dmg zig cc -x c++
```

仅在实验机的 Android A 非特权 shell 里运行临时 AArch64 读取程序。使用 NativeMtkUfs 的实际块回调和文件模拟的底层传输，主机端 diting 54b7cd5 读取器解析 APFS。Windows adb 1.0.40 的 shell -T 会改变二进制换行，首次在偏移零发现差异。Android 模式改为定长十六进制回传，保留传输结果与原始输入的逐字节比较。临时目录及其中的测试输入、可执行文件用后清理。

结果为 33 个匹配的块请求、20 个根目录条目。SystemVersion.plist 的 ProductName 为 iPhone OS，版本 27.2.1，构建 24B156，ReleaseType 为 Restore。读取并确认 /sbin/launchd 是 639568 字节的 arm64e MH_EXECUTE，/usr/lib/dyld 是 1446480 字节的 arm64e MH_DYLINKER。两者均未执行。没有启动恢复流程、挂载根卷、改分区或使用 XNU 直接控制 UFS。--boot-files 同样支持 OS，拒绝将 Restore 标识认作正常 OS。

### 只读提交 OS 和 SystemOS

核对到 NativeMtkUfs 原先只在 start 中提交 OS。第二个服务依赖没有调用方的 yunluo_publish_cryptex，而且会先注册固定主设备号的 /dev/cryptex。现将两个服务的准备放进同一次 start。保留同一把 UTP 锁和主实例的读缓冲区，SystemOS 作为主实例的子服务。准备全部完成后，先向 IOKit 提交 SystemOS，再提交 OS。阶段 10 只表示两次提交已发出，匹配过程是异步的。移除旧的裸块设备、按 UUID 全局轮询的线程和另一机型的进程追踪依赖。

[上游 SHNGROOT 布局](https://github.com/UniXNU/UniXNU/blob/988d8affbe863b62a4101cef5164b8acfd1e555e/scripts/unixnu/userdata.py)按 1 MiB 对齐。[diting 参考尺寸](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/migration/ios27/target.toml#L37-L46)给出 OS 10580131840 字节、SystemOS 6322913280 字节。按此估算，两者从分区内第 256 和 2583296 个 4 KiB 块开始，双卷加头部共 16904093696 字节，约 15.74 GiB。实际卷尺寸仍需从可挂载的原始卷读取。

Android A 上只读查询 lpdump 的两个槽位。super 共 9663676416 字节，A 的 10 段线性映射结束于 512 字节扇区边界 12780112，B 无已分配范围。即使计入整个尾部也只有 3120259072 字节。当前手机没有独立 unixnu 分区。Android 文件系统的空余容量不能直接当成空闲物理块。保留分区表、A 槽与共享数据分区，继续禁用 UFS 控制器和直接 DMA。

```sh
python drivers/NativeMtkUfs/Test/publish-pair.py --android SERIAL zig cc -x c++
```

在 K70U 的 Android A 普通 shell 中运行 AArch64 测试程序，输入是 4096 字节的几何样本。使用驱动原有 diskWindows 和新增 publishReadOnlyPair 方法，模拟 IOKit 的服务和引用计数。正常路径依次提交 SystemOS 和 OS，拒绝重复提交。未完成布局验证、容量少一块，以及分配实例、初始化、分配锁、设置属性、attach、start 六处失败，均未单独提交 OS。测试结束后清理临时文件。本次未编译完整 XNU、未测试硬件 UFS、未挂载文件系统。

### 核对双系统方案在 K70U 的前提

依据[上游双系统说明](https://unixnu.com/porting/dual-system-partition)与 [gpt.py](https://github.com/UniXNU/UniXNU/blob/988d8affbe863b62a4101cef5164b8acfd1e555e/scripts/dual_sys/gpt.py#L84-L95)，只读核对当前 Android A 设备的 LU2。/data 是 F2FS，dm-62 唯一底层分区是 sdc91，二者长度均为 1009498048 个 512 字节扇区。以下所有 LBA 均按 4096 字节计。

- 主 GPT 在 LBA 1，声明可用范围 34 至 129155063。第一个分区 misc 实占 8 至 135，起点早于声明的可用范围。NativeMtkUfs 的 matches 会拒绝此布局。此前只看到旧窗口被拒，不能将失败仅归因于缺少 unixnu 条目。
- 主 GPT 指向的备用表头 LBA 129155071 读出全零，最后 8 块内没有 EFI PART 签名。这个结果描述当前 Android 块设备视图，未推断其他设备或出厂状态。
- 主表中 92 个在用分区按物理起点排序后，自第 8 块至最后可用块连续无空隙。userdata 位于 2963712 至 129150967，包含整个旧参考范围，之后仍有 4096 块的 flashinfo，直至 129155063。即使单看分区顺序也不满足上游要求。

扩展 read-window.cpp 的实验机输入模式。主 GPT 条目从 LBA 2 读取 4 块，仅通过内存输入 read-window --lab-gpt，检测上述错位、包含关系、尾部分区和最大连续空隙。表头另行只读检查。测试通过表示识别出不兼容布局。未修改生产驱动的边界条件，未执行上游缩容、写表、修复或格式化操作。

### F34 实机交接核对与 PID 1 执行位置

[交接记录](handover-f27-f34.md)及实验源码见 92e3304。Android A 的 boot_b 头为 k70u.uefi=966c370:f34，机型 2407FRK8EC，pmsg-ramoops-0 长 1712 字节。sdc93 为 unixnu，按 sysfs 的 512 字节单位换算，起点是 123907840，长度为 5243128 个 4096 字节块。此前 92 分区的观察属于旧布局。没有再次写分区。本次实机日志的 SystemOS 设备名是 /dev/disk5s1，后续不应固定盘号。

在同一份日志中依次看到 MOUNT_OK、ROOTAUTH code=80、ROOTAUTH_RO_ALLOW、SYS_MOUNT_OK、INIT_RET pid=1 /sbin/launchd code=0 和四次 UABORT。根卷认证失败后，F34 实验代码继续执行。PROC_SIG 返回成功只涉及进程签名，不证明根卷认证通过。不能将此镜像当成可信启动基线。未观测到 launchd 主循环或 SpringBoard。

```sh
python scripts/entry/exec_trace.py CORE DITING dev-f34.macho prelink/kernel.macho OS.dmg pmsg.bin
```

用文件集内 com.apple.kernel 的 __TEXT_EXEC 段对照原生内核，段位移为 0x3894000。两次返回地址 0xfffffff00b11bf70 均还原成 0xfffffff007887f70，即 _proc_exit+0x84。两份产物中的上一条指令均为从 _proc_exit+0x80 到 _proc_prepareexit 的直接调用。此处分支传入常量 0 和 TRUE。rv=0 不能证明用户态请求了 exit(0)。

[XNU proc_exit](https://github.com/apple-oss-distributions/xnu/blob/ac9718fb1af618d5ce8678d0dc6e8a58f252216f/bsd/kern/kern_exit.c#L2299-L2326) 处理任务最后一个线程结束时的清理。[exec 的进程替换](https://github.com/apple-oss-distributions/xnu/blob/ac9718fb1af618d5ce8678d0dc6e8a58f252216f/bsd/kern/kern_exec.c#L5908-L5921)会转移 P_REF_SHADOW 和 initproc。首次尝试开发版 launchd 返回 ENOENT，后续 /sbin/launchd 执行成功。两次 EXIT_DET 的名称均为 init，与清理失败候选和被替换任务相符。缺少 proc_is_shadow 和 p == initproc 的直接记录，尚不能逐个确认进程身份。

从卷 2913A3C9-CACD-44DB-A47E-90F19C3610A5 读取 SystemVersion.plist 和 /usr/lib/dyld。根据 LC_UNIXTHREAD 的 __dyld_start 0x59f0 与 EXEC_DONE.entry 推得基址 0x10101d000。四个 PC 按顺序对应 start、_mach_absolute_time、mach_o::UnsafeHeader::inDyldCache、mach_o::Image::makeFromDyldMapped+0x38。F34 仅记录前四次异常入口，未记录页处理返回结果。最后一行不能定位为崩溃点。此处没有证明共享缓存已映射。

### 24B156 SystemOS 共享缓存目录核对

本机 diting 54b7cd5 的 APFS 读取器在 SystemOS 文件树块 58963 报错，未用这个结果判断目录缺失。另用 7-Zip 26.04 的 APFS 读取器列出 SystemOS 卷 C78313FC-73C7-461D-A8A7-D3273E1B2B7B 的 System/Library/Caches/com.apple.dyld 目录，并将主文件读入主机内存。

`python scripts/entry/cache_inventory.py 141-10617-235.dmg --seven 7z` 按 [Apple 共享缓存头与分卷表](https://github.com/apple-oss-distributions/dyld/blob/main/include/mach-o/dyld_cache_format.h) 解析。主文件 dyld_shared_cache_arm64e 为 802816 字节，表偏移 369960，表内 81 个不同的分卷均在目录中且非空，合计逻辑长度 6255214592 字节。另列出 .atlas 和 .symbols。DriverKit 目录中的同名缓存不参与比较。

7-Zip 对该卷提示 Unsupported method。此次只读主文件并核对目录项，未证明每个分卷都可解压、签名有效或已被启动中的 dyld 成功映射。

### F35 可复现诊断镜像

基于 71fa414 的 `scripts/build-iphone-linux.py DEPS WORK --trace-boot -j 30`。仅将只读介质驱动、内存日志和 BootTrace.cpp 链入开发内核，未调用 F30 至 F34 的外部钩子。根卷认证失败仍由上游处理。AUTH 三个参数分别为 APFS 返回值、所有者策略授权结果、根设备号。ROOT 表示 vfs_mountroot 成功，ACCEPT 才表示已越过认证检查。

原生内核 23809496 字节，24B156 严格预链接输出 93519872 字节，未解析引用和存根均为 0。用 `fileset_volume.py --f35` 和 966c370 固件打包。稀疏卷占 98967552 字节，LZ4 为 49770541 字节，主体为 49778688 字节。实验签名产物 K70U-F35/boot.lab.bin 与机内 b17201 的完整父描述匹配。保留机内 init_boot_b 和 vbmeta_b。离线工具输出的精简父描述不用于手机。

### 解析 F35 日志

在主机运行 `python scripts/entry/boot_trace.py pmsg.bin`。只输出最后一个 UFSIN! 之后的 F35 标记和数字事件。FAULT/RESULT、CALL/RETURN 依靠各自独立的序号匹配。缺失返回值可能源于截断、异步返回或正在处理的请求。CALL 只包含系统调用号，不能推断打开的路径。CLEAN 的 shadow 和 current_init 位用于区分 exec 期间清理的进程。

主机 C++ 测试将 BootTrace.cpp 接到内存外的标准输出。分别生成 2049 次缺页与系统调用请求，解码匹配 35 组缺页、130 组系统调用，无多余或缺失的返回。此结果只验证记录格式与采样。

### F35 真机结果

[e23e540](https://github.com/ikun514/K70U-UniXNU-Port/commit/e23e540e11f5c575572a29310c0f67a8d2c8f6c5) 的 K70U-F35/boot.lab.bin，固件 966c370，内核 71fa414。只刷 boot_b。重进硬件 Fastboot 后 A 成功可启动，B 未标记成功、可启动且余 6 次。启动约 240 秒后 ADB 回连，Android A 完成启动，KernelSU uid 0 和 SELinux Enforcing。boot_b 版本为 k70u.uefi=966c370:f35。pmsg 共 632 字节。

```text
UFSIN! APPHDR CLASOK HOFOK! RSTOK! LNKOK! DSCOK! GPTOK! MANOK! CNTOK!
APPSUB SYSSUB OSSUB! SUBMIT OSR001 APPR01 SYSR01 APPUUI OSR016 OSR064
SYSR08 SYSR32 SYSR64 OSUUID OSR128
ROOT rootdev=0x1000006
AUTH apfs_errno=80 owner_authorized=0 rootdev=0x1000006
```

vfs_mountroot 成功。FSIOC_KERNEL_ROOTAUTH 在该根卷返回 EAUTH，未获其他受信策略授权，符合上游走认证失败分支的条件。记录在 AUTH 处结束，无 ACCEPT 或 INIT。只看到 SystemOS 读请求，本轮没有 SystemOS 联合挂载的证据。不能从本次日志推断用户态是否可用。

### F35 之后的只读存储容量测量

`scripts/entry/root_budget.py` 从标准输入读取一块 4096 字节的 SHNGROOT v1 清单。Android A 上只读核对 unixnu 指向 sdc93、分区容量及清单中的两个范围。按 UniXNU 的 `scripts/build-sheng-source-storage.py` 与 `scripts/unixnu/root_policies.py` 格式估算，OS 块表 82657280 字节，SystemOS 块表 49397760 字节，VROOTB01 含两个签名头的目录 1152 字节，合并为 132056192 字节。该长度大于当前 96 MiB 稀疏载荷区。分区内清单声明范围之后有 4571758592 字节，其用途未知。本次未写分区。重复卷条目被测试工具拒绝。

这里只计算容量。SHNGROOT 布局检查不能代替签名策略和实际挂载设备绑定。现有 F35 介质驱动未接入 VerifiedRoot。原始 iPhone 配置的 root 节只列两卷 UUID。尚缺与这些卷对应的可信策略及内核的验证路径。

### 24B156 双卷只读策略与传输测试

`scripts/entry/signed_media.py IMAGES PRIVATE PUBLIC OUTPUT --generation 1` 用仓库自带的 VerifiedRoot 生成两个签名包并按上游 VROOTB01 编排。输入为本机已获得的 24B156 OS、SystemOS 和独立的 UFS 实验签名身份。与 boot、gki、root 签名角色隔离。私钥、公钥和载荷留在仓库外。容器 UUID 和卷 UUID 是两种标识。工具核对两容器的 NXSB、容量和容器 UUID，卷 UUID 取自该构建已识别的两个卷。签名描述本地输入，不能证明 Apple 来源。

`drivers/RothkoRamMedia/Test/replay_verified.py BUNDLE PUBLIC IMAGES ZIG UCRT64` 用 Zig 0.13、OpenSSL 3.6.5 和 VerifiedRoot 的 C 实现实测。两卷分别有 2583040 和 1543680 个 4096 字节块。签名包 132056192 字节。VerifiedPair 只有在两个包同时通过、代次及卷身份符合时才允许读。一次最多读取 32 块到独立缓冲区，整批认证成功后才传给调用方。

实际读两卷各自的首 32 块和最后一块，4 次成功交付。交换目录项、错误代次、破坏第二个签名、越界请求均被拒绝。只在内存中改变两卷各自最后一块传输的末字节，调用方缓冲区保持不变。测试不改变原始文件，不修改 APFS 认证决策。未测内核中的数据传输。

### F36 内核集成

`scripts/build-iphone-linux.py DEPS WORK --verified-media PUBLIC_ANCHOR -j 30` 只传入独立的 395 字节公开信任锚。stage_verified.py 在临时工作树中将 VerifiedRoot 的 C 实现与 XNU 适配器加入只读介质归档，不修改 F34 存档或 F35 构建选项。读取前仍检查 GPT 和 SHNGROOT。F36 预期清单位于 unixnu 内偏移 16128 MiB，连续 32241 个 4096 字节块。策略读取仅允许在发现阶段逐批进行。任一卷认证失败时停止发布两卷，不能退回未认证读取。

当前实验机在 Android A 对上述范围做了一次只读占用检查。清单声明的结束偏移 16904093696 字节，候选区间从 16911433728 开始，连续 132059136 字节均为零。本次检查未安装策略，不代表该区间在其他设备上可用。

### F36 策略装载主机测试

在 replay_verified.py 参数中添加 `--discovery`。测试使用当前生成的签名包和与目标构建相同的 PolicyWindow.h。在模拟 UFS 上，若清单已占用拟用区间、分配失败或在读完 64 块后发生中断，均未发布介质，发现阶段的访问范围已关闭。完整传输从 LU2 块 128036608 开始，共 32241 块。最后一次读 17 块，末块仅 1152 字节属于签名包。两个卷同时通过后记录 VROK!!。该标记只表明介质签名策略载入成功。

### F36 打包和取证

F36 使用 `fileset_volume.py --f36` 和 966c370 固件。打包时需要策略发现、读取和认证结果标记以及上游根卷认证失败路径。沿用实验签名的 boot_b 结构，不改签已安装的完整父描述。boot_trace.py 仅解码最近一次 F35 或 F36 的记录。在主机上将 F36 合成标记附加到 F35 实测日志后只得到 F36 标记。若其后混入旧版标记则拒绝解码。

### 首次安装的 Data 输入

`python scripts/entry/var_input.py DITING OS.dmg OUTPUT.tar.gz` 从固定参考版本的 APFS 读取器访问原始 OS 文件。仅处理 24B156 的 private/var，沿用上游 make-data-seed.py 排除 staged_system_apps，不改动设置向导和激活状态。只处理原始镜像，不访问实验手机上的用户文件。

本机导出包括根目录在内的 189 个目录、56 个文件和 1 个时区符号链接。检查归档得到 246 个唯一名称、29809634 字节文件内容、26046873 字节压缩输入。mobile 的属主是 501:501、模式 0711，tmp 为 01777。归档保留数字属主、权限和秒级修改时间，不包含 APFS 扩展属性或卷元数据。链接指向 iOS 文件系统的绝对路径。只在目标文件系统内按链接处理，不能在主机上跟随。该输入需要构造成可写 Data 文件系统并验证挂载，不能当作 RAMDisk 引导。

### iPhone 恢复卷元数据

`scripts/entry/volume_inputs.py IPSW_DIRECTORY` 读取 24B156 BuildManifest.plist 和同目录内三个原始 .root_hash 文件。按 V54AP 抹除安装和升级安装分别取路径和 Personalize 条件，检查独立 IM4P 容器的类型和长度。本机从 board.toml 指定的 Apple 恢复包按 ZIP 区间取得三个成员，每个 229 字节，内含 208 字节载荷。SystemVolume 为 isys，Cryptex1,SystemVolume 为 cssy，Cryptex1,AppVolume 为 casy。两种安装清单均要求个性化。

三份 IM4P 本身都不包含个性化 IM4M。这里没有做签名认证，不能把独立介质签名当作 [Apple 系统卷封印](https://support.apple.com/guide/security/signed-system-volume-security-secd698747c9/web)。本地 OS 的 APFS 读取器报告 role 1、sealed False、快照数 0。仅凭这些输入无法判定 EAUTH 的具体内部原因。

### F36 真机结果

内核 [243a9e7](https://github.com/ikun514/K70U-UniXNU-Port/commit/243a9e741605ce88a53519a1becbbdf6caf5b62f)，打包 [434a0b1](https://github.com/ikun514/K70U-UniXNU-Port/commit/434a0b1d6e9e7d39fd62a3a61f937dd2c5c08676)，固件 966c370。原生内核 23828040 字节，严格预链接产物 93519872 字节，未解析引用和存根均为 0。稀疏卷实占 98975744 字节，LZ4 为 49776014 字节，主体为 49782784 字节。

在指定实验机 Android A 核对独立 unixnu 分区为 sdc93，偏移 16128 MiB 的区间位于两卷外。经 Windows ADB 管道传输首次仅写入 147 字节，改用 adb push 的本地临时文件后，从同一偏移覆盖写入完整 132056192 字节并同步。末块余下 2944 字节沿用原有零填充。临时文件已移除。后续保留此策略，不能把该范围当成空白。未改变 GPT、OS 或 SystemOS。

K70U-F36/boot.lab.bin 与机上 b17201 的完整父描述和 init_boot_b 匹配。硬件 Fastboot 仅刷写 boot_b。重进 Fastboot 确认 A 已成功且可启动，B 未标记成功、可启动、余 6 次。从启动 B 到 ADB 回连约 238 秒。Android A 完成启动，KernelSU uid 0，SELinux Enforcing。boot_b 头为 k70u.uefi=966c370:f36，pmsg 为 272 字节。

```text
UFSIN! APPHDR CLASOK HOFOK! RSTOK! LNKOK! DSCOK! GPTOK! MANOK! VRLOAD VRHEAD
```

策略区分配和首批 32 块读取完成。日志未出现 VRHALF、VRIO!!、VRREAD、VRFAIL、VROK!!、ROOT 或 AUTH。尚无证据确认已完成前 16384 块。未证实重启原因。F35 的 EAUTH 仍待解决，不能将其当作本次的停止点。

### F37 链路切换实验

`--g1-media PUBLIC_ANCHOR` 复用 F36 已安装的双卷策略。只在确认本机 GPT、清单和 APFS 容器后、读取策略前请求 HS-G1。保留现有收发通道数。参考 [Linux UFS 核心](https://github.com/torvalds/linux/blob/master/drivers/ufs/core/ufshcd.c) 和 [UFSHCI 定义](https://github.com/torvalds/linux/blob/master/include/ufs/ufshci.h)，要求空队列、命令完成、电源模式完成、UPMCRS 为 PWR_LOCAL 并回读目标模式和档位。切换失败时不在未知状态下读盘。G1GOOD 只代表该次切换回读符合条件，读盘和认证仍需独立证据。策略读取开始后记录前四次批量传输、每 1024 块和最后一次完成时的累计块数及微秒数。

### F37 打包和日志

F37 沿用 966c370 稀疏卷、既有签名角色和独立 unixnu 策略。打包使用 `--f37`，要求同时存在 G1 和签名读取标记。启动记录以 F37 的 UFSIN! 为界，PRE 为切换前模式，REJ 为拒绝的属性，PMC 为本地请求的完成状态，TMO 为超时前收集到的事件位。BLK 和 USE 必须成对出现才计算吞吐量，计时含策略分配和读取。主机模拟的 1024 块、1000000 微秒样例解析为 4.00 MiB/s。

Zig 0.13 主机编译 `drivers/RothkoRamMedia/Test/link-g1.cpp`，覆盖命令先完成、模式先完成和同时完成。队列忙、属性被拒、两个单事件超时、UIC 错误、完成状态不符、命令结果异常和模式未变均被拒绝。没有用主机结果推断硬件档位。

### F37 真机结果

内核 [2801c8d](https://github.com/ikun514/K70U-UniXNU-Port/commit/2801c8de1ce3b222221898aa24c108229c8fc119)，打包 [088debe](https://github.com/ikun514/K70U-UniXNU-Port/commit/088debee42c0d1d7a9758611add2260ad0616ac9)，固件 966c370。原生内核 23827448 字节，严格预链接产物 93519872 字节，未解析引用和存根均为 0。LZ4 为 49778107 字节，主体 49782784 字节。K70U-F37/boot.lab.bin 与现有完整 B 槽签名描述匹配，沿用 F36 的 unixnu 数据。硬件 Fastboot 只刷写 boot_b，重入确认 A 成功可启动，B 可启动、未标记成功、剩余 6 次。

从启动到 ADB 上线约 238 秒。手机自动回退到 Android A，已完成启动，KernelSU uid 0，SELinux Enforcing。boot_b 头为 k70u.uefi=966c370:f37。pmsg 为 1648 字节。

```text
UFSIN! APPHDR CLASOK HOFOK! RSTOK! LNKOK! DSCOK! GPTOK! MANOK! G1REQ! G1GOOD
VRLOAD VRHEAD VRHALF VRREAD VROK!! CNTOK! APPSUB SYSSUB OSSUB! SUBMIT
PRE=0x55 PMC=0x1
blocks=32    us=64822
blocks=1024  us=100575
blocks=16384 us=641557
blocks=32241 us=1200391
```

HS-G1 模式、收发档位、通道数和系列回读通过。策略装载共 132059136 字节，含末块填充，计入分配的平均速度为 104.92 MiB/s。计时结束点为最后一次读取返回，未计入后续签名认证。VROK!! 说明两个签名策略均已被 VerifiedRoot 打开。三个 registerService 调用已返回。未观察到 APPR01、SYSR01、OSR001、读取错误、OSUUID、ROOT、AUTH 或 INIT。只证明发布请求已提交，尚不能确认服务匹配、上层回调执行、APFS 认证或用户态启动。下一项测量为签名认证耗时、服务匹配、首次请求参数检查及数据交付。

### F38 发布前诊断

`--probe-media PUBLIC_ANCHOR` 和 `fileset_volume.py --f38` 复用 F37 的 HS-G1 及 F36 签名包。在 VRREAD 与 VROK!! 之间增加第二个完成时间点。首次发布前调用真实传输接口，依次对两卷的第一个块执行只读、逐块认证和 NXSB 几何检查。仅在两次探测成功时才注册服务。PRIO!! 表示没有收到数据，PRBAD! 表示收到数据后认证或几何检查未通过。OSPASS 与 SYPASS 不等于挂载成功。

MSTATE 表示进入设备状态回调，MEDPUB 表示观察到 IOMedia 发布事件，单独不能归因于某个卷。OSCALL、SYCALL、APCALL 记录三类设备各自的首次 IOStorage 请求入口，ARGOK!、LOCKIN、IODONE 分别表示参数检查通过、取得读锁、准备回调。IODONE 本身不能证明读盘成功。主机使用现有签名包和两份原始卷测试发布前的读取，正常路径通过，篡改内存数据及模拟读取失败分别得到 PRBAD! 和 PRIO!!。

### F38 真机结果

[e8a54f9](https://github.com/ikun514/K70U-UniXNU-Port/commit/e8a54f9c33fd9219dfcc10f548feadb6b26a7639) 构建的 K70U-F38/boot.lab.bin，固件 966c370。24B156 严格预链接生成 93519872 字节，未解析引用和占位函数均为 0。核对本机已装的 B 槽父描述和 init_boot 后，仅刷 boot_b。硬件 Fastboot 显示 A 成功，B 余 6 次。07:38:07 重启，07:42:04 Android A 重新连接。随后确认 sys.boot_completed=1、KernelSU uid 0、SELinux Enforcing。boot_b 标记为 k70u.uefi=966c370:f38。pmsg 共 1776 字节。

```text
UFSIN! APPHDR CLASOK HOFOK! RSTOK! LNKOK! DSCOK! GPTOK! MANOK! G1REQ! G1GOOD
VRLOAD VRHEAD VRHALF VRREAD VROK!! CNTOK! OSPROB PRDATA OSPASS SYPROB PRDATA SYPASS
APPSUB SYSSUB OSSUB! SUBMIT
PRE=0x55 PMC=0x1
blocks=32241 us=1201210
policy authentication us=175958
```

策略装载平均 104.85 MiB/s，另耗时 175958 微秒打开两份策略。OS 和 SystemOS 的首块均经正常读取接口交付给探测器并通过逐块认证和 NXSB 检查。未看到 MSTATE、MEDPUB、OSCALL、SYCALL、APCALL 或 ROOT。两次首块读取发生在注册服务之前。日志无法确认匹配工作是否已经执行，也不能判断重启原因。F35 的根卷认证问题及 Data 挂载仍未解决。下一步跟踪 IOService 发布、匹配与客户端关联。

### F39 同步匹配实验

`--sync-os PUBLIC_ANCHOR` 与 `fileset_volume.py --f39` 沿用 F38 读盘和认证路径。仅对 OS 设备使用 kIOServiceSynchronous。AppOS、SystemOS 沿用原有注册方式。依据 ac9718fb1af6 的 IOService::startMatching，同步调用可能等待子服务完成。观察到 OSSYNC 但无 OSBACK 时，不能推断具体阻塞位置。

NOTIFY 表示两个通知均已安装，NONOT! 表示至少一个不可用。OSPUB!、OSMAT! 只记录目标 OS 设备的发布和匹配通知。OSBACK 之后读取 getState、getBusyState 和有无直接客户端。CLIENT 不能确定客户端类型或挂载状态。主机检查生成的三个注册点，并用合成的状态字 0x1e 和繁忙计数 0 测试解码。

### F39 真机结果

[6cb891a](https://github.com/ikun514/K70U-UniXNU-Port/commit/6cb891a5850ba8b3f3e475d7fbaf8096126a98c0) 构建 K70U-F39/boot.lab.bin，固件 966c370，24B156 严格预链接 93519872 字节，未解析引用和占位函数均为 0。保留已安装的 B 槽完整父描述和 init_boot，仅刷 boot_b。硬件 Fastboot 确认 A 成功，B 余 6 次。07:54:48 重启，07:58:47 Android A 重新连接。随后确认 sys.boot_completed=1、KernelSU uid 0、SELinux Enforcing。boot_b 标记为 k70u.uefi=966c370:f39。pmsg 共 1824 字节。

```text
UFSIN! APPHDR CLASOK HOFOK! RSTOK! LNKOK! DSCOK! GPTOK! MANOK! G1REQ! G1GOOD
VRLOAD VRHEAD VRHALF VRREAD VROK!! CNTOK! OSPROB PRDATA OSPASS SYPROB PRDATA SYPASS
APPSUB SYSSUB NOTIFY OSSYNC OSPUB! MSTATE OSMAT!
PRE=0x55 PMC=0x1
blocks=32241 us=1199942
policy authentication us=175427
```

OS 设备收到发布和匹配通知。MSTATE 是三个设备共用的首次状态查询，无法唯一归属。未观察到 OSBACK、MEDPUB、OSCALL、SYCALL、APCALL、ROOT 或 AUTH。不能据此认定匹配到的客户端类型、系统卷挂载状态或复位原因。

核对 ac9718fb1af6 的 iokit/Kernel/IOService.cpp，doServiceMatch 在回调返回后才清理配置状态并递减繁忙计数，startMatching 的同步路径还可能等待子服务。下一步恢复异步注册并保留 OS 通知，用有上限的采样分别记录 OS 及其直接客户端的状态和繁忙计数，区分等待调度、下游注册和首个块读取。保留原有认证路径。

### F40 异步匹配与调度

`--sample-os PUBLIC_ANCHOR` 和 `fileset_volume.py --f40` 保持 F38 的两卷预读和逐块认证。按 256 块分组，每组结束、发现窗口关闭后请求休眠 1 ms。VRYLD!、VRWAKE 单独标记第一次让出和返回。加载耗时包括这些调度等待。

OS 设备采用 kIOServiceAsynchronous，OSBACK 仅表示异步调用返回。保留两项 OS 通知到第 5 次采样结束。相邻采样分别请求等待 1、9、40、150 ms，实际时间由 TUS 给出。STA 和 BSY 为设备状态及繁忙计数，CST 和 CBS 来自持有引用的首个直接 IOService 子节点。GRAND! 表明该子节点还挂有客户端。它们无法单独证明文件系统类型或挂载成功。主机验证 F39 与 F40 的注册选项独立，以及 F39 日志后合成 F40 样本的状态解码。

### F40 真机结果

[948162f](https://github.com/ikun514/K70U-UniXNU-Port/commit/948162fb1b9c7494488cc2cb1a142d7a6b54ea43) 构建 K70U-F40/boot.lab.bin，固件 966c370。24B156 严格预链接 93519872 字节，未解析引用及占位函数均为 0。保留现有 B 槽完整父描述与 init_boot，只写 boot_b。硬件 Fastboot 确认 A 成功、B 余 6 次。08:14:39 重启，08:18:37 Android A 重新连接。随后确认 sys.boot_completed=1、KernelSU uid 0、SELinux Enforcing。boot_b 版本 k70u.uefi=966c370:f40，pmsg 共 480 字节。

```text
UFSIN! APPHDR CLASOK HOFOK! RSTOK! LNKOK! DSCOK! GPTOK! MANOK! G1REQ! G1GOOD
VRLOAD VRHEAD VRYLD!
PRE=0x55 PMC=0x1
blocks=128 us=68443
```

第一次让出在 256 块传输完成、发现窗口关闭后，紧接着调用 IOSleep(1)。VRYLD! 出现而 VRWAKE 缺失。先前复位阶段 IOSleep(100) 已经返回。没有到达本轮的通知注册、客户端采样或上层 IO。不能由此断定计时器故障或复位原因。需要在切速及策略分配前后区分可恢复的调度点并捕获 panic。

### F41 唤醒边界与 panic 记录

`--trace-wake PUBLIC_ANCHOR` 和 `fileset_volume.py --f41` 在 F40 路径上增加三次单独的 IOSleep(1)。PREYLD、PREWAK 位于 HS-G1 切速前，G1YLD!、G1WAKE 位于切速回读后，MEMYLD、MEMWAK 位于策略内存分配成功且尚未读入数据的位置。其后保留原有的 VRYLD! 和 VRWAKE。各等待点之前均无未完成的读请求。

0005-wake-trace.patch 仅在 DEVELOPMENT 且启用 ROTHKO_WAKE_TRACE 时向现有 pmsg 写入 panic 或 panic_with_data 的格式字符串，不展开参数，不改变 panic 处理。其他崩溃路径或尚未映射记录区时可能无记录。主机验证唤醒点生成顺序及合成 panic 格式的解码。

### F42 读盘路径

F37 在 SUBMIT 后没有记录 OSR001，F38 的两次预读成功，F39 的 OSPUB! 和 OSMAT! 说明 OS 设备可以执行匹配。故优先消除 F35 到 F37 间新增的长期内存占用。不能由这些现象断定内存压力是复位原因。

仍从 unixnu 的 16128 MiB 处以 HS-G1 读取原策略包。两卷均通过原版 vr_open 后才从已认证的内存生成每 4 KiB 页的摘要。释放 132059136 字节临时分配后保留 1039904 字节索引和两个设备独立复用的页。后续每次按需读一页，先比对内存索引，再调用 vr_verify_block，整批通过后才交付。原来的数据读接口仍限制在两个 OS 窗口内，策略读仅限驱动内部且每次 1 块。此改动减少常驻量，未降低初始化峰值。

主机用 24B156 的两卷及现有签名包验证了跨页和末块传输。修改策略页、修改数据、策略读失败及索引空间不足时均未交付错误数据。

### F42 只读审计

用 --audit-media 选择源存储及其 XNU 加密适配器。构建检查 XNU_OWNER_ROOT_AUDIT 为 1、XNU_OWNER_ROOT_TRUST 和 XNU_VERIFIED_ROOT_PROBE 均为 0。0006 在 bsd_init 单元对错误组合直接报错，不更改上游 AUTH 失败分支。挂载须为只读，实际块设备须等于根选择器，OS 卷 UUID 唯一、BSD 设备号匹配、介质只读、来源是已认证的 OS 提供者并已完成读取。若条件不全则审计返回 0。BootTrace 保持 AUTH 原义，BIND 记录 owner、readonly、mount_device，POLICY 记录 selected_device、trust、apple_autherr。owner 与 owner_authorized 是不同字段。

单测 audit-only.cpp 用独立的设备证据夹具测试匹配、重复、无验证或读取、写保护缺失、设备号变更和越界。以 TRUST=1 编译应被拒绝。主机测试不构成真机授权。

### F42 SystemOS 独立补丁

0007-systemos-union.patch 单独挂在 24B156 的 load_init_program。仅在 Apple 根认证成功且底层为只读时使用。以实际 SystemOS UUID 所在的已验证提供者查找 BSD 名称，按只读联合挂载到 /。回读来源设备号、APFS 类型、根节点和挂载标志全部符合才更新 dyld_flags 的 bit 3 并同步 commpage。挂载错误不继续。不会把 owner 观察值当作授权。开发镜像停在 AUTH 时只能确认编译链接，不能宣称执行过挂载。

### F42 严格预链接

使用 dce666e 同一份设备源码、24B156 输入和 RELEASE 参考内核，在两个独立构建目录对照。两次均启用 XNU_SOURCE_STORAGE、XNU_SOURCE_CORECRYPTO14、XNU_OWNER_ROOT_AUDIT。XNU_OWNER_ROOT_TRUST 和 XNU_VERIFIED_ROOT_PROBE 均为 0。没有使用 iOS 17 测试卷、强制授权钩子或 F40/F41 调度探针。

| XNU_CRYPTO_BOOTSTRAP | 原生 arm64e 字节数 | 24B156 严格预链接 |
| --- | ---: | --- |
| prelinked | 23,488,024 | 失败。原生内核缺少 `__fips_hmacs`，fileset_segmented.py 的 patch_entry_header 要求恰好一个 32 字节的 corecrypto HMAC 字段。 |
| source | 23,831,760 | 通过。4 KiB 页的 MH_FILESET 为 93,519,872 字节，mapping_complete 为真、allow_missing 为假、未解析引用 0、存根 0。 |

F42 采用 source，后续 `--audit-media` 也默认选用它。未改动预链接检查。已在原生内核确认只读审计和 SystemOS 设备查询符号，在最终集合确认 SYS_MOUNT_OK 和 DYLD_FLAGS_8 代码标记。标记存在只证明代码已链接。

### F42 复现和交接

实测版本为 [dce666e3b205a9b91231d786baeeffa3fcaa3b64](https://github.com/ikun514/K70U-UniXNU-Port/commit/dce666e3b205a9b91231d786baeeffa3fcaa3b64)，含独立的 0007 联合挂载补丁。策略页改动为 `a2a65dc649c4b4589d2e33f9bf0fdba1cabcc261`，设备审计为 `ed9a6315fc63c80acf6fd7223b78700b2554fced`。默认参数在 `6419b7d3598fb29c137612164dd8bdb8285f759c` 跟进，实测构建显式指定 source。使用 Silicium-Rothko `966c370097752f48c89a81fddd03138c43918fe6` 的 RELEASE 固件。

下列变量指向仓库外的输入和输出。按 [Linux 构建说明](linux-build.md) 准备工具链。DEPS 下的 core、soc、diting、iphone-xnu.git 分别使用 `988d8affbe863b62a4101cef5164b8acfd1e555e`、`1e38ac7b45376680024d5da1217a9d6d7d463215`、`54b7cd546edd1124323e92cfff363812d05beaa9`、`ac9718fb1af618d5ce8678d0dc6e8a58f252216f`。OUT 是已建目录，NEW_WORK 和 FSET 使用新路径。ANCHOR 是现有策略包对应的公钥锚。主机回放用 Windows Zig 和带 libcrypto.dll.a 的 OpenSSL SDK，IMAGES 提供 24B156 的只读卷。以下以 shell 变量表示各平台的绝对路径。

```sh
python3 scripts/resolve-iphone.py "$DEPS"
zig cc -std=c++17 drivers/RothkoRamMedia/Test/audit-only.cpp -o "$OUT/audit" && "$OUT/audit"
python3 drivers/RothkoRamMedia/Test/replay_verified.py "$POLICY_BUNDLE" "$OWNER_PUBLIC_PEM" "$IMAGES" "$ZIG" "$OPENSSL_SDK"
```

Linux 只编译原生内核。取回 kernel.macho 后，使用 iPhone 24B156 的 BuildManifest、解压内核集合及独立的 RELEASE 参考内核（REF 为 ref-2927be7.macho）严格预链接。DTB、ROM_IMAGES、SHIM 和 FD 分别沿用 rothko.dtb、RisingOS 镜像目录、fileset-shim.bin 和上述固件 SILICIUM_UEFI-966c370-release.fd。

```sh
export UNIXNU_TOOLCHAIN=/opt/unixnu-linux MAKEFLAGS=-j16
python3 scripts/build-iphone-linux.py "$DEPS" "$NEW_WORK" --audit-media "$ANCHOR" --audit-crypto source -j 16
NATIVE="$NEW_WORK/out/rothko/ios-27.2.1-24B156/rothko/kernel/kernel.macho"
python3 scripts/entry/strict_fileset.py "$DEPS/core" "$DEPS/diting" "$IOS/BuildManifest.plist" "$IOS/kernelcache.decompressed" "$NATIVE" "$REF" "$FSET"
python3 scripts/entry/fileset_volume.py --f42 "$DEPS" "$DTB" "$IOS/BuildManifest.plist" "$FSET/kernel.macho" "$ROM_IMAGES" "$SHIM" "$FD" "$OUT/F42-boot.offline.bin"
python3 scripts/entry/lab_sign.py "$OUT/F42-boot.offline.bin" "$KEYDIR" "$AVBTOOL" "$OUT/K70U-F42"
# avbtool 按分区名定位文件，使用同一镜像的临时硬链接。以下为 POSIX 主机写法。
( cd "$OUT/K70U-F42" && ln boot.lab.bin boot.bin && trap 'unlink boot.bin' EXIT && python3 "$AVBTOOL" verify_image --image boot.bin --key "$KEYDIR/boot.pem" )
```

复用机内 unixnu + 16128 MiB 策略包。仅适用于已核实型号的 rothko 实验机，硬件 fastboot、A 已成功、B 槽现有 init_boot 与完整 vbmeta 父描述匹配、签名检查通过且 boot_b 容量为 64 MiB。KEYDIR 仅在本机可用。严禁刷写离线生成的精简父描述。只由引导程序维护槽位记录，不直接写 misc。

```sh
fastboot -s "$TARGET" flash boot_b "$OUT/K70U-F42/boot.lab.bin"
fastboot -s "$TARGET" set_active b
fastboot -s "$TARGET" reboot bootloader
# 确认 B 为当前槽且可用，剩余次数大于零，A 仍成功后再启动
fastboot -s "$TARGET" reboot
# 自动回退 Android A 后，在仓库外读取一次 pmsg
adb -s "$TARGET" exec-out su -c 'cat /sys/fs/pstore/pmsg-ramoops-0' > "$PMSG"
python3 scripts/entry/boot_trace.py "$PMSG"
```

### F42 真机验收通过

2026-12-28，K70U-F42/boot.lab.bin 只写入 boot_b 一次。启动前确认 A 成功、B 剩余 6 次尝试。09:14:46 重启，09:18:44 自动回到 Android A，随后确认 sys.boot_completed=1，SELinux Enforcing。回读 boot_b 的版本标记为 `k70u.uefi=966c370:f42`。未重传策略包，未改卷、GPT 或其他分区，槽位记录由引导程序正常更新。云端构建实例已删除。

从 2410 字节 pmsg 提取到一次 F42 起点。HS-G1 下读取 32241 块花费 1.201246 秒，104.84 MiB/s，策略认证耗时 175573 微秒。记录顺序为 VRFREE → VROK!! → 双卷预读通过 → SUBMIT → OSCALL → OSR001 → OSUUID → ROOT → BIND → POLICY → AUTH。OSR001 来自 doAsyncReadWrite 首次成功交付 OS 数据，预读不计入该标记。

| 审计项 | 实测值 |
| --- | --- |
| rootdev、mount_device、selected_device | 三者均为 `0x1000008` |
| owner、readonly | 均为 1 |
| trust、owner_authorized | 均为 0 |
| apple_autherr、apfs_errno | 均为 80（EAUTH） |

F38 已验证两卷首块，F39 已观察到 OS 发布与匹配通知。F42 在注册前释放整张策略表，仅保留页索引及工作页，恢复了此前缺失的首个 OS 读完成，后续达到 OSR128。结果支持大块常驻分配造成内存压力的解释。此次没有对照测量内存水位或复位原因，无法断定唯一根因。

只读设备绑定符合预期。Apple 原有认证失败仍阻止放行，最后为 AUTH，没有 ACCEPT。SystemOS 只读联合挂载及 dyld 标志改动通过编译和严格预链接，未获得运行时证据。交接停在该处。

### F43 / F43b 启用上游 Owner Root 信任并进入 SystemOS + dyld 共享缓存映射

在 F42（`bf7cff3`）已实测 `owner=1`、`readonly=1`、`rootdev == mount_device == selected_device` 的基础上，新增可选 `--trust-media` 开关启用上游 `XNU_OWNER_ROOT_TRUST=1`（同时保留完整 `VerifiedRoot` 逐块验签、`MNT_RDONLY`、唯一 `IOMedia` 提供者与 `dev_t` 绑定检查，无 `hook_f31.py` / `ROOTAUTH_RO_ALLOW` 绕过）。

最小改动：
- `drivers/RothkoRamMedia/AuditOnly.h`、`patches/xnu/ios27/0006-audit-only.patch`：仅在显式定义 `ROTHKO_OWNER_TRUST` 时允许 `XNU_OWNER_ROOT_TRUST=1`，未修改 `native_verified_block_root_authorized(dev_t)` 判据。
- `patches/xnu/ios27/0007-systemos-union.patch`：在 `ROTHKO_OWNER_TRUST=1` 时接受 `native_owner_root_accepted == 1`，保留 `rootvnode == top`（已在 F43b 真机 `SYSVAL=0x7b` 确认）及 `vnode_mountedhere(oldroot) == mp`、`selected == actual`、`MNT_RDONLY | MNT_UNION`、`apfs` 校验。
- `scripts/build-iphone-linux.py`：新增 `--trust-media`（复用 `--audit-crypto source` 与 `ROTHKO_WAKE_TRACE=1` 仅记录 `K70PAN` 格式串，不含睡眠），校验 `_native_owner_root_accepted_checkpoint` 符号。
- `scripts/entry/fileset_volume.py`、`lab_sign.py`、`boot_trace.py`、`stage_verified.py`：增加 `F43` / `--f43` 打包与解码支持。

构建与校验：
- 原生 `arm64e` 内核（`F43b`：`23,826,200` 字节）与 `24B156` 严格预链接（`93,519,872` 字节）均为 **0 未解析引用、0 存根**。
- `boot_b` 头为 `k70u.uefi=966c370:f43`，AVB 经 `openssl` + `avbtool.py verify_image` 验证通过（`49,807,360` 字节，`boot.pem` 同一公钥）。仅刷写 `boot_b`，未改动 LK、A 槽、GPT、`unixnu` 或策略包；手机自动回退 Android A（`Enforcing`）。构建云机已删除。

#### F43 首轮真机结果（`rootvnode == oldroot` 误判测试）
- `BIND owner=1 readonly=1 mount_device=0x1000008`
- `POLICY selected_device=0x1000008 trust=1 apple_autherr=80`
- `AUTH apfs_errno=80 owner_authorized=1 rootdev=0x1000008`
- `ACCEPT rootdev=0x1000008`
- `K70PAN: rothko: unexpected SystemOS mount @%s:%d`（证实 `mount()` 和 `vnode_lookup("/")` 本身均成功，误判源于未实测前把 `0007` 的 `rootvnode == top` 改成了 `rootvnode == oldroot`）。

#### F43b 修正后真机结果（`pmsg` 12,561 字节，242 秒回退 Android A）
- `HS-G1`：`PRE=0x55`、`PMC=0x1`、`32241` 块 `1,200,646` us（`104.89 MiB/s`），策略认证 `175,434` us。
- 根卷接受：`ROOT rootdev=0x1000007`、`BIND owner=1 readonly=1 mount_device=0x1000007`、`POLICY selected_device=0x1000007 trust=1 apple_autherr=80`、`AUTH apfs_errno=80 owner_authorized=1 rootdev=0x1000007`、`ACCEPT rootdev=0x1000007`。
- `SystemOS` 联合挂载：`SYSVAL=0x7b`（`MNT_RDONLY|MNT_UNION`、`vnode_mountedhere(oldroot)==mp`、`top!=oldroot`、`selected==actual==0x1000008`、`apfs`、`rootvnode==top` 全为 1），`SYSFLG=0x14809021`，`SYS_MOUNT_OK: /dev/disk5s1`，`DYLD_FLAGS_8`。
- `launchd` 与 `dyld` 执行：`INIT index=0 errno=2` → `CLEAN status=0 shadow=1 current_init=0` → `ENTRY entry=0x1012ad9f0 stack=0x16ec77000` → `SWITCH new_pid=1 old_shadow=1 new_shadow=0` → `INIT index=1 errno=0`。
- **前 32 个 `FAULT` 及 `FAULT #128`（栈页）全部返回 `result=0`**；无 `BREAK`、`FAIL`、`REASON` 或 `K70PAN`。
- **记录满前 128 个 `CALL`/`RETURN`**，循环调用 `463`/`339`/`153`/`92`/`197`/`73`（全部 `error=0`，仅首个 `463` 返回 `ENOENT(2)` 后立即成功），并触发 **`SYS512` 与 `SYS02K`（超过 2,048 次 `SystemOS` 已认证块读）**。
- 后续交接给 Codex：此时已完全跨过 `AUTH`/`ACCEPT` 门槛；只需从 `CALL #128` 之后继续（建议先在 `RothkoUfsMedia` / `BootTrace` 补 `SYS08K`/`SYS32K` 与 `CALL`/`FAULT` 里程碑，确认 81 个 `dyld_shared_cache` 分卷是否因 `242s` 超时未读完或卡在后续系统调用，随后推进 `var_input.py` 可写 `Data` 卷及 `launchd` 后续依赖）。

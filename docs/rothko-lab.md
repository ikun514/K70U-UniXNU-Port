# K70U 实验机记录 · F27 起

最新实测见 [F46bj](#f46bj-按键客户端与服务探针复验)，早期启动基线见 [F43b](#f43b)。早期入口探针、F01–F26 与分区变更前的测量见[历史归档](archive/rothko-lab-f01-f26.md)。

## F27–F34 只读 UFS 与首次执行

[F27–F34 交接记录](handover-f27-f34.md)保留每轮变量和真机回执。F27 链路启动失败，F28 在设备复位后读到有效 GPT。随后实验机使用独立的 `unixnu` 分区。F29 发布 OS 卷，F30 的 `vfs_mountroot()` 返回 0。F31–F34 的实验钩子曾在根认证失败时继续执行，不能作为 F43b 的信任依据。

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

## F35–F41 逐块校验与链路诊断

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

本轮仅查看现有 `first-var.tar.gz` 索引。可见 `private/var/db/com.apple.xpc.launchd/config`、`private/var/log/com.apple.xpc.launchd` 和 `private/var/run`（0:1，0775）。这些条目可供后续挂载核对，尚无真机写入或缺失服务的结论。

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

## F42 只读根卷审计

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

## F43 / F43b 启用上游 Owner Root 信任

[基线记录 b441caf](https://github.com/ikun514/K70U-UniXNU-Port/commit/b441cafa54ce6a9fa8323e0ca12185ef061a75b9)对应固件 `966c370`。两次实验的镜像头均标记为 `f43`，修正后的产物为 `K70U-F43b/boot.lab.bin`。

在 F42（`bf7cff3`）已实测 `owner=1`、`readonly=1`、`rootdev == mount_device == selected_device` 的基础上，新增可选 `--trust-media` 开关启用上游 `XNU_OWNER_ROOT_TRUST=1`（同时保留完整 `VerifiedRoot` 逐块验签、`MNT_RDONLY`、唯一 `IOMedia` 提供者与 `dev_t` 绑定检查，无 `hook_f31.py` / `ROOTAUTH_RO_ALLOW` 绕过）。

最小改动：
- `drivers/RothkoRamMedia/AuditOnly.h`、`patches/xnu/ios27/0006-audit-only.patch`：仅在显式定义 `ROTHKO_OWNER_TRUST` 时允许 `XNU_OWNER_ROOT_TRUST=1`，未修改 `native_verified_block_root_authorized(dev_t)` 判据。
- `patches/xnu/ios27/0007-systemos-union.patch`：在 `ROTHKO_OWNER_TRUST=1` 时接受 `native_owner_root_accepted == 1`，保留 `rootvnode == top`（已在 F43b 真机 `SYSVAL=0x7b` 确认）及 `vnode_mountedhere(oldroot) == mp`、`selected == actual`、`MNT_RDONLY | MNT_UNION`、`apfs` 校验。
- `scripts/build-iphone-linux.py`：新增 `--trust-media`（复用 `--audit-crypto source` 与 `ROTHKO_WAKE_TRACE=1` 仅记录 `K70PAN` 格式串，不含睡眠），校验 `_native_owner_root_accepted_checkpoint` 符号。
- `scripts/entry/fileset_volume.py`、`lab_sign.py`、`boot_trace.py`、`stage_verified.py`：增加 `F43` / `--f43` 打包与解码支持。

构建与校验：
- 原生 `arm64e` 内核（`F43b`：`23,826,200` 字节）与 `24B156` 严格预链接（`93,519,872` 字节）均为 **0 未解析引用、0 存根**。
- `boot_b` 头为 `k70u.uefi=966c370:f43`，AVB 经 `openssl` + `avbtool.py verify_image` 验证通过（`49,807,360` 字节，`boot.pem` 同一公钥）。仅刷写 `boot_b`，未改动 LK、A 槽、GPT、`unixnu` 或策略包；手机自动回退 Android A（`Enforcing`）。构建云机已删除。

### F43 首轮真机结果（`rootvnode == oldroot` 误判测试）
- `BIND owner=1 readonly=1 mount_device=0x1000008`
- `POLICY selected_device=0x1000008 trust=1 apple_autherr=80`
- `AUTH apfs_errno=80 owner_authorized=1 rootdev=0x1000008`
- `ACCEPT rootdev=0x1000008`
- `K70PAN: rothko: unexpected SystemOS mount @%s:%d`（证实 `mount()` 和 `vnode_lookup("/")` 本身均成功，误判源于未实测前把 `0007` 的 `rootvnode == top` 改成了 `rootvnode == oldroot`）。

### F43b

修正后真机记录为 12,561 字节的 `pmsg`，启动后 242 秒回退 Android A。
- `HS-G1`：`PRE=0x55`、`PMC=0x1`、`32241` 块 `1,200,646` us（`104.89 MiB/s`），策略认证 `175,434` us。
- 根卷接受：`ROOT rootdev=0x1000007`、`BIND owner=1 readonly=1 mount_device=0x1000007`、`POLICY selected_device=0x1000007 trust=1 apple_autherr=80`、`AUTH apfs_errno=80 owner_authorized=1 rootdev=0x1000007`、`ACCEPT rootdev=0x1000007`。
- `SystemOS` 联合挂载：`SYSVAL=0x7b`（`MNT_RDONLY|MNT_UNION`、`vnode_mountedhere(oldroot)==mp`、`top!=oldroot`、`selected==actual==0x1000008`、`apfs`、`rootvnode==top` 全为 1），`SYSFLG=0x14809021`，`SYS_MOUNT_OK: /dev/disk5s1`，`DYLD_FLAGS_8`。
- `launchd` 与 `dyld` 执行：`INIT index=0 errno=2` → `CLEAN status=0 shadow=1 current_init=0` → `ENTRY entry=0x1012ad9f0 stack=0x16ec77000` → `SWITCH new_pid=1 old_shadow=1 new_shadow=0` → `INIT index=1 errno=0`。
- **前 32 个 `FAULT` 及 `FAULT #128`（栈页）全部返回 `result=0`**；无 `BREAK`、`FAIL`、`REASON` 或 `K70PAN`。
- 前 128 个 `CALL` 均有 `RETURN`，观察到 `463/339/153/92/197/73` 循环。首次 `463` 返回 `ENOENT(2)` 后成功。最后一对为 `CALL #128` / `RETURN`，系统调用 `153`（`pread`）返回 0 错误码。
- `SYS512` 和 `SYS02K` 分别表示 SystemOS 成功完成第 512 和第 2,048 次读请求。每次请求可包含多个块。计数器不区分文件，不能由此推断 81 个分卷都已映射。

后续需缩小 #128 到 #512 的采样空档，核对分卷读取、共享区域映射结果、退出原因和复位来源。242 秒包括回退过程，尚无看门狗超时证据。已导出 [Data 种子](#首次安装的-data-输入)，仍需验证可写 `/private/var`、服务依赖和 `launchd` 主循环。

### 构建基线整理

[9b009c8](https://github.com/ikun514/K70U-UniXNU-Port/commit/9b009c81644b5ebf4503e2c49729b5a8e42ee5ab) 将主线只读传输迁至 [RothkoRamMedia/Ufs](../drivers/RothkoRamMedia/Ufs/)。[构建脚本](../scripts/entry/stage_verified.py)一次选择模式，生成 `UfsConfig.h` 和签名模式所需的 `UfsAnchor.h`。原始 AppOS 单卷构建继续使用父目录的驱动。F43b 复用 [F42 构建输入](#f42-复现和交接)，内核选项改为 `--trust-media "$ANCHOR" --audit-crypto source`，离线打包使用 `--f43`。

主机对比以 b441caf 为参照。用相同测试锚点分别生成 F35–F43 的构建目录，以 Zig 的 C++ 预处理器和相同的空 SDK 头对比每个模式下的引擎、介质、运行时与日志源码，忽略空行与行首尾空白，36 组均一致。签名模式的三个 VerifiedRoot 文件也一致。配置解析应用 110 个补丁，AppOS 回调、HS-G1、只读审计和本地双卷策略回放通过。用既有 F43b 文件集离线打包得到 49,790,976 字节的未签名主体。此次检查未重新编译 arm64e 内核或上机。

### F44 启动输入核对

运行 `python scripts/entry/var_input.py DITING OS.dmg first-var.tar.gz --inspect`，只读核对[首次安装的 Data 输入](#首次安装的-data-输入)与 24B156 的 `/System/Library/xpc/launchd.plist`。不解包、不读取手机用户目录。

- 246 项种子中，`db/com.apple.xpc.launchd/config` 和 `log/com.apple.xpc.launchd` 均为 0:0、0755，`run` 为 0:1、0775，`tmp` 为 0:0、1777。相对上游 `make-data-seed.py` 还需补齐 `keybags`、`mobile/tmp` 和 `containers/{Bundle,Data/System,Shared/SystemGroup,Temp}`。
- `LaunchDaemons` 含 733 项。抽查的 `logd`、`notifyd`、`configd`、`securityd`、`mobile.keybagd`、`watchdogd`、`backboardd`、`SpringBoard` 都能定位到常规文件。其中 `logd`、`mobile.keybagd`、`backboardd`、`SpringBoard` 设置了 `RunAtLoad`。静态检查无法确认作业加载、凭据可用性或进程存活。

### F44 真机结果

- 内核源码 `83823b3`，打包与解码 `c3c5be6`，产物 `K70U-F44/boot.lab.bin`，镜像头 `k70u.uefi=966c370:f44`。Linux 复用工具链和 Clang 缓存，浅克隆 core `988d8aff`。沿用 `--trust-media "$ANCHOR" --audit-crypto source`、HS-G1 和机内 16,128 MiB 偏移的策略包。未传输策略或更改 AUTH。
- 原生内核 23,834,480 字节，严格预链接 93,519,872 字节，0 未解析引用、0 存根。离线主体 49,795,072 字节，AVB 覆盖 49,811,456 字节。签名留在本机，核对完整父链的 boot 公钥，`avbtool verify_image` 校验签名和摘要。仅刷 `boot_b`，通过硬件 fastboot 切换 B，重进引导程序确认 A 可用、B 剩余 6 次。
- `python scripts/entry/service_inventory.py CORE FILESET --compare-storage ORIGINAL_KC` 确认四种存储对象的大小与 24B156 一致。文件集含 IOCryptoAcceleratorFamily，未见直接声明 IOAESAccelerator 的 personality。SoftwareAES 没有列出此 iOS 配置。是否有子类发布服务需运行时证据。
- 用 `python scripts/entry/boot_trace.py PMSG` 解码。密集记录前 2,048 次 PID 1 系统调用和前 512 次缺页，随后稀疏采样，`LAST` 单独保存后续最新的系统调用进出状态。`CACHE` 标识 PID 1 按实际 vnode 文件名发出的定位读取，序号 0 是主缓存。正字节数只能证明读到数据。另记 `REGION` 及系统调用 536 的结果以核对共享区域映射。

实机回读镜像头匹配。B 启动后 237 秒 ADB 恢复，253 秒 Android A 完成启动，SELinux Enforcing。pmsg 共 27,002 字节，只有一个 F44 起始标记。

- HS-G1 读 32,241 块用时 1,201,268 µs（104.84 MiB/s），认证 175,432 µs。只读绑定 `0x1000008`，`trust=1`、`apple_autherr=80`、`owner_authorized=1`、`ACCEPT`。动态解析 `SYS_MOUNT_OK: /dev/disk1s1`、`DYLD_FLAGS_8`，`INIT index=1 errno=0`。
- `FAULT #1..199` 全部成功。前 128 对调用都有返回。19 条 `CACHE` 包括主缓存两次和 `.01` 至 `.17` 各一次。第 128 次 `pread(153)` 读取 `.17` 的 16,384 字节，错误码 0。未观察到 `.18` 至 `.81`、`REGION`、`LOOKUP`、`BREAK`、`FAIL`、`REASON` 或 `K70PAN`。
- 第 512、1,024、2,048 次 SystemOS 读完成时分别在 #45、#69、#117，时间戳为 26,282,859、31,366,000、41,570,517 µs。未达到 SYS04K、SYS08K、SYS32K。奇数分卷的 `fcntl` 至下个 `mmap` 入口间隔约 2.5 秒，偶数分卷约 6 毫秒。
- 最后一条为 `CALL #129 syscall=92 faults=199 us=43147982`，即 `fcntl` 入口。未见返回。时间戳是内核时钟读数。Android `ro.boot.bootreason=reboot`、`sys.boot.reason=bootloader`，不能据此判定看门狗超时。下轮区分具体 fcntl 命令、逐块校验耗时与读请求大小。

### F44b 真机结果

源码 `091c368`，构建顺序检查 `24f0fbb`。产物 `K70U-F44b/boot.lab.bin` 与 F44 共用 `966c370:f44` 镜像头，以 `WDT`、`SYSIO`、`SIGDONE` 区分。复用 F44 的源代码加密实现、所有者信任、HS-G1 和原机策略。增量编译内核 23,836,376 字节，严格预链接 93,519,872 字节，0 未解析引用、0 存根。AVB 验签覆盖 49,811,456 字节。仅刷 `boot_b`，正常切 B 后确认 A 可用，B 剩余 6 次。

- 设备树 `watchdog@1c00b000` 兼容 mt6589-wdt。同版 Android 模块与 [Linux mtk_wdt_ping](https://github.com/torvalds/linux/blob/master/drivers/watchdog/mtk_wdt.c) 的重载操作一致。只在已启用、读到新编号分卷的 16 KiB 头部、距首卷不超过 120 秒时续期。未修改模式或时长。实测 `mode=125 length=51200`，共 81 次重载，首末时间戳 23,043,340 和 129,329,675 µs。原 F44 停点与看门狗期限相符，未读到能独立确定复位来源的记录。
- HS-G1 策略读取 104.86 MiB/s，认证 175,379 µs，`ACCEPT`、`SYS_MOUNT_OK: /dev/disk4s1`、`DYLD_FLAGS_8`、`INIT index=1 errno=0`。第 129 次调用为 `fcntl` 命令 97，约 2.50 秒后登记成功。主缓存和 81 个编号分卷都有读取，82 次 `SIGDONE` 全为 0。末卷在 #513 完成登记，#520 进入系统调用 536，`REGION files=83 mappings=105 result=0` 且返回错误码 0。达到 SYS04K、SYS08K，最后一组 SYSIO 为 14,848 个请求、1,467,595 块，未达到 SYS16K 或 SYS32K。
- 646 次系统调用都有返回。#641 `objc_bp_assist_cfg_np` 返回 5，随后 #642 至 #646 均成功。#646 为 `mprotect(74)`，入口时已发生 1,173 次缺页。普通采样中的 513 条 RESULT 全部为 0。独立的失败标记为 `FAIL pc=0x18b84f170 result=1 far=0x541f9201370`，随后 `REASON status=11 namespace=2 reason=11`、`CLEAN status=11 shadow=0 current_init=1`。无 BREAK 或 K70PAN。唯一的 var-other 查询在 CLEAN 之后，不能据此把信号 11 归因于 Data。
- pmsg 105,375 字节。B 启动后 565 秒 ADB 恢复，580 秒 Android A 启动完成，SELinux Enforcing。Android 复位字段仍为 reboot 和 bootloader。后续要解析共享区域实际滑移和故障指令，再判断可写 Data 对启动的影响。

### F44c 内存盘构建与判据

- 本机运行 `python scripts/entry/var_input.py DITING OS.dmg first-var.tar.gz --inspect --layout LAYOUT`。仅从本地导出 22 个固定启动目录的数字属主和权限。打包器核对清单，补齐 9 个目录（含父目录），将 31 条记录写入 `/chosen/rothko-var`。核对 ADT 其余属性未变，长度 16,072 字节。清单、种子和私钥均留在本机。
- Linux 环境使用 [apfsprogs b9c4cb4](https://github.com/linux-apfs/apfsprogs/tree/b9c4cb404f88ffab6c4f260bbab29a8fb4784907) 的 `mkapfs`、`apfsck`（分别在对应子目录运行 make 并加入 PATH）。原构建参数 `--trust-media "$ANCHOR" --audit-crypto source` 增加 `--ram-var`，生成全新 32 MiB 区分大小写的空 APFS 卷，检查后只编入非零页。离线打包使用 `--f44 --ram-var LAYOUT`。未启用该选项的内核不创建内存盘。
- SystemOS 校验完成后检查 md0 空闲、专属内存范围、APFS 设备号和挂载标志。只对该临时卷建目录，从已挂载的只读系统复制 DarwinDirectory 的 43,016 字节记录文件。重启即丢弃。没有持久化、设置向导修改或任何 UFS 写入。该最小输入不包含预装资源、完整用户偏好和时区链接。
- `RAMVAR` 阶段 1 至 5 对应清单与设备占用、内存分配、md0 范围、挂载、设备和可写标志检查。6 是目录创建，7 是文件复制，8 且 errno 为 0、目录数 31 表示上述操作全部完成。若缺失标记，不能推断挂载成功。

### F44c 真机结果

`204bb98`，`K70U-F44c/boot.lab.bin`，固件 `966c370:f44`。原生 23,935,992 字节，严格预链接 93,519,872 字节，0 未解析引用、0 存根。确认空卷 UUID 进入文件集，AVB 校验覆盖 49,778,688 字节。保持既有 AUTH、原机策略与 HS-G1，仅刷 `boot_b`，正常切槽。566 秒 ADB 恢复，578 秒 Android A 启动完成，SELinux Enforcing。pmsg 共 105,778 字节。

- 策略 104.84 MiB/s，认证 175,312 µs，`ACCEPT`、`SYS_MOUNT_OK: /dev/disk3s1`、`DYLD_FLAGS_8`。两个启动阶段的 var 查询后记录 `RAMVAR stage=4 error=2 dirs=0`。md0 的内存范围和设备号已核对，挂载阶段返回 ENOENT，尚无可写 Data 的证据。
- `INIT index=1 errno=0`，81/81，`SYS08K`、`SLIDE slide=0x90e0000`、`REGION files=83 mappings=105 result=0`。最后一组 SYSIO 为 15,360 个请求、1,500,182 块。648 对系统调用，末次 `mprotect` 成功。随后 `FAIL pc=0x1894fb170 result=1 far=0x541f6ead370`，`esr=0x92000004`，`REASON status=11 namespace=2 reason=11`，没有 BREAK 或 K70PAN。
- 从 PC 减去实测滑移量得到 `0x18041b170`。在 24B156 缓存主表和 .01 中定位到 `/usr/lib/libobjc.A.dylib`，该处从 x19 指向的地址读数据。返回位置对应 `0x18041b4a4`，调用前对类指针取位 3 至 42。F44b 由动态配置区及缓存表位置推得滑移量 `0x0b434000`，得到相同 PC。两轮 FAR 减去各自滑移量也相同。原生内核 `gT0Sz=gT1Sz=26`，用户和内核均为 38 位。下一轮验证用户地址宽度与 4 KiB 页表层级，保持内核地址几何和信任策略。

### F44d 真机结果

内核源码 `8a468a1`，产物 `K70U-F44d/boot.lab.bin`，固件 `966c370:f44`。复用工具链、`--trust-media`、`--audit-crypto source`、`--ram-var` 及机内策略。原生内核 23,937,744 字节，严格预链接 93,536,256 字节，0 未解析引用、0 存根。AVB 验签覆盖 49,782,784 字节。仅刷 `boot_b` 并正常切 B，确认 A 可用、B 剩余 6 次。239 秒 ADB 恢复，254 秒 Android A 启动完成，SELinux Enforcing。完整回读匹配，pmsg 共 2,954 字节。

- 主机检查原生内核 `gT0Sz=21`、`gT1Sz=26`，用户与内核地址宽度函数依次返回 43、38。未到达首卷读取，缺少 `VMABI` 实机读数。
- HS-G1 策略读取 105.13 MiB/s，认证 175,670 µs。只读绑定、`ACCEPT`、`SYS_MOUNT_OK: /dev/disk3s1`、`DYLD_FLAGS_8`。挂载点、md0 块设备身份及记录文件查询均成功，`VARPATH 0/0/0`。随后 `RAMVAR stage=4 error=2 dirs=0`，需定位挂载内部的 ENOENT。
- 和 F44c 相同，首个候选 `INIT index=0 errno=2` 后有影子进程清理、`ENTRY` 和 `SWITCH new_pid=1 old_shadow=1 new_shadow=0`。随后出现 `K70PAN`，仅保留带 PC、LR 和保存状态的格式串。未到 `INIT index=1`，无 CALL、FAULT、REASON、BREAK 或 FAIL。本轮早于 F44b/c 的 libobjc 故障，尚不能判定用户地址调整的效果。Android 复位字段为 reboot 和 bootloader。

### F44e 真机结果

内核源码 `9723e62`，产物 `K70U-F44e/boot.lab.bin`，固件 `966c370:f44`。保留 F44d 构建参数、HS-G1、上游所有者信任及机内策略。原生内核 23,938,616 字节，严格预链接 93,536,256 字节，0 未解析引用、0 存根。AVB 校验覆盖 49,786,880 字节。仅刷 `boot_b`，正常切槽，A 可用、B 余 6 次。237 秒 ADB 恢复，253 秒 Android A 完成启动，SELinux Enforcing。pmsg 共 5,248 字节。

- 策略读取 105.12 MiB/s，认证 176,487 µs。`ACCEPT`、`SYS_MOUNT_OK: /dev/disk3s1`、`DYLD_FLAGS_8`。首次实测 `VMSTART user_bits=43 kernel_bits=38 tg0=0`。
- 用独立的 32 MiB RAM 块设备取代 md0，保留原空卷及本机目录输入。只在只读联合挂载核对后发布。`VARVOL attempt=0 observed=15 matches=1` 表示唯一卷的 UUID、提供者、可写属性和 BSD 节点都通过检查。`VARPATH 0/0/0`、`VARMNT error=0 flags=24`、`VRWR01`、`RAMVAR stage=8 error=0 dirs=31`。挂载后核对了卷设备、APFS、可写、nosuid 和 nodev，完成 31 个目录和 43,016 字节记录文件的写入。重启即丢弃。67 个 LOOKUP 都在初始设置期间，不能用于推断用户服务的文件需求。
- `ENTRY` 和 `SWITCH` 后出现 `KSTATE`，随后 `K70PAN`。ESR 为 `0x72000002`。按文件集中 com.apple.kernel 的 `__TEXT_EXEC` 段内偏移 0x5c464 对照同次原生内核和指令，PC 位于 `ipc_kobject_disable_locked+0x38`，为数据指针认证异常。未见第二个 INIT、用户缺页或系统调用。F44d 只有格式串，两轮在同一阶段停止。下一轮核对用户地址宽度配置的生效时机，保持认证检查完整。

### F44f 真机结果

内核源码 `9197763`，产物 `K70U-F44f/boot.lab.bin`，固件 `966c370:f44`。沿用 F44e 的所有者信任、机内策略、HS-G1 及 RAM Data。仅将最终用户地址宽度的设置提前到撤下启动页表时，用户表安装时校验宽度。未改动 IPC 或指针认证。原生内核 23,938,624 字节，严格预链接 93,536,256 字节，0 未解析引用、0 存根。AVB 校验覆盖 49,786,880 字节。仅刷 `boot_b` 并正常切槽，A 可用、B 余 6 次。566 秒 ADB 恢复，578 秒 Android A 启动完成，SELinux Enforcing。pmsg 共 159,546 字节。

- 策略读取 105.01 MiB/s，认证 175,577 µs。`ACCEPT`、`SYS_MOUNT_OK: /dev/disk5s1`、`DYLD_FLAGS_8`。VMSTART 和 VMABI 均为 43/38/0。唯一 RAM 卷通过检查，`VARMNT error=0 flags=24`、`VRWR01`、`RAMVAR stage=8 error=0 dirs=31`。
- `SWITCH` 后达到 `INIT index=1 errno=0`，81 个编号分卷全部有正字节读取，82 次签名登记均成功。#520 系统调用 536 和 `REGION files=83 mappings=105 result=0` 均成功。514 个缺页结果样本全为 0，未见 BREAK、FAIL、REASON 或 K70PAN。SYS16K 在 #662，SYS32K 在 #1366，时间戳分别为 144,241,756 和 151,226,279 µs。
- 按 24B156 的 `bsd/kern/syscalls.master` 核对，PID 1 的 `kevent_id(375)` 有 26 次成功返回，与 `posix_spawn(244)` 交替出现，包括 #1139/1141、#1157/1159、#1176/1178、#1343/1345。14 次派生中 13 次成功，#920 返回 ENOENT。由此确认已进入事件循环，服务是否就绪及持续运行有待核对。启动设置后记录 45 次 var-other、3 次 var-log、2 次 var-run、9 次 libexec 和 2 次 LaunchDaemons 查询，已达查询采样上限。
- 1,366 次 CALL，1,314 次直接 RETURN，另有 32 条 RESUME 样本。末次 #1366 为 `workq_kernreturn(368)`，入口时已发生 2,504 次缺页。此类调用可以通过 continuation 恢复，不能把缺少直接返回的 52 个调用判为阻塞。此后仍有 SystemOS 读进度。末次缓存头续期在 129,401,238 µs，Android 复位字段为 reboot 和 bootloader，尚无独立的超时证据。下轮区分派生目标、子进程退出及后续事件。

### F44g 真机结果

内核源码 `33a30e0`，产物 `K70U-F44g/boot.lab.bin`，固件 `966c370:f44`。原生内核 23,939,400 字节，严格预链接 93,536,256 字节，0 未解析引用、0 存根。AVB 覆盖 49,786,880 字节。沿用 HS-G1、16128 MiB 处的原策略及所有者信任。仅刷 `boot_b`，正常切 B 后确认 A 可用、B 余 6 次。566 秒 ADB 恢复，581 秒 Android A 启动完成，SELinux Enforcing。pmsg 共 162,152 字节。

- 策略读取 104.90 MiB/s，认证 175,036 µs。`ACCEPT`、`SYS_MOUNT_OK: /dev/disk5s1`、`DYLD_FLAGS_8`，VMSTART 和 VMABI 均为 43/38/0。RAMVAR 8/0/31、81/81、REGION 83/105/0、SYS32K。末次 #1367 为 `workq_kernreturn`，入参记录时累计 2,534 次缺页，后续仍有 SystemOS 读取。未见 REASON、FAIL、BREAK 或 K70PAN。
- 14 次 `posix_spawn` 中 13 次成功。第五次 #921 返回 ENOENT，其间有 PID 6 的退出请求。13 条非影子进程的 CHILD 中 PID 6、9 的原始状态为 1，其余 11 条为 0，命名空间均为 0。成功派生不等于服务就绪。25 次直接返回的 `kevent_id` 均为 0 个事件。事件循环活动的依据是重复的事件注册、工作队列调用及进程派生和退出，无法由直接返回值证明有事件交付。末卷之后只允许由正事件数触发的 45 秒内最多 3 次续期，实测未触发。
- `python scripts/entry/var_input.py DITING OS.dmg first-var.tar.gz --inspect --spawns PMSG` 使用本机 733 项服务目录，按程序路径的 FNV-1a 编号找候选。未记录 SPAWN。源码确认 `exec_activate_image` 在外层清理前已释放路径。需提前采样。静态核对 backboardd、SpringBoard、runningboardd 均在目录中且为 RunAtLoad，OS 可执行文件存在。文件集有 IOHIDFamily、IOMobileGraphicsFamily 和 IOCryptoAcceleratorFamily，尚待检查实际发布情况。

### F44h 真机结果

内核源码 `157f911`，产物 `K70U-F44h/boot.lab.bin`，固件 `966c370:f44`。原生内核 23,940,192 字节，严格预链接 93,536,256 字节，0 未解析引用、0 存根。AVB 覆盖 49,786,880 字节。复用 HS-G1、机内策略和所有者信任。仅刷 `boot_b`，正常切槽并确认 A 可用、B 余 6 次。645 秒 ADB 恢复，657 秒 Android A 启动完成，SELinux Enforcing。pmsg 共 194,705 字节。

- 策略读取 104.95 MiB/s，认证 176,468 µs。`ACCEPT`、`SYS_MOUNT_OK: /dev/disk3s1`、`DYLD_FLAGS_8`，VMSTART 和 VMABI 均为 43/38/0。RAMVAR 8/0/31、81/81、82 次 SIGDONE 成功、REGION 83/105/0、SYS32K。517 个缺页样本均为 0。
- 将路径标识采样提前至 exec_save_path 成功之后。SPAWN 表示非 exec 替换的程序激活结果，含其他父进程的尝试。共 24 次，其中两次 ENOENT。PID 1 发出 23 次 posix_spawn，22 次成功，#928 返回 2。31 次 kevent_id 直接返回均为 0 个事件。#844 和 #1440 成功派生后各续期一次，共用 F44g 的时间与次数上限。
- 除 733 项服务目录外，以相同算法比对本机 OS 的程序目录和启动程序中的绝对路径字面量。PID 6 和 9 的候选分别为 `/usr/libexec/HorizonSetup` 和 `/usr/local/bin/snapshottool`，OS 中未找到。编号可能碰撞。PID 12、13、15 匹配 keybagd、usermanagerd、xpcroleaccountd，均有原始状态 0 的退出请求。PID 22、23 匹配 sysstatuscheck、prng_seedctl，原始退出状态分别为 256 和 3328。没有证据证明凭据服务已就绪或图形服务已运行。
- #740 和 #1163 的 IOService 查询均见 IOSurfaceRoot、IOCPU 和 IOMedia。其他 13 个类别没有有效的查询结果，不能据此认定缺失。`CPUS requested=0 secondaries=0 timers=1`，只观察到 CPU 0 计时器活动。
- #1826 `mprotect` 成功返回后出现 `K70PAN`，格式为 `memorystatus: all %s victims exhausted`。对照 kern_memorystatus.c，候选耗尽且清理缓存和内核分配区后系统状态仍不健康，具体原因参数未知。无 PID 1 REASON、BREAK 或 FAIL。当前 ADT 未指定窗口大小，DarwinBoot 默认使用 256 MiB。下一轮仅调整常规内存分配请求，保持现有内存保护与保留区。

### F44i 真机结果

复用 `157f911` 严格文件集，打包 `90dc0a4`，产物 `K70U-F44i/boot.lab.bin`，固件 `966c370:f44`。在 `--f44 --ram-var LAYOUT` 基础上增加 `--window-mib 384`。设备树从 16,072 增至 16,116 字节，仅增加 /chosen 下的 darwinboot-memory-size。由 DarwinBoot 在当次 UEFI 常规内存中申请连续空间。无固定基址、高地址范围扩展或保留区更改。保持 0 未解析引用、0 存根，AVB 覆盖 49,786,880 字节。仅刷 `boot_b` 并正常切槽，A 可用、B 余 6 次。596 秒 ADB 恢复，612 秒 Android A 完成启动，SELinux Enforcing。pmsg 共 210,169 字节。

- HS-G1 104.89 MiB/s，认证 176,471 µs。机内策略与所有者信任不变。`ACCEPT`、`SYS_MOUNT_OK: /dev/disk3s1`、`DYLD_FLAGS_8`，VMSTART 和 VMABI 均为 43/38/0。RAMVAR 8/0/31、81/81、REGION 83/105/0，达到 SYS16K，未见 SYS32K。两次服务采样结果同 F44h，计时器掩码 1。
- 24 条程序激活记录中 22 次成功。PID 1 的 23 次派生中 #920 返回 ENOENT，其余成功。失败的两项激活与 F44h 相同。本机 `var_input.py --inspect --spawns PMSG` 自 `857a512` 起也读取 launchd 的 XML 字符串和 MSUEarlyBootTask 的固定字符串，能关联这两轮的所有激活标识。两者未阻止后续程序执行。
- 没有复现内存恐慌。44 次直接 kevent_id 返回均为 0 个事件。末次 `LAST #2856 syscall=328 return error=0`，即 `__pthread_kill`，随后 `REASON status=6 namespace=2 reason=6`、`CLEAN status=6 shadow=0 current_init=1`。未见 BREAK、FAIL、K70PAN。还需定位终止线程的用户栈和 #2048 之后的错误。此次未独立测量内核可用内存大小。

### F44j 真机结果

内核源码 `ba1e3c2`，产物 `K70U-F44j/boot.lab.bin`，固件 `966c370:f44`。原生内核 23,939,488 字节，严格预链接 93,536,256 字节，0 未解析引用、0 存根，AVB 覆盖 49,790,976 字节。仅刷 `boot_b`，正常切槽后确认 A 可用，B 余 6 次。596 秒 ADB 恢复，612 秒 Android A 启动完成，SELinux Enforcing。pmsg 共 265,628 字节，只有一项 UFSIN!。厂商环中匹配本次压缩长度 49,767,257 的记录有三条。无法据此确定执行过几次 XNU 或哪一次留下日志。

- 保持原策略和所有者信任。HS-G1 105.00 MiB/s，认证 176,484 µs。`ACCEPT`、`SYS_MOUNT_OK: /dev/disk5s1`、`DYLD_FLAGS_8`、RAMVAR 8/0/31、81/81、82 次 SIGDONE 成功、REGION 83/105/0、SYS16K。519 个缺页样本全为 0。实测 max_mem 为 402,653,184 字节，#2858 时可用页计数 33,473。
- 24 条程序激活、22 次 PID 1 派生成功，#925 返回 ENOENT。40 次直接 kevent_id 返回均为 0 个事件。服务快照同 F44h。sysstatuscheck 和 prng_seedctl 的启动项未显式要求 RequireSuccess，后续 launchd_cache_loader 和 init_exclavekit 均成功退出。
- #2854 `__sysctl` 返回 ENOENT。#2858 `__pthread_kill` 返回 0，随后 REASON 6/2/6、CLEAN 6/0/1。未见 BREAK、FAIL、K70PAN。用主程序头和共享区域滑移核对 24 帧回溯，launchd +0x24f68 的前一条调用为 os_lockdown_mode_enabled。libsystem_darwin +0x52c0 前的失败分支对应 `security.mac.lockdown_mode_state_public`。24B156 原版有该只读整数接口，当前内核只有内部状态项。F44i 和 F44j 连续两轮在信号 6 终止。下一轮需保留调用者资格检查并返回内核实际状态，不更改策略。

### F44k 真机结果

源码 `972fe41`，含 `5906517` 的只读状态接口。产物 `K70U-F44k/boot.lab.bin`，固件 `966c370:f44`，原生 23,940,928 字节，严格预链接 93,536,256 字节，0 未解析引用、0 存根，AVB 覆盖 49,790,976 字节。复用 384 MiB、RAM Data、HS-G1、上游所有者信任与原机策略。仅刷 `boot_b` 并正常切槽，A 可用，B 余 6 次。633 秒 ADB 恢复，648 秒 Android A 启动完成，SELinux Enforcing。只读检查 A 成功、B 剩余次数和优先级均为 0。

- 104.87 MiB/s，认证 175,878 µs。`ACCEPT`、`SYS_MOUNT_OK: /dev/disk5s1`、`DYLD_FLAGS_8`、RAMVAR 8/0/31、81/81、82 次 SIGDONE 成功、REGION 83/105/0、SYS32K，521 个缺页样本均成功。未见 BREAK、FAIL、REASON、K70PAN。
- 只读接口检查平台程序或相应 entitlement，返回内核 getter 的真实状态。此前的 SIGABRT 消失。129 条 kevent_id 中 #5778、#6326、#6343、#6384 各返回一个事件。106 次激活中 104 次成功。按本机 24B156 服务目录匹配，PID 29 对应 SpringBoard，另有 81 次 xpcproxy。路径标识可能碰撞，尚不证明服务就绪或界面可见。4 次服务快照仍只确认 IOSurfaceRoot、IOCPU 和 IOMedia。
- 首试 `--fast-reset`。同版 mtk_wdt.ko 的 restart 走独立 SWRST。FDT 的 57 个固定保留区无明确可用的专属页，未借用 NONRST、pstore 空洞或其他固件内存。按 [AOSP bootloader_control](https://android.googlesource.com/platform/bootable/recovery/+/refs/tags/android-10.0.0_r25/bootloader_message/include/bootloader_message/bootloader_message.h) 只读校验槽位，实测首轮 B 余 5 次，优先级 A/B 为 6/7。厂商环中匹配压缩长度的记录有三条。
- pmsg 356,867 字节，一次 UFSIN。#8192 sendto 返回 55。首 356,421 字节与其后的 16 字节校验行一致，但再后仍有 430 字节，含 #9216 workq_kernreturn 和 #9217 续期。LAST 停在 #8192，不能当成末次调用。校验行未位于末尾，不能满足快速重试条件。本轮未加速。需排除计算校验时强制写入和续期并发，单独验证硬件复位。

### F44l 真机结果

源码 `f8a074f`，产物 `K70U-F44l/boot.lab.bin`，原生 23,941,064 字节，严格预链接 93,536,256 字节，0 未解析引用、0 存根，AVB 覆盖 49,790,976 字节。沿用 F44k 固件、内存、RAM Data、HS-G1、机内策略和所有者信任。仅刷 `boot_b` 并正常切槽，A 可用，B 余 6 次。298 秒 ADB 恢复，311 秒 Android A 完成启动，SELinux Enforcing。只读复核 A 成功，B 剩余次数和优先级均为 0。

- 策略读取 104.95 MiB/s，认证 176,544 µs。`ACCEPT`、`SYS_MOUNT_OK: /dev/disk3s1`、`DYLD_FLAGS_8`、RAMVAR 8/0/31、81/81、82 次 SIGDONE 成功、REGION 83/105/0、SYS32K、521 个缺页样本均成功。未见 BREAK、FAIL、REASON 或 K70PAN。
- 102 次激活中 100 次成功，包括 77 个 xpcproxy 候选及 PID 29 的 SpringBoard 候选。新增的映像替换记录只见 PID 7，尚未识别 backboardd。#5581、#6519、#6523 各返回一个事件。
- 冻结所有写入和续期后再校验。首轮 B 余 5 次。#8192 sendto 返回 55，内核时间 150,447,222 µs。pmsg 共 356,518 字节，UFSIN 仅一次，`RESET remaining=5 crc=ok trailing=0`。首轮日志完整保留，校验行只能证明已准备复位。
- 厂商环中 7 至 0 的计数依次递减，6、4、2 后各有一次与本轮压缩长度一致的加载记录。按 RTC 秒级时间，6→5 为 177 秒，4→3 与 2→1 各 46 秒。总耗时比 F44k 减少 337 秒。未确认 SWRST 在一秒内生效。真机 FDT 和 SoC 描述均为 PSCI 1.0，通道 SMC。下轮对照标准系统复位，继续核验完整性及耗时。

### F44m 真机结果

源码 `e8efc18`，产物 `K70U-F44m/boot.lab.bin`，固件 `966c370:f44`。原生 23,941,408 字节，严格预链接 93,536,256 字节，0 未解析引用、0 存根，AVB 覆盖 49,790,976 字节。与 F44l 使用相同的 384 MiB 请求、RAM Data、机内策略、所有者信任和 HS-G1。仅刷 `boot_b` 并正常切槽，确认 A 可用、B 余 6 次。280 秒 ADB 恢复，295 秒 Android A 完成启动，SELinux Enforcing。回读 A 成功，B 剩余次数及优先级均为 0。

- 104.88 MiB/s，认证 176,149 µs。`ACCEPT`、`SYS_MOUNT_OK: /dev/disk5s1`、`DYLD_FLAGS_8`、RAMVAR 8/0/31、81/81、82 次 SIGDONE 成功、REGION 83/105/0、SYS32K、521 个缺页样本均为 0。未见 BREAK、FAIL、REASON 或 K70PAN。
- 128 条 kevent_id 中 #5753、#6262、#6280、#6322 各交付一个事件。102 条激活记录中 100 次成功，包括 77 个 xpcproxy 候选。PID 29 成功激活的路径标识匹配 SpringBoard，此后同 PID、进程名 SpringBoard 的系统调用采样依次为 1、2、4、8、16、32、64、128。第 128 次为 madvise。此证据覆盖进程执行，尚不能确认 UI 主循环或首帧。采样前未见 backboardd。两项均有 RunAtLoad、KeepAlive 和 mobile 用户配置。3 次服务查询仍只确认 IOSurfaceRoot、IOCPU 和 IOMedia，仅 CPU 0 有计时器活动。
- [限时采样](linux-build.md#f44-限时采样) 在首轮 PID 1 #8192 fstat64 成功返回后冻结，时间戳 153,222,943 µs。该点是人为选择的结束条件。pmsg 356,628 字节，单一起点，`SLOT remaining=5`，`RESET remaining=5 crc=ok trailing=0`。只读取已有槽位状态，不借用空闲物理页或寄存器。未主动制造 panic，panic 路径仅做主机模拟。
- 将复位请求换为 PSCI SYSTEM_RESET。厂商环内 6→1 均有匹配本次压缩长度 49,769,419 的加载记录。按 RTC 秒级数据，6→5 为 154 秒，5→4、4→3、3→2、2→1 依次为 22、21、22、21 秒。没有 0 对应的同类 RTC 数据。后续间隔包含固件和 XNU 早期路径。判定通过即发出 SMC，尚不能用 RTC 验证复位信号的亚秒延迟。与 F44k 相比，Android A 完整回退缩短 353 秒。下一次深入测试应调整采样目标，观察 backboardd 和 SpringBoard 的运行及显示依赖。

### F44n 真机结果

源码 `54772fb`，镜像 `K70U-F44n/boot.lab.bin`，固件 `966c370:f44`。24B156 原生内核 23,942,800 字节，严格预链接 93,536,256 字节，0 未解析引用、0 存根，AVB 验证 49,795,072 字节。沿用 F44m 配置、机内 16128 MiB 偏移策略和 32 MiB 易失 Data，追加 [25 秒窗口](linux-build.md#f44n-进程与服务快照)。仅刷 `boot_b`，标准切槽，A 已成功、B 余 6 次。

- HS-G1 104.86 MiB/s，`ACCEPT`、`DYLD_FLAGS_8`、81/81 分卷正读取量、`SYS64K`，522 对抽样缺页均成功。PID 1 从 #4096 定时至 #13180，末次为 `workq_kernreturn` 入口。窗口按计划结束，未见 BREAK、FAIL、REASON 或 K70PAN。
- 第 2/7/12/17/22/25 秒分别看到 11/82/84/87/88/89 个进程。末次仍有 41 个 xpcproxy。路径标识与进程名交叉匹配。两位目标均未记录退出，调用计数仍在增加。

| 进程 | 累计 BSD 调用 | 首个枚举线程 | 第 25 秒快照 |
| --- | --- | --- | --- |
| SpringBoard PID 29 | 61 → 273 → 581 → 689 → 707 → 728 | 第 12 秒 workloop 同步等待，此后端口接收 | 6 线程中 5 等待，最近 workq_kernreturn 未见同步返回，最近非零 unlink 返回 1 |
| backboardd PID 65 | 第 17 秒起 203 → 1,212 → 1,425 | 第 17 秒 workloop 同步等待，此后端口接收 | 7 线程中 4 等待，最近 kevent_id 返回 0，最近非零 persona 返回 3 |

首个线程的提示不含端口对端。调用记录为进程级跨线程汇总，不能将最近一次错误认作停点。runningboardd 仍存活，早期 keybagd PID 12 退出状态为 0，后续 PID 50 仍在运行。未采到独立 WindowServer、mobileactivationd、applekeystored 或 securityd。启动目录中没有独立 WindowServer 项，按需服务缺少样本不能认定已退出。

10 次有效注册表遍历均看到 66 个提供者。32 项中仅 IOSurfaceRoot、IOCPU、IOMedia 匹配。IOAESAccelerator、AppleEffaceableStorage、IOCryptoAccelerator、IOHIDDevice、IOHIDEventService 已有类但没有匹配实例。IOMobileFramebuffer、IOFramebuffer、AGX、IOGPU、AppleMultitouchDevice、AppleKeyStore、AppleSEPManager 和 AppleSEPKeyStore 未见匹配。副核请求与运行计数均为 0，定时器掩码 1。尚无 UI 就绪或哪个服务导致等待的证据。

首轮保留 367,785 字节，单起点，`RESET remaining=5 crc=ok trailing=0`。6 次加载，首段 RTC 间隔 173 秒，后续可测间隔 21/22/21/22 秒（含固件）。298 秒 ADB 恢复，314 秒 Android A 启动完成，SELinux Enforcing。A 成功，B 优先级和次数均归零。下一步只在实际交接参数匹配时验证 N12 36 的 XNU 启动画面，独立核对移动帧缓冲服务。

### F44o 真机结果

源码 `07fab8f`，镜像 `K70U-F44o/boot.lab.bin`，固件 `966c370:f44`。F44n 基线上追加 [单帧显示检查](linux-build.md#f44o-单帧显示检查)。24B156 原生内核 23,960,504 字节，严格预链接 93,536,256 字节，0 未解析引用、0 存根，AVB 验证 49,795,072 字节。Android A 实时 FDT 确认 N12 36、保留区与显示寄存器范围。仅刷 `boot_b`，标准切槽，A 成功、B 余 6 次。

- `GOP` 为 1220 × 2712、行距 4992。`SCANOUT` 核对 32 位深度、启动参数及控制台物理基址均匹配。`FBMAP` 地址对齐，逐页核对通过。
- `PANEL ink=0 readback=0 pulse=0`。首次服务快照时显示寄存器映射或就绪检查失败，尚未写入启动图，未触发 DSI 提交。现场可能有短暂闪动，画面内容未确认。下一步拆分映射、DSI 模式与忙位、同步组和叠加层拒绝原因，保留写入前检查。
- HS-G1 104.89 MiB/s，`ACCEPT`、`DYLD_FLAGS_8`、81/81 分卷、`SYS64K`。窗口在第 25 秒 PID 1 #12890 到期。SpringBoard PID 29 累计 661 次，backboardd PID 65 累计 1,392 次，两者首个枚举线程均在等端口接收。末次匹配仍为 IOSurfaceRoot、IOCPU、IOMedia。
- 367,400 字节单起点，`RESET remaining=5 crc=ok trailing=0`。首段 RTC 173 秒，后续可测间隔 22/22/21/22 秒。298 秒 ADB 恢复，314 秒 Android A 启动完成，SELinux Enforcing。A 成功、B 次数与优先级归零。

#### 触控报文主机检查

Android A 当前绑定的模块为 `focaltech_touch_rothko`，驱动信息确认 10 个槽、坐标上限 121999 / 271199。本机核对该模块的读取和中断处理路径，发现多种上报格式。[离线解析器](../kits/rothko/FocalTechReport.h) 只接受其中类型 2 的完整读响应。其坐标以 1/16 像素表示，不能将 Android 的显示坐标单位直接用在报文上。尚未确认真机当前使用哪种格式和长度。

主机使用 `clang++ -std=c++17 kits/rothko/test_focaltech.cpp -o /tmp/ftcheck && /tmp/ftcheck`。合成样本覆盖 CRC、状态、截断、非目标类型、重复 ID、边缘坐标和 10 个触点。未接入启动镜像，未操作 SPI、供电或复位引脚。

### F44p 真机结果

源码 `b154061`，镜像 `K70U-F44p/boot.lab.bin`，固件 `966c370:f44`。24B156 原生内核 23,977,176 字节，严格预链接 93,536,256 字节，0 未解析引用、0 存根，AVB 验证 49,795,072 字节。保留 25 秒采样、单帧开关与全部写入前检查。仅刷 `boot_b`，正常切槽，A 成功、B 余 6 次。

- DSI0 命令模式，首次读忙位为 1。显示寄存器映射成功，等待 96,011 次轮询（13 MHz 计时上限 50 ms）后仍未就绪。未清忙位、未写图、未触发刷新。无法从此记录确定忙位成因。
- 同步组 0 各组模式均为 0。叠加单元 0 的图层掩码为 3，两个图层均为 1220 × 2712、格式 2。首层 `0xfd91f000` 行距 4992，次层 `0xfe612000` 行距 4880。另两个单元无启用图层。下一轮在发布卷前提前检查，严禁忙时强行提交。F44o、F44p 均尚未进入绘制。
- HS-G1 104.99 MiB/s，`ACCEPT`、`DYLD_FLAGS_8`、81/81、`SYS64K`。到期 PID 1 #13400，SpringBoard PID 29 累计 694 次，backboardd PID 65 累计 1,440 次。末次匹配仍为 IOSurfaceRoot、IOCPU、IOMedia。
- 368,942 字节单起点，`RESET remaining=5 crc=ok trailing=0`。首段 RTC 173 秒，后续可测间隔 21/22/21/22 秒。298 秒 ADB 恢复，314 秒 Android A 启动完成，SELinux Enforcing。A 成功、B 次数与优先级归零。

### F44q 真机结果

源码 `f2b4d79`，镜像 `K70U-F44q/boot.lab.bin`，固件 `966c370:f44`。24B156 原生内核 23,977,352 字节，严格预链接 93,536,256 字节，0 未解析引用、0 存根，AVB 验证 49,795,072 字节。保留 F44p 配置，增加卷发布前的检查，要求两个图层均匹配。仅刷 `boot_b`，正常切槽，A 成功、B 余 6 次。

| 检查时点 | 初始忙位 | 13 MHz 计数 | 轮询次数 | 最终忙位 | 绘制与提交 |
| --- | --- | --- | --- | --- | --- |
| 校验完成、发布卷之前 | 1 | 650,020 | 96,650 | 1 | 均未执行 |
| PID 1 #729 首次服务快照 | 1 | 650,019 | 96,716 | 1 | 均未执行 |

两次均为命令模式。控制台、组 0、单元 0 的两个全屏图层与 F44p 一致。两段约 50 ms 的采样均未看到空闲。两次采样之间没有连续观测。未写入启动图、清除忙位或触发 DSI。现场观察为闪一下后黑屏，闪动来源未确定。尚无可见的苹果启动图、用户态合成或触控响应证据。

- HS-G1 104.91 MiB/s，`ACCEPT`、`DYLD_FLAGS_8`、81/81、`SYS64K`。25 秒窗口在 PID 1 #13140 到期，末次 #478 返回 0。SpringBoard PID 29 累计 737 次 BSD 调用，4 线程中 2 等待。backboardd PID 65 累计 1,716 次，9 线程中 4 等待。两个首枚举线程均为可运行状态，不能据此判断服务准备完毕。末次仍仅匹配 IOSurfaceRoot、IOCPU、IOMedia，未观察到副核运行。
- 369,243 字节单起点，`RESET remaining=5 crc=ok trailing=0`。首段 RTC 175 秒，后续可测间隔 21/22/22/21 秒。301 秒 ADB 恢复，314 秒 Android A 启动完成，SELinux Enforcing。A 成功、B 次数与优先级归零。
- **三轮复盘点。** F44o、F44p、F44q 均未越过绘制前检查，暂停刷机。建议先比较 [b1720a](archive/rothko-lab-f01-f26.md#b1720a-刷新后的控制器状态) 的早期空闲状态和当前固件最后一次刷新至 XNU 接管之间的差异。现有证据无法区分交接时序、时钟或面板同步问题，不支持忙时强制提交。

### F44r 真机结果

复盘后首轮。源码 `0b9081a`，镜像 `K70U-F44r/boot.lab.bin`，固件 `966c370:f44`。原生内核 23,978,008 字节，严格预链接 93,536,256 字节，0 未解析引用、0 存根，AVB 验证 49,799,168 字节。核对两份 Mach-O 中的 28 次读取与内核数据区目标。只刷 `boot_b`，正常切槽，A 成功、B 余 6 次。

[采样定义与参考源码](linux-build.md#f44r-交接状态和命令触发)。物理入口（阶段 0）、卷发布前（阶段 1）、首次服务快照（阶段 2）的全部字段相同。下表均为十六进制。

| 寄存器组 | 三次共同值 |
| --- | --- |
| START / INTEN / INTSTA | 1 / 0 / 800a5014 |
| CON_CTRL / MODE_CTRL / TXRX | 0 / 0 / 0001023c |
| PSCTRL / CMDQ_SIZE / CMD_TYPE | 2c0504c4 / 8001 / 50000 |
| DBG6 / DBG7 / 再读 INTSTA | 01000008 / 1 / 800a5014 |
| OVL EN / SRC / RDMA0 / RDMA1 | 00e00001 / 3 / 1 / 1 |
| MMSYS0 CG0、CG1 / MMSYS1 CG0、CG1 / OVLSYS0 CG0 | 0、0 / 0、0 / 0 |
| SPM 显示 VCORE / DIS0 / DIS1 / OVL0 | e2f10012 / e2f12332 / e2f12332 / e2f12332 |
| DSI 侧同步组 0 EN / SOF / MOD | 0 / 0 / 8101 |

- CMD_MODE，外部 TE 使能。按厂商位定义，INTSTA 同时含忙、TE 就绪、帧完成、下溢和输入未完成位。共享的历史状态位不能确定各事件先后或证明本帧正在等 TE。两次约 50 ms 后忙位仍高。CON_CTRL 的 DSI_EN 为 0，F44r 在写帧前拒绝。两次 PANEL 均为 0/0/0。机主只看到闪动或黑屏。
- 当前 RELEASE 固件在 StopRefresh 中仅停止刷新。回到 Android 后，console 与 pmsg 均未找到固件刷屏日志。阶段 0 是 DarwinEnter 交给 XNU 的状态，不能代替固件最后一次 START 写入时的采样。下一步依据厂商 mtk_dsi_stop、mtk_dsi_enable 和 mtk_dsi_start 检验该使能位，保留路由、模式、TE、DSC 和 PHY。
- `ACCEPT`、`DYLD_FLAGS_8`、HS-G1 104.92 MiB/s、81/81、`SYS64K`。25 秒到期 PID 1 #13130，SpringBoard 671 次、backboardd 1,516 次。首轮 369,672 字节，单起点，CRC 正确、尾随 0。298 秒 ADB 恢复，314 秒 Android A 启动完成，SELinux Enforcing。A 成功、B 次数和优先级归零。

### F44s 真机结果

源码 `1caee39`，镜像 `K70U-F44s/boot.lab.bin`，固件 `966c370:f44`。原生 23,978,512 字节，严格预链接 93,536,256 字节，0 未解析引用、0 存根，AVB 验证 49,799,168 字节。只刷 `boot_b` 并正常切槽。A 成功，B 余 6 次。

- 物理入口和卷发布前的 DSI、时钟、OVL 状态复现 F44r。第一次通过双层检查，`START=0` 读回成功。向初值全零的 CON_CTRL 写入 DSI_EN，`DSIEN step=2`，立即回读和用户空间阶段均为 0。两次读数中 START 均为 0，INTSTA 仍为 0x800a5014，DBG6/7 仍为 0x01000008 / 1。没有写图或发送新帧。现场首段只见闪动或黑屏。
- 此次实验证明通用寄存器定义中的使能位未按预期读回。无法据此认定控制器关闭。下一轮去掉 CON 写入和通用使能位前提，限定实测交接特征，执行板级固件原有的同步组与 START 顺序。
- 25 秒到期 PID 1 #13015，SpringBoard 686 次、backboardd 1,379 次。HS-G1 104.92 MiB/s、`ACCEPT`、`DYLD_FLAGS_8`、81/81 和 `SYS64K`。首轮 370,933 字节，单起点，CRC 正确、尾随 0。298 秒 ADB 恢复，314 秒 Android A 启动完成，SELinux Enforcing。A 成功、B 次数和优先级归零。

### F44t 真机结果

源码 `c69641b`，镜像 `K70U-F44t/boot.lab.bin`，固件 `966c370:f44`。原生 23,978,304 字节，严格预链接 93,536,256 字节，0 未解析引用、0 存根，AVB 验证 49,799,168 字节。沿用 `--trust-media --audit-crypto source --ram-var --fast-reset --graphics-seconds 25 --boot-frame`、HS-G1 和机内策略包。仅刷 `boot_b`，正常切槽。

- **机主确认苹果图案持续可见。** 只提交一帧。主层和镜像层分别读回 51,849 个非黑像素。现场观察覆盖首轮的一段时间，未计时到复位。
- 从 XNU 物理入口到提交前、提交后和用户空间采样，`START=1 INTSTA=0x800a5014 CON=0 MODE_CTRL=0 TXRX=0x1023c`，两路 OVL RDMA 都为 1。物理入口是最接近交接的读数，未取得 UEFI 最后一次刷新时的直接日志。
- 卷发布前等待约 50 ms（96,192 次轮询）后，交接状态符合板级条件，`FRAMEPATH phase=1 firmware=1`。使能三个同步组后写 START 0→1。没有写 CON、清中断、切 TE 或调时钟和 PHY。`pulse=5` 未观察到新的 BUSY 边沿。后期 `ready=0` 时已用完单次提交机会。实测表明该路径不能仅凭 BUSY 高或 CON 读零拒绝刷新，尚不能解释该位一直为高的硬件原因。
- HS-G1 104.92 MiB/s、`ACCEPT`、`DYLD_FLAGS_8`、81/81 和 `SYS64K`。25 秒采样结束时 PID 1 #13223，SpringBoard（29）659 次、backboardd（65）1,140 次系统调用。匹配 IOSurfaceRoot、IOCPU、IOMedia，未匹配移动帧缓冲、AGX 或 HID。下一步核对 24B156 的帧缓冲服务和真实换帧请求。
- 17:03:38 从 B 启动。首轮 370,575 字节，单起点，CRC 正确、尾随 0。301 秒 ADB 恢复，314 秒 Android A 完成启动，SELinux Enforcing。A 成功、B 次数和优先级归零。

### F44u 真机结果

源码 `0d92ee9`，`K70U-F44u/boot.lab.bin`，沿用 F44t 固件、信任路径、机内策略包、单帧和快速复位配置。增加 [IOKit 采样](linux-build.md#f44u-图形进程的-iokit-请求)，窗口调至 30 秒。原生 23,979,352 字节，七处采样调用路径已核对。严格预链接 93,536,256 字节，0 未解析、0 存根。AVB 验证 49,803,264 字节。只刷 `boot_b`，正常切槽。

- 机主确认苹果图案一直可见，未见其他画面。两层各读回 51,849 个非黑像素，`FRAMEPATH firmware=1`、`pulse=5`、`INTSTA=0x800a5014`。没有真实用户态帧提交的证据。
- **SpringBoard（29）在标号 17 和 22 的两次快照之间进入 exit_with_reason**，`CHILD status=5 namespace=2 reason32=5` 对应 OS_REASON_SIGNAL、SIGTRAP。计数停在 736，最后记录为 368 workq_kernreturn 入口。22 和 27 秒仍能枚举到进程。此标记在退出函数入口，不能证明退出清理完成，也不能把 368 当作触发点。
- backboardd（65）到标号 27 时已执行 2,357 次系统调用。8 条 IOFIND 均为 `0xe00002f0`（kIOReturnNotFound），其中 AppleKeyStore 6 次，未分类 2 次。16 条 IONOTIFY 注册成功，包括 IOHIDDevice 和 IOService 各 1 次。未见 IOITER、IOOPEN 或 IOMETHOD。订阅成功不代表有设备。未分类项不能排除显示请求。不能据此把 SIGTRAP 归因于 KeyStore。
- 24B156 本机参考文件的 `__PRELINK_INFO` 中，IOMobileGraphicsFamily 没有 IOKit 匹配项。AppleMobileDispH18P-DCP 的 AppleCLCD2 通过 AppleARMIODevice 匹配 `disp0,t8150` 或 `dispext0,t8150`。参考设备树内屏为 `arm-io/disp0`（display-subsystem）。移植目标的 arm-io 只有 intc，严格文件集包含图形框架，未包含该 DCP 驱动。保持 MT6989 的控制器描述，不复制原机寄存器或绑定表。
- HS-G1 104.95 MiB/s、`ACCEPT`、`SYS_MOUNT_OK: /dev/disk5s1`、`DYLD_FLAGS_8`、81/81、`SYS64K`。PID 1 #4096 在 148.289 s，最后一次续期 161.048 s。末条滚动记录为 #14379 persona 返回 3，186.028 s。快照标号是累计请求延时，实际执行有调度延迟。30 秒结束标记、CRC、PID 1 REASON 和 K70PAN 均未见。
- 首轮 `SLOT remaining=5`，373,095 字节，仅一个起点，**部分日志**。无 CRC 时沿用保护逻辑，不覆盖也不快跳。17:26:40 从 B 启动，RTC 中三次该大小载荷的加载到下一次启动分别间隔 210、211、212 秒，符合看门狗到期时序，未直接证明复位源。660 秒 ADB，676 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。云机及启动盘已清理。
- 下一轮用已完成过的 25 秒窗口，优先定位 SpringBoard 的 SIGTRAP 和 backboardd 对设备树的显示查询。保持复位策略、AUTH 和 DSI 写入不变。

### F44v 真机结果

源码 `345239f`，镜像 `K70U-F44v/boot.lab.bin`，沿用 F44u 的固件、机内策略、认证和快速复位。增加显示发现和断点标记，采样回到 25 秒。原生 23,980,160 字节，严格预链接 93,536,256 字节、0 未解析、0 存根，AVB 验证 49,803,264 字节。仅刷 `boot_b`，正常切槽。

- 两层各读回 51,849 个非黑像素，单次提交，`pulse=5`。本轮未单独征询肉眼观察。PID 1 #13561，SpringBoard（29）710 次、backboardd（65）1,373 次。后者在第 12 秒首次被快照捕获。3 次 AppleKeyStore 查询未找到。没有可识别的显示节点查询、移动帧缓冲打开或用户画面提交。未见 APPTRAP 或 PID 29 退出，窗口内活动量低于 F44u，不能判断问题已消失。
- 核对本机 24B156 共享缓存的 IOMobileFramebuffer 框架，存在 `IODeviceTree:/arm-io`、`device_type`、`display-subsystem` 和 `ext-display-subsystem` 字符串。静态证据不能代替实际查询。主机内存试算表明一个仅描述内屏的子节点可装入现有 16 KiB 设备树，不引入原机硬件地址。
- HS-G1 104.92 MiB/s、`ACCEPT`、`SYS_MOUNT_OK: /dev/disk1s1`、`DYLD_FLAGS_8`、81/81 和 `SYS64K`。首轮 371,722 字节，单起点，CRC 正确，尾随 0。17:56:15 启动 B，298 秒 ADB，314 秒 Android A 完成，Enforcing。A 成功、B 次数和优先级归零。云机及启动盘已清理。

### F44w 真机结果

打包源码 `0398a26`，内核 `345239f`，镜像 `K70U-F44w/boot.lab.bin`。在 F44v 上仅增加 [内屏描述](linux-build.md#f44w-内屏描述)，设备树 16,116 → 16,284 字节。沿用 93,536,256 字节严格预链接文件，0 未解析、0 存根。AVB 验证 49,803,264 字节。本机打包，未新建云机。仅刷 `boot_b` 并正常切槽。

- `FRAMEPATH firmware=1`，两层各读回 51,849 个非黑像素，`pulse=5`。只记录到 XNU 单帧提交。10 次注册表遍历各有 67 个提供者，所查 32 类中仍仅匹配 IOSurfaceRoot、IOCPU、IOMedia。无选定的 IOPATH、IOCHILD、IOPROP，无 IOOPEN、IOMETHOD。静态节点描述本身没有带来可观测的显示服务或合成器提交。
- 25 秒采样正常结束，PID 1 #13507。SpringBoard（29）686 次，backboardd（65）1,453 次，最后均为 368 入口。AppleKeyStore 查询未找到 6 次，未复现 F44u 的 SIGTRAP。没有 PID 1 REASON、BREAK、FAIL 或 K70PAN。HS-G1 104.98 MiB/s，`ACCEPT`、`SYS_MOUNT_OK: /dev/disk5s1`、`DYLD_FLAGS_8`、81/81、`SYS64K`。
- 18:04:27 从 B 启动，首轮 371,298 字节，单起点，剩余 5 次，CRC 正确，尾随 0。298 秒 ADB，314 秒 Android A 完成，SELinux Enforcing。A 成功、B 优先级和次数归零。

#### F44u–F44w 复盘边界

三轮均未从 XNU 启动图推进到移动帧缓冲服务或真实用户态换帧，按约定停止真机实验。F44u 捕获 SIGTRAP 时还没有调用栈探针。F44v/w 没有复现，尚不能定位触发函数。未分类的请求和有限的采样窗口都可能造成漏观测。缺少 KeyStore 的证据不足以解释退出。建议复盘 24B156 显示服务的匹配和打开条件、首个换帧所需的 IOSurface 接口以及如何在现有看门狗预算内捕获首次异常。暂不接入触控。

### F44x 真机结果

源码 `ef739ca`，镜像 `K70U-F44x/boot.lab.bin`。采用 [24B156 原生移动帧缓冲与临时 Data 状态](linux-build.md#f44x-原生移动帧缓冲与临时-data-状态)。原生内核 24,066,128 字节，严格预链接 93,601,792 字节，0 未解析、0 存根。206 个分支归属 IOMobileGraphicsFamily，8 个归属 IOSurface。AVB 验证 49,831,936 字节。云机和启动盘已删除。只刷 `boot_b`，正常切槽。

- **10 次 SERVICES 均匹配 AppleKeyStore、IOMobileFramebuffer 和 IOSurfaceRoot**。MOBILE 4 返回 0 和 7648，5 至 7 实例和父节点探测成功，8 至 12 确认 1220×2712、默认表面、单层属性、供电请求和启动。未见 MCLIENT、MSWAP 或 MCOMMIT。机主只看到苹果图案，两层各读回 51,849 个非黑像素，pulse=5。
- `RAMVAR 8/0/31` 后记录一次 AKSSTATE 打开、一次选择器 0 成功。此版没有记录调用方。未见 backboardd 的 IOFIND，尚不能确认其已用到 KeyStore。
- 25 秒窗口结束，PID 1 #11816。SpringBoard（29）215 次 BSD 调用，最后 361 为 bsdthread_terminate，22 和 25 秒仍有两个等待线程，首线程提示 2（Mach 端口接收）。backboardd（65）121 次，最后 500 getentropy 返回 0，唯一线程提示 4（Mach 端口发送）。依据 ac9718f 的 block_hint.h，末条 BSD 系统调用无法解释这两个 Mach 等待。未见 APPTRAP、两进程 CHILD 或 PID 1 REASON、BREAK、FAIL、K70PAN。未达到 F44u 的调用深度，无法判断 SIGTRAP 已消失。下一步定位端口发送阻塞与接收方。
- HS-G1 104.88 MiB/s，所有者只读绑定、`ACCEPT`、`SYS_MOUNT_OK: /dev/disk3s1`、`DYLD_FLAGS_8`、81/81、SYS64K。20:09:30 从 B 启动，首轮 369,286 字节，单起点、剩余 5 次、CRC 正确、尾随 0。301 秒 ADB，314 秒 Android A 完成，SELinux Enforcing。A 成功，B 优先级和次数归零。

### F44y 真机结果

源码 `4d39c4b`，镜像 `K70U-F44y/boot.lab.bin`，采用 [55 秒图形采样](linux-build.md#f44y-图形进程发送等待)。原生内核 24,066,504 字节，严格预链接 93,601,792 字节，0 未解析、0 存根，206+8 个原生显示和 IOSurface 分支。AVB 验证 49,831,936 字节。云机和启动盘已删除。只刷 `boot_b`，正常切槽。

- 16 次 SERVICES 均匹配 AppleKeyStore、IOMobileFramebuffer、IOSurfaceRoot。**backboardd（65）两次找到 KeyStore，AKSPID、IOOPEN 确认打开成功**。对应的 0、17、35、17、7、17 均返回 0。全部进程中有一次 107 被拒绝，未提供该操作。
- **37 至 42 秒快照间 backboardd 首次打开原生显示客户端**，MCLIENT type=0 result=0。共 4 个进程打开成功。backboardd 调用 IOMobileFramebufferUserClient 14 次。88、18、8、29 和两次 72 成功，15 返回 0xe00002bc，57、22、33、三次 79 和 74 返回 0xe00002c7。AppleCLCD 和 AppleM2ScalerCSCDriver 未找到。未观察到 MSWAP 或 MCOMMIT。两层启动图仍各读回 51,849 个非黑像素，机主不在场，屏幕内容未获确认。下一步直接检查 24B156 刷新订阅列表，不能单凭编号认定 72 的语义。
- 12 秒快照中 SpringBoard 曾向 notifyd 发送时排满 32/32，27 秒快照中 backboardd 曾向 logd 发送时排满 1/1，均继续前进。55 秒时 PID 1 #18161，SpringBoard（29）696 次，3 线程均等待，首线程提示端口接收。backboardd 1,875 次，10 线程中 8 个等待，首线程提示信号量。未见 APPTRAP 或两进程 CHILD。另 19 次 SIGKILL 包括 keybagd，原因待定。没有 PID 1 REASON、BREAK、FAIL 或 K70PAN。尚不足以判定早前的 SIGTRAP 已解决。
- HS-G1 104.78 MiB/s，`ACCEPT`、`SYS_MOUNT_OK: /dev/disk1s1`、`DYLD_FLAGS_8`、81/81、SYS64K、RAMVAR 8/0/31。7 次 ACTIVE，20:29:43 从 B 启动，首轮 387,942 字节，单起点，CRC 正确、剩余 5 次、尾随 0。331 秒 ADB，344 秒 Android A 完成，SELinux Enforcing，A 成功，B 优先级和次数归零。

### F44z 真机结果

源码 `50b41e1`，镜像 `K70U-F44z/boot.lab.bin`，采用 [刷新通知](linux-build.md#f44z-刷新通知)。原生内核 24,067,088 字节，严格预链接 93,601,792 字节，0 未解析、0 存根。与 F44y 比较，子类为清理定时器覆写 stop、free，其余 204+8 个原生分支目标均未变。AVB 验证 49,831,936 字节。云机和启动盘已删除。仅刷 `boot_b`，正常切槽。

- 16 次 SERVICES 均匹配三项。backboardd（65）打开 AppleKeyStore 和 NativeLegacyDisplay，type=0、result=0。明确识别到 AppleKeyStoreUserClient 的 0、17、35、17、7、17，全部成功。IOMobileFramebufferUserClient 的 14 条方法及结果与 F44y 相同。两次 72 返回成功。
- MREFRESH 0 返回周期 216,666、状态 0。45 条空闲抽样均为上电、累计通知 0。未观察到订阅、MKICK、MSWAP、MCOMMIT。故不能根据其他版本的选择器 72 推断本轮已订阅 VSYNC。双缓冲读回各 51,849 个启动图非黑像素，pulse=5。没有用户态画面证据。
- 55 秒 PID 1 #16019，backboardd 1,954 次，9 线程中 6 个等待，首线程提示 6，多次快照末条 BSD 调用为 334（__semwait_signal）。SpringBoard 701 次，4 线程中 3 个等待，首线程提示 2。进程级最后调用不能直接归属首线程。未见两者 CHILD 或 APPTRAP，另有 6 个 SIGKILL。没有 PID 1 REASON、BREAK、FAIL 或 K70PAN。下一轮定位实际用户态等待栈。
- HS-G1 104.80 MiB/s，`ACCEPT`、`SYS_MOUNT_OK: /dev/disk3s1`、`DYLD_FLAGS_8`、81/81、SYS64K、RAMVAR 8/0/31。20:51:31 从 B 启动，首轮 388,462 字节，单起点，CRC 正确、剩余 5 次、尾随 0。332 秒 ADB，344 秒 Android A 完成，SELinux Enforcing，A 成功、B 优先级和次数归零。

### F45a 真机结果

源码 `503c3a8`，镜像 `K70U-F45a/boot.lab.bin`。沿用 F44z 的 55 秒窗口，加入 [显示调用与信号量等待栈](linux-build.md#f45a-显示调用与信号量等待栈)。原生内核 24,067,856 字节，严格预链接 93,601,792 字节，0 未解析、0 存根。212 个原生分支与 F44z 完全相同。AVB 验证 49,836,032 字节。临时云机和启动盘已删除。只刷 `boot_b`，正常切槽。

- 16 次 SERVICES 均匹配 AppleKeyStore、IOMobileFramebuffer 和 IOSurfaceRoot。backboardd（65）两次找到 KeyStore，成功打开两个客户端，6 次 KeyStore 状态调用均返回 0。IOMobileFramebufferUserClient 的 14 次调用和结果与 F44y/z 相同。启动图两层各读回 51,849 个非黑像素，pulse=5。机主回复时仅见苹果图案，未覆盖整个窗口。45 条空闲抽样均为上电、累计通知 0，未见 MKICK、MSWAP、MCOMMIT。
- 14 个 MSTACK 各有 16 帧，回溯错误均为 0。显示方法样本为 15、三次 79、74 和第一次 72。第三个 79 栈经过 IOMobileFramebufferGetBandwidth。第一次 72 经过 IOMobileFramebuffer +0x326d4、QuartzCore +0x249780。此处只有一次 72 的调用栈，无法判定两次请求各自订阅哪类通知。
- **8 次 BSD 334 样本的 16 帧一致**。从当前线程向调用方依次为 __semwait_signal、usleep、QuartzCore +0x3e6694、libdispatch、QuartzCore +0x3e659c、+0x2dbe0、+0x249d88、+0x21643c。基于当轮 SLIDE、24B156 各镜像 __TEXT 和函数起点及导出表核对。符号分卷 .81 的资源叉使用 [libzbitmap 2fcb080](https://github.com/eafer/libzbitmap/tree/2fcb080) 在本机按页读取。未公开原始栈或系统文件。
- 对照 QuartzCore +0x3e65b4 起始函数，该等待分支用 IOServiceMatching 查找 `IOAcceleratorES`，再调用 IOServiceGetMatchingServices 和 IOIteratorNext。迭代为空时调用 usleep(100000)，最多睡眠 300 次，标称约 30 秒，加上调度和查询耗时。第一个等待样本位于 32 至 37 秒快照间。55 秒采样可能仍在等待期内。101 条未分类 IOITER 受记录上限约束，不能当作实际重试总数。此处确认了轮询对象，未证明它是唯一依赖，也未证明超时后会失败。
- PID 1 #15887。backboardd 1,933 次 BSD 调用，11 个线程中 9 个等待，首线程提示 6。SpringBoard（29）710 次，3 线程均等待，首线程提示 2。未见两进程 CHILD、APPTRAP 或 APPSTACK。另有 9 次 SIGKILL。没有 PID 1 REASON、BREAK、FAIL 或 K70PAN。16 次 CPUS 均未请求或启动副核，未匹配 IOGPU、AGXAccelerator、IOHIDSystem、IOHIDEventService 或 IOAESAccelerator。未确认激活服务就绪。
- HS-G1 104.76 MiB/s，所有者只读绑定与 `ACCEPT`、`SYS_MOUNT_OK: /dev/disk3s1`、`DYLD_FLAGS_8`、81/81、SYS64K、RAMVAR 8/0/31。7 次 ACTIVE。21:10:19 从 B 启动，首轮 396,970 字节，单起点、剩余 5 次、CRC 正确、尾随 0。332 秒 ADB，344 秒 Android A 完成，SELinux Enforcing，A 成功，B 优先级和次数归零。

#### F44y 至 F45a 复盘边界

三轮都已打开两个客户端，连续停留在相同的 14 次显示方法调用，未收到首次合成器换帧。按约定停止真机试验，等待人工复盘。复盘重点是如何覆盖 IOAcceleratorES 等待结束后的第一条路径，并独立观察 SpringBoard 的 SIGTRAP。未接入触控。

### F45b 真机结果

源码 `9228d10`，镜像 `K70U-F45b/boot.lab.bin`。复盘后启用 [软件合成发现路径](linux-build.md#f45b-软件合成发现路径)，对照 F45a 保留 55 秒窗口。原生 24,072,208 字节，严格预链接 93,618,176 字节，0 未解析、0 存根。原 212 个分支不变，新增的构造与析构均归属 IOGPUFamily。AVB 验证 49,836,032 字节。云机和启动盘已删除，仅刷 `boot_b`，正常切槽。

- **CPUDISP 1 返回 0/136，2 返回 0，3 和 4 均为 1/1**。按 IOAcceleratorES 查到本轮发布的对象。backboardd 的两次 IOAcceleratorES 枚举都创建了迭代器，未再采到旧的 334 轮询栈。随后首次打开 IOSurfaceRoot，IOSurfaceRootUserClient 13 成功。没有注册 AGX 或 Metal 插件。
- backboardd（65）打开 KeyStore 与 NativeLegacyDisplay，记录到原生移动显示方法 41 次。原 14 次后出现 25、12、79、6、27、84、50，随后有 20 次 82 成功返回。按 F45c 对照纠正，82 是保护选项查询。此时每角色 IOMETHOD 的 48 条限额已经用完，不能当作总调用数。两次直接查询 IOMFBDisplayRefresh 均未找到。45 条空闲检查未见订阅，未观察到独立记录的 MKICK、MSWAP 或 MCOMMIT。启动图双层读回各 51,849 个非黑像素，pulse=5。屏幕内容未获独立确认。
- PID 1 #15483。backboardd 4,464 次 BSD 调用、19 线程。SpringBoard（29）1,906 次、5 线程，也成功打开 KeyStore。未见两进程 CHILD、APPTRAP 或 PID 1 REASON、BREAK、FAIL、K70PAN。另有 5 次 SIGKILL。下一步区分查询和提交调用，独立记录 IOSurface 活动。
- HS-G1 104.85 MiB/s，`ACCEPT`、`SYS_MOUNT_OK: /dev/disk3s1`、`DYLD_FLAGS_8`、81/81、SYS64K、RAMVAR 8/0/31。02:39:55 从 B 启动，单起点，首轮 390,567 字节，CRC 正确、剩余 5 次、尾随 0。332 秒 ADB，344 秒 Android A 完成，SELinux Enforcing，A 成功、B 优先级和次数归零。

### F45c 真机结果

源码 `ba8e760`，镜像 `K70U-F45c/boot.lab.bin`。[独立采样查询与提交](linux-build.md#f45c-区分查询与提交)。原生 24,072,856 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，原生分支 214 个，AVB 验证 49,840,128 字节。已删除云机和启动盘。只刷 boot_b，正常切槽。

- MOBILE 16 为 1/1，刷新属性已发布。CPUDISP 4 为 1/1。两个显示客户端来自 PID 61、99。backboardd 未到显示打开阶段，无法判断刷新属性对查询的影响。MKICK、MSWAP、MCOMMIT 均为 0。启动图双层读回各 51,849 个非黑像素，pulse=5。
- 第 27 秒 backboardd（65）向 logd（28）发送 11603 时队列 6/6，随后仍成功打开 KeyStore。第 32 秒前收到 SIGKILL。五个 backboardd（65、112、117、131、142）均打开 KeyStore 后以信号 9 退出。SpringBoard（29）退出，重启的 116、119 收到信号 9。全程共 32 条信号 9 退出记录。不能把队列快照当作退出原因。PID 1 #23095，满 80 秒。未见 APPTRAP、REASON、BREAK、FAIL 或 K70PAN。
- HS-G1 104.80 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk1s1、DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/31。03:01:00 从 B 启动，首轮 396,473 字节，单起点，CRC 正确、剩余 5 次、尾随 0。356 秒 ADB，371 秒 Android A 完成。Enforcing，A 成功、B 优先级和次数归零。

### F45c 同镜像对照

为区分启动时序波动与可复现回退，03:08:52 核对机内 `K70U-F45c/boot.lab.bin` 与本地签名镜像完全一致（源码 `ba8e760`），仅正常切槽，无刷写。前一次日志已单独保存。

- **纠正 82 的含义**。上次把相邻私有函数归给了前一个导出符号。六次实测栈都经 CFRunLoopRun、QuartzCore +0x2e9ec、+0x50530、IOMobileFramebuffer +0x743c 和 IOConnectCallScalarMethod。24B156 的 +0x5052c 经跳板调用 IOMobileFramebuffer +0x6bb0（GetProtectionOptions，分派偏移 0xd70）。SwapCancel 在 +0x73c8，分派偏移 0xc70。两者不同。[hakios 的旧版选择器表](https://github.com/oosexgang/hakios-xnu-kernel/blob/63fc2b4633bac3af8e57dadab9f5a8d4cb940438/xnu/files/iokit/Kernel/MiniIOMobileFramebuffer.cpp#L42-L65) 也将 82 和 52 分列。保护选项保持原样。
- backboardd（65）成功打开 KeyStore、NativeLegacyDisplay、IOSurfaceRoot。IOMFBDisplayRefresh 直接命中。MFBOP 82 达 #2048，采样均成功。MSURFOP 只见 13 一次。24B156 的 IOSurfaceClientCreateChild 有选择器 0 路径，未见此调用。未见 MFBOP 4/5、MKICK、MSWAP 或 MCOMMIT。47 次空闲检查未见订阅。查询在运行循环内重复，尚不能指认它阻塞渲染或证明软件合成器已创建。
- 第 77 秒 backboardd 6,892 次 BSD 调用、17 线程，SpringBoard（30）1,886 次、5 线程，未见两者退出或 APPTRAP。另有 13 条信号 9 退出。PID 1 #18611，满 80 秒。无 REASON、BREAK、FAIL、K70PAN。前一次早退未稳定复现。
- HS-G1 104.79 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk1s1、DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/31。首轮 400,051 字节，单起点，CRC 正确、剩余 5 次、尾随 0。356 秒 ADB，372 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。

### F45d 真机结果

源码 `8ee3326`，镜像 `K70U-F45d/boot.lab.bin`，同一 80 秒窗口。[初始化检查和采样点](linux-build.md#f45d-核对-iosurface-初始化)。原生 24,073,632 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，214 个原生分支，AVB 验证 49,840,128 字节。临时云机与启动盘已删除。只刷 boot_b，正常切槽。

| 实测位置 | 24B156 首轮观测 |
|---|---|
| 显示与发现 | CPUDISP 4 为 1/1。backboardd（65）打开 KeyStore、NativeLegacyDisplay 和 IOSurfaceRoot。IOMFBDisplayRefresh 直接命中。两次 AGXAccelerator 查找从 QuartzCore +0x137c64 和 +0x3d64d0 返回未找到。没有证据表明这两次调用在内核中持续阻塞。 |
| IOSurface | **MSABI 40 字节、版本检查通过**。唯一观察到的 MSURFOP 是选择器 13，栈为 QuartzCore +0x138150 → IOSurfaceClientGetPropertyMaximum → _ioSurfaceConnectInternal → IOSurface +0x500c。只能确认初始化及能力查询。 |
| 运行循环 | 保护选项查询至少 2,048 次，两个样本均为 QuartzCore +0x50530。六个 madvise 样本中四个经 QuartzCore +0x94354、+0x32154、+0xa348、+0x9420 和 CFRunLoopRun。另外两个分别涉及 HID 回调注册和偏好初始化。不能把内存调用或 82 计成帧。 |
| 提交 | 未观察到 MSURFOP 0 或 MFBOP 4/5。47 次空闲检查未见订阅。MKICK、MSWAP、MCOMMIT 都为 0。启动图双层读回各 51,849 个非黑像素，pulse=5。未获独立的屏幕观察。 |

第 77 秒 backboardd 8,667 次 BSD 调用，19 线程。第 72 秒 SpringBoard（29）1,973 次、4 线程。末尾 backboardd 向 notifyd（102）发送 1026 时队列为 32/32，单次快照无法判定因果。未见两进程退出或 APPTRAP。另有 20 条信号 9 退出。PID 1 #19222，满 80 秒。无 REASON、BREAK、FAIL、K70PAN。

HS-G1 104.85 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk1s1、DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/31。03:30:52 从 B 启动，单起点，首轮 403,443 字节，CRC 正确、剩余 5 次、尾随 0。356 秒 ADB，368 秒 Android A 完成。Enforcing，A 成功、B 优先级和次数归零。

**暂停复盘**。F45b、F45c 同镜像对照、F45d 三份到达 IOSurfaceRoot 的样本都止于首次分配和提交之前。F45c 另一次启动更早退出。复盘重点为 24B156 如何选择渲染后端、是否有首个可绘制场景事务到达。当前无法从两次 AGX 缺失推断必须具备 GPU，也没有证据表明仅发布 IOAcceleratorES 即可启用软件合成。暂不改认证、保护选项或 DSI0。

### F45e 真机结果

恢复后以 `f0fe149` 构建 `K70U-F45e/boot.lab.bin`。[采样方法](linux-build.md#f45e-首次分配前的更新状态)。原生 24,073,904 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，214 个原生分支。AVB 验证 49,840,128 字节。临时实例和启动盘均已确认不存在。仅刷 boot_b，正常切槽。

- **五份 MRENDER 状态均为 247（0xf7）**。样本 6、7 的列表计数为 1，9、10、11 为 2，updated 均为 1。24B156 的 QuartzCore +0x30078 写入 0xf7 后跳往 +0x3211c，跳过正常 +0x2fa08 的 begin_update 调用。不能直接将列表数解释为可绘制图层数。
- MSLIMIT 的宽、高、每行字节上限均为 2,147,483,647。13 号响应 40 字节，版本通过。排除这三项上限不足。82 号保护查询到 #2048，未观察到 MSURFOP 0、MFBOP 4/5、MKICK、MSWAP 或 MCOMMIT。机主观察到苹果图案，双层读回各 51,849 个非黑像素，pulse=5。
- 77 秒 backboardd（65）8,711 次 BSD 调用、21 线程，SpringBoard（29）1,920 次、4 线程。无两进程退出或 APPTRAP。另有 19 条信号 9 退出。PID 1 #19271，满 80 秒，未见 REASON、BREAK、FAIL、K70PAN。
- HS-G1 104.86 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk5s1、DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/31。08:04:00 从 B 启动，单起点，首轮 403,952 字节，CRC 正确、剩余 5 次、尾随 0。356 秒 ADB，368 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。

### F45f 真机结果

源码 `b357a78`，镜像 `K70U-F45f/boot.lab.bin`。[固定模式与请求记录](linux-build.md#f45f-固定显示模式)。原生 24,091,008 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，214 个原生分支。AVB 验证 49,844,224 字节。临时实例和启动盘已删除。仅刷 boot_b，正常切槽。

- MOBILE 17 从 0 到 3，backboardd 对 ColorElements、TimingElements 均直接命中。MOBILE 18 返回 0，detail 先 5 后 6。**选择器 12 请求 1 返回成功**。79 的参数依次见 76、74、121、65，均返回 0xe00002c7。未见参数 64。不能据此认定已选择固定模式。
- 显示、KeyStore 和 IOSurfaceRoot 打开，13 号响应 40 字节，版本 1，三项上限均为 INT_MAX。82 号查询至少 2,048 次。六次 MRENDER 均为 0xf7，updated 为 1，前四次列表计数 1，后两次 2。未见 MSURFOP 0、MFBOP 4/5、MKICK、MSWAP 或 MCOMMIT。机主仍只看到苹果图案，双层读回各 51,849 个非黑像素，pulse=5。
- 第 77 秒 backboardd（65）8,479 次 BSD 调用、20 线程，SpringBoard（30）1,826 次、6 线程。未见两者退出或 APPTRAP。另有 14 条信号 9 退出。PID 1 #19660，满 80 秒，未见 REASON、BREAK、FAIL、K70PAN。
- HS-G1 104.75 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk3s1、DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/31。08:25:59 从 B 启动，单起点，首轮 404,344 字节，CRC 正确、剩余 5 次、尾随 0。356 秒 ADB，372 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。

### F45g 真机结果及三轮复盘

仅上机一次，源码 `a79be6e`，镜像 `K70U-F45g/boot.lab.bin`。[SwapWait 调用链与状态字段](linux-build.md#f45g-追加-swapwait-关联采样)。原生 24,092,848 字节，严格预链接 93,618,176 字节，0 未解析、0 存根。对比 F45f，213 个直接原生分支目标不变。新增回调经原生虚表 +0x4e8 调用 Legacy::setPowerState，核对最终镜像中该槽指向原有 IOMobileGraphicsFamily 目标。AVB 验证 49,844,224 字节。已确认临时实例及启动盘均已删除。仅刷 boot_b，正常切槽。

- **本轮比 F45f 更早退出**。MOBILE 19、20 均返回 0，detail 为 1，未见 21 回调。NativeLegacyDisplay 启动成功，47 次空闲检查没有订阅。backboardd（65）成功打开 AppleKeyStore，随后收到信号 9，重启后的 113 也收到信号 9。SpringBoard（29）退出，116、117 收到信号 9，第 80 秒见 119。MCLIENT 成功的是 PID 61，不能归给 backboardd。
- 第 27、42 秒有向 logd（28）发送时队列 6/6 的快照，F45f 也曾见满队列。无法据此判定信号来源或认定 PM 引入了回退。未见 APPTRAP、REASON、BREAK、FAIL、K70PAN。窗口 80 秒，PID 1 最后 #16814，系统调用 368 入口。
- **没有取得 SwapWait 实参对应的返回值或显示状态**。无 MFBOP、MWAIT、MPOWER、MRENDER 或 MSURFOP，未见 MKICK、MSWAP 或 MCOMMIT。缺样不能解释为 state[4] 或 flags_140 等于 0。F45f 的选择器 6 唯一一次调用返回 0，未记录实参或栈，尚不能断言就是 SwapWait(0, 0x80000003)。双层启动图读回各 51,849 个非黑像素，pulse=5。未获独立目视确认。
- HS-G1 104.81 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk3s1、DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/31。08:56:07 从 B 启动，单起点，首轮 389,928 字节，CRC 正确、剩余 5 次、尾随 0。356 秒 ADB，371 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。

**暂停复盘**。F45e 和 F45f 合计 11 个样本均为 0xf7，F45g 在采样点之前退出。连续三轮未越过首次提交前的阻断。建议复盘后以 F45f 的驱动行为为对照，仅带入读取 SwapWait 与状态的采样，隔离逻辑 PM 和启动波动。若确认返回 0 且后续 state[4] 已为 1，再沿 AddContext 的两个写入点核对场景更新。未改写 SwapWait 返回值、用户态显示状态或认证策略。

### F45h 真机结果

复盘后仅移除 F45g 的逻辑显示 PM，保留只读采样。[对照范围](linux-build.md#f45h-隔离逻辑显示-pm)。源码 `7f04779`，镜像 `K70U-F45h/boot.lab.bin`。原生 24,091,504 字节，严格预链接 93,618,176 字节，0 未解析、0 存根。214 个原生分支的符号、归属和目标均与 F45f 一致。AVB 验证 49,844,224 字节。确认云机和启动盘均已删除。仅刷 boot_b，正常切槽。

**SwapWait 成功，后续 state[4] 为 1**。backboardd（65）的 site 1006 仅一次。选择器 6 的三个输入为 `(0, 0x80000003, 0)`，返回 0。用清理栈的 QuartzCore +0x32154 确定共享缓存滑移量，再按同一滑移核对调用链。由外向内，关键返回地址为 QuartzCore +0x32bdc → +0x93fc8 → +0x37c6c → +0x2df00 → 回调 +0x8faf4 → IOMobileFramebuffer +0x1300。+0x8faf0 调用 SwapWait 跳板，+0x8fafc 保存返回值，+0x2df04 读取该值。

实测经 +0x93fc4 的虚表 +0xf8 调用及回调路径，未命中原先为 +0x2f990 和 +0x2df28 直调路径设置的 waiting=1 条件。未取得调用中的状态快照，无法直接观察 state[4] 从 0 变为 1 的时刻。后续六次 waiting=0 均与各自的 MRENDER 匹配。

| 样本 | state[0..5] | byte_2c3 | byte_75e0 | flags_140 | flags & 0xa | entries | 状态 |
|---|---|---|---|---|---|---|---|
| 7–10 | 1, 1, 0, 0, 1, 1 | 0xff | 0x00 | 0x80010 | 0 | 1 | 0xf7 |
| 11–12 | 1, 1, 0, 0, 1, 1 | 0xff | 0x00 | 0x80010 | 0 | 2 | 0xf7 |

**下一处检查点**。+0x74d80 的显示条件 `0xff & 0x10` 成立。若 +0x761d 的最低位为 0，且分支时与清理时读数相同，则 +0x74dbc 写回的 +0x75e0 仍为 0，+0x74dec 取反后返回 1，跳过 begin_update。+0x761d 未采样，清理快照也不能证明分支瞬间的所有输入。

24B156 的 CARenderUpdateAddContext 和 AddContext3 共用 +0x5eaf0。以下偏移属于这个函数的栈帧，不能套用到 render_for_time 的清理栈。

- +0x5f948 读取栈偏移 0x170 的字。与 0x28000 相交时，+0x5f964 写入更新标志第 1 位。
- +0x5f978 读取栈偏移 0xf0 的字。其第 22 位为 1，或前述交集非零且更新对象 +0x5f2 的最低位为 0 时，+0x5f9a4 写入第 3 位。
- 实测 0x80010 只有第 4、19 位置位。+0x5f9b4、+0x5fa34 分别有设置这两位的路径。未直接采到上述写入点，不能据此断定是哪一层或哪个进程没有提交场景。保留原生 SwapWait 和保护选项。

backboardd 打开 AppleKeyStore、NativeLegacyDisplay、IOSurfaceRoot，SpringBoard 打开 AppleKeyStore。77 秒两者分别为 PID 65、20 线程和 PID 29、4 线程。80 秒内未见两者退出。不能从这一次对照确认 F45g 早退的原因。MSURFOP 只见 13，82 号显示查询至少 1,024 次，47 次空闲检查未见订阅。未见 MFBOP 4/5、MKICK、MSWAP 或 MCOMMIT。机主仍只看到苹果图案，双层读回各 51,849 个非黑像素，pulse=5。

PID 1 最后 #20329，系统调用 368 入口。未见 APPTRAP、BREAK、FAIL、REASON 或 K70PAN。HS-G1 104.86 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk5s1、DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/31。09:21:29 从 B 启动，单起点，首轮 405,468 字节，CRC 正确、剩余 5 次、尾随 0。356 秒 ADB，369 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。

### F45i 真机结果

源码 `6017fc5`，镜像 `K70U-F45i/boot.lab.bin`。[上下文采样和寄存器来源](linux-build.md#f45i-跟踪合成上下文)。原生 24,092,448 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，214 个原生分支与 F45h 一致。AVB 验证 49,844,224 字节。临时云机及启动盘均已确认删除。仅刷 boot_b，正常切槽。

**七个周期、11 次 AddContext 入口均为 backboardd（65）**。两个 contextId 都直接从上下文读出 PID，根图层 ID 均非零。1、2、64 号查询只见 2507164273，提交和变更种子为 1/1。512、1024、1536、2048 号先见 3985615616（1/1），再见 2507164273（3/1）。清理栈的 contexts、prepared、layer0 三项从 1/1/1 变为 2/2/2，不能把根图层存在等同于存在可显示的像素。

| 查询 | +0x5f948 的 contextId | sp+0x170 | sp+0xf0 | flags_5f2 | byte_761d |
|---|---|---|---|---|---|
| 1 | 2507164273 | 0x20 | 0x10000800008 | 0x43 | 0 |
| 2、64 | 2507164273 | 0 | 0x10000800000 | 0x43 | 0 |
| 512、1024、1536、2048 | 3985615616 | 0 | 0x10000800000 | 0x43 | 0 |

本次 +0x5f948 的执行断点在首次命中后撤下，下一次 +0x5eb40 重新启用。F45i2 补测确认存在绕过汇总点的分支。后四个周期的第二个上下文在 +0x5f1ac、+0x5f1b0 均为两个栈字段全零、flags_5f2=0x42，缺少它在汇总点的直接读数。不能把缺样当成零。

**0x80010 的来源**。首次遍历前后 sp+0x170 从 0 变为 0x20，sp+0xf0 保持 8。其余已采的遍历前后两字均为零。+0x38eac 的 +0x405f8、+0x405fc 把 0x28000 中任一位置位的情况归并到 bit 17，+0x40620 写回。实测没有产生该位。+0x5f638 调用 +0x51394 后，汇总点 sp+0xf0 新增的位是 23 和 40。+0x52b08、+0x5cfac 的合并掩码能直接保留 bit 23，并能将 bit 39 左移到 bit 40。+0x5f9b4、+0x5fa34 分别设置 0x10 和 0x80000，未满足 bit 22 或 0x28000 条件。此处只能确认根图层参与的更新及其标志，不能给图层内容命名。

七次 +0x74d80 **入口**均为 flags_140=0x80010、flags_5f2=0x52、byte_761d=0。六次清理仍是 0xf7，byte_75e0=0。未见 MSURFOP 0、MFBOP 4/5、MKICK、MSWAP 或 MCOMMIT。机主只看到苹果图案，双层读回各 51,849 个非黑像素，pulse=5。

SpringBoard（29）第 57 至 77 秒每次均 4/4 线程等待，首线程 block_hint=2（Mach 接收）。进程级最后调用 361、368 分别对应工作线程结束和 workq_kernreturn，无法据此指认首线程等待的服务。lsd、runningboardd 有启动记录。系统卷存在 /Applications/Setup.app/Setup，路径过滤未覆盖 /Applications/。未观察到 SpringBoard 所属的顶层上下文，但无法排除嵌入图层或未采样时段。未见两进程退出、APPTRAP、BREAK、FAIL、REASON 或 K70PAN。

PID 1 满 80 秒，最后 #17928，系统调用 368 入口。HS-G1 104.80 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk5s1、DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/31。09:57:43 从 B 启动，单起点，首轮 409,192 字节，CRC 正确、剩余 5 次、尾随 0。356 秒 ADB，368 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。

### F45i2 真机结果

源码 `553cc16`，镜像 `K70U-F45i2/boot.lab.bin`。[分支和接收等待对照](linux-build.md#f45i2-分支和接收等待对照)。原生 24,093,424 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，214 个原生分支与 F45i 一致。AVB 验证 49,848,320 字节。临时云机和启动盘均已确认删除。仅刷 boot_b，正常切槽，沿用 HS-G1、--trust-media、--audit-crypto source、--fast-reset 和机内 16128 MiB 策略包。

**第二个上下文三次都绕过了汇总点。** 本轮共 6 次查询采样、9 次 AddContext 入口。两个 contextId 的 +0xec 均为 backboardd（65），根图层 ID 非零。上下文 ID 只用于本次启动。表内 byte_761d 均为 0。

| 查询 | contextId | 取值位置 | sp+0x170 | sp+0xf0 | flags_5f2 |
|---|---|---|---|---|---|
| 1 | 2765990211 | +0x5f948 | 0x20 | 0x10000800008 | 0x43 |
| 2、64 | 2765990211 | +0x5f948 | 0 | 0x10000800000 | 0x43 |
| 512、1024、1536 首个 | 2669410052 | +0x5f948 | 0 | 0x10000800000 | 0x43 |
| 512、1024、1536 第二个 | 2765990211 | +0x5f8f4、+0x5fb80 | 0 | 0 | 0x42 |

首个上下文在 +0x5f548 至 +0x5f8c8 之间新增 sp+0xf0 的 bit 23 和 40。bit 23 路径在 +0x5f9b8 至 +0x5f9c0 清除 update+0x5f0 的 bit 16，解释 flags_5f2 从 0x43 到 0x42。第二个上下文的提交和变更种子为 3/1。三次都命中 +0x5f8c8 → +0x5f8f4 → +0x5fb80，未经过 +0x5f948。由分支条件可知 x26 非空，x26+0x98、+0x9c 两个有符号量至少一个非正，update+0x5f0 的 bit 1、update+0x143 的 bit 4、x22+0x1a 的 bit 6 都为零。未记录两项的具体值。此处没有产生 0x28000 或 bit 22。

**SpringBoard（29）首线程等待 LaunchServices。** 用 24B156 的 82 号调用栈核对共享缓存偏移，根据函数入口、导出符号、类引用及调用桩解析接收栈。各时刻均校验线程与普查首线程一致。

- 第 7 秒接收序号 30 在 SBLogTelemetrySignposts → os_log_create。
- 第 17 至 47 秒序号 83 在 FBSystemShellInitialize → BKSDisplayServicesStart → _BKSDisplayGetMainScreenInfo。之后已越过该调用。
- 第 57、62、67、72、77、80 秒均为序号 260，mach_msg2_trap，options 低两位为 2。24 帧记录无回溯错误。ControlCenterServices +0xe460 调用 `_queue_filterModuleMetadataByAssociatedBundleAvailability:`。BSCollectionFilter 回调读取 associatedBundleIdentifier，+0xed0c 调用 `-[LSApplicationRecord initWithBundleIdentifier:allowPlaceholder:error:]`。CoreServices +0x2b57c 取得 synchronousRemoteObjectProxyWithErrorHandler:，+0x2b594 调用 `getServerStoreNonBlockingWithCompletionHandler:`。Foundation 经 xpc_connection_send_message_with_reply_sync 和 dispatch_mach_send_with_result_and_wait_for_reply 等待回复。方法名中有 NonBlocking，客户端实际走同步代理。
- 将系统卷 com.apple.lsd 的 /usr/libexec/lsd 与 EXEC 路径散列及 CHILD 的 PID 对照。118、119、120、122、124、125、128、129 均执行成功后以 status=9、namespace=2、reason32=9 结束。对应 OS_REASON_SIGNAL 和 SIGKILL。没有记录发送方，也未确认具体 Mach 端点。可确认同一时间段存在服务反复退出，不能据此断定退出原因或全部因果关系。
- 未见 Setup 精确路径的 SPAWN 或 EXEC，也未见 SpringBoard 所属的顶层上下文。无法排除未采样时段和嵌入图层。

六次 +0x74d80 均为 flags_140=0x80010、flags_5f2=0x52、byte_761d=0。四次清理为 0xf7、state[4]=1、byte_2c3=0xff、byte_75e0=0。未见 MSURFOP 0、MFBOP 4/5、MKICK、MSWAP 或 MCOMMIT。双层读回各 51,849 个非黑像素，pulse=5。机主未观察到本轮屏幕，未作目视判定。

PID 1 满 80 秒，最后 #19386，系统调用 368 入口。HS-G1 104.85 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk5s1、DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/31。未见 APPTRAP、BREAK、FAIL、REASON 或 K70PAN。10:24:47 从 B 启动，单起点，首轮 413,616 字节，CRC 正确、剩余 5 次、尾随 0。356 秒 ADB，371 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。

F45h、F45i、F45i2 连续三轮停在首次换帧前，暂停实测等待复盘。建议下一步先定位 lsd 的 SIGKILL 来源，核对 LaunchServices 回复是否恢复以及 SpringBoard 是否随后提交可绘制图层。

### F45j 真机结果

源码 `b9fe6c9`，镜像 `K70U-F45j/boot.lab.bin`。[退出采样](linux-build.md#f45j-追踪-lsd-退出)。原生 24,094,696 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，214 个原生分支与 F45i2 一致。AVB 验证 49,856,512 字节。临时云机与启动盘均已删除。仅刷 boot_b，正常切槽。

**12 次 lsd 执行均以 SIGKILL 结束。** 退出原因均为 namespace=2、64 位 code=9。退出原因内的发送方 PID 与首次投递现场 PID 均为各自的 lsd，flavor=0，未记录指定 PID 的 kill 系统调用。CS 标志均为 0x22002301，CS_VALID=1、CS_ENTITLEMENTS_VALIDATED=0、CS_KILLED=0。内存状态 0xa084、jetsam_flags=0。没有证据表明是 jetsam 或代码签名击杀。相同 PID 不能证明用户代码主动自杀。

12 份退出栈完全一致。_LSServerMain → CoreServices +0x1ccc5c → +0x183c90 → libdispatch +0xa008、+0x18488、+0x245f0、+0x25228 → kevent_id。各实例记录 144 至 147 次系统调用，最后均为 375 返回 0。退出栈无法证明信号从哪个内核调用点发出，下一步在投递时记录内核相对返回位置。

| 每个 PID 末 8 次失败 | 次数 | 结果 |
|---|---|---|
| csops 169，操作 16（DER entitlement 数据） | 3 | ERANGE 34 |
| persona 494 | 2 | ESRCH 3 |
| open 5、openat 463 | 1、2 | ENOENT 2 |

每个实例的 namei 失败均为 /usr 组 key=40492 三次、/Library 组 key=65269 两次，均为 ENOENT。没有看到 /private/var 组失败。未覆盖所有文件操作，未将 ERANGE 视作权限拒绝。未改动 RAM 目录、认证或信号行为。

SpringBoard 首线程第 52 至 80 秒采到的接收序号为 261，复核栈仍经过 ControlCenterServices +0xed10、CoreServices +0x2b598 和 xpc_connection_send_message_with_reply_sync。七个查询周期共 10 个 AddContext 入口，均归属 backboardd，门控 0x80010，六次清理 0xf7。未见 MSURFOP 0、MFBOP 4/5、MKICK、MSWAP、MCOMMIT。两层读回各 51,849 个非黑像素，pulse=5。按日志判断，未请求目视。

PID 1 满 80 秒，最后 #19313，系统调用 368 入口。HS-G1 104.83 MiB/s，ACCEPT，本轮 SYS_MOUNT_OK: /dev/disk3s1，DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/31。未见 BREAK、FAIL、REASON 或 K70PAN。11:15:54 从 B 启动，单起点，首轮 429,070 字节，CRC 正确、剩余 5 次、尾随 0。356 秒 ADB，368 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。

### F45k 真机结果

源码 `f595c4c`，镜像 `K70U-F45k/boot.lab.bin`。[投递栈](linux-build.md#f45k-定位-sigkill-投递来源)。原生 24,094,976 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，214 个原生分支与 F45j 一致。AVB 验证 49,856,512 字节。临时云机和启动盘确认删除。仅刷 boot_b，正常切槽。

首轮未见 lsd 的 EXEC、LSEXIT 或 LSKERN。SpringBoard 首线程第 7 至 37 秒都在第 30 次接收，67 秒才采到第 84 次。backboardd 两个实例（65、113）都以 SIGKILL 结束，SpringBoard（29）退出后另两个实例（116、118）也以 SIGKILL 结束。没有 AddContext、MSWAP 或 MCOMMIT。两层读回各 51,849 个非黑像素，pulse=5。此轮不能据此判断 lsd 是否恢复。下一轮直接用机内同一镜像控制构建差异。

PID 1 满 80 秒，最后 #16944，系统调用 368 入口。HS-G1 104.95 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk2s1、DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/31。未见 BREAK、FAIL、REASON 或 K70PAN。11:38:02 从 B 启动，单起点，首轮 392,391 字节，CRC 正确、剩余 5 次、尾随 0。356 秒 ADB，371 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。

### F45k2 真机结果

复用 `f595c4c` 的 `K70U-F45k/boot.lab.bin`。完整读取 boot_b 与签名镜像逐字节比对，仅正常切槽，未刷写。复测到达 lsd，说明上一轮更早的退出具有时序差异。

**9 个 lsd 实例的内核投递栈完全一致。** 对本轮预链接报告中的 __TEXT_EXEC 与 __TEXT 重定位量求差得到 0x36f4000，按此校正 LSKERN。按调用顺序为 user_take_ast → ast_taken_user → SENDING_NOTIFICATION__THIS_PROCESS_HAS_TOO_MANY_KQWORKLOOPS → ipc_notify_no_senders_kobject → task_fatal_port_no_senders → task_identity_token_try_sigkill → psignal_internal。该通知仅在硬限制分支创建 fatal port。退出均为 namespace=2、code=9，最后仍是 kevent_id 成功返回。用户退出栈可复核到 _LSServerMain。

24B156 libsystem_kernel 的 posix_spawn +0xcf48 传入 0x100 字节，首个扩展指针在 +0xc8。set_crash_count_np 在 +0xaf10 写 +0xb4、+0xb8，set_kqworklooplimit_ext 在 +0xaed0 写 +0xbc、+0xc0，conclave 内存限制在 +0xc4。当前原生 _posix_spawnattr 将崩溃计数、重启节流放在 +0xac、+0xb0，KQ 两个限制在 +0xb4、+0xb8，导致节流值被读作硬限制。系统卷 com.apple.lsd 的 ThrottleInterval 为 1。下一轮在导入处核对实参并修正资源字段，不改硬限制处理逻辑。

SpringBoard 第 52 至 80 秒采到同一接收序号 260。栈仍经 ControlCenterServices +0xed10、CoreServices +0x2b598 和同步 XPC。七个周期 10 个 AddContext 入口仍均属 backboardd。门控 0x80010，五次清理 0xf7。无 MSWAP 或 MCOMMIT。双层读回各 51,849 个非黑像素，pulse=5。

PID 1 满 80 秒，最后 #18560，系统调用 368 入口。HS-G1 104.90 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk5s1、DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/31。未见 BREAK、FAIL、REASON 或 K70PAN。11:45:36 从 B 启动，单起点，首轮 426,767 字节，CRC 正确、剩余 5 次、尾随 0。356 秒 ADB，371 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。

### F45l 真机结果

源码 `5ca29f4`，镜像 `K70U-F45l/boot.lab.bin`。[导入资源字段](linux-build.md#f45l-导入-24b156-的-spawn-资源字段)。原生 24,095,144 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，214 个原生分支与 F45k 一致。AVB 验证 49,856,512 字节。临时云机及启动盘确认删除。仅刷 boot_b，正常切槽。

**lsd 循环退出已消失。** 只见 1 次成功执行，PID 110 在代理和实际程序两个阶段均收到 256 字节属性，程序的 crashes=0、throttle=1、soft=0、hard=0。此前的原生布局会把 1 当作 KQ 硬限制。SpringBoard 与 backboardd 的节流值分别为 5、10，软硬限制均为零。未改变资源限制判断、信号处理、认证、SwapWait 或电源行为。

第 32 至 77 秒每次普查均能看到同一 lsd，未见其 CHILD 或 LSEXIT。37 至 67 秒累计 157 次系统调用，72 秒增至 307 次，77 秒为 533 次，最后一次 220 返回成功，最近的失败为 open 的 ENOENT。服务在窗口后段仍有活动。

**尚未确认同步调用返回。** SpringBoard 第 62、67、72、77、80 秒均为接收序号 262，解析仍为 ControlCenterServices +0xed10 → CoreServices +0x2b598 → xpc_connection_send_message_with_reply_sync。六次 AddContext 入口均为上下文 847675299，owner=65（backboardd），没有观察到 SpringBoard 的顶层上下文。门控 0x80010，五次清理 0xf7。未见 MSURFOP 0、MFBOP 4/5、MSWAP 或 MCOMMIT。两层读回各 51,849 个非黑像素，pulse=5。

PID 1 满 80 秒，最后 #16712，系统调用 368 入口。HS-G1 104.85 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk5s1、DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/31。未见 BREAK、FAIL、REASON 或 K70PAN。12:08:02 从 B 启动，单起点，首轮 415,169 字节，CRC 正确、剩余 5 次、尾随 0。356 秒 ADB，372 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。

### F45m 真机结果

源码 `62fdb69`，镜像 `K70U-F45m/boot.lab.bin`。[存活进程的采样点](linux-build.md#f45m-观察仍存活的-launchservices)。原生 24,095,336 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，214 个原生分支与 F45l 一致。AVB 验证 49,856,512 字节。完整签名镜像与基于 F45l 的本机差分还原结果逐字节一致。云机和启动盘已删除。仅刷 boot_b，正常切槽。

**lsd 已进入注册流程。** 唯一一次成功执行为 PID 109，throttle=1，KQ soft/hard=0/0。标号 17 至 92 均存活，未见其 CHILD 或 LSEXIT。标号 77 的快照累计 661 次调用，最近八次失败均为 ENOENT，路径分组为 System/Library 四条、其他绝对路径四条。标号 92 增至 1,915 次，之后仍有采样。

| 调用序号 | 24B156 用户栈 |
|---|---|
| 192、512 | CoreServices 的 _LSServerMain |
| 768 | _LSCreateRegistrationData → CFPropertyListCreateDeepCopy |
| 1024 | _LSCreateRegistrationData → CFBundleGetInfoDictionary |
| 1536 | _LSPlistDataGetValueForKey → _CFPropertyListCreateFiltered |
| 2048 | CFBundleCopyResourceURLForLocalization → open_nocancel |

SpringBoard 标号 57 至 92 的八次接收快照均为 259，栈仍经 ControlCenterServices +0xed10、CoreServices +0x2b598 和同步 XPC。八个 AddContext 入口均为上下文 4046318904、owner 65（backboardd）。门控 0x80010，五次 0xf7。无 MSURFOP 0、MFBOP 4/5、MSWAP 或 MCOMMIT。启动图两层读回各 51,849 个非黑像素，pulse=5。

**110 秒窗口未完成。** 首轮 434,584 字节，一个起点，SLOT 剩余 5 次，未见结束标记或 CRC。第十次续期在 234.478 秒，PID 1 最后 #19302 为 368 入口，258.957 秒。时间差符合看门狗到期，不能直接确认复位源。HS-G1 104.81 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk5s1、DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/31。未见 BREAK、FAIL、REASON 或 K70PAN。12:29:53 从 B 启动，736 秒 ADB，752 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。

离线核对 246 项首次安装种子，存在 db/lsd 目录（501:501、0755），31 项 RAM 布局未包含它。系统卷存在 /System/Library/CoreServices/com.apple.launchservices.lsd.csdb（999,884 字节）。CoreServices 含 /var/db/lsd/com.apple.lsdidentifiers.plist、/private/var/db/lsd/com.apple.lsdschemes.plist 字符串。现有失败快照不能确认访问顺序或缺目录是否阻塞同步回复。

### F45n 真机结果

源码 `e86f73c`，镜像 `K70U-F45n/boot.lab.bin`。[目录和查找计数](linux-build.md#f45n-核对-launchservices-目录和查找结果)。原生 24,095,512 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，214 个原生分支与 F45m 一致。AVB 验证 49,856,512 字节。签名镜像差分还原一致。临时云机及启动盘已删除。仅刷 boot_b，正常切槽。

**目录已创建，注册流程尚未到达上轮的采样点。** 原布局逐项不变，增加种子中的 db/lsd（501:501、0755）。RAMVAR 8/0/32。lsd PID 114 仅执行一次，throttle=1、KQ soft/hard=0/0，未见退出。标号 62 为 93 次调用，67 为 94 次。标号 72、77、82、85 均为 166 次，两个线程均在等待，首线程提示 2（Mach 接收）。进程的最后一次 BSD 调用为 workq_kernreturn 入口，无法据此判断首线程在等待哪个请求。

标号 77 和 85 的 LSLOOK 均为 System/Library 命中 1，usr 命中 12、失败 3，相对路径命中 9，Library 和 mobile-prefs 各失败 2，均为 ENOENT。未观察到组 18 至 20，无法将本轮等待归因于数据库查找。未达到 LSWORK 第一个 192 次采样点。

SpringBoard 标号 72、77、82、85 的接收序号均为 260。栈仍经 ControlCenterServices +0xed10、CoreServices +0x2b598 和同步 XPC。六个 AddContext 入口均为上下文 404250905、owner 65（backboardd）。门控 0x80010，六次 0xf7。无 MSURFOP 0、MFBOP 4/5、MSWAP 或 MCOMMIT。启动图两层读回各 51,849 个非黑像素，pulse=5。

PID 1 满 85 秒，末次 #17645 为 75 返回 0。HS-G1 104.84 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk3s1、DYLD_FLAGS_8、81/81、SYS64K。未见 BREAK、FAIL、REASON 或 K70PAN。13:47:29 从 B 启动，一个起点，首轮 424,415 字节，CRC 正确、剩余 5 次、尾随 0。359 秒 ADB，375 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。

### F45o 真机结果

源码 `140bd82`，镜像 `K70U-F45o/boot.lab.bin`。[双进程接收栈](linux-build.md#f45o-比较两个进程的-mach-接收)。原生 24,095,560 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，214 个原生分支与 F45n 一致。AVB 验证 49,856,512 字节。签名镜像差分还原一致。云机和启动盘已删除。仅刷 boot_b，正常切槽。

**lsd 的早期等待是一次同步容器查询。** PID 113 只执行一次，throttle=1、KQ soft/hard=0/0，未见退出。标号 57、62、67 的 LSWAIT 均为接收 37。23 帧用户栈经 _LSServerMain（CoreServices +0x183154）、+0x104030、libsystem_containermanager 的 _container_query_get_result_at_index、container_xpc_send_sync_message 和同步 XPC。标号 62 的 161 次调用在 72 增至 201，调用 192 经 _LSServerMain +0x1833d4（相对 CoreServices 基址）进入 getuid。该等待已结束，无法仅凭栈确定容器查询结果。

标号 77、85 分别为 544、660 次调用。两次 LSLOOK 均为 db/lsd 组失败 2 次、.csstore 组失败 5 次，均为 ENOENT。未观察到组 18。组 19 包含子项，不能将 ENOENT 归为目录本身缺失。空白 RAM 卷上也不能将缺少现成缓存判定为注册失败。

**系统卷累计忙时。** 从请求 65,536 至 131,072，PROGRESS 由 166.888 秒到 196.131 秒，SYSIO 由 91.387 秒到 113.585 秒。区间内共 80,961 块，锁内累计 22.197 秒，占 75.91%。含设备读取、验证、交付。计数覆盖所有进程。下一步在相同窗口对照重复读取的开销。

SpringBoard 标号 52 至 85 的接收仍为 260，栈经 ControlCenterServices +0xed10、CoreServices +0x2b598 和同步 XPC。七个 AddContext 入口均为上下文 4046379901、owner 65（backboardd）。门控 0x80010，五次 0xf7。无 MSURFOP 0、MFBOP 4/5、MSWAP 或 MCOMMIT。启动图两层读回各 51,849 个非黑像素，pulse=5。

PID 1 满 85 秒，末次 #17202 为 398 入口。HS-G1 104.93 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk3s1、DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/32。未见 BREAK、FAIL、REASON 或 K70PAN。14:09:17 从 B 启动，单起点，首轮 426,940 字节，CRC 正确、剩余 5 次、尾随 0。362 秒 ADB，375 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。

### F45p 真机结果

源码 `4319eb4`，镜像 `K70U-F45p/boot.lab.bin`。[只读索引页复用](linux-build.md#f45p-对照只读索引页的重复传输)。原生 24,095,872 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，214 个原生分支与 F45o 一致。AVB 验证 49,856,512 字节。签名镜像差分还原一致。云机和启动盘已删除。仅刷 boot_b，正常切槽。

RAWIO 327,680 次请求中命中 298,988 次（91.24%）。SystemOS 第 65,536 至 131,072 次请求间锁内累计时间从 F45o 的 22.197 秒降至 13.208 秒，本轮占区间 64.41%。两轮块数分别为 80,961 和 79,640，不是完全相同的访问序列。首个 lsd 到标号 32 已有 629 次调用，47 时为 7,053 次。调用 4,096 的栈为 CoreServices +0x1a1178 → +0x1a04a0 → CoreServicesStore 的 _CSStoreGarbageCollect → ftello → lseek。

**新的退出原因是 jetsam 高水位。** 两次执行均为 throttle=1、KQ soft/hard=0/0。PID 112 和 117 分别在累计 7,053 和 6,773 次调用后以 status=9 退出。末条为 199 和 75，均返回 0。两次 namespace=1、code=2、state=0x80a4、jetsam_flags=0x28000000、CS_KILLED=0，未捕获用户 kill。对照 ac9718f 的 bsd/sys/reason.h 和 kern_memorystatus.h，分别是 OS_REASON_JETSAM 和 JETSAM_REASON_MEMORY_HIGHWATER，与 F45k2 的 2/9 不同。

24B156 系统卷 com.apple.jetsamproperties.V54.plist 的 Version4/Daemon/Override/com.apple.lsd 指定优先级 140、活动软限制 16 MiB、非活动硬限制 12 MiB。当前 ac9718f 的 memorystatus_kill_hiwat_proc 按物理占用与当前生效的 MB 限额比较。尚无退出瞬间的具体占用和生效限额。先保持配置与执行逻辑不变，对照扩大 UEFI 常规内存请求后的行为。

SpringBoard 标号 32 至 85 接收为 260，仍经 ControlCenterServices +0xed10 和 CoreServices +0x2b598。十次 AddContext 入口有两个上下文，owner 都为 65（backboardd）。门控 0x80010，五次 0xf7。未见 MSURFOP 0、MFBOP 4/5、MSWAP 或 MCOMMIT。启动图两层读回各 51,849 个非黑像素，pulse=5。

PID 1 满 85 秒，末次 #17850 为 368 入口。HS-G1 104.83 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk4s1、DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/32。未见 BREAK、FAIL、REASON 或 K70PAN。14:31:17 从 B 启动，单起点，首轮 437,766 字节，CRC 正确、剩余 5 次、尾随 0。350 秒 ADB，365 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。

### F45q 真机结果

打包 `66d3c82`，复用内核 `4319eb4`，镜像 `K70U-F45q/boot.lab.bin`。[内存申请对照](linux-build.md#f45q-对照常规内存分配量)。两份 16,168 字节的 ADT 解析后仅 darwinboot-memory-size 由 384 MiB 改为 768 MiB。严格预链接 93,618,176 字节、0 未解析、0 存根、214 个分支目标一致，AVB 验证 49,856,512 字节。本地打包，未新建云机。仅刷 boot_b，正常切槽。

14:40:41 从 B 启动。RTC 中三次匹配本轮载荷大小的记录至下一次启动间隔约 176、177、176 秒。pmsg 仅 96 字节，未见 F44 的 UFSIN 起点，解码器按预期拒绝。console-ramoops 中也未找到 DarwinBoot、EFI_OUT_OF_RESOURCES 或 K70U-F44。没有直接证据确认实际分配结果或停止位置，无法评价 jetsam、合成器或换帧。557 秒 ADB，572 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。下一轮改用 512 MiB 对照。

### F45r 真机结果

打包 `2914566`，复用内核 `4319eb4`，镜像 `K70U-F45r/boot.lab.bin`。本地对照 F45p，解析两份 16,168 字节 ADT 后确认仅 darwinboot-memory-size 从 384 MiB 改为 512 MiB。严格预链接 93,618,176 字节、0 未解析、0 存根、214 个分支目标一致，AVB 验证 49,856,512 字节。未新建云机。仅刷 boot_b，正常切槽。

14:52:11 从 B 启动，RTC 中有三次匹配本轮载荷大小的记录。pmsg 仅 96 字节，未见 F44 的 UFSIN 起点。未取得 XNU 实际分配大小或失败位置，不能判断 lsd 或换帧结果。557 秒 ADB，572 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。停止扩大申请，回到已确认可启动的 384 MiB，直接测量高水位分支。

### F45s 真机结果

源码 `7ff25db`，镜像 `K70U-F45s/boot.lab.bin`。[高水位采样](linux-build.md#f45s-高水位选择现场)。原生 24,096,120 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，214 个分支目标与 F45p 一致。AVB 验证 49,856,512 字节。临时云机和启动盘已删除。仅刷 boot_b，正常切槽。

**384 MiB 下复现并量化了两次高水位退出。** MEMORY 确认 402,653,184 字节。两个实例优先级 140，活动和非活动限额分别为 16 和 12 MiB。选择时实际限额均为 16,777,216 字节。系统软阈值 14,745 页，临界阈值 4,915 页，页长 4,096 字节。

| lsd PID | 物理占用字节 | 可用页 | 距软阈值缺口 | 末次调用 |
|---|---:|---:|---:|---|
| 113 | 18,035,520 | 12,558 | 2,187 页 | #7247，199 返回 0 |
| 117 | 18,051,776 | 10,524 | 4,221 页 | #7340，199 返回 0 |

两个 PID 随后均出现 CHILD status=9、LSEXIT 1/2，CS_KILLED=0。调用 4,096 栈仍见 _CSStoreGarbageCollect。第三个实例 PID 127 在标号 85 仍存活，物理占用 5,332,800 字节。当前 RAM Data 在发布前整块分配并清零 32 MiB，下一轮保留逻辑容量，比较按需分配对压力和注册的影响。

SpringBoard 标号 17 至 85 接收为 259，仍经 ControlCenterServices +0xed10 和 CoreServices +0x2b598。15 个 AddContext 入口的两个上下文均归属 backboardd（65）。门控 0x80010，六次 0xf7。未见 MSURFOP 0、MFBOP 4/5、MSWAP 或 MCOMMIT。启动图两层读回各 51,849 个非黑像素，pulse=5。

PID 1 满 85 秒，末次 #19903 为 368 入口。HS-G1 104.85 MiB/s，ACCEPT、SYS_MOUNT_OK: /dev/disk3s1、DYLD_FLAGS_8、81/81、SYS64K、RAMVAR 8/0/32。未见 BREAK、FAIL、REASON 或 K70PAN。15:16:52 从 B 启动，单起点，首轮 445,601 字节，CRC 正确、剩余 5 次、尾随 0。362 秒 ADB，378 秒 Android A 完成，Enforcing，A 成功、B 优先级和次数归零。

### F46a 真机结果

原生内核 `feb181d`，打包 `49507ea`，独立 RELEASE 固件 `e759131`，镜像 `K70U-F46a/boot.lab.bin`。[跨空洞窗口](linux-build.md#f46a-跨空洞窗口)。F45t 仅主机验证，已恢复 F45s 的 32 MiB 预分配 RAM Data、85 秒采样和原版 jetsam。原生 24,097,504 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，214 个分支目标与 F45s 一致。ADT 16,372 字节，本地 AVB 验证 49,864,704 字节。只刷 boot_b，正常切槽。

**XNU 实测可用 2496 MiB。** 本轮高地址发布前，在 DarwinBoot 分配点测得最大常规段从 0x48a00000 开始，长 0x1e500000（485 MiB），对齐后最大容量 0x1befc000（468,697,088 字节）。按旧 AllocateWindow 的判断，F45q / F45r 请求均没有合格候选，正常取得内存图后会返回 EFI_OUT_OF_RESOURCES。旧镜像没有直接留下返回码。

EFISPAN 起点 0x16d004000、跨度 2560 MiB，EFIHOLE 唯一空洞为 0x1be000000 起的 64 MiB。MEMORY 为 2,617,245,696 字节，首次 579,769 页可用，调用 33,792 时仍有 471,451 页。HS-G1 和所有者认证策略保持不变，ACCEPT、SYS_MOUNT_OK /dev/disk1s1、DYLD_FLAGS_8、81/81 分卷正读和 SYS64K 均成立。RAMVAR 8/0/32。

17 至 85 秒均见同一 lsd PID 110，末次 131,325 次调用，足迹 6,145,472 字节。未见 LSHIWAT 或 LSEXIT。目录组 lsd-dir 仍有两次 ENOENT，csstore 组有五次。SpringBoard PID 30 和 backboardd PID 65 存活到 85 秒。MSBWAIT 最晚仅采到 17 秒的接收 84，尚不能据此确认注册完成或同步等待解除。13 次 AddContext 入口均属于 PID 65，5 次 MRENDER 均为 0xf7，MSWAP 和 MCOMMIT 均为 0。PANEL 和 MIRROR 各读回 51,849 像素。副核 0，定时器 1。

首轮 pmsg 449,356 字节，单次启动，尾标 CRC 正确。350 秒 ADB 恢复，363 秒 Android A 启动完成，Enforcing，B 重试和优先级均为 0。下一轮扩大读缓存和 RAM Data，按首次安装种子补目录，增加晚期接收和注册进展采样。专用编译机转为停机保留磁盘模式。

### F46b 真机结果

源码 `5427d21`，固件 `e759131`，镜像 `K70U-F46b/boot.lab.bin`。[目录与缓存配置](linux-build.md#f46b-目录与只读缓存)。云端增量编译原生 24,113,920 字节、严格预链接 93,618,176 字节，0 未解析、0 存根、214 个分支目标一致。ADT 29,216 字节。仅下载待签名镜像，摘要一致，本地 AVB 验证 49,864,704 字节。仅刷 boot_b，正常切槽。自动回到 Android A，B 重试和优先级均为 0。首轮 pmsg 473,735 字节，单次启动，尾标 CRC 正确。

ACCEPT、SYS_MOUNT_OK /dev/disk4s1、DYLD_FLAGS_8 和 81/81 分卷正读。MEMORY 2,617,245,696 字节，在第 39,424 次调用时有 439,127 页可用。修正解码器对数字后缀的过滤后，原始记录回放确认 RAMDIR2 为 197 项、14,580 字节、128 MiB，RAMVAR 8/0/197。第 229,376 个缓存请求累计命中 213,866 次，同一计数 F46a 为 209,328 次。两轮工作量不同，不能从命中数直接推算速度。

lsd PID 110 在 105 秒时为 221,955 次调用，未见 LSHIWAT 或 LSEXIT。主线程接收 229 的栈包含 __LSServerMain 和 xpc_connection_resume，第 196,608 次工作调用仍在 CFBundleCopyResourceURLForLocalization 查找目录。lsd-dir 组两次 ENOENT，csstore 组五次，分组包括目录下的文件，不能据此认定目录本身缺失。SpringBoard PID 29 在 22 秒接收 270，32 至 105 秒停在接收 271，栈包含 CoreServices +0x2b750 和同步 XPC。未证实注册完成。15 次 AddContext 入口全部归属 backboardd PID 65，三次 MRENDER 均为 0xf7，MSWAP 和 MCOMMIT 都为 0。镜像层读回 51,849 个像素。

### F46c 真机结果

源码 `d82d1a5`，固件 `e759131`，镜像 `K70U-F46c/boot.lab.bin`。[双核对照](linux-build.md#f46c-双核对照)。云端原生 24,114,128 字节，严格预链接 93,618,176 字节，0 未解析、0 存根、214 分支检查通过。待签名镜像摘要一致，本地 AVB 验证 49,864,704 字节。仅刷 boot_b 并正常切槽。387 秒自动回到 Android A，B 重试与优先级均为零。pmsg 单次启动，473,546 字节，尾标 CRC 通过。

ACCEPT、SYS_MOUNT_OK /dev/disk5s1、DYLD_FLAGS_8、81/81 分卷正读，MEMORY 2,617,245,696 字节。27 次 CPUS 采样均为 requested=1、secondaries=0、timers=1。CPU1 始终为步骤 3，MPIDR、定时器和 SGI 读数均为 0。ArmCpu::startThread 在调用 processor_start 前写入 3，但本版 ml_processor_register 内已执行 processor_boot。注册返回后驱动的 2、3 会覆盖更早的 4 至 7。conduit=1 证明进入过 startCPU 的 SMC 路径，不能据此证明副核执行到了复位向量。旧记录的 psci_u32 初值与成功值均为 0。[F46e 复核](linux-build.md#f46e-副核首次启动)。CPU0 定时器从 14,996 增至 42,970。下轮先恢复单核。

RAMVAR 8/0/197，AKSPID 仍拒绝打开，已定位旧目录数检查。[F46d 修复及探针](linux-build.md#f46d-目录就绪与应用扫描)。lsd 到 110 秒共 92,613 次调用，无 LSEXIT 或 LSHIWAT。SpringBoard 主线程从第 22 秒至 110 秒的末次接收均为 268，栈包含 ControlCenterServices +0xeb1c、__os_log_impl、libdispatch 和 mach_msg，和 F46b 的 CoreServices 等待不同。仅此无法认定已完成注册或确定日志服务死锁。镜像读回 51,849 像素，MSWAP、MCOMMIT 均为 0。

### F46d 真机结果

源码 `9457e2d`，固件 `e759131`，镜像 `K70U-F46d/boot.lab.bin`。使用 2496 MiB、单核、原版 jetsam、16 MiB 缓存、128 MiB 临时 Data 和 [VAR2 就绪检查](linux-build.md#f46d-目录就绪与应用扫描)。云端原生 24,114,856 字节，严格预链接 93,618,176 字节，0 未解析、0 存根、214 分支一致。仅下载待签名镜像，摘要匹配，本地 AVB 验证 49,868,800 字节。仅刷 boot_b 后正常切槽。490 秒自动回到 Android A，B 优先级和重试均归零。pmsg 单次启动 381,128 字节，CRC 正确。ACCEPT、SYS_MOUNT_OK /dev/disk5s1、DYLD_FLAGS_8、81/81 分卷正读、SYS64K。

RAMVAR 8/0/197 后 backboardd 的 AKSPID 为 2/0，AKSSTATE 选择器 0、17、35 均返回 0。lsd 同一实例持续到第 210 秒共 697,836 次系统调用，无高水位或退出记录。LSAPPS 从第 62 秒的 34 个包增加到 97 秒的 155 个，第 262,144 次调用时达到 221 个，之后保持。总计 99,195 次应用路径尝试、2,346 次直接 Info.plist 查询，跳过 0 次。csstore 从 97 秒的 0/0/5 变为 210 秒的 7/4/8（找到、成功但无叶节点、失败）。这些数据支持应用扫描推进，不能单独证明每个应用注册成功。

**SpringBoard 已越过 LaunchServices 同步等待。** 第 32 至 192 秒仍为接收 263，栈含 CoreServices +0x2b750。第 197、202、207、210 秒依次为 818、930、1554、1563。末次栈包含 UIKitCore、CoverSheet、PosterBoardServices、BoardServices 和 libxpc。只有一次末尾栈，尚不能认定新死锁。前期 103 条 MCTX 均为 backboardd，最后一次采样查询 4096 在第 87 至 92 秒之间，未覆盖上述变化。MSWAP 和 MCOMMIT 均为 0，启动图镜像读回 51,849 像素。

### F46e2 首次换帧请求

源码 `d7d1fce`，固件 `e759131`，镜像 `K70U-F46e2/boot.lab.bin`。[300 秒采样](linux-build.md#f46e2-晚期合成采样)。云端原生 24,115,096 字节，严格预链接 93,618,176 字节，0 未解析、0 存根、214 分支一致。待签名镜像摘要匹配，本机 AVB 验证 49,868,800 字节。仅刷 boot_b，正常切槽，578 秒自动回到 Android A。B 重试与优先级均归零。首轮 pmsg 411,559 字节，单次启动，尾标 CRC 通过。ACCEPT、SYS_MOUNT_OK /dev/disk3s1、DYLD_FLAGS_8、81/81 分卷正读，SYS64K。

**SpringBoard 进入主事件循环。** 第 187 秒接收仍为 258，第 192 秒变为 802。第 300 秒接收 10,641，用户栈含 GSEventRunModal、UIApplicationMain 和 SBSystemAppMain。lsd 同一实例 692,698 次系统调用，221 个应用包散列，未观察到 LSEXIT、LSHIWAT 或 APPTRAP。csstore 计数为 9/4/8。SpringBoard、backboardd、lsd、mobileactivationd 均存活到 300 秒。

**MSWAP 3，MCOMMIT 0。** 查询 11,264 首次采到 SpringBoard PID 29 的上下文，12,288 已有根层。早期和间歇 MGATE 的 18 个样本仍为 0x80010，未覆盖实际提交瞬间。第 257 至 267 秒 backboardd PID 65 连续三次送来 BGRA 请求，均为 check=0。每次 MKICK 均为 0/1/1，随后 MOBILE 13/1，队首存在但再次解析图层或取得 backing 失败。未进入像素提交。启动图镜像读回 51,849 个非黑像素。后续 selector 6 等待错误出现于队列未退休之后，未改动等待逻辑。

[副核](linux-build.md#f46e-副核首次启动)记录 SMPRESET 2/4/256，SMPSTEP 4/0/0，CPU_ON 已返回 0，CPU1 通过 MPIDR 0x100 匹配且进入 start_cpu，未到 initCPU，未观察到副核定时器或 SGI。下轮隔离显示问题，暂用单核。

### F46f 真机结果

源码 `e9c09ea`，固件 `e759131`，镜像 `K70U-F46f/boot.lab.bin`。单核、300 秒，[换帧队列修复](linux-build.md#f46f-换帧队列)。云端原生 24,115,200 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，214 分支目标一致。待签名镜像摘要一致，本机 AVB 验证 49,872,896 字节。仅刷 boot_b 并正常切槽。578 秒自动回到 Android A，B 重试与优先级归零。首轮 pmsg 389,205 字节，单次启动，尾标 CRC 正确。ACCEPT、SYS_MOUNT_OK /dev/disk1s1、DYLD_FLAGS_8、81/81 分卷正读，SYS64K。

lsd 运行到 300 秒，696,214 次调用，221 个不同应用包散列。未记录 LSEXIT 或 LSHIWAT。SpringBoard 已进入事件循环，采到 21 条属于 PID 29 的 MCTX。第 272 秒后 backboardd 的 IOSurface 创建与显示选择器 4 返回成功，随后 CHILD 记录 PID 65、状态 10、命名空间 2、原因 10，即 SIGBUS。第 277 至 300 秒 SpringBoard 保持接收序号 5,085，栈含同步 XPC、BoardServices 与 BackBoardServices。未出现 MSWAP、MQUEUE、MREAD 或 MCOMMIT，尚无法评估队列修复。启动图镜像读回 51,849 像素。现场反馈仅见苹果图案，反馈时间早于上述事件。

### F46g 首次连续提交真实帧

源码 `300bd60`，固件 `e759131`，镜像 `K70U-F46g/boot.lab.bin`。单核 300 秒，保留 [F46f 队列修复](linux-build.md#f46f-换帧队列)，增加 [异常记录](linux-build.md#f46g-显示进程异常)。云端原生 24,115,376 字节，严格预链接 93,618,176 字节，0 未解析、0 存根，214 分支目标一致。仅下载待签名镜像，摘要一致，本机 AVB 验证 49,872,896 字节。仅刷 boot_b 并正常切槽。597 秒自动回到 Android A，B 重试和优先级归零。首轮 pmsg 410,809 字节，单次启动，尾标 CRC 正确。ACCEPT、SYS_MOUNT_OK /dev/disk3s1、DYLD_FLAGS_8、81/81 分卷正读、SYS64K。

**首次连续收到真实合成帧并触发 DSI0。** 在第 252 至 257 秒之间首次提交。backboardd 的 MSWAP 和 MCOMMIT 均达到 48 条记录上限。53 次 MQUEUE 全部为单层、身份匹配、完整头复检失败。首次入队后 updated 和 disabled 同为 0x80000007，随后可见两者同为 1。这解释了 F46e2 重做验证时拒绝队首的现象。首帧已观察到 MOBILE 14，家族完成当前请求。48 条帧记录含 7,161 至 13,328 个非黑像素，前三次 MREAD 分别为 10,524、7,291、7,165，两块帧缓冲逐像素不一致数均为 0。每次 pulse 均为 5，表示已触发，观察期内未看到 BUSY 下降。现场疑似看到手势线。尚未独立确认具体图形、完整界面或触控响应。

SpringBoard、backboardd、lsd 和 mobileactivationd 均存活到 300 秒，SpringBoard 接收序号 11,382。lsd 共 708,105 次系统调用，221 个不同应用包散列，无 LSHIWAT 或 LSEXIT。F46f 的 SIGBUS 本轮未复现，故障原因仍待确认。未修改 SwapWait、认证或 jetsam。

### F46h 真机确认 iOS 界面

源码 `a04eb88`，固件 `e759131`，镜像 `K70U-F46h/boot.lab.bin`。沿用 F46g 单核、300 秒、HS-G1、所有者信任和快速复位，增加 [触控身份和画面区域](linux-build.md#f46h-触控身份和画面区域)。云端原生 24,115,928 字节，严格预链接 93,618,176 字节，0 未解析、0 存根、214 个分支目标一致。待签名镜像两端摘要一致，本机 AVB 验证 49,872,896 字节。仅刷 boot_b 并正常切槽。583 秒后 Android A 启动完成，B 优先级和重试均为零。读回 boot_b 全镜像摘要匹配。首轮 pmsg 407,491 字节，单次启动，CRC 正确。ACCEPT、SYS_MOUNT_OK /dev/disk5s1、DYLD_FLAGS_8、81/81 分卷正读、SYS64K。

**机主在首次重启前拍到顶部时间和电池图标、底部两行提示、白色手势条和右下角圆形按钮。** 现场确认真实系统界面已经显示。照片未入库。MSWAP、MCOMMIT 各达到 48 条记录上限。第 1、2、3、17、33、49 帧双缓冲读回均无差异。六次抽样非黑像素并集的外接矩形为 x=136..1155、y=50..2695，底部 128 行有 4,831 至 5,044 个非黑像素。第 49 帧为 7,165 个非黑像素，其中 5,044 个在底部。pulse=5 仍未观测到 BUSY 下降。SpringBoard、backboardd、mobileactivationd、lsd 均活至 300 秒。未见 APPFAULT、APPTRAP 或 LSEXIT。本轮进程普查没有 Setup 项，尚不能确认 Setup.app 进程、激活完成或交互。

FTPOWER 两路均为 0，GPIO3 输出低、GPIO4 输入低，SPI6 选择 7、未门控，231 至 234 功能号打包值为 0x2202。GPIO232 片选仍是 GPIO。按保护条件跳过芯片读取。本轮无触控输入。下一步核对电压选择和上电顺序，再验证 FT3683 身份及报告。

### F46i 触控芯片识别和 Setup 退出

源码 `af246b4`，固件 `e759131`，镜像 `K70U-F46i/boot.lab.bin`。单核 300 秒，追加 [触控冷启动](linux-build.md#f46i-触控冷启动)。原生 24,116,376 字节，预链接 93,618,176 字节，0 未解析、0 存根，214 分支目标一致。载荷两端摘要一致，本机 AVB 验证 49,881,088 字节。仅刷 boot_b 和正常切槽。579 秒自动回到 Android A，B 重试和优先级归零。单次首轮 pmsg 410,031 字节，CRC 通过。ACCEPT、SYS_MOUNT_OK /dev/disk1s1、DYLD_FLAGS_8、81/81、SYS64K。

**XNU 首次确认 N12 36 触控芯片 FT3683。** 交接仍为双电源关、复用 0x2202。FTVOLT 0/12/13，FTSTART 3/8738/17，复用 0x2222 且两路电源读回已开。复位释放后 GPIO3/4 均高，FTID 0/54/131，即 A3=0x36、9F=0x83，两次校验均正确。尚无触控报告或 HID 投递。

Setup PID 208 在第 227 至 267 秒的九次普查中出现，此后 CHILD 记录 status=9、namespace=10（OS_REASON_SPRINGBOARD）、reason32=0x8badf00d，符合应用看门狗终止。尚不能由故障码确定超时调用。SpringBoard PID 30、backboardd PID 65、lsd 和 mobileactivationd 均活到 300 秒。MSWAP、MCOMMIT 各达到 48 条上限。六次读回均无差异，第 49 帧 10,307 个非黑像素，其中底部 128 行占 8,186。后续核对 Setup 主线程和实际输入，保持原看门狗及 jetsam。

### F46j 双核阶段采样未留 pmsg

固件 `e759131`，双核对照镜像（`0028-secondary-mmu-stages.patch`）。仅刷 boot_b 并正常切槽。自动回退 Android A 时为 `AP_WDT`，未采集到 `pmsg-ramoops-0`（仅存此前切槽时的 `console-ramoops-0`）。无法由此确认 CPU1 最后停留在哪个阶段。

离线复查源码发现：`ArmCpu::startCPU` 仅对 `LowResetVectorBase`、`ResetHandlerData` 和 `const_boot_args` 执行 `cleanToMemory`，`osfmk/arm64/cpu.c` 仅刷新 `CpuDataEntries[cpu]` 与 `cpu_data_ptr`。`cpu_ttep`、`bootstrap_pagetables`（34 页）与 `rothkoSecondaryHandoff` 在 `PSCI CPU_ON` 前尚未刷至 PoC。后续双核排查需先补齐上述缓存刷回，再复测 `SMPRESET`。

### F46k 触控 IOHIDDevice 首次活跃与 DriverKit FPAC 定位

固件 `e759131`，单核 300 秒，新增 `--focal-hid`（`RothkoTouch.cpp` `NativeHidInput : public IOHIDDevice`、`FocalTechStream.h`）与 `0029-setup-wait.patch`（`SETWAIT`/`SETFRAME`），并修复 `test_trace.py` 对 `header=0x21` 的断言。云端原生 24,130,576 字节，严格预链接 93,634,560 字节，0 未解析、0 存根；保留全部 214 个基础分支，并因接入 `NativeHidInput` 新增 50 个 `com.apple.iokit.IOHIDFamily` 分支（共 264）。载荷两端摘要一致（`0f94696e...90be`），本地 RSA-2048 AVB 验证 49,893,376 字节（签名后 `ee3811df...1916`）。仅刷 boot_b 并正常切槽，359 秒 ADB 恢复，374 秒 Android A 启动完成。单次首轮 pmsg 255,176 字节，CRC 通过。

- **FT3683 的 `IOHIDDevice` 与 `IOHIDInterface` 首次进入 active。** `FTID status=0 high=54 low=131`，随后 `FTHID step=1 result=208 detail=1`、`step=2 result=0 detail=0`、`step=3 result=1 detail=1`；`providers` 从 69 增至 71，`active` 新增 `IOHIDDevice` 与 `IOHIDInterface`。
- 在 `call=32512`（`EXEC pid=151`，`available_pages=444449`）处提前复位，记录 `KSTATE pc=0xfffffff00b32a04c lr=0xfffffff00b40aba8 esr=0x72000000`（`EC=0x1C`，FPAC）。经符号化与反汇编确认：`PC = IODispatchQueue::Dispatch(IORPC)+0xe4`，`LR = IOUserServer::kernelDispatch(OSObject*, IORPC)+0x208`；Linux Clang 缺少 `__builtin_load_member_function_pointer`，`SimpleMemberFunctionCast` 回退为 `union` 分支，将 `IODispatchQueue::SetPort_Impl` 按 `0xe2c1` 签名后以 `0xe4fe`（`SetPort_Handler`）执行 `blraa`，必然触发 FPAC。尚未到达 Setup 或触控报文阶段。

### F46l2 修复 SimpleMemberFunctionCast 并越过 FPAC

固件 `e759131`，单核 300 秒，在 F46k 基础上合入 `0030-iig-ptrauth-member-cast.patch`（适配自 `diting` 同名补丁，保留 `0002-typed-notification-handler.patch`）：在内核编译分支将 `.iig.cpp` 的 `SimpleMemberFunctionCast` 改为调用 `OSMetaClassBase::_ptmf2ptf`。首次构建（`F46l`）刷前反汇编拦截到一处增量构建陷阱：`iokit/DriverKit/Makefile` 已生成新 `DriverKit/*.iig.cpp`，但 XNU 实际编译的是 `iokit/DEVELOPMENT/DriverKit/*.iig.cpp` 里的旧副本，导致仍残留 `0xe2c1`/`0xe4fe` 不匹配。确认全部 18 个文件的差异均仅此 4 行后，同步副本并清理旧 `.iig.cpo` 增量重编为 `F46l2`。

云端原生 24,146,968 字节，严格预链接 93,634,560 字节，0 未解析、0 存根、214 基础 + 50 `IOHIDFamily` 共 264 分支及全部标记通过。预链接反汇编确认 `IODispatchQueue::Dispatch` 已调用 `OSMetaClassBase::_ptmf2ptf`（`0xfffffff00b2bd7b8`），以 `0xe4fe` 重签后执行 `blraa x9, #0xe4fe`。载荷两端摘要一致（`b71a4ce4...35d`），本地 RSA-2048 AVB 独立验签通过（49,885,184 字节，签名后 `f7e4eb52...03b3`）。仅刷 boot_b 并正常切槽，338 秒 ADB 恢复，353 秒 Android A 启动完成（`Enforcing`）。单次首轮 pmsg 247,540 字节，CRC 通过。

- HS-G1 读取 32,241 块耗时 1,199,868 µs（104.96 MiB/s），策略认证 176,194 µs，`ACCEPT`、`SYS_MOUNT_OK: /dev/disk1s1`、`DYLD_FLAGS_8`、`RAMVAR stage=8 error=0 dirs=197`、81/81 分卷正读。`PANEL` 与 `MIRROR` 各读回 51,849 个像素（`pulse=5`）。
- 触控链路复现成功：`FTVOLT 0/12/13`、`FTSTART 3/8738/17` 与 `4/3/1`、`FTID 0/54/131`、`FTHID 1/208/1` → `2/0/0` → `3/1/1`，`providers` 由 69 增至 72，`active` 含 `IOHIDDevice` 与 `IOHIDInterface`。
- **F46k 的 FPAC（`esr=0x72000000`）已彻底消除。** 本轮推进至 `KEVENT call=30500`（`EXEC pid=149`，`available_pages=448850`）后命中新的 EL1 数据中止：`KSTATE pc=0xfffffff00b31d5d4 lr=0xfffffff00b406df4 esr=0x96000004`（0 级转换故障）。符号化与反汇编定位（复核 F46l2 镜像后修正 4 字节偏移）：`PC = __Block_copy + 0x30`（`ldr x21, [x8, #8]`，`[x0, #24]` 已读出带签名描述符指针），`LR = OSAction::SetAbortedHandler(void () block_pointer) + 0x1c`。尚未进入 `FTRX`/`FTSCAN`、`SETWAIT` 或 `MSWAP`。

### F46m 修复 Block 描述符鉴权并打通 IOHIDEventService 与 FT3683 SPI6 读包

源码 `0eaac42`，固件 `e759131`，单核 300 秒。合入 `0031-block-descriptor-pac.patch`（取自固定版本 `UniXNU-diting`：在 Linux Clang 缺少 `ptrauth_signed_block_descriptors` 时对带签名的 Block 描述符执行 `autda`/重签与 `isa` 签名）及 `0032-action-block-trace.patch`（`BLKCALL`/`BLKDONE`）。135 个补丁重放通过，18 对 DriverKit 生成文件核对一致。

云端原生 24,147,064 字节（`0522c005...4c6b`），严格预链接 93,634,560 字节，0 未解析、0 存根、214 基础 + 50 `IOHIDFamily` 共 264 分支及全部标记通过。预链接反汇编确认 `__Block_copy` 已对 `[x22, #24]` 检查非内核指针并执行 `autda`/`xpacd`，`IODispatchQueue::Dispatch` 保持 `_ptmf2ptf` → `0xe4fe` 重签。载荷两端摘要一致（`34260fb2...7a3`），本地 RSA-2048 AVB 独立验签通过（49,885,184 字节，签名后 `4e26f1de...14ed`）。仅刷 boot_b 并正常切槽，568 秒 ADB 恢复，584 秒 Android A 启动完成（`Enforcing`）。单次首轮 pmsg 413,121 字节，CRC 通过。

- **彻底越过 `OSAction::SetAbortedHandler` 崩溃，跑满完整 300 秒窗口**（`WINDOW seconds=300 call=66074 state=1`）。`KSTATE=0`、`APPFAULT=0`、`APPTRAP=0`。`BLKCALL`/`BLKDONE` 三次调用均为 `shape=3`（带签名描述符），三次均 `copied=1`。
- **触控栈 `IOHIDEventService` 首次进入 active。** `FTVOLT 0/12/13`、`FTSTART 3/8738/17` 与 `4/3/1`、`FTID 0/54/131`、`FTHID 1/208/1 → 2/0/0 → 3/1/1 → 4/7/0`（`7 = IOHIDInterface | IOHIDEventDriver | IOHIDEventService` 全部挂接）。`SERVICES` 的 `active` 增至 8 项，含 `IOHIDEventService`、`IOHIDDevice` 与 `IOHIDInterface`。
- **FT3683 实机连续读包通过完整 CRC-16。** `FTSCAN polls=1000 reads=917 reports=0`。19 条 `FTRX` 采样（含第 1..12、16、32、64、128、256、512、1024 次）全部为 `status=4`（`Result::variant`）、`header=0x5f`（`packet.bytes[8]`），说明 2,185 字节 SPI6 传输、`rx[3] & 0xa0 == 0` 以及 2,176 字节 CRC-16（`0xffff`/`0x8408`）全部通过，仅高半字节为 `5` 而非解码器当前要求的 `2`（故未生成 HID 报告）。下轮需打印 `status=4` 帧的前段字节并区分静置与触碰报文格式。
- **显示与 Setup**：`MSWAP=43`、`MCOMMIT=42`、`MREAD=5`（全部 `different=0`），`MBOX` 外接矩形 `x=136..1155`、`y=50..2695`（`last128=4908..8847`）。`Setup` PID 210 从第 232 秒存活至 292 秒（`SETWAIT` 第 232..252 秒为 `receive=215`，第 257 秒转至 `receive=440`，15 线程；297/300 秒 `threads=unknown`）。`CHILD pid=124` 为 `0x8badf00d`（`namespace=10`）。HS-G1 104.87 MiB/s、认证 175,783 µs、`ACCEPT`、`SYS_MOUNT_OK: /dev/disk5s1`、`DYLD_FLAGS_8`、`RAMVAR 8/0/197`、81/81 分卷正读。

#### F46m 的 Setup 主线程等待栈复核

在本机 24B156 的 arm64e 共享缓存中，将每条 SETFRAME 的 PC 减去本轮 SLIDE（0x11ee8000）。按 Mach-O 的 __TEXT 范围归属镜像，以 .81.dyldlinkedit 的函数起点和导出表定位，再由 __objc_methlist 的相对 IMP 和共享选择子池还原方法。下列偏移相对各镜像。四组均为 24 帧、error=0。215 的第 15..20 帧在共享缓存外，另用同版 SystemOS 的 Applications/Setup.app/Setup 校验。按 4 KiB 枚举映射位置，只有应用偏移 0x4d1000 同时命中 6 个 BL/BLRAA 返回点，选择子与上下层调用相符。

| 秒 | receive | 主线程调用方向与判断 |
| --- | --- | --- |
| 232..252 | 215 | UIKitCore 创建场景 → Setup 的 scene:willConnectToSession:options: → ensureSetupControllerWithFactoryBlock: → init → prepareAutoLockTime（+0x1e4350）→ +0x1e4300 → ManagedConfiguration +0x7a194 的 setValue:forSetting: → +0x7aec4、+0x79320、+0x79448、+0x79780 的 setParametersForSettingsByType:…waitUntilCompleted:errorCompletionBlock: → Foundation 转发 → xpc_connection_send_message_with_reply_sync → dispatch_mach_send_with_result_and_wait_for_reply → mach_msg。LIVE 五次均为 1/2，即 TH_WAIT、端口接收。Setup 的导入表和调用点确认写入 MCFeatureAutoLockTime，NSNumber 参数是 300。ManagedConfiguration 含 profiled 及 profiled.public 服务名，尚无端口证据区分。 |
| 257 | 440 | FrontBoardServices 快照请求 → UIKitCore 的 _createSnapshotContextForScene:withName:performLayoutWithSettings: → _performWithUICACommitStateSnapshotting: → QuartzCore +0x12ddc4 的 synchronize → +0x12e500 → mach_msg。收包选项 0x102、超时参数 1000 ms，返回路径检查消息 ID 0x73796e63（sync）。LIVE 为 9/8，采样当时等待内核读写锁写端。 |
| 262 | 441 | FrontBoardServices 的 performSnapshotWithContext: → libdispatch → _os_semaphore_create → semaphore_create。已离开 440，LIVE 为 1/6，等待信号量。 |
| 267..292 | 444 | UIKitCore 的 _prepareForSuspend → collectBackingStores → AssertionServices 的 acquire → RunningBoardServices +0x11238 的 acquireWithError: → +0xd620 的 acquireAssertion:error: → +0x16848 的 sendToConnection:error: → 同步 XPC。LIVE 六次均为 4/0，即 TH_RUN。 |

0023 已去掉 0017 的端口等待过滤，0029 复用这个行为。receive 是最近一次接收入口序号。按固定 XNU ac9718fb 的 thread.h、block_hint.h 和 0008 的采样实现，最后六次已知状态为运行中或在运行队列。444 是最后可定位的接收调用，不能把 267..292 秒归因于 runningboardd 阻塞。同期 runningboardd PID 30 仍有 14 个线程。297/300 秒的 unknown 对应任务不可取或 task_lock_try 失败，进程系统调用计数达 1831。下一步需采样 TH_RUN 时的实际执行 PC 与接收返回，确定挂起准备后的去向。

### F46n 前置测量与单指解码

Android A 的 N12 36 驱动报告 FT3683、固件 0x92、SPI6 mode 0 和 2176 字节。复核本机 focaltech_touch_rothko 模块，fts_irq_handler 的常规路径按 report[1] 高半字节分派 0、2、8，类型 2 的触点仍从偏移 4 开始，每点 8 字节。enable_touch_raw=1 时通过 get_raw_data_base_common 取得缓冲，在 24 字节主机元数据后读寄存器 1，再通知触控服务。XNU 的 readReport 命令字 0x8008a001 在总线上为 01 a0 08 80，去掉 7 字节前缀和 2 字节 CRC，report[1] 对应 packet.bytes[8]。主机元数据不在 SPI 上。

在 Android 锁屏只读采样 /dev/xiaomi-touch 的原始环形缓冲，并与 focaltech_ts 的 ABS_MT_POSITION_X/Y 对照。rothko_fts_thp_config.ini 给出 17×37、use_diff_frame=1、无轴交换或翻转、按下 300 和抬起 220。实测静置和触碰都有 A5 5F，故 5F 不能判断静置，也不能将低四位当作 15 个手指。字节 4..11 和 12..19 逐字节互补，48..49 为 37、17。自偏移 64 起的 629 个有符号大端 16 位差分值按 x×37+y 排列。纵滑时峰值从网格 (7,26) 移至 (7,12)，对应 Android 纵坐标同步减小。

F46n 保留原类型 2 路径，另按固定长度、CRC、签名、反码与尺寸识别矩阵。取正峰附近 3×3 加权中心，按节点中心映射到原 HID 单指路径，拒绝孤点与大面积信号。仅有效矩阵可产生抬起，保留末次坐标，handleReport 成功后提交状态。FTHEAD 最多记录 20 个样本的前 16 字节，FTGRID 配对输出峰值和索引。

Windows Zig cc 运行 test_focal_stream.cpp、test_trace.py 通过。按约 40 ms 采样的本机缓冲回放，静置 1250 次中 1242 次匹配矩阵，0 次按下。实触 3700 次中 3696 次匹配，产生 40 次按下、100 次移动、40 次抬起，Android 同期有 41 组按下和抬起。环形缓冲可含重复帧，回放时重建 SPI 前缀和 CRC，不能代替 XNU 线上 CRC 或 UI 验证。

### F46n 真机单指报告与首帧后的 SIGBUS

源码 5c5a3f6，K70U-F46n/boot.lab.bin，e759131，24B156 单核 300 秒。云端 GCC 三项 FT 测试和 trace 回放通过，未改 DriverKit，18 对生成文件一致。原生 24,147,088 字节，严格预链接 93,634,560 字节，0 未解析、0 存根。214 基础和 50 IOHIDFamily 分支的符号、属主与目标全部和 F46m 相同。载荷两端 SHA-256 一致，本机 avbtool 验证 RSA-2048 与 49,885,184 字节，签名镜像 SHA-256 为 cf9ba09ad8cb2f9ba9d3bf7bf9463b14a4fe4ddbd58ff916653b2249da746b44。仅刷 boot_b。ADB 569 秒，Android A 582 秒，Enforcing。首轮 pmsg 404,997 字节，单起点、CRC 正确、尾随 0。

**实机首次完成 5 组单指按下和抬起，handleReport 成功 42 次。** FTHID step=4 result=7，20 条 FTRX 均为 status=6（matrix）、header=0x5f。前 10 个 FTGRID 样本峰值为 5..10。第 1314 次读取首触，峰值 1233、索引 173，随后抬起峰值 16。5 组按下峰值范围 804..1335，抬起 9..149。FTSEND 稀疏日志共 15 条，按下、移动和抬起各 5 条，全部 result=0、presented=1。FTSCAN 1500/1423/28 → 2000/1898/42 → 3000/2855/42。机主只见标志或黑屏，未见界面。尚未验证用户态触摸响应。

- 首帧 MSWAP/MCOMMIT 各 1，MREAD nonblack=10805 different=0，pulse=5。第 3 次与第 4 次读包之间 backboardd PID 65 已发生 APPTRAP、APPFAULT 各 1，CHILD 状态 10。早于第一笔触摸。KSTATE=0，WINDOW seconds=300 call=81454 state=1，ACCEPT、SYS_MOUNT_OK /dev/disk1s1、RAMVAR 8/0/197、81/81。
- 本机 24B156 去 slide 0x12248000，PC 为 libsystem_platform.dylib 的 __platform_memset_pattern16 +0x100（stp q1, q2, [x3]），LR 为 CoreGraphics +0x51bb8。QuartzCore +0x2e2360、+0x2e29d8 和 dispatch_apply 在栈。ESR 0x92000061，FAR 0x11b607548，EXC_ARM_DA_ALIGN。目标仅 8 字节对齐。需查映射内存类型，不能仅从 FAR 推定是哪个 surface。
- Setup PID 208 在 232..247 秒的 receive=213 再现同一 ManagedConfiguration 写入路径。252..272 秒的 438 对应 F46m 的 441，最近一次接收为快照流程的 semaphore_create，采样状态为 TH_RUN。

### F46o 检查首帧后的对齐异常与触摸

源码 112539c，K70U-F46o/boot.lab.bin，e759131，24B156 单核 300 秒。仅刷 boot_b。原生 24,147,224 字节，严格预链接 93,634,560 字节，0 未解析、0 存根，214 基础 + 50 IOHIDFamily = 264 分支，符号、属主与目标均与 F46m 一致。未改 DriverKit，18 对生成文件一致。离线载荷 49,868,800 字节，SHA-256 两端一致。本机 avbtool 校验 RSA-2048，签名镜像 49,885,184 字节，SHA-256 为 dd5d6fd0f178c2c89132b0b8c74541afe73759b58ef6dad19462c417f022d776。

0033 仅在 DEVELOPMENT 且定义 ROTHKO_CACHE_TRACE 时将 VM_WIMG_RT 的 DRAM 分支改用与 WCOMB 相同的 Normal Non-cacheable 属性，保留非 DRAM 路径和 NX/PXN。已确认重编 pmap.o 并核对分支。若显示进程再次发生用户态对齐异常，APPATTR 记录翻译属性或失败码。F46n 没有采集该属性，不能断言其故障页使用了 RT。FTHEAD、FTGRID 使用独立于 FTSEND 的日志预算。

**300 秒内记录到 40 次 MSWAP、39 次 MCOMMIT，未复现 F46n 的 SIGBUS。** ADB 566 秒，Android A 582 秒，Enforcing。首轮 pmsg 414,255 字节，单起点，CRC 正确，尾随 0。ACCEPT、SYS_MOUNT_OK /dev/disk2s1、RAMVAR 8/0/197、81/81。WINDOW 结束时 call=65429、state=1。KSTATE、APPTRAP、APPFAULT 均为 0，无 APPATTR。

- backboardd 保持 PID 65 至 297 秒。首次提交在 257 和 262 秒普查之间，最后一帧序号 39、nonblack=10244、pulse=5。序号 1、2、3、17、33 的 MREAD 均为 different=0。读回只能确认缓冲内容，不能确认现场画面或手势响应。
- FTHID step=4 result=7。首帧后轮询，282 秒普查后 FTSCAN 500/429/0，287 秒普查后仍有第 512 次读取。18 条 FTRX 均为 status=6、header=0x5f，9 条 FTGRID 峰值 5..9。全程无 FTSEND。不能将不同启动中 F46n 的触摸和 F46o 的画面合并为一次交互验证。
- Setup PID 207 的 receive=206 经本机 24B156 去 slide 0x0fbb0000 后，ManagedConfiguration 五个偏移均与 F46m 的 215 相同。232、237、242 秒主线程处于 1/2，247 秒转为 4/0。247 和 252 秒之间收到看门狗终止记录（status=9，namespace=10，reason=0x8badf00d）。尚未证明自动锁屏写入独自导致超时。
- Setup 以 PID 239 重启，257..297 秒均有 LIVE，未见新的 SETWAIT。0017、0023 和 0029 中的接收采样器只在 tid 为零时登记首线程，输出还要求与登记的 tid 一致。下一版需要在进程更替时重新登记，并隔离上个 PID 的调用记录。

补查 F46n 的 Android 坐标回放。按原始缓冲时间戳去重，对峰值至少 300 且满足邻域条件的帧，取最近 12 ms 内的有效触摸坐标。两侧时钟以首个候选样本对齐，在 ±35 ms 内按 1 ms 步长寻找最多匹配数。偏移修正 −12..−9 ms 时均配对 136 帧，质心和 Android 坐标的绝对差中位数为 X 18.3..18.6、Y 11.5..11.8 像素，最大差分别为 73.4、61.1 像素。时间配对和滑动速度会影响差值。节点中心插值理论上距底边至少约 37 像素，需分别测量按钮命中和边缘手势。

### F46o 复测与首帧条件

机主确认首轮错过触摸窗口。复测前在 Android A 对照完整 boot_b，仍为 112539c 的 K70U-F46o/boot.lab.bin，SHA-256 同上。只重新激活 B 槽并重启，没有刷写分区镜像。ADB 566 秒，Android A 579 秒，Enforcing。单起点 pmsg 400,214 字节，CRC 正确、尾随 0。ACCEPT、SYS_MOUNT_OK /dev/disk5s1、RAMVAR 8/0/197、81/81。WINDOW 300 秒结束时 call=78393、state=1。KSTATE、APPTRAP、APPFAULT 均为 0。

**机主看到标志或黑屏，已实触。** backboardd PID 65 至少存活至 292 秒，MSWAP、MCOMMIT 均为 0。芯片 ID 36 83，FTHID step=3 result=1。RothkoTouch 的 tick 在首次提交前每 250 ms 重新排队，未进入 poll。没有 step=4、FTSCAN、FTRX、FTSEND，不能据此评价触点识别率。

Setup PID 243 于 267..272 秒之间启动，首次普查比上轮晚 45 秒。272..297 秒六次 receive=206。24B156 去 slide 0x1b91c000 后仍为 F46m 的 215 所在的 ManagedConfiguration 自动锁屏写入链。前四次 LIVE 为 1/2，最后两次为 4/0。窗口结束前未观察到该 PID 的退出记录。下轮需为晚启动保留首帧后的实触时间。

#### Setup 重启采样主机验证

e1f1916 的 0034 尚未装入上述两次 F46o 镜像。只对 Setup 重登第一位 BSD 调用者，以线程 ID 检查发布和读取，保留跨 PID 唯一的接收序号及 65536 次总上限。137 个补丁回放通过。取已应用补丁的接收器和登记代码，用 Zig cc 模拟重启、旧栈拒收、旧线程回溯期间新进程先发布、重复输出去重、SpringBoard 首次登记和计数上限，均通过。实机仍待捕获重启后的 SETWAIT。

### F46p 单核实触与晚期缺页错误

**首次在同一次启动中观察到真实单指上报、HID 用户客户端和持续换帧。** 机主反馈画面很卡，可能有响应，尚未确认菜单弹出、页面切换或内容跟手。420 秒是配置上限。本次没有 WINDOW 结束标记和 RESET CRC，以下计数均来自未封口的首轮记录。

源码 50261b3，含 e1f1916 的 0034，K70U-F46p/boot.lab.bin，e759131，24B156 单核。原生 24,147,344 字节，严格预链接 93,634,560 字节，0 未解析、0 存根。214 基础 + 50 IOHIDFamily 共 264 分支，符号、属主和目标与 F46m 相同。未改 DriverKit，18 对生成文件一致。离线载荷 49,868,800 字节，SHA-256 两端一致。avbtool 验证 SHA256_RSA2048 及 49,885,184 字节，签名镜像 SHA-256 为 64d4302be5c1fa49a57ca13606086ae20837445bda0fa3fb92ccf36810c81865。仅刷 boot_b。ADB 1001 秒，Android A 1013 秒，Enforcing。单起点 pmsg 404,924 字节。ACCEPT、SYS_MOUNT_OK /dev/disk5s1、RAMVAR 8/0/197、81/81。

#### 触摸与画面

- 262..267 秒之间首次提交。FTHID step=4 result=15，包含 IOHIDEventServiceUserClient 子节点。19 个 FTRX 样本均为 status=6、header=0x5f。前 7 个 FTGRID 样本峰值 5..12。第 171 次读取峰值 1295，索引 295，即 (7,36)，第 213 次峰值 1312，索引 590，即 (15,35)，落在右下方。
- 267..272 秒之间首次按下，presented=4。68 条 FTSEND 含 31 次按下、6 次移动、31 次抬起，全部 result=0。FTSCAN 500/439/23 → 1000/879/89 → 1500/1275/162 → 2000/1695/186。成功报告至少 186 次。FTSCAN、FTHID、FTRX、FTSEND 合计已达 96 条，后续缺少日志不能当作停止轮询。
- MSWAP 和 MCOMMIT 各达到 48 条上限。第 12 帧起非黑像素覆盖全屏。第 1、2、3、17、33、49、65、81 帧双缓冲读回差异均为 0。337 秒后仍有按下至抬起期间 presented 从 66 增至 67。单凭提交计数变化不能区分动画和触摸响应。

#### Setup 重启与用户态异常

- PID 208 在 227..247 秒的 receive=207 与 F46m 的 215 同一自动锁屏设置写入链，247 秒转为 TH_RUN，随后 status=9、namespace=10、reason=0x8badf00d。PID 243 在 262 秒开始出现独立 SETWAIT 和 SETFRAME。0034 跨重启采样生效。
- 本机 24B156 去 slide 0x12d34000。PID 243 的 629、631、635 已在 UIApplicationMain → GSEventRunModal → CoreFoundation 事件循环。277、282 秒的 643、647 位于 UIKit 场景设置切换和 _deactivateForReason:notify:。287 秒的 687 回到事件循环。312..357 秒最后接收为 699，317 秒起 LIVE 为 TH_RUN。
- KSTATE 0，APPTRAP 和 APPFAULT 各 5。按固定 XNU 的 sleh.c 与 kern_return.h，五次 code=10 是 vm_fault 返回的 KERN_MEMORY_ERROR。与 F46n 对齐异常不同。297 秒后 backboardd PID 65 一次数据读取异常（ESR 0x92000007）。__platform_memmove +0x1a4 的 ldr x6, [x1], #8 读地址落在 BackBoardHIDTouchEventProcessor 映像内。栈含该框架 +0x4800 的 appendDescriptionToFormatter:、Foundation 的 stringByAppendingString: 与 BaseBoard 的 descriptionForRootObject:。这个路径只证明触摸处理框架参与运行，无法证明特定控件收到事件。
- 307 秒后 SpringBoard PID 29 四次指令缺页异常（ESR 0x82000007）。已捕获的栈含 SwiftUICore、Gestures 的 updateWithNodes:reason:updateHandler: 和 UIKitCore。lsd PID 111 另见 LSEXIT namespace=2 code=10，此处为信号编号。367、377 秒出现 backboardd PID 339、383，后续 SpringBoard PID 385。尚无证据把缺页失败归因于某一项存储或内存问题。

#### 420 秒窗口核查

构建目录确认 FAST_RESET=1 和 GRAPHICS_SECONDS=420。反汇编确认 rothkoWindow 返回 420，rothkoEventProgress 检查 armedTries=5 并选择 42 或 3。实机 WDT mode=125、length=51200、SLOT remaining=5。第 4096 次调用在 136.765 秒，最后第 101091 次调用在 517.381 秒，间隔约 380.6 秒。最后可见 LIVE 为第 377 秒。ACTIVE 记录到第 27 次，恰为共享任务日志第 768 条。续期操作先于限额判断，无法由此得出实际续期次数。没有确认首轮复位源。

后续保持单核窗口上限 420 秒。优先隔离续期和触控计数日志，定位共享缓存缺页返回错误的路径。确认具体控件对实触有响应后，转 F46j 的 CPU_ON 前 PoC 刷回实验，范围为 cpu_ttep、bootstrap_pagetables 和 rothkoSecondaryHandoff。

#### F46p 后的主机回归

针对两组日志恰好达到限额的问题，将 ACTIVE 独立限为 42 条，FTSCAN 独立限为 21 条（0..10000，每 500 次）。使用 Zig cc 执行 drivers/RothkoRamMedia/Test/test_trace.py，在 301 和 420 秒合成场景中先耗尽 768 条任务和 96 条触控记录，再检查每次有效续期和每条轮询汇总均留下记录。越界汇总和超过上限的续期均被拒绝。未改变 WDT 配置、轮询时机和窗口长度。改动仅通过主机测试，未刷入 F46p。

### F46p 追查与 F46q 失败采样

重新按原始字节顺序检查首轮 pmsg。原解码器将六字符标记汇总在首行，并跳过了传输十六进制字段。补解码后，292..297 秒之间、第 24 帧之后，先出现 UFT=0、UOC=0xf、UDB=0，再出现 SystemOS 读错（卷内 4 KiB 块 0x487d9），第 26 帧后 OS 块 0x154c9 读错。其后才有 5 次 APPFAULT code=10 和 lsd SIGBUS。此 UTP 分支把 ready 清零并设置 dmaBad，之后两卷的物理读取都会失败。首因已定位在 UTP 未观察到完成。F46p 未保存请求类型，不能区分原始数据与哈希表页的首次物理读，也不能把各 VM 地址逐个配到块号。

Android A 恢复后，只读解析 unixnu 头与两卷偏移，分别从上述两个起点连续回读 32 块，逐字节比对本机 24B156 DMG 并逐块核对设备上的哈希表项，均一致。该对照没有重验整份签名，不能排除运行时传输失败。

末个缓存头在 123.343497 秒。PID 1 第 4096 次调用在 136.764543 秒，计划结束约 556.765 秒，续期允许截止约 558.343 秒。已记录的第 1..27 次 ACTIVE 在 133.460008..395.247451 秒，相邻间隔 10.009..10.293 秒，均值 10.069 秒。最后一次恰好耗尽共享额度，无法由此推断后续续期次数。LAST 在 517.380914 秒，距计划结束仍约 39.4 秒。没有有效封口，inspectPrevious 无法设置 priorTries，后续 B 槽尝试不能走有效 CRC 的快速重启路径。与 1001 秒才恢复 ADB 相符。无法从该日志确认首轮复位源或每次重试时长。

F46q 在 UTP 截止时再读同一门铃。仅在该位已清零时重新失效描述符缓存并读 OCS。仍忙、OCS 仍为 0xf 或有致命位，继续停用引擎。其余结果仍通过原 OCS、UPIU、SCSI、残量及 VerifiedRoot 检查。未重发命令。可复现的竞态是检查门铃时仍忙，线程恢复执行时已过截止时间，原逻辑未复查描述符。F46p 的 0xf 也可能只是初值，需以 UTPEND 实测区分。

### F46q 单核完整窗口与读盘回归

**420 秒结束，42 次有效续期，首轮 CRC 正确，未复现 KERN_MEMORY_ERROR。** 源码 170b8fe，包含 9838ebd、0034 和 0035。K70U-F46q/boot.lab.bin，e759131，24B156 单核。138 个补丁可应用。GCC 与 Zig cc 通过 UTP 截止竞态和日志测试。主机用 Android A 只读取得的完整策略包、本机公钥、两卷 DMG 运行 replay_verified.py，签名、边界、篡改拒绝和复制检查通过。18 对 DriverKit 生成文件一致。原生 24,149,224 字节，严格预链接 93,634,560 字节，0 未解析、0 存根，214 基础 + 50 IOHIDFamily 分支与 F46m 相同。离线载荷 49,872,896 字节，两端 SHA-256 一致。avbtool 验证 RSA-2048 和 49,889,280 字节。签名镜像 SHA-256 为 0962e0509cca449b44892bacbaeef794b5d5064d3398a365a089aed339199ce0。

仅刷 boot_b。ADB 686 秒，Android A 702 秒，Enforcing。首轮 412,490 字节，单起点、remaining=5、CRC 正确、尾随 0。ACCEPT，SYS_MOUNT_OK /dev/disk3s1，RAMVAR 8/0/197，81/81，KSTATE=0。

- 唯一 UFSERR 在启动后 21.270 秒、布局发现前，PID 0，available_pages=596542，原始 GPT LBA 1，stage=5，error=0x60102（sense 6 UNIT ATTENTION、response 1、status 2）。现有 GPT 重试成功。未见 UTPEND、UTPREG、UFSHEX、VRERR、BIOERR 或 VMERR。最后 SYSIO 达到 409600 次成功请求、1896072 块，RAWIO 491520 次、468618 次命中。lsd PID 112 在第 420 秒仍有 LSLIVE，未见 LSEXIT。
- F46p 的传输失败导致两卷都不可读，足以解释后续缺页失败。主机验证截止时再次取样可避免误停。F46q 没有触发这条慢路径，所以无法实机验证当时门铃与 OCS 的最终组合，亦不能确认每个异常的物理块号。故障采样只在异常分支取 PID、页数和时间，VM 返回点增加一次错误码判断。
- 末个缓存头 123.259655 秒，窗口第 4096 次调用 136.658295 秒。第 1..42 次 ACTIVE 在 133.366034..546.808258 秒，相邻间隔 10.001..10.410 秒。最后调用 #127315 在 557.848472 秒，距末次续期 11.04 秒。按 [Linux MTK WDT 的编码](https://github.com/torvalds/linux/blob/master/drivers/watchdog/mtk_wdt.c#L340-L357) 估算，mode=125 含双阶段位，length=51200 对应每阶段 25 秒。F46p 从第 27 条记录至 LAST 仍经过约 122 秒，不能认定第 27 次后停止续期。两轮的 ADB 恢复时间差为 315 秒，符合首轮有无有效 CRC 时不同的重试路径。未测得 F46p 硬件复位原因。
- 另有两次 backboardd 对齐异常，PID 65、279 均为 code=257、ESR 0x92000021，APPATTR attr=12（0x0c）、fsc=0。24B156 去 slide 0x12abc000 后同在 vImage +0x230770 的 ldp q4, q5, [x3], #0x20，QuartzCore +0x2e08dc、+0x2e29d8 和 dispatch_apply 在栈。两处地址均只对齐到 8 字节。此次仅 1 次 MCOMMIT，读回全黑。FTSCAN 最后为 4000/3878/0。本轮没有以控件响应为验收条件，显示问题仍在。
- 下轮转双核 PoC 刷回，不再延长单核窗口。保留失败采样以区分副核交接、存储和显示异常。

### F46r 双核启动与中断实测

**CPU1 已进入运行态。21 组快照均有两个核的定时器和 SGI 计数，四项计数在每次采样之间都增长。** 24B156、固件 e759131，源码 305d7b8，K70U-F46r/boot.lab.bin。双核启动参数与 80 秒窗口见[构建记录](linux-build.md#f46r-双核交接)。本轮不要求实触。

- 0036 在副核启动前将 cpu_ttep 的存储位置和 34 页 bootstrap_pagetables 刷至 PoC，清理并失效 rothkoSecondaryHandoff。初版 7b4e9a6 未刷机。反汇编发现 Darwin arm64 汇编器省略了分号后的指令，导致缓存维护缺少最后的 ISB，ArmCpu::signalCPU 的系统寄存器路径缺少 SGI 发送，轮询缺少计时读取。305d7b8 改为分行汇编，并修正自测输入、输出序号。两项修改一起上机，无法单独归因。
- 139 个补丁通过。云端 build-arm-driver.py ArmCpu、check-rothko-dts.py 和 check-secondary-objects.py（6a22e8e）通过。反汇编核对 0x22000 字节、0x80 字节、dsb sy 和 isb，两个发送点都有 dsb ishst、msr ICC_SGI1R_EL1 和 isb。18 对 DriverKit 文件一致。原生 24,149,128 字节，严格预链接 93,634,560 字节，0 未解析、0 存根，214 基础 + 50 IOHIDFamily 分支与 F46m 逐项一致。离线载荷 49,872,896 字节，两端摘要一致。RSA-2048 验证通过，覆盖 49,889,280 字节。签名镜像 SHA-256 为 81259a2b2bf275bdf702362dd1c3de7bf23b1f54153c4ad15f426c2e1c25e675。
- 仅刷 boot_b。342 秒 ADB 回连，358 秒 Android A 完成启动，Enforcing。首轮 pmsg 458,830 字节，单起点，remaining=5，CRC 正确，尾随 0。ACCEPT，SYS_MOUNT_OK /dev/disk4s1，RAMVAR 8/0/197，81/81 分卷正读。
- 21 次均为 CPUS requested=1 secondaries=1 timers=3、SMPRESET call=2 phase=25 affinity=256、SMPSTEP step=7 failure=0 psci_u32=0。CPU1 的 MPIDR 低 32 位为 0x81000100，亲和值 0x100。计数来自 ArmCpu 中断处理函数。

| 核心 | 定时器首次 → 末次 | SGI 首次 → 末次 |
| --- | ---: | ---: |
| CPU0 | 4,654 → 20,566 | 816 → 62,129 |
| CPU1 | 10,852 → 26,606 | 335 → 63,564 |

8 次 ACTIVE，第二到第三次间隔 22.316 秒，期间两核计数与 SYSIO 仍增长。其余间隔约 10 秒。窗口结束 call=44272 state=1，LAST 在 215.264451 秒。唯一 UFSERR 仍为布局发现前 GPT LBA 1 的 0x60102，重试恢复。SYSIO 最后 245760 次、1702218 块。UTPEND、UTPREG、VRERR、BIOERR、VMERR、KSTATE、APPTRAP 和 APPFAULT 均为 0。lsd PID 119、SpringBoard PID 30、backboardd PID 65 在第 80 秒仍存活。

本轮在首帧之前结束，未见 MCOMMIT、FTSCAN、SETWAIT。尚未测得双核下的首帧时间、Setup 看门狗退出率或控件响应，亦未验证其余六核。后续保持双核，对照首帧、Setup 启动与退出时间，保留读盘及对齐异常采样。

### F46q 对齐异常与 F46s 映射采样

F46q 两次 ESR=0x92000021 均为用户态读对齐错误。24B156 共享缓存去 slide 后，vImage +0x230770 处的 `ldp q4, q5, [x3], #0x20` 每次读两个 16 字节向量。往前追踪，函数入口从第二个缓冲描述符读出数据指针和行跨度，分别置于 x15 和 x11，每行将 x15 复制给 x3。写回另经 x2。两次 FAR 低四位都为 8。故障发生在混合层输入读取阶段，不能据此指认 DSI 目标帧缓冲。调用路径含 QuartzCore +0x2e08dc、+0x2e29d8 及 dispatch_apply。

[PAR_EL1](https://support.arm.com/documentation/ddi0601/2020-12/AArch64-Registers/PAR-EL1--Physical-Address-Register) 翻译成功时，APPATTR 取高 8 位有效属性。核对 F46q 预链接内核启动代码，写入 [MAIR_EL1](https://documentation-service.arm.com/static/5fad544dca04df4095c1c90c#page=145) 的值为 `0x0c0804ff00bb44ff`。按低字节开始计，索引 1 为 0x44（Normal NC），索引 7 为 0x0c（Device-GRE）。APPATTR 十进制 12 正是后者。Device 内存不支持该未对齐访问。

F46q 的 `_wimg_to_pte` 在 0xfffffff00adb7c04。反汇编中 +0x30 与 +0x6c 同跳至 +0xc8，+0xe4 比较物理地址相对 DRAM 起点的偏移与范围大小，范围内 +0xec 将 0x1c 减到 0x04。属性位 [4:2] 因而为 1。0033 已进入成品，排除了受管 DRAM 的正常 RT 分支直接生成 0x0c 的解释。

| 24B156 WIMG | DRAM 上的索引 | DRAM 外的索引 |
| --- | ---: | ---: |
| WCOMB 0x06、RT 0x17 | 1 | 7 |
| IO 0x07 | 7 | 3 |
| POSTED 0x27 | 7 | 5 |
| POSTED_REORDERED 0x2e | 7 | 6 |
| POSTED_COMBINED_REORDERED 0x26 | 7 | 7 |

IOMemoryDescriptor.cpp 的 iomd_mem_types 将 kIOInhibitCache 转为 VM_WIMG_IO，将 kIORealTimeCache 转为 VM_WIMG_RT。pmap_enter_options_internal 可用显式 WIMG 覆盖页策略，pmap_update_cache_attributes_locked 也会更新已有映射。F46q 未记录页策略和映射申请者，无法从 0x0c 唯一倒推申请参数。0037 记录异常页分类及其当前策略，不改变映射。

最小修复应在确认所属缓冲区后，限定到 CPU 合成使用的受管 DRAM 表面，在分配或创建映射时统一选择正常内存属性，检查同一页的其他映射和缓存同步。若范围判断失败，应先核对 gDramBase/gDramSize 与实际 DRAM 覆盖。保留 MMIO、UFS DMA、全局 MAIR 和访问保护。不要全局替换所有 VM_WIMG_IO，也不要单改 NativeLegacyDisplay 的内核只读回读映射来推断用户态问题已解决。

### F46s 双核 240 秒与高窗口越界

**双核跑满，Setup 进入主事件循环。两次 backboardd 对齐异常，唯一提交全黑。** 源码 85b869b，K70U-F46s/boot.lab.bin，固件 e759131，24B156，cpus=2。140 个补丁通过，Zig cc 和 GCC 日志回放通过，ArmCpu 和 cpu.o 指令检查通过，18 对 DriverKit 副本一致。原生 24,149,776 字节，严格预链接 93,634,560 字节，0 未解析、0 存根，214 基础 + 50 IOHIDFamily 绑定与 F46m 一致。载荷 49,872,896 字节，摘要两端一致，AVB RSA-2048 验证覆盖 49,889,280 字节。签名 SHA-256 为 26db84427d24c6a2c87948d26d375fc3a13e6e839d512e362998121fca1c6123。

核对机内 b17201 完整父描述、init_boot_b 及 F46r 镜像后仅刷 boot_b。已回 Android A，Enforcing，头部读回一致。恢复时另行取得 pmsg，未取得精确回连秒数。首轮 389,281 字节，单起点，remaining=5，CRC 正确，无尾随。ACCEPT、SYS_MOUNT_OK /dev/disk4s1、RAMVAR 8/0/197、81/81。唯一 UFSERR 为早期 GPT LBA 1 的 0x60102，重试恢复。UTPEND、UTPREG、VRERR、BIOERR、VMERR、KSTATE 均为 0。

- WINDOW 从 135.220356 到 375.311719 秒，实长 240.091363 秒，最后 call=130325。首个 MCOMMIT 距窗口起点 239.434550 秒，pulse=5，MREAD nonblack=0、different=0。未取得非黑首帧。F46p 首个非黑提交在 262..267 秒，超出本次窗口，不能据此计算 UI 加速比。
- 24B156 共享缓存 slide=0x13814000。Setup PID 312 在第 186.121773 秒首次发起系统调用，较 F46p 的 222..227 秒提早约 36..41 秒。第 187 秒 receive=168，第 192、197 秒 receive=547、558 均到达 GSEventRunModal / UIApplicationMain。第 202 秒起普查未见此 PID。PID 383 于第 232.173360 秒启动，第 237、240 秒 receive=1086、1128 也在主循环。SpringBoard 退出专用额度内无 0x8badf00d 记录。PID 312 消失原因不明，第二实例只观察了约 8 秒，不能判定超时已经消失。
- ACTIVE 共 23 次。第 2 到 3 次从 142.490512 到 164.614393 秒，间隔 22.123881 秒，复现 F46r 同一位置的 22.316074 秒间隔。其余均低于 11 秒。期间 SYSIO 65536 到 131072，PROGRESS 两点相隔 16.378046 秒，PID 1 调用号仅由 15441 增至 15449。两个定时器仍增长。续期由符合条件的 PID 1 事件触发，证据指向读盘期间 launchd 进展稀疏，未见整机停转或复位。
- 34 条 CPUS 均为 1/1/3。48 组 SMPRESET 2/25/256、SMPSTEP 7/0/0，最后一组在第 217 秒。CPU1 timer 11458→59193、SGI 301→140644，CPU0 timer 4029→54795、SGI 819→140846。CPU1 SGI 在第 12 和 17 秒同为 17919，之后恢复增长。末段受日志额度限制。
- PID 65 在 192..197 秒间重现 vImage +0x230770 读异常，PID 325 在首次黑帧提交后出现 libsystem_platform 的 __platform_memset_pattern16 +0x100 写异常（stp q1, q2, [x3]）。两者均经 QuartzCore +0x2e29d8，code=257、APPATTR=0x0c、MAIR=0x0c0804ff00bb44ff、dram=0、managed=1、page_wimg=0x06。由此锁定 WCOMB 页被按非 DRAM 路径映为 Device-GRE。F46q 同一读故障缺少当时的 APPMAP，归因依据是本轮复现。
- 只读解析两版载荷，/chosen 的 dram-base=0x40000000、dram-size=0x1c0000000，XNU arm_init.c 直接采用，vm_param.h 的 is_dram_addr 上界为 0x200000000。两轮 EFISPAN 均为 [0x16d004000, 0x20d004000)，上端 208 MiB + 16 KiB 在此上界之外。Android A 实机 FDT 内存为 [0x40000000, 0x340000000)，/proc/iomem 确认 [0x1c0000000, 0x33d600000) 为 System RAM。应优先纠正实验机 ADT 的物理 DRAM 长度。可分配内存仍由 DarwinBoot 的 2560 MiB 窗口和排除区决定。此次没有更改映射、启用更多核心或调整 WDT。

**后续离线对照**　在 F46s 的 29216 字节 ADT 上验证了[只调整 dram-size 的可选打包参数](linux-build.md#f46s-后的-dram-描述对照)，其余属性相同，未刷机。目标是让高窗口内受管的 WCOMB 页走已有 Normal NC 分支。双核尚无非黑首帧，继续保持两核。待验收后再做分核交接区、八核统计及 SMP 额度、实机 MPIDR / cluster_type / GICR 核对，再评估 80 秒的多核短窗。

### F46t 双核恢复连续非黑帧

**第 195.843843 秒首次提交非黑帧，48 条 MCOMMIT 均为非黑且 pulse=5，6 次回读均一致。Setup 同一 PID 运行至 240 秒。** 源码 18cfa4f，K70U-F46t/boot.lab.bin，24B156、e759131。复用 F46s（85b869b）已验证的 240 秒双核载荷和同一严格预链接内核，0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。离线调用 --lab-dram-12g 对应的 lab_dram_12g，重放 ADT 检查、重压对应 LZ4 块，完整解压核对仅 /chosen/dram-size 从 0x1c0000000 改到 0x300000000。载荷 49,872,896 字节。AVB RSA-2048 覆盖 49,889,280 字节，签名 SHA-256 为 53b530d7c7c66a00a3aa7956f35172e04b8aaecdb7a1ded4d780bb5a036e76f4。

仅刷 boot_b。ADB 在 510 秒回连，518 秒 Android A 启动完成，Enforcing。pmsg 单起点，396599 字节，remaining=5，CRC 正确，尾随 0。窗口 135.126058..375.201423 秒，结束 call=106246。ACCEPT、SYS_MOUNT_OK /dev/disk4s1、RAMVAR 8/0/197、81/81。EFISPAN、EFIHOLE 和 max_bytes=2617245696 与 F46s 一致。MAIR 仍为 0x0c0804ff00bb44ff。未见 APPFAULT、APPTRAP、KSTATE、VMERR、VRERR、BIOERR、UTPEND、UTPREG。早期 GPT 仍有一次 0x60102，重试恢复。两种对齐异常本轮均未复现。

- 首帧为 6901 个非黑像素。第 48 条在窗口 +238.150610 秒。MREAD 在第 1、2、3、17、33、49 帧的 different 均为 0，第 49 帧仍有 7296 个非黑像素。FTHID step=4 result=15。没有安排人工实触，FTSCAN 3000/2924/15，捕获一组按下与抬起。无法由此确认人为输入、控件响应或排除误触。
- Setup PID 307 从第 186.314082 秒首次系统调用到结束至少 53.76 秒。SETWAIT 从 187 秒 receive=113 到 240 秒 receive=583。无对应 CHILD、无换 PID。另有 PID 124 的 namespace=10 reason32=0x8badf00d，不能归给 Setup。
- ACTIVE 24 次，第 2 到 3 次间隔 21.920061 秒，与 F46r/F46s 同位置抖动一致。48 组中 CPU1 timer 12073→234565、SGI 250→138367，CPU0 timer 3389→224377、SGI 863→135711。33 条 CPUS 均为 1/1/3。
- 实机 Android FDT 的 8 个 CPU reg 与本地 rothko.dtb、载荷 ADT 一致，为 0x000..0x700，步长 0x100。板级 FDT 的 unixnu,cluster-type 与 ADT 的 cluster-type 均为 4E + 4P。GICR 地址 0x0c440000，长度 0x200000，板级描述步长 0x20000。尚未验证 CPU2..7 的 XNU 中断投递。下一步先处理 USB 调试和 UFS 冷启动成本。

### F46u MT6989 USB0 与 UFS 能力短测

**Android 对照。** 本机 FDT 的 usb0@11201000 是连接到主机且已配置为 high-speed 的 UDC。MAC 为 0x11201000 长 0x2e00，IPPC 为 0x11203e00 长 0x100，USB2 PHY 为 0x11e40000 长 0x400。GIC SPI 273，电源域 2，sys_ck、host_ck、frmcnt_ck，OTG、force-vbus。另一个 usb1 未连接。Android 只读 debugfs 的 HW_ID/SUB_ID 为 0x20180724/0x10060000，U2_CTRL 为 0x1848，STS1 为 0x01013d0f。TX/RX 各 0x2000 字节，EPINFO 为 0x0808。SPARE0 为 0。参见 [MT6989 DTS](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/arch/arm64/boot/dts/mediatek/mt6989.dts#L11607-L11639) 和 [MTU3 寄存器](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/usb/mtu3/mtu3_hw_regs.h)。

**构建。** 在原 F44 trust、G1、RAM Data、fast-reset 组合上给 build-iphone-linux.py 增加 --lab-transport-probe。保持双核与 --lab-dram-12g。仅在 B 剩余 5 次且 A 健康、WDT 和 pmsg 检查通过后，在发布介质之前读取本地与对端 PA_MAXRXHSGEAR。检查 SPM +0xe10、TOPCKGEN +0xa0/+0xb0、PERICFG_AO +0x14。仅在通过时读 IPPC，再按标识和复位状态决定是否读取 MAC。TRDONE 后请求现有 CRC 复位。USB 采样没有写寄存器、确认中断、读取 FIFO 或操作 PMIC。

**目标边界。** [MT6991 的参考实现](https://github.com/songyingqi12321/mtk-dimensity-ios-xnu/blob/6ddd719779eae66210d6b30e01802710fe269f31/patches/xnu-12377/added/bsd/dev/board/usb_mtk.c) 的 eUSB2 转接器、UTMI 宽度、PMIF 操作不适用于直接移植。优先只发启动进度的 CDC-ACM，保留 pmsg CRC 作为独立回收渠道。CDC-ECM 还需要网络接口、双向帧收发和主机驱动。SSH 另需机内认证服务，当前不开放命令入口。

**UFS 成本。** Android 读到双向 G4 x2、FAST、Rate B。FDT 的 UFS 时钟档位是 273 / 499.2 MHz。F46t 的第 1、81 份头分别在 24.250920 和 122.358317 秒，间隔 98.107397 秒。夹住第 81 份头的 SYSIO 两次累计 busy_us 为 62635283 和 63645298，含读盘之外的介质层开销。不能按物理档位倍率直接折算整段时间。下一步先单独评估同 Rate A 的 G3，保留当前通道数和所有读回检查。G4 另需核对 [初始适配](https://github.com/torvalds/linux/blob/master/drivers/ufs/core/ufshcd.c)、PHY 与时钟条件。没有改动认证策略。

**F46u 实测。** 3b6841c，K70U-F46u/boot.lab.bin，24B156、e759131、双核。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 68a6024d6b185de7a079ef36f49e504a661a1c4f4904188b404fc6234ffea854。仅刷 boot_b。150 秒 ADB 回连，165 秒 Android A 启动完成，Enforcing。2093 字节，单起点，remaining=5，CRC 正确，尾随 0。GPT 仍有一次可恢复的 0x60102。G1GOOD、VROK、OSPASS、SYPASS、TRDONE，按预期未发布介质，未进入图形窗口。

- XNU 的 UPW=0xe2f3000d、UCK=0x01050204、UXC=0x02010101、UFC=0，电源和门控检查通过。USB0 ID 与 Android 一致，UC0=0x10411021、UC2=1、US1=US2=0、UP2=0x4f、UDC=0x101。IP 仍处于软件复位，设备侧掉电，U2 主机选择、掉电和禁用位均置位。此时跳过 MAC 读取。下一次先按 MT6989 次序解除复位和启用 U2 设备端，仅在 PLL、参考时钟及两级复位检查通过后访问 MAC。
- 本地 HSG=5、对端 PSG=5，当前 LRX=LTX=1。G1 Rate A 单通道，策略 32241 块耗时 1.201011 秒，104.86 MiB/s，认证 0.173928 秒。能力上限不能保证在当前 PHY 和时钟下稳定升档。

### F46v USB0 高速串口首次实收

6f1a050，K70U-F46v/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 dd42e3077b31055a3c5847325d9367b711ce0a298ee5fb0a1ce79a3d0311ef95。仅刷 boot_b。双核，--lab-transport-probe --lab-acm。162 秒 ADB 回连，177 秒 Android A 启动完成，Enforcing。2733 字节，单起点，remaining=5，CRC 正确，尾随 0。原 G1 x1 与两端能力一致，GPT 重试恢复，VROK、OSPASS、SYPASS、TRDONE。

**Windows 在回 A 前实收 45/45 条固定进度。** XSPHY U2 的 DTM0/1 为 0x02000000/0。只在 F46u 初态启用设备端，UA1=0xd0f，UA2=1，UAP=0x1848。端点及 FIFO 与 Android 一致，UCF 低三位为 3，UPM=0x64f1。1 次总线复位，41 个 SETUP，1 次 STALL，与查询未实现的字符串 0xee 一致。配置和 DTR 均置位。Windows 自动识别串口，接收 45 条 VROK OSPASS SYPASS，设备相对时间 986..11998 ms，设备 USN=45。12 秒后断开并执行寄存器恢复，未启用 DMA、命令输入、ECM 或 SSH。本轮只验证媒体检查完成后的固定进度，尚未覆盖正常加载过程。

[1209:0001](https://pid.codes/1209/0001/) 为共享的非唯一私测标识，禁止在分发、量产、销售设备上使用。测试时只接一台实验机。保留原 CRC 封存与回 A 流程。

### F46w G3 单通道与实时分卷进度

c556158，K70U-F46w/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 f81091141253c3357a57d99931e4603135870faa03e9d3989bc8862ff0c58b42。仅刷 boot_b。双核，55 秒，--lab-transport-probe --lab-acm --live-acm --lab-g3。280 秒 ADB 回连，296 秒 Android A 启动完成，Enforcing。444270 字节，单起点，remaining=5，CRC 正确，尾随 0。

**第 1 到第 81 个分卷用时 62.244930 秒，比 F46t 缩短 35.862467 秒（36.6%）。** 第 81 份头从 122.358317 秒提前到 86.682335 秒。两轮图形窗口不同，不能用整轮时长计算 UFS 收益。

- G1GOOD、G3GOOD，PMC 均为 1，UCL=0x07050202。两端最高档位均为 5。G3 x1 Rate A 读回成功，未调时钟或电压。32241 块策略读取用时 0.383454 秒，328.44 MiB/s，认证 0.174038 秒。VROK、OSPASS、SYPASS。第 10752 次请求与 F46t 同为 1347826 块，累计介质忙时从 62.635283 秒降到 27.136610 秒。保留 G3 作为可选短测参数。G4 未实测。
- Windows 实收 185/186 包。81 个 RELOAD 无缺号，78 个 SYSIO、16 个 CPUS、5 个 ACTIVE、3 个 FTHID 以及起始进度和窗口开始均收到。窗口结束已写入 pmsg，串口未收到。最后一组 CPUS 和 WINDOW 紧邻，发送后即断开。下一轮在定时结束时给最后一包最多 2 ms 等待。
- WINDOW 97.257625..153.214130 秒。ACTIVE 第 1 到 2 次相隔 21.552377 秒。CPU0 和 CPU1 的 timer、SGI 持续增长。GPT 仍有一次可恢复的 0x60102。未见 UTPEND、VRERR、BIOERR、VMERR、KSTATE 或 APPFAULT。未见 MCOMMIT，FTHID 到 step=3，未验收显示与触控。

### F46x 八核短窗与跨簇中断验收

280d779，K70U-F46x/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 cf8b134519f399d18ba65938bd1f645fc0c050ffb95034971061416dc16bbc87。仅刷 boot_b。内核源码 4c1e043，280d779 调整反汇编检查的顺序，复用同一批通过检查的对象。--cpus 8，80 秒，保留 F46w 的 G3 和实时 ACM。解压后确认 12 GiB 描述、2560 MiB 窗口和 cpus=8。304 秒 ADB 回连，320 秒 Android A 启动完成，Enforcing。单起点，344114 字节，remaining=5，CRC 正确，尾随 0。

**8 核首次通过 80 秒短窗。** 21 组 CPUS 均为 7 个请求、7 个副核运行。共 168 条 SMPCORE，全部 step=7、failure=0。CPU1..7 的 SMPHAND 均为 call=2、phase=25、conduit=1、PSCI 返回 0，affinity 0x100..0x700 与各 MPIDR 低 24 位一致。前 4 组 timer 位图 0x0f，后 17 组 0xff。部分相邻样本计数相同，八核计数均未回退且最后两组各核的 timer 和 SGI 仍在增长。无需回退到 4 核。

| 核心 | timer 首末值 | SGI 首末值 |
| --- | --- | --- |
| CPU0 | 7667 → 20684 | 252 → 129946 |
| CPU1 | 3246 → 15044 | 372 → 129078 |
| CPU2 | 281 → 11100 | 108 → 123290 |
| CPU3 | 1 → 10948 | 30 → 120749 |
| CPU4 | 0 → 10610 | 62 → 119591 |
| CPU5 | 0 → 10471 | 4 → 107176 |
| CPU6 | 0 → 10752 | 6 → 97564 |
| CPU7 | 0 → 10250 | 3 → 109821 |

- G3 Rate A x1，策略读取 326.98 MiB/s。81/81，分卷 1..81 为 24.084164..86.581645 秒，间隔 62.497481 秒。10752 次 SystemOS 请求累计忙时 27.135369 秒，与双核 G3 接近。
- WINDOW 97.389976..177.417712 秒，80.027736 秒，结束 call=100662。ACTIVE 7 次，间隔最大 21.125208 秒。GPT 早期一次 0x60102 重试恢复。未见 APPFAULT、APPTRAP、KSTATE、VMERR、VRERR、BIOERR、UTPEND 或 SIGBUS。无 Setup 样本、无 MCOMMIT 和 MREAD，FTHID 到 step=3。没有实触，也不能用本轮确认长窗显示、Setup 和温控稳定性。
- USB 实收 203/204 包。81 个 RELOAD、89 个 SYSIO、21 个 CPUS、7 个 ACTIVE、3 个 FTHID 全部收到，还有起始进度和 WINDOW 开始。即使给最后两包最多 2 ms，最后一个 WINDOW 仍只在 pmsg 看到。USN 是提交到设备 FIFO 的计数。串口断开不能证明实验完成，以回 A 后的 CRC 为准。
- 可用 python scripts/entry/check_smp.py PMSG --cpus 8 重放。检查单起点、CRC、窗口、每核计数及交接。传入错误核数 4 会拒绝。本轮按无调频温控的短窗约束收尾，不追加 240 秒测试。

### F46z 八核长窗中途复位与目录创建失败

14fdff9，K70U-F46z/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 a99f573d92623899cdfd2e49603b154a58b35dce37c21d6d38696b35455ae6c9。仅刷 boot_b。跳过未上机的 F46y。8 核，G3 Rate A x1，实时 ACM，300 秒目标，128 MiB 易失 Data，64 MiB SystemOS 小块缓存。ADB 第 365 秒恢复，Android A 第 381 秒就绪，Enforcing。单起点 300408 字节，remaining=5，CRC 正确，尾随 0。

**首帧之前提前复位。** WINDOW 开始于 97.413567 秒，LAST 236.833250 秒，距开始 139.420 秒。没有 WINDOW 结束。K70PAN 记录 vnode_rele_ext 使用计数为负。32 组 CPUS 均见 7 个副核，最后八核均为 step=7、failure=0。FTHID 到 step=3，未见 Setup、MCOMMIT、MREAD 或 FTSEND。KSTATE、VMERR、APPFAULT、VRERR、BIOERR、UTPEND、SIGBUS 均未见，GPT LBA 1 的早期 0x60102 重试恢复。不能据 CRC 判定完成 300 秒。

本机 24B156 共享缓存符号化显示，SpringBoard PID 30、418、438 均在 BaseBoardUI +0x33f0 触发 brk，首条由 SpringBoardHome +0x120150 调入。该断言分支指向 BSUIMappedImageCache.m 第 225 行的目录创建失败。此前 PID 1 调用 136363 返回 errno 28，其后 SpringBoard PID 402 和 logd 也有 ENOSPC。F46t 也曾记录 ENOSPC。扩大易失 Data 检验这一线索，尚不能断定 vnode 引用失衡与空间耗尽存在因果关系。

策略读取 326.36 MiB/s。串口收到 236 条，81 个分卷头间隔 62.459 秒。SMALLIO 最后 679936 次请求，39135 次命中，约 5.76%。ACTIVE 第 1 到 2 次间隔 21.054474 秒，覆盖续期目标时刻的 PID 1 慢调用为 0，期间 SYSIO 仍在推进。续期由 spawn 和有事件的 kevent 返回驱动，间隔不能直接当作 CPU 卡死时间。

### F46aa 八核与 256 MiB 易失 Data 首测

c85e938，K70U-F46aa/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 0df8aeb3af00ed60cd2cd6befdbfca1fe5419abefcf3b97d4f4492262d8e5c30。仅刷 boot_b。保留 F46z 的 G3 Rate A x1、8 核、实时 ACM、64 MiB 小块缓存与 300 秒目标。RAMDIR2 确认 256 MiB、197 个目录。ADB 在 560 秒回连，575 秒 Android A 就绪，Enforcing。单起点 152065 字节，remaining=5，没有 CRC 或窗口结束。

81 个分卷头全部收到。WINDOW 起点 97.495376 秒。ACTIVE 仅一次，96.796649 秒。PID 1 的 LAST 为 108.182007 秒第 15978 次调用 361，即 bsdthread_terminate。后续 12、17、22 秒的 CPUS 仍见相同调用计数，CPU6 定时器从 991 增到 1991，CPU0 SGI 从 13486 增到 17414。最后 SYSIO 163840 次，串口内核时标 121.766 秒，约 24.26 秒后断开。距唯一续期约 49.23 秒，疑似看门狗复位，缺少直接复位原因。最后一次线程退出调用无法证明主线程阻塞位置。

未记录 K70PAN、KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR 或 UTPEND。早期 GPT LBA 1 重试恢复。没有 Setup、首帧或触控样本，未运行到 F46z 的故障时段，暂不能判断扩容效果。

#### F46aa 同镜像复测

逐字节核对现有 boot_b 后只切到 B 重启，没有重新刷写。ADB 第 561 秒恢复，Android A 第 576 秒就绪，Enforcing。单起点 152354 字节，remaining=5，无 CRC。WINDOW 起点 97.944171 秒。唯一 ACTIVE 在 97.158339 秒，串口约 49.22 秒后断开。LAST 仍为 361，调用 15571，108.215329 秒，与首轮相差约 33 毫秒。22 秒仍有 81 个进程，SYSIO 最后 147456 次。没有首帧或 Setup 样本。

本次捕获 K70PAN 的 Ticket spinlock timeout，尚无锁持有者及调用栈。两次相似的断开时序不能归因于续期额度不足。最后一次续期都只用了 30 次额度中的 1 次。第二轮的 panic 也无法直接解释第一轮缺失的尾标。

### F46ab 八核 192 MiB 易失 Data 未取得启动记录

fbbfaa2，K70U-F46ab/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 57ea6897ef556206f87993a887c97cd124cd00777685664ad7944f7befa62974。仅刷 boot_b。8 核、G3 Rate A x1、实时 ACM、300 秒目标。构建时选择 192 MiB 易失 Data，关闭 64 MiB 小块缓存。F46ab 全部 64 MiB 的 boot_b 读回与签名文件逐字节一致。离线解压确认 8 核启动参数、12 GiB 描述、2560 MiB 窗口均与 F46x 相同，前三个 8 MiB 固件块内容一致。

第 609 秒观察到 ADB 在线，第 621 秒 Android A 就绪，Enforcing。Windows 未观察到新 ACM 枚举。回 A 后仅有 console-ramoops-0，未见 pmsg 或控制台里的 XNU 标记。无法确认启动阶段、Data 实际容量、G3、核心、Setup 或首帧状态。无日志不能用于认定某个具体故障。

### F46ac 四核同簇复现早期停顿

fbbfaa2，K70U-F46ac/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 e85b576ad14b6adc85144cdaf863dac0ac8ebef19a7d886989b53bb486ff1417。仅刷 boot_b。沿用 F46ab 已预链接的内核，在本地重新打包。解压后仅 cpus=8 改为 cpus=4 一个字节。延续 G3、300 秒、192 MiB 易失 Data、无小块缓存。ADB 第 560 秒恢复，第 573 秒 Android A 就绪，Enforcing。单起点 149645 字节，remaining=5，无 CRC。

串口恢复，分卷 81 在 86.637 秒。RAMDIR2 确认 192 MiB 和 197 个目录。3 个副核均已交接，最终计时器位图 0x0f，四核均 step=7、failure=0。WINDOW 从 97.332332 秒开始。唯一 ACTIVE 为 96.646064 秒。第 15727 次调用 361 留下 LAST，时标 108.094009 秒，与 F46aa 两轮的 108.182007、108.215329 接近。最后一次串口 SYSIO 为 147456。约第 48.5 秒断开，缺少结束标记和 CRC。

未见 K70PAN、KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR 或 UTPEND。无 Setup、MCOMMIT、MREAD 或 FTSEND。四核下也出现同样的早期停顿，无法单凭四核恢复枚举认定八核跨簇是根因。

### F46ad 八核 192 MiB 与故障现场采样

6e2c4cd，K70U-F46ad/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 dbcde5d0f6c0df8a44c5cf9a7ebc2b841c27f1905df4c1179f07b38d0a44eec5。仅刷 boot_b。在 F46ab 配置上增加 0039，仅在 ticket 锁超时及 vnode_rele_ext 负引用计数的 panic 分支记录等待 CPU 和至多 16 个已还原内核地址的调用帧。8 核、G3、192 MiB 易失 Data、不启用小块缓存、300 秒目标。ADB 第 559 秒恢复，第 572 秒 Android A 就绪，Enforcing。单起点 151145 字节，remaining=5，无 CRC。

ACM 恢复。81 个分卷头到 86.421 秒。唯一 ACTIVE 为 96.493920 秒，WINDOW 起点为 97.201808 秒。RAMDIR2 确认 192 MiB。LAST 107.754450 秒为第 15782 次调用 361。第 22 秒仍有 81 个进程、7 个副核。最后 SYSIO 147456 次，1576877 块，忙时 42.342101 秒，串口约在窗口第 48.52 秒断开。

没有 KLOCK、KVNODE、KFRAME 或 K70PAN 样本，不能得出锁持有者和阻塞调用栈。也未见 KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR 或 UTPEND。没有首帧、Setup 和实触证据。四核 F46ac 与八核 F46ad 在相同容量下的停顿相近。

### F46ae 八核长窗与 ActivityKit 等待

124b288，K70U-F46ae/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 81f44cc2614fb6e067a0dd10ad34495f277df5b4f5f374e8bd748dab91ba8f77。仅刷 boot_b。沿用 6e2c4cd 的内核实现。相对 F46ad 仅将易失 Data 从 192 MiB 改为 128 MiB，保留 8 核、G3 Rate A x1、实时 ACM、300 秒和 0039，关闭小块缓存。中断后重新取证时第 581 秒确认 Android A 已就绪，Enforcing，实际回连可能更早。单起点 377906 字节，remaining=5，CRC 正确，尾随 0。

**首次在八核收到完整 300 秒窗口的起止消息。** WINDOW 97.161046..397.260117 秒，跨度 300.099071 秒，结束调用 316331。策略读取 330.66 MiB/s。81 个分卷头间隔 62.154885 秒。29 次 ACTIVE，最长间隔 21.250165 秒。ACM 收到 280/280 条，UEN=1，UET=11429 微秒。Windows 在收尾时设备移除，已单独处理串口释放时发生的 I/O 异常。

65 组 CPUS。CPU6 交接记录为 phase=25、MPIDR 低位 0x600、PSCI 返回 0，但 affinity 仍是初始化值 0xffffffff。最后两组 CPU6 timer 从 31156 到 31572，SGI 从 328799 到 334509。F46aa 首轮也出现这一现象。check_smp.py 因 CPU6 交接不匹配而未通过，保留原判据。

**SpringBoard PID 30 在第 112..300 秒的接收序号保持为 1027。** 24B156 本地共享缓存定位到 ActivityKit +0x14b74，经 BoardServices +0xf860、+0x2d568、+0xec18 进入同步 XPC 调用，最后为 mach_msg2_trap。该线程在等待回复。launchd 目录与 EXEC 标识匹配到 chronod PID 111 和 liveactivitiesd PID 129 启动过，缺少接收端持续状态，尚不能确认具体阻塞对象。第 300 秒还有 262 个进程。未观察到 Setup、MCOMMIT、MREAD 或 FTSEND，FTHID 到 step=3。

没有 K70PAN、KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR 或 UTPEND。唯一 UFSERR 为 GPT LBA 1 早期可恢复的 0x60102。没有采到 ENOSPC。完整窗口无法单独证明显示或触控可用。

### F46af 空间耗尽与重启卸载栈

6c35d4a，K70U-F46af/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 ec834af41580bea154c3715dcd35cfe6c2cd528d03638d356a91eceed3995a6d。仅刷 boot_b。沿用八核、G3 Rate A x1、实时 ACM、300 秒目标、2560 MiB 窗口、128 MiB 易失 Data，关闭小块缓存。ADB 第 363 秒回连，第 378 秒 Android A 就绪，Enforcing。单起点 305627 字节，remaining=5，CRC 正确，尾随 0。WINDOW 只收到起点 97.178632 秒，最后的系统调用记录在 234.895988 秒，距起点 137.717356 秒。13 次 ACTIVE 的最大间隔为 21.182650 秒。

0040 在副核开启 MMU 后首次写回前对本核槽执行 dc ivac 和 dsb sy。7 个副核均达 phase=25、call=2，affinity 与 MPIDR 低位 0x100..0x700 一致。CPU6 本次为 0x600、PSCI 返回 0，仍需复测。

**首次 ENOSPC 在窗口第 20.405560 秒，累计至少 32768 次。** 按本地启动项与 EXEC 对照，最初六次为 logd_helper PID 104 的 write。126.588659 秒起 lsd PID 114 等也报错。4096、8192、16384 次采样均为 PerfPowerServices PID 85，32768 次为 PID 1。采样能定位收到错误的进程，无法据此判定空间主要由谁占用。liveactivitiesd PID 123 的 receive 从第 32 秒的 66 增到第 132 秒的 144，chronod PID 115 存活。

SpringBoard PID 30、433、450 三次 APPTRAP 在同一 PC 0x1bdee03f0，去掉共享缓存偏移 0x21f8000 后对应 BaseBoardUI +0x33f0，与 F46z 的 BSUIMappedImageCache.m 第 225 行创建目录失败断言一致。未见 Setup、MCOMMIT、MREAD、FTSEND。KSTATE、APPFAULT、VMERR、VRERR、BIOERR、UTPEND 均为零。早期 GPT 探测有一次已知的 UFSERR 0x60102。

CPU6 最后出现 vnode_rele_ext 引用数为负的 panic，KVNODE tag=0、type=8。用同一构建的原生内核符号和首帧 rothkoFatalContext +0xe0 推算 0x3878000 位置差，16 帧中 15 帧可对齐到代码。随后从 F46af 镜像提取 fileset，符号表中 rothkoFatalContext 地址分别为 0xfffffff007361490 与 0xfffffff00abd9490，确认位置差。第 6 帧 0xfffffff00aa18f20 位于 APFS 的 __TEXT_EXEC +0xa4f90。调用顺序为 reboot → reboot_kernel → vfs_unmountall → vfs_iterate → unmount_callback → dounmount → APFS → vflush → vnode_reclaim_internal → vclean → vnode_update_identity → vnode_rele_internal。崩溃发生在重启卸载过程中。重启的触发原因仍未查明。

### F46ag 稀疏 Data 实测与首次续期后停顿

c676430，K70U-F46ag/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 1e661415f58e0a0226bf194b5f8519325bb44d4fd3368ef90f87fab2b182b12d。仅刷 boot_b。八核、G3 Rate A x1、实时 ACM、300 秒目标、2560 MiB 窗口、无小块缓存。ADB 第 563 秒回连，第 573 秒 Android A 就绪，Enforcing。单起点 151942 字节，remaining=5，无 CRC 或结束标记。

**512 MiB 容量生效，窗口第 2..22 秒只安装了 64 个 4 KiB 块。** RAMDIR2 为 197 个目录。VARPAGES 从 29 到 57、59、64，最后五次为 64/131072，数据块占 256 KiB，另计 1 MiB 指针表及分配器开销。最后 MEMORY 为 529414 个可用页。未见 NOSPACE 或 BIOERR。VARPAGES 与 CPUS 相邻发送，ACM 只收到 CPUS，页数来自 pmsg。

7 个副核的 phase=25、PSCI=0、affinity 全部匹配，包括 CPU6。最后 5 组 CPUS 计时器位图均为 0xff，末组全核 step=7、failure=0。没有 CRC，严格 SMP 检查未通过。

81 个分卷头收齐，末次 86.194 秒。WDT mode=125、length=51200。唯一 ACTIVE 在 96.213595 秒，WINDOW 从 96.885090 秒开始。PID 1 最后一次调用 #15794 为 107.056665 秒的 bsdthread_terminate 入口。SpringBoard PID 30 从第 7 到 22 秒停在 receive=24。去掉共享缓存偏移，13 个非零地址与 F46af 的同序号栈相同，包含 SBSystemAppMain → SBLogTelemetrySignposts → os_log_create → mach_make_memory_entry_64 → mach_msg2_trap。仅凭接收栈无法确定锁持有者。

SystemOS 仍在读，最后 SYSIO 为 147456 次、1576739 块、忙时 42.090429 秒。该采样距 ACTIVE 约 23.017 秒。ACM 断开距 ACTIVE 约 49.22 秒，与硬件双阶段超时吻合，尚缺复位源。未见 Setup、帧提交、FTSEND、KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、UTPEND。一次 UFSERR 为已知 GPT 0x60102。

### F46ah 八核 300 秒完整窗口、全屏非黑帧与 512 MiB 触顶

源码 581a275，K70U-F46ah/boot.lab.bin，24B156、e759131、--lab-dram-12g。八核、G3 Rate A x1、实时 ACM、300 秒目标、2560 MiB 窗口、512 MiB 按需稀疏易失 Data。离线载荷 49,885,184 字节（`0dd522ca...227f`），签名镜像 SHA-256 为 `15b7e53b0679ed4ca3671109851fcae42f85a061772c3029cf277acf1ef74ccb`。仅刷 boot_b。ADB 第 526 秒恢复，Android A 第 538 秒就绪，Enforcing。单起点 433,213 字节，remaining=5，CRC 正确，尾随 0。云机保持 TERMINATED（留盘）。

**八核首次在 300 秒长窗零崩溃跑完，同时达成全屏非黑帧、Setup 存活、HID 用户客户端活跃与 8 核交接校验全通过。**

- **窗口与看门狗**：`WINDOW target=300s observed=300.104990s`（97.319103..397.424093 秒，结束 `call=261733`，`processes=326`，`proxies=0`）。`ACTIVE` 30 次，`max_gap=12.582913s`，此前反复卡顿的约 21–22 秒间隔已消除。USB ACM 实收 418 包，含最终 `WINDOW state=1`。
- **八核校验通过**：`python scripts/entry/check_smp.py PMSG --cpus 8` 通过（65 组快照，`timers=255`）。CPU1..7 的 `SMPHAND` 全部 `call=2 phase=25 conduit=1 psci_u32=0`，`affinity` 与 `mpidr` 低位 `0x100..0x700` 完全一致；全部 8 核均为 `step=7 failure=0`，定时器 `163,385..417,743`，SGI `225,339..274,712`。
- **存储与稳定性**：G3 Rate A x1，策略读取 `329.79 MiB/s`（认证 `173,800 µs`），`ACCEPT`、`SYS_MOUNT_OK: /dev/disk4s1`、`DYLD_FLAGS_8`、`RAMVAR stage=8 error=0 dirs=197`、81/81 分卷正读。`K70PAN=0`、`K70DAT=0`、`KSTATE=0`、`APPFAULT=0`、`APPTRAP=0`、`VMERR=0`、`VRERR=0`、`BIOERR=0`、`UTPEND=0`、`VARFULL=0`；仅保留早期可恢复 GPT LBA 1 的 `UFSERR 0x60102`。
- **显示与 Setup**：`MSWAP=29`、`MCOMMIT=27`（全部非黑、`pulse=5`，覆盖 `156.568254..181.399801s`）。4 次 `MREAD` 全部 `different=0`：第 1..3 帧 `7,687 / 7,203 / 10,339` 像素，第 17 帧全屏 `3,308,640` 像素（`MBOX 0..1219 × 0..2711`，`last128=156,160`）。`PANEL` 与 `MIRROR` 各 `51,849` 像素。`Setup` PID 420 自 `150.887411s` 存活至 `300s`（`observed_exits=0`、`watchdog=0`），`SETWAIT` 从 `receive=205` 推进至 `827`。`SpringBoard` PID 30、`backboardd` PID 65、`lsd` PID 121 均存活至 `300s`。
- **触控**：`FTVOLT 0/12/13`、`FTSTART 3/8738/17` 与 `4/3/1`、`FTID 0/54/131`、`FTHID 1/208/1 → 2/0/0 → 3/1/1 → 4/15/0`（`client_seen=True`）。`reports_at_least=486`，`FTSEND` 采样 33 次按下、32 次抬起、0 错误（`FTSCAN` 最后 `10000/9587/486`）。
- **关键遗留问题：512 MiB 稀疏 Data 仍于 240.222 秒触顶。** `VARPAGES` 从启动时的 `29` 页涨至 `127,723` 页（`239.446s`），最终停在 `128,385 / 131,072` 块（约 `501.5 / 512 MiB`，`VARFULL=0`）；随后 `NOSPACE` 自 `240.222285s` 起累计达到 `65,536+` 次（首条 `pid=181 syscall=486`，后续 `pid=130 / 110 / 40` 等）。下一轮需扩大稀疏易失 Data 上限（如 `1024 MiB`）或推进限定区间的持久 Data 卷，并结合真人实触验证 UI 响应。

机主确认本轮有实际触摸，画面变化能与操作对应。IOFEED 显示第 2、3 次 ACTIVE 分别由第 81920、147456 次成功 SystemOS 读取触发，随后恢复由 launchd 活动续期。

### F46ai 八核 1024 MiB 稀疏 Data 验收

cba9717，K70U-F46ai/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 92d8ee2a2c9bb9708c17570d8b8ad48492d8d792dc6e50e3060b3030cec1b840。仅刷 boot_b。沿用 F46ah 八核、G3 Rate A x1、实时 ACM、2560 MiB 物理窗口和 300 秒目标。ADB 第 527 秒回连，第 539 秒 Android A 就绪，Enforcing。单起点 429345 字节，remaining=5，CRC 正确，尾随 0。

**RAMDIR2 确认 1024 MiB，197 个目录，完整窗口未观察到 NOSPACE。** 65 次采样的 VARPAGES 峰值为 234497/262144，已安装约 916.00 MiB，另有 2 MiB 指针表和分配器开销。该数不等于 APFS 占用量。F46ah 首次报错在启动第 240.222285 秒，记录至少 65536 次。本轮直到 398.256632 秒都没有该标记。该卷仍然易失，没有对 sdc93 做写入。

- WINDOW 98.150632..398.256632 秒，共 300.106000 秒。ACM 实收 352 包，含结束标记。30 次 ACTIVE，最大间隔 12.273845 秒。第 2、3 次由 SystemOS 读进度触发。策略读取 329.42 MiB/s，认证 177329 微秒。分卷 81/81，首末间隔 63.151597 秒。
- check_smp.py 的 8 核检查通过，共 65 组快照。K70PAN、K70DAT、KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND 均为零。一次 UFSERR 为已知 GPT LBA 1 的 0x60102。
- Setup PID 409 于窗口第 148.589711 秒启动，存活至第 300 秒，receive 从 452 到 867，未见退出或 0x8badf00d。SpringBoard PID 30、backboardd PID 65、lsd PID 121 均存活至结束。首个非黑帧在窗口第 154.420531 秒，距启动 252.571163 秒。33 条 MCOMMIT 均非黑、pulse=5，最后到窗口第 183.213188 秒。第 1、2、3、17、33 帧 MREAD 均 different=0。未见 F46ah 实触后的全屏非黑帧。
- FTHID step=4 result=15，FTSCAN 10000/9946/0。22 条 FTRX 均 status=6，13 个矩阵采样峰值 5..12，按下阈值 300。无 FTSEND，本轮缺少可对应到真人操作的触点证据。

### F46aj 八核 G4 双通道与 1024 MiB Data

d2e827c，K70U-F46aj/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 18511bc0e11cfbb6c17254655cff9a96dc11336296536da6bc665f2a70d4f42d。仅刷 boot_b。在 F46ai 的八核、实时 ACM、1024 MiB 稀疏易失 Data、2560 MiB 物理窗口和 300 秒目标上启用 --lab-g4-x2。ADB 第 517 秒回连，第 530 秒 Android A 就绪，Enforcing。单起点 432079 字节，remaining=5，CRC 正确，尾随 0。构建机已停机留盘。

**实机确认 G4 Rate A x2。** G1GOOD → G3GOOD → G4GOOD，三次 PMC 均为 1。连接通道 CRX/CTX 和切换后活动通道 LRX/LTX 均为 2。两端最高接收档位均为 5。VROK、OSPASS、SYPASS 通过。保持时钟和供电不变，未写入 UFS 数据卷。

| 同一配置下的实测项 | F46ai G3 x1 | F46aj G4 x2 |
| --- | ---: | ---: |
| 32241 块策略读取速率 | 329.42 MiB/s | 689.56 MiB/s |
| 策略认证 | 177329 µs | 173365 µs |
| 第 1..81 份分卷头间隔 | 63.151597 s | 54.457638 s |
| 启动至首个非黑帧 | 252.571163 s | 238.246304 s |
| 已安装 Data 块峰值 | 916.00 MiB | 903.44 MiB |

每项各测一次。策略读取约为上轮 2.09 倍，分卷头间隔缩短 8.694 秒，启动至首帧缩短 14.325 秒。首帧时间还包含用户态启动和调度。

- WINDOW 88.718818..388.822487 秒，跨度 300.103669 秒。ACM 收到 353 包，含结束标记。30 次 ACTIVE，最大间隔 12.490741 秒。第 2、3 次由 SystemOS 读取进度触发。65 组快照通过八核校验。
- RAMDIR2 为 1024 MiB、197 个目录。VARPAGES 峰值 231280/262144。未见 NOSPACE、K70PAN、K70DAT、KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR 或 UTPEND。唯一 UFSERR 为早期 GPT LBA 1 的 0x60102。
- Setup PID 402 于窗口第 144.005411 秒启动，存活至第 300 秒，receive 从 394 增至 943。未见退出或 0x8badf00d。SpringBoard PID 30、backboardd PID 65、lsd PID 110 同时存活。第 149.527486..178.079728 秒有 33 条非黑 MCOMMIT，均为 pulse=5。第 1、2、3、17、33 帧 MREAD 均 different=0。未观察到全屏非黑帧。
- FTHID step=4 result=15。FTSCAN 10000/9960/0。在 22 条 FTRX 样本中，第 1024 次读包未完成，status=255，后续矩阵读包恢复，其余 21 条为 status=6。12 组 FTGRID 峰值 5..10。没有 FTSEND。保留本轮 boot_b 供真人交互复验，需对照具体手势、画面和触点事件。

### F46aj 实触复测与提交间隔

d2e827c，K70U-F46aj/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 18511bc0e11cfbb6c17254655cff9a96dc11336296536da6bc665f2a70d4f42d。本次核对机内 boot_b 摘要后直接复用，没有刷写。沿用八核、G4 Rate A x2、1024 MiB 易失 Data、实时 ACM。ADB 第 518 秒恢复，Android A 第 530 秒就绪，Enforcing。单起点 439020 字节，remaining=5，CRC 正确，尾随 0。

**机主确认画面能随操作响应，卡顿明显。** F46ah 已在 G3 与 512 MiB Data 上确认实触。本次补充扩容和双通道后的交互结果。FTHID step=4 result=15，FTSCAN 10000/9723/309，采样成功按下和抬起各 34 次，FTSEND 采样错误为 0。首个按下在启动第 244.481 秒，首次全屏非黑提交为第 5 帧，在第 246.012 秒。期间有多次输入，时间相邻无法单独确定单次点击延迟。

- 首帧在启动第 240.806820 秒，距 WINDOW 起点 151.665385 秒。38 条 MCOMMIT 均非黑、pulse=5，其中 26 条为全屏 3308640 像素。第 1、2、3、17、33 帧双缓冲回读均 different=0。Setup PID 416 从窗口第 145.555412 秒存活至第 300 秒，receive 从 213 到 834，未见退出或 0x8badf00d。
- 用 window_summary.py 对相邻成功提交分组。未记录回读的 33 个间隔中位数 823.694 毫秒，带回读的 4 个间隔中位数 1651.644 毫秒。F46aj 首轮分别为 786.687 和 1570.078 毫秒。FTSCAN 前 4000 轮约用 48.475 秒，平均约 12.1 毫秒一轮。提交间隔包含生产端等待，不能当作触摸延迟或纯复制耗时。BootFrame.cpp 每帧从主缓冲读回并复制到紧凑缓冲，采样帧还会逐像素比较两个缓冲。下一步宜分段计时，评估从同一份源像素直接写两份缓冲。
- WINDOW 89.141435..389.245106 秒，共 300.103671 秒。30 次 ACTIVE，最大间隔 12.543681 秒。ACM 收到 435 包，含 WINDOW 结束。Windows 释放串口时报告设备已移除，随后调整主机脚本并用模拟端口回放验证。G4GOOD，连接与活动通道均为 2，策略读取 691.51 MiB/s，81 个分卷头间隔 54.915944 秒。VARPAGES 峰值 237978/262144，约 929.60 MiB，未见 NOSPACE。
- **严格 SMP 检查未通过。** 65 组快照中 8 核均为 step=7、failure=0，7 个副核交接均匹配。CPU1 第 292、297、300 秒的 SGI 计数依次为 247652、247949、247949。末段定时器从 399935 到 400313。检查仍要求末两组有增长，现将持平和计数倒退分别报告。单凭这 3 秒没有新增 SGI 无法认定核心停止，也没有证据将其与此前卡顿关联。
- K70PAN、K70DAT、KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND 均为 0。仅一次早期 GPT LBA 1 的 UFSERR 0x60102。

### F46ak USB 双向调试与截屏

00a6b38，K70U-F46ak/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 909583a36abc04ad84976770c815e9086e9a73bc299117e57e7ca0d5ef19fb94。仅刷 boot_b。沿用 F46aj 八核、G4 Rate A x2、1024 MiB 易失 Data 和 300 秒窗口，加 `--lab-ecm`。未安排人工实触。未写入 sdc93。

- Windows 自动绑定 usbccgp、usbser、WinUSB，三个设备错误码均为 0。第一次 ping 在设备启动第 22.702 秒返回。ACM 继续发送进度，ECM 的 status 可查询帧号、Data 驻留块、ACTIVE 续期序号及触摸采样。客户端与[构建说明](linux-build.md#acm-日志和-ecm-双向调试)使用私有以太网报文，尚无 IP 网络或 SSH。仅在可信 USB 主机上启用，截屏无登录鉴权。
- 主机运行 `python scripts/entry/usb_debug.py watch --wait 135 --seconds 320 --output DIR`，收到第 2、7、22 帧。第 22 帧可见西语上滑提示。主机监听在设备运行约 285 秒时中断，未收到结束行，ACM 留下 307 条，与 USN 一致。约 342 秒重新打开 WinUSB，单独调用 status、screen、ping 后再运行 watch，均成功。第 33 帧显示英文上滑提示。最后一次查询在第 375.500 秒返回。两次监听间的主机记录有缺口。
- 四张截图均为 610 × 1356，每张传输 1654320 字节。主机校验帧号、偏移、长度和生成的 PNG 块 CRC，单次往返约 360、375、375、379 毫秒，不含编码。图像取自成功提交的 BGRA 表面，未读取物理面板。四张图像仅在本地检查。
- 退出统计 ERQ=81、ETX=14341、EBD=0、EFB=4、EAL=0。77 个短应答加 4 × 3566 个图像分包正好等于 ETX。控制端点有一次 STALL，URQ 中可见查询接口 0 的扩展属性，设备仅在接口 2 返回该属性。没有逐条 STALL 关联记录。
- 窗口起点在启动后 88.075 秒，持续 300.099 秒，CRC 正确。首帧在启动后 240.659 秒。33 次成功提交均非黑，未观察到全屏非黑帧。5 次 MREAD 均 different=0。普通提交间隔中位数 798 毫秒，带回读为 1561 毫秒。Setup PID 411 在窗口内 146.916 秒启动，300 秒仍存活，未见退出或 0x8badf00d。FTHID step=4 result=15，FTSCAN 10000 次轮询、9955 次读取、0 次触摸报告。
- 策略读取 690.23 MiB/s，81 个分卷头间隔 54.604 秒，Data 峰值 235343/262144 块，约 919.31 MiB，未见 NOSPACE。ACTIVE 30 次，最大间隔 12.735 秒。K70PAN、K70DAT、KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND 均为 0。保留一次已知早期 GPT LBA 1 的 UFSERR 0x60102。
- 8 核末次均为 step=7、failure=0。CPU5 最后两次 SGI 均为 215156，timer 从 190356 到 190732，严格 SMP 检查未通过。手机自动回到 Android A，回读 boot_b 散列匹配。

### F46al USB IPv4 与持久 Data 首次建卷

ccddbef，K70U-F46al/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 c95bf53235adb340629752356575214ad70b3f1b8915f4b54c1ea8503d70922d。仅刷 boot_b。在 F46ak 上增加 `--lab-ip --lab-varstore`，将 Data 容量改为 2048 MiB。固定范围和命令见[实验配置](linux-build.md#xnu-usb-ipv4-和持久-data)。此次未启用 05411a2 的触控边缘修正。

- 启动第 22.528 秒收到 ping。主机通过 WinUSB 向 XNU 的 kue0 发送 4 组 ARP 和 ICMP，每组依次测试 32、900、1472 字节 ICMP 载荷。4 次 ARP 和 12 次回显均通过。设备 NIP=0、NIN=16、NOU=30、NDR=0。95 个诊断请求、3 张截图、0 个坏包。主机在窗口末段中断监听，设备端收尾按 pmsg 核对。尚无用户态 SSH。
- 实测 sdc93 起点为 LU2 的 123907840 号 4 KiB 块，SHNGROOT 两卷终点为 16121 MiB。机内策略保留在 16128 MiB。Android A 对 [17408,19457) MiB 分段只读校验，结果均为全零。驱动复查空卷后初始化，VST=1，VARMNT error=0，RAMVAR stage=8，197 个目录。VRD=552567，VWR=353811，均为累计 4 KiB 传输块数。未见 NOSPACE。回 A 后标记、NXSB、容量与容器 UUID 正确，13 个通过 Fletcher 校验的 NXSB 检查点中最大事务号为 1176。
- 8 核 G4 x2，策略读取 689.91 MiB/s。窗口 300.100844 秒，65 组快照通过严格 SMP 检查，CRC 正确。ACTIVE 最大间隔 12.289 秒。启动第 247.196 秒出现非黑帧，33 次非黑提交，5 次 MREAD 一致。Setup PID 423 在窗口第 150.275 秒启动，300 秒仍存活。FTHID result=15，未实触。
- 未见 KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND。早期 GPT LBA 1 一次 UFSERR 0x60102。回到 Android A，boot_b 散列匹配。

### F46al 重启后的检查点

ccddbef，K70U-F46al/boot.lab.bin。回读确认 boot_b 与首次建卷的签名镜像一致，复用原槽，未刷写。ADB 于第 635 秒恢复，Android A 在第 647 秒就绪。未观察到 ACM 或 ECM，回 A 时没有 pmsg，console 中没有 K70U 或 XNU 标记。无法确认最远启动阶段和复位原因。

`python scripts/entry/check_varstore.py --after 1176` 只读核对标记、容器头和 UUID，通过校验的检查点仍有 13 个，最大事务号从 1176 升至 1295。说明有新事务落盘。本轮缺少 VST、挂载和用户进程记录，尚未证明具体设置保留。

### F46al 持久 Data 重开与 USB TCP

ccddbef，K70U-F46al/boot.lab.bin。复用首次建卷时的 boot_b，未刷写，未实触。启动前回读签名镜像散列匹配。G4 x2，策略读取 691.69 MiB/s。第 514 秒 ADB 恢复，第 529 秒 Android A 就绪，Enforcing。

- VST=2，VARMNT error=0，RAMVAR stage=8 error=0 dirs=197。容量 2048 MiB，VRD=44127，VWR=78642，均为累计 4 KiB 块数。未见 NOSPACE。回 A 后运行 `python scripts/entry/check_varstore.py --after 1295`，标记、容器与 UUID 一致，13 个有效检查点，最大事务号升至 1497。**确认跨重启重开原卷并继续读写**。尚未逐项确认用户修改的设置。
- 窗口从启动第 87.716 秒开始，持续 300.097440 秒。65 组八核快照与 CRC 通过，30 次 ACTIVE，最大间隔 11.408 秒。Setup PID 294 在窗口第 51.909 秒启动，最后一次观测在 297 秒，未见退出或 watchdog。FTHID result=15。
- 首次非黑提交在启动第 144.001 秒，首次建卷时为 247.196 秒。33 次非黑提交，5 次 MREAD 一致，普通提交间隔中位数 781.615 毫秒。第 32 帧截图显示状态栏、底部横条和信息按钮，主体黑底。没有全屏交互证据。
- 启动第 22.272 秒收到 ping。4 次 ARP 和 12 次 ICMP 均成功，3 次截图耗时 382–418 毫秒，NDR=0，EBD=0。首屏后通过 `usb_ssh.py` 的 TCP 连接逻辑访问设备端 SSH，收到校验及确认号匹配的 RST。TCP 请求已经到达设备，当时没有可登录的 SSH 服务。
- KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND 均为 0。仍有一次 GPT LBA 1 的 UFSERR 0x60102。

### F46am 持久设置逐文件比对

80336ad，K70U-F46am/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 15e88cd0aeba8598c6d33d2b1b9dc12c6806478ae3f14dd85b29bd81aba51d78。仅刷 boot_b。沿用八核、G4 x2 目标、2 GiB varstore、300 秒窗口。带入 FT3683 边缘坐标修正、实时进程与 Data 查询和按需板级读数。

- Windows 观察期间没有发现新的 ACM 或 ECM 接口。未发出板级查询，回 A 后没有 pmsg，无法确认启动阶段、USB 未枚举原因或实际窗口长度。Android A 于启动约 649 秒后核对就绪，boot_b 全部读回散列匹配。
- Android A 只读检查 13 个 APFS 检查点，最新事务号从 1497 增至 1599。对照 F46al 的本地基线，DarwinDirectory 的 recordStore.data、全局偏好、SpringBoard、系统网络及 Preferences 四份偏好 plist 的对象号、创建时间、内容摘要均相同。未操作屏幕，未测用户主动更改设置后的行为。
- 可用 [只读检查方法](linux-build.md#xnu-usb-ipv4-和持久-data)复现。F46am 的 G4 和 USB 共同依赖可追加的 pmsg 与快速复位条件，下一版分开诊断通道与日志环。

### F46an USB 实时进程与温度查询

ec4ccd0，K70U-F46an/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 68f93f0bbe60b36e4bac7ef34af2f6465b14ca0b64bea02214e797d656477668。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、300 秒。仅首次尝试的 USB 诊断独立于 pmsg 追加条件。本轮 ring=0，armed=5，wdt_ready=1，没有复现不可追加的日志环。ADB 在第 514 秒恢复，第 530 秒 Android A 就绪，Enforcing。

- 启动第 22.331 秒收到 ping，第 42.361 秒查询到 VST=2、RAMVAR stage=8、error=0、197 个目录。19 组实时采样，窗口第 52 秒 Setup PID 289 的接收序号为 483，第 297 秒为 990。SpringBoard、backboardd、lsd 对应 PID 30、65、116。pmsg 最后一条 Setup LIVE 在第 292 秒，独立的 USB 记录延续到 297 秒，未见进程退出或 watchdog。
- 启动第 140.664 秒出现非黑提交，33 次提交均有非黑像素，普通提交间隔中位数 789.120 毫秒。5 次 MREAD 均一致。第 32 帧以黑底为主，能看到时间、底部横条和信息按钮。FTHID result=15，未实触。3 次截图传输耗时 386–437 毫秒。4 次 ARP、12 次 ICMP 成功，238 条诊断请求，坏包和网络丢包均为 0。
- MFG0 ack=3、on=3、iso=0、clk_dis=0。尚未访问 GPU 寄存器。CPU0、4、7 域 LUT 首档分别是 2000、2850、3400 MHz，请求寄存器为 1014000、702000、1274000，状态均为 3。请求值不能说明实际时钟。
- 启动第 340.846 至 356.863 秒读取 16 个 MCU LVTS 通道，有效位全部置位。使用 Android A 本机系数换算，范围为 34.813–37.576°C。第 368.875 秒重读第 0 组，四个读数均变化。未更改电压、频率、温控阈值或时钟使能。
- 窗口 300.095239 秒，CRC 正确，ACTIVE 最大间隔 11.295 秒。八核 65 组采样，CPU6 最后两次 timer 均为 105379，SGI 从 114190 到 114200，严格 SMP 检查未通过。策略读取 692.10 MiB/s。无 KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND 或 NOSPACE。仍有一次 GPT LBA 1 的 UFSERR 0x60102。
- Data 读 45179 块、写 67200 块，最新检查点从 1599 增至 1857。五个基线文件仍在，四个对象和内容相同，.GlobalPreferences.plist 已更新且可解析为字典。未验证人工更改设置。

### F46ao 日志环缺失时的 USB 诊断与 GPU 隔离

4a16ba3，K70U-F46ao/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 8c4e053a69d7496d79ffb3ef7facf68d7b76ace85f18bc5ce53c405af0bd524e。仅刷 boot_b。八核、2 GiB 持久 Data，配置窗口 300 秒。回 A 后 boot_b 全量散列一致，没有 pmsg。

- 启动第 23.466 秒收到 ping，tries=5、ring=2，日志环头缺少预期标记。armed=0，wdt_ready 从 0 变为 1。原有逻辑未启用 G4，81 份分卷的 RELOAD 从 24.169 到 122.125 秒，耗时 97.956 秒。USB 仍可用，8 组状态，2 次 ARP、6 次 ICMP 全部成功。
- 窗口从 135.059 秒开始。仅见 3 次 ACTIVE，最后一次在 152.197 秒，最后一条 ACM 为 177.072 秒的 CPUS。随后断连，符合续期额度耗尽的时序，缺少复位原因证据。窗口第 27 秒 SpringBoard、backboardd 和 lsd 的 PID 分别为 30、65 和 114。断连前未观察到 Setup 或首帧，无法核验整窗和 CRC。
- 第 43.492 秒 VST=2、stage=8、197 个目录。回 A 后只读比对，最新事务号从 1857 升至 1960，13 个有效检查点，五个基线文件的对象、创建时间和内容一致。
- MFG0 两次均为上电、无隔离。第 83.529 秒 MFG1_PWR_CON=0x3312，SLP_PROT_EN_STA=0xfeffff90，EMI0/1=0。MFG1 仍断电、隔离且关钟，GPU 查询按预期跳过。实机设备树 gpueb-support=1，gpufreq-bringup=0，GPUEB 共享区 1536 KiB，内存表首项 16 KiB。未向电源域或邮箱写入。
- GPIO196 mode=1、direction=0、level=0，复用模式下不能据此认定音量键状态。三个 CPU 域状态均为 3。LVTS0 两次采样均有四路无效，另 12 路为 33.284–34.035°C。

### F46ap 缺少日志环签名时的完整窗口

1c91a26，K70U-F46ap/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 e98fa00e628b7b8a962abbab73a11dd18b1372384534791119ad278b1c27f11d。仅刷 boot_b。八核、2 GiB 持久 Data，配置 300 秒。首次启动再次出现 tries=5、ring=2、armed=0，wdt_ready=1。这次 timed=1、gear=4，未向无签名的日志环写入。

- 启动第 22.564 秒收到 ping。81 个 RELOAD 从第 23.057 到 75.198 秒，区间 52.141 秒，F46ao 同口径为 97.956 秒。这包含分卷间的其他工作，不能据此换算策略包吞吐。第 42.603 秒 VST=2、stage=8、197 个目录。
- ACM 记录窗口 83.953–384.042 秒，持续 300.089 秒。30 次 ACTIVE，最大间隔 11.069 秒。33 条 CPUS 均为请求和运行的副核各 7 个，ACM 不含各核 timer 和 SGI。18 组 USB 采样，Setup PID 299 在窗口第 57 到 277 秒的接收计数从 383 增至 1081。SpringBoard、backboardd、lsd 分别为 30、65、115。4 次 ARP、12 次 ICMP 全部成功。
- 第 143.740 秒收到第一条 MREAD。5 次回读差异都为 0。ACM 收到第 2 到 33 帧的 32 条非黑提交，间隔中位数 804 毫秒。第 2、22、32 帧截图耗时 382–393 毫秒。第 32 帧仍为黑底、状态栏、底部横条和信息按钮，第 381.103 秒提交序号仍是 33。FTHID result=15，未实触。
- 最后一次错误查询在第 365.090 秒，KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、NOSPACE 均为 0。首次查询已见 UFSERR=1，未再增加。仅凭计数无法确定块号和错误码。没有完整 CRC，不能覆盖最后约 19 秒的错误状态。
- MFG0 两次上电，第 244.972 秒的 MFG1 为 0x3312，隔离状态与 F46ao 一致，再次跳过 GPU 读取。第 341.061–357.082 秒采集 16 路有效 LVTS 读数，34.153–35.761°C。第 369.099 秒重读第 0 组有变化。
- 第 861 秒 ADB 恢复，第 874 秒 Android A 就绪。boot_b 全量散列匹配，无 pmsg。只读检查 13 个有效检查点，最新事务号从 1960 增至 2250。五个基线文件均在，四个完全一致。.GlobalPreferences.plist 更换了对象且内容有变化，四份 plist 都能解析成字典。
- 回 A 后使用 gpueb_inventory.py 解析实机 FDT。GPUFREQ 通道 1 的收发缓冲分别从第 4 和第 58 个字偏移开始，各 32 字节，整个邮箱已分配 88/160 个字。GPR13 位于 0x13c4fd50。共享区首项 16 KiB，内存表两项之和比预留长度多 16 KiB，不能按该表顺序将日志区映射到尾部以外。F46ap 未查询 GPR13。

### F46aq GPUEB 交接状态与逐核 USB 采样

794de6d，K70U-F46aq/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 419a2b1481aaaec7e9dfac6b752976ab9085a90193f1a67779454fe82962f44e。仅刷 boot_b。八核、2 GiB 持久 Data，配置 120 秒。未实触。tries=5、ring=2、armed=0、wdt_ready=1，gear=4、timed=1。以 [ACM 和 WinUSB 记录](linux-build.md#无-pmsg-时的窗口复盘)交叉核对。

- 第 22.453 秒首次 ping。第 22.461 秒首次读到 UFSERR，volume=255、block=1、stage=5、error=0x60102。发生于初始 GPT 读取，sense=6，现有 UNIT ATTENTION 重试成功。第 34.498 秒 Data 已重开，VST=2、stage=8、197 个目录。81 次 RELOAD 从第 23.087 到 77.678 秒。
- 窗口第 88.114 秒开始，第 208.149 秒结束，历时 120.035 秒。12 次 ACTIVE，最长间隔 10.495 秒。八核各有 10 组有效 USB 样本，均为 step=7、fail=0。最后两组采样号 151334 和 152480，CPU0 到 CPU7 的 timer 分别增加 63137、54436、7923、3322、2167、1450、311、2620，SGI 分别增加 699、562、480、317、212、170、91、212。没有留存 CRC，不能核验全部 SMPHAND 和最后一次 pmsg 快照。
- 第 146.432 秒开始非黑提交，距窗口开始 58.318 秒。33 帧均有非黑像素，最后一帧在 174.408 秒，提交间隔中位数 789 毫秒。5 次 MREAD 差异均为零。FTHID result=15。第 1、19、33 帧预览传输耗时 388–441 毫秒。3 次 ARP 和 9 次 ICMP 全部成功。
- Setup PID 304 在窗口第 67–112 秒的接收计数从 644 增至 737。最后一次错误计数采样在第 205.129 秒，UFSERR 仍为 1，KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR 和 NOSPACE 均为 0。
- 第 62.573、110.686、163.594 秒，GPUEB GPR13 均有非空值且同次复读一致，GPUFREQ 收发位均为 0。MFG1 在第 50.542 秒仍为 0x3312。未清除交接值、发送 IPI 或给 GPU 上电。MCU LVTS 有 14 路有效，36.303–40.536°C，第 0 组有两路无效。
- 第 761 秒 ADB 恢复，第 776 秒 Android A 就绪。全量回读 boot_b 散列匹配，未发现 pmsg。最新检查点从 2250 升至 2440，13 个有效。五个基线文件都在，四个完全一致，.GlobalPreferences.plist 对象和内容更新，四份偏好 plist 均可解析为字典。第 33 帧仍是黑底、状态栏、底部横条和信息按钮。
- 对照本机 gpueb.ko 和 mtk_gpufreq_wrapper.ko 可见 GPR13 按 4 字节索引，发送长度 8 个字，初始化命令为 0，基址和长度分别位于偏移 16、24。共享状态区内 power_count 在 0x1c，GPU 和 STACK 频率在 0x44 和 0x48，power_control 在 0xc4，shader_present 在 0xd0。Android 的 gpufreq_status 显示双电源、GPUEB 开启、43 个工作档和 55 个签名档，shader_present=0x7700bb。这些是 Android 基准，XNU 尚未建立共享状态。

### F46ar GPUEB 共享状态握手

980d42e，K70U-F46ar/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 b85a4909500bb8cbbae7c6befe9ec5db3b31b4a8af8d1ea0e4f4a0ed48f6adca。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data，120 秒。启用 --lab-gpueb。ring=0、armed=5，未实触。

- 第 62.738 秒 GPR13 有效。第 70.748 秒首次观察到 phase=3、result_zero=1、power_control=1、shader_present=0x7700bb，与 Android A 的 12 核掩码一致。第 78.768 秒 GPR13 已清，收发位均为 0。共享区持续到第 205.262 秒仍可读，power_count=0、GPU/STACK 频率为 0，dvfs=0x122。MFG1 于第 50.708 和 82.794 秒均为 0x3312。本轮仅建立固件共享状态，未请求 GPU 上电或提交任务。
- 窗口 120.041782 秒，CRC 正确，八核 29 组快照通过，12 次 ACTIVE，最大间隔 10.240407 秒。Setup PID 300 在窗口第 52.628 秒启动，存活到 120 秒，最后接收序号 750，无退出或 watchdog。
- 启动第 144.953 秒首个非黑提交，距窗口开始 57.095 秒。33 次提交均非黑且有 pulse，普通提交间隔中位数 778.519 毫秒。5 次 MREAD 全部一致。FTHID result=15。ECM 三次截图，网络无坏包和丢包。ACM 收到结束标记后 Windows 在释放串口时报告设备已移除。
- 策略读取 692.31 MiB/s。第 21.250 秒一次 GPT LBA 1 的 UFSERR，stage=5、error=0x60102，与 firstio 一致。KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND、NOSPACE 均为 0。LVTS 12 个有效通道为 34.125–37.153°C。
- Data 重开，读 42916 块、写 55679 块。第 335 秒 ADB 恢复，第 351 秒 Android A 就绪，Enforcing，boot_b 全量回读匹配。13 个检查点，最新事务号从 2440 升至 2566。四个基线文件完全一致，全局偏好对象及内容变更，四份偏好字典均可解析。

### F46as GPUEB 配对上电和释放

e384ee6，K70U-F46as/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 5596e8588018f7880d94cb2dfef64b9369f49e611738773b35f49553bb7512ff。仅刷 boot_b。八核、G4、2 GiB 持久 Data，120 秒。启用 --lab-gpueb 和 --lab-gpu-id，ring=2、armed=0，使用 USB 双路采样，未实触。

- 第 82.795 秒 gpupower 为 state=4，上电应答 1、释放应答 0，power_count 回到 0。上电时 MFG1_PWR_CON=0xc001220d，SLP_PROT_EN_STA=0xfeffffff，EMI0/1=0。当前代码要求 RPC 掩码 0xef006f 对应位全清，未通过，因此没有执行 GPU_ID 读取，gpuid 全零。第 90.818、122.925、159.792 秒 MFG1 已恢复 0x3312，SLP_PROT_EN_STA=0xfeffff90。共享状态的 GPU 和 STACK 频率均为 26000 kHz。尚需核对 GPUEB 模式下的总线保护及运行时激活。
- ACM 窗口 87.853–207.891 秒，持续 120.038 秒，12 次 ACTIVE，最大间隔 11.170 秒。八核各有 10 组有效样本，step=7、fail=0，最后两组 timer 和 SGI 均增长。无 pmsg CRC。ACM 结束后 Windows 返回移除码 433，监听正常退出。
- 第 142.920 秒首次非黑提交，33 次非黑，连续提交间隔中位数 791.5 毫秒。五次 MREAD 一致，三次截图耗时 378–424 毫秒，FTHID result=15。Setup PID 289 在窗口第 117 秒 receive=784。第 205.323 秒仅见 GPT LBA 1 的 UFSERR 0x60102 一次，KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、NOSPACE 均为 0。LVTS 有效 8 路为 36.730–37.974°C，另 8 路无效。
- 第 762 秒 ADB 恢复，第 778 秒 Android A 就绪，boot_b 全量回读匹配。13 个有效检查点，最新事务号从 2566 升至 2814，五个基线文件均在，四个完全一致，全局偏好对象和内容更新，四份偏好字典均可解析。

### F46at 运行时激活后读取 G720 身份

ee481c0，K70U-F46at/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 44d9d61e77a837527a5abb1d487188ad1ed214d5e93b26dfc365fca9455e4e23。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、120 秒。首轮 ring=0、armed=5，启用 --lab-gpueb 和 --lab-gpu-id。未实触。

- 上电后新增 GPUEB 命令 7，申请运行时激活，至少等待 5 毫秒后采样。第 82.601 秒首次查询到 **GPU_ID=0xc8700008**。采样时 MFG1_PWR_CON=0xc001660d、SLP_PROT_EN_STA=0xfe10ff90，EMI0/1=0，沿用 F46as 的 0xef006f 保护掩码，检查通过。激活时 active_count=1、dvfs=0x100，GPU/STACK 共享频率均为 260000 kHz。GPU_ID 来自直接 MMIO。shader、tiler、L2 的 READY 均为 0，固件共享状态 shader_present=0x7700bb。尚未启动 CSF 或提交硬件绘制。
- 命令 6 和 7 均收到申请 1、归还 0 的应答，先退出激活再释放电源，active_count 和 power_count 均归零。第 90.623 秒 MFG1 恢复 0x3312，SLP_PROT_EN_STA 恢复 0xfeffff90。没有直接改写时钟、调压或清除保护位。16 路 LVTS 全部有效，32.111–35.154°C。
- 窗口 120.038005 秒，CRC 及八核 29 组快照通过。13 次 ACTIVE，最大间隔 10.092428 秒。Setup PID 300 从窗口第 53.069 秒存活到 120 秒，无退出或 watchdog。距窗口开始 57.618 秒首个非黑提交，33 次均有非黑像素和 pulse，普通提交间隔中位数 802.067 毫秒。五次 MREAD 一致，FTHID result=15，三次截图，网络无丢包和坏包。仍由 CPU 合成。
- 策略读取 691.94 MiB/s。仅第 21.238 秒一次 GPT LBA 1 的 UFSERR 0x60102。KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND、NOSPACE 均为 0。Data 重开，读 51857 块、写 61345 块。第 335 秒 ADB 恢复，第 350 秒 Android A 就绪，Enforcing，boot_b 全量回读一致。最新检查点从 2814 升至 2963，四个基线文件相同，全局偏好更新，四份偏好均可解析。

### F46au G720 单元掩码和地址空间

64f9b93，K70U-F46au/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 765a5a1769beca4dde9e6794d02c99e1cb7e905707b61be24998c20a882ca3aa。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、120 秒。启用 --lab-gpueb 和 --lab-gpu-id，ring=0、armed=5，未实触。

- 直接读到 GPU_ID=0xc8700008，PRESENT 低位为 shader=0x7700bb、tiler=1、L2=1，shader 与 GPUEB 共享状态相同。三个 READY 均为 0。MMU_FEATURES=0x2830，VA 48 位、PA 40 位，AS_PRESENT=0xff，CSF_ID=0x04200412，MCU_STATUS=0，COHERENCY_FEATURES=1。采样时 active_count=1，GPU/STACK 均报 260000 kHz。退出后两个引用均归零，第 90.806 秒 MFG1 再次为 0x3312。尚未写 GPU 页表、启动 MCU 或提交渲染任务。
- 窗口 120.037467 秒，CRC 正确，12 次 ACTIVE，最长间隔 10.584804 秒。八核 29 组快照。**严格 SMP 检查未通过**。CPU6 在窗口第 117 至 120 秒的两次采样间 timer 保持 61182，SGI 从 103936 到 103948。前一段 timer 增加 133。USB 第 205.385 秒读到的 CPU6 采样号 143383 与第 117 秒对应，终点采样号 143534。USB 较早的增量不能替代完整保留日志的最后一组，不能据此判断 CPU6 停核。
- Setup PID 298 在窗口第 54.513 秒启动，存活至 120 秒，未观察到退出或 watchdog。窗口第 59.132 秒首个非黑提交。pmsg 中有 33 次非黑提交且都有 pulse，ACM 收到 32 条。普通提交间隔中位数 784.973 毫秒，五次 MREAD 一致。三次截图，最后一帧可见状态栏、Swipe up to open、底部横条及信息按钮，主体仍为黑底。FTHID result=15。16 路 LVTS 有效，33.761–36.737°C。
- 策略读取 691.91 MiB/s。仅第 21.259 秒一次 GPT LBA 1 的 UFSERR 0x60102。KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND、NOSPACE 均为 0。Data 重开，读 45944 块、写 55921 块。第 335 秒 ADB 恢复，第 350 秒 Android A 就绪，Enforcing，boot_b 全量回读匹配。13 个有效检查点，最新事务号从 2963 升至 3076。五个基线文件均在，四个完全一致，全局偏好更新，四份偏好均可解析。

#### F46au 回 A 后的主机页表验证

从本机读取 303104 字节 CSF 0.3 固件，通过管道交给 [test_csf](linux-build.md)，未把固件写入仓库或镜像。实际布局使用 10 个页表页、180 个独立普通页，合计 778240 字节。普通页包含 12 个共享页。逐页反查地址和权限并对照原始数据通过，64 个受保护页全部未映射。测试只在主机内存运行。

### F46av 核对 AS0 与 MFG SMMU

7024128，K70U-F46av/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 4499e58046092eabafb2c75b1dc7893b0c0adc22b5dd04bfb140fbff41069dbe。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、120 秒，启用 --lab-gpueb 和 --lab-gpu-id，ring=0、armed=5，未实触。

- 实机设备树的 Mali 与 mfg_smmu 寄存器窗口匹配。开机第 82.755 秒 USB 读到已缓存的 AS0 快照。表基址寄存器为零，AS_STATUS=0、TRANSCFG_LO=1、FAULTSTATUS=0。按 [Panthor 寄存器定义](https://codebrowser.dev/linux/linux/drivers/gpu/drm/panthor/panthor_regs.h.html) 此时 AS0 未映射。MFG SMMU IDR0=0x080f363f，CR0、CR0ACK、GBPA 均为 0。按 [SMMUv3 位定义](https://codebrowser.dev/linux/linux/drivers/iommu/arm/arm-smmu-v3/arm-smmu-v3.h.html) 未观察到 SMMUEN、UPDATE 或 ABORT 置位。没有写入翻译配置或页表，不能据此确认 GPU 的 DMA 可达范围。
- GPU_ID=0xc8700008、shader_present=0x7700bb、MMU_FEATURES=0x2830、AS_PRESENT=0xff、CSF_ID=0x04200412，MCU_STATUS=0。采样时共享区 GPU 和 STACK 均报 260000 kHz，active_count=1。释放后 active_count 和 power_count 均为 0，第 90.777 秒 MFG1 为 0x3312。显示仍由 CPU 合成。
- CRC 正确，窗口 120.035601 秒，12 次 ACTIVE，最大间隔 11.105704 秒。八核共 29 组快照。**严格 SMP 检查未通过**。CPU6 与 F46au 一样在最后两组间 timer 没有增长，本次为 67384，SGI 从 105661 到 105668。前一段 timer 增加 89。其他七核末段两种中断均增长。
- Setup PID 291 在窗口第 52.461604 秒启动，至 120 秒未退出，未触发 watchdog。33 次非黑提交都有 pulse，窗口第 56.980391 至 85.310830 秒，普通提交间隔中位 783.557 毫秒。五次 MREAD 一致。USB ARP 3/3、ICMP 9/9，三次截图均成功。第 32 帧可见状态栏、底部横条和信息按钮，主体仍为黑底。FTHID result=15。16 路 LVTS 有效，33.259–37.286°C。
- 策略读取 690.81 MiB/s。第 21.272 秒一次 GPT LBA 1 的 UFSERR 0x60102，后续挂载正常。KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND、NOSPACE 均为 0。Data 重开，读 48496 块，写 67703 块。第 335 秒 ADB 恢复，350 秒 Android A 就绪，Enforcing，boot_b 全量回读匹配。13 个有效检查点，最新事务号 3076 → 3271。五个文件均在，四个完全一致，全局偏好发生更新，四份偏好均可解析。

#### F46av 回 A 后的固件布局回放

主机用 3ca2180 的 test_csf 经标准输入读取本机 CSF 0.3。页表 10 页、普通数据 180 页，按 XNU 16 KiB 粒度共需 48 页即 786432 字节。已逐页比对，12 页共享区的位置和末尾补零正确，64 页受保护范围均未映射。未启动 MCU 或执行 GPU 作业。

### F46aw XNU 连续内存装载 CSF

2d0676d，K70U-F46aw/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 9cf93bbdbe3b92623b1c927edbd860e5313fe1d6905c4a70b32aece86e56ac2f。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、120 秒，--lab-gpueb、--lab-gpu-id 和 --lab-csf。ring=0、armed=5。固件取自本机 Android A，私有镜像解压后逐字节核对通过，仓库未收录固件。

- 第 82.902 秒读到 csfstage=5。XNU 为本机固件成功分配 786432 字节连续内存。10 个页表页和 180 个普通页使用 778240 字节。共享段相对偏移 729088，长 49152 字节，12 个页的地址、可写和禁止执行属性检查通过，之后清零归还。64 个受保护页未映射。CPU 使用测试用 AttrIndx，未向 AS0 安装页表、启动 MCU 或执行 GPU 作业。
- GPU_ID=0xc8700008、MMU_FEATURES=0x2830、CSF_ID=0x04200412。采样时 AS0 未映射，MFG SMMU 与 F46av 相同。active_count 和 power_count 均归零，第 90.922 秒 MFG1 恢复 0x3312。主机监听在启动约 111 秒时中断，第 183.902 秒恢复 WinUSB。回连后再次读到 csfstage=5。ARP 3/3，ICMP 9/9，ECM 无丢包或坏包。第 33 帧截图可见状态栏、底部横条与信息按钮，主体仍为黑底。
- 保留日志 320567 字节，CRC 正确，窗口 120.041545 秒。12 次 ACTIVE，最大间隔 10.256544 秒。严格 SMP 检查通过，八核共 29 组。CPU6 最后两段 timer 分别增加 187、204，SGI 增加 23、44。末段各核在最新 IPI 后的 CNTV_CTL_EL0 均为 1，CPU6 剩余 463299573 ticks。此前多次接近 2³¹，说明可能存在很长的定时器间隔。F46au 和 F46av 缺少相应采样，不能追溯判定原因。
- Setup PID 293 在窗口第 51.800161 秒启动，至 120 秒未退出，watchdog 为 0。33 次非黑提交均有 pulse，窗口第 56.205685 至 84.824963 秒，普通间隔中位 783.499 毫秒。5 次 MREAD 全部一致。FTHID result=15，FTSCAN 累计上报 21 条，采到 3 对按下和抬起，无上报错误。没有人工操作确认，不能排除误触。
- 策略读取 689.86 MiB/s。仅第 21.278 秒出现一次 GPT LBA 1 的 UFSERR 0x60102，之后挂载成功。KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND、NOSPACE 均为 0。Data 重开，读 50140 块、写 65435 块。约 351 秒确认 Android A 就绪，Enforcing，boot_b 全量回读匹配。13 个有效检查点，最新事务号 3271 → 3427。五个基线文件均在，四个完全一致，全局偏好更新，四份偏好均可解析。

### F46ax AS0 绑定与恢复

9c0e6e8，K70U-F46ax/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 7ce09a85821bdf12a25213fcd790a9ea721b4af8f8bcbd6347449455137bd654。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、120 秒，--lab-gpu-id、--lab-csf、--lab-as0。ring=0、armed=5。未实触。

- 首次在 XNU 内将机内 CSF 页表交给 G720 AS0。连续分配 768 KiB，按段选取 WB 或 NC 属性，逐行 DC CVAC 后执行 DSB SY。开机第 82.861 秒 as0trial 返回 phase=7、checks=0xf、transcfg=0x420001c6、faults=0、pinned=0。两次 UPDATE 均完成，页表基址、属性及转换模式读回匹配，恢复原值后释放内存。MCU 未启动，尚无设备读取页表的证据。两个引用归零，第 90.881 秒 MFG1 恢复 0x3312。
- CRC 正确，窗口 120.040706 秒，12 次 ACTIVE，最大间隔 10.517659 秒。八核 29 组，**严格 SMP 检查未通过**。CPU6 最后两组 timer 均为 58607，但 SGI 从 104962 增至 104972。两个匹配 IPI 的 CNTV_CTL_EL0 均为 1，剩余计数 383571882 → 343925708，差 39646174，按 13 MHz 约 3.05 秒。两次采样均未到期，符合长定时器等待，不能据此判定停核。
- Setup PID 277 在窗口第 46.901948 秒启动，至 120 秒未退出，无 watchdog。33 次非黑提交均有 pulse，窗口第 51.649453 至 80.691615 秒，普通间隔中位 784.476 毫秒。5 次 MREAD 一致。ARP 3/3、ICMP 9/9，三次截图，第 32 帧为黑底、状态栏、底部横条和信息按钮。FTHID result=15。LVTS 有效 12 路为 32.732–35.859°C，另四路无效。
- 策略读取 690.36 MiB/s。第 21.247 秒一次 GPT LBA 1 的 UFSERR 0x60102，之后挂载正常。KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND、NOSPACE 均为 0。Data 读 49560 块，写 56146 块。第 335 秒 ADB 恢复，350 秒 Android A 就绪，Enforcing，boot_b 全量回读匹配。13 个检查点，最新事务号 3427 → 3548。四个文件字节未变，SpringBoard 偏好对象已替换，全局偏好内容更新，四份偏好均可解析。

### F46ay 首次 CSF MCU 尝试在窗口前中断

4ecd871，K70U-F46ay/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 13678be2642f9ac80c08a8cfab5c3279e6fd5a55dabf526f70664d245d6bea53。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、目标窗口 120 秒。启用 --lab-as0 和 --lab-mcu，ring=0、armed=5。

- 第 70.633 秒 csfstage=5，已准备 786432 字节连续内存，GPUEB 应答成功，尚未开始激活。第 78.656 秒最后一次 WinUSB 应答。ACM 第 80.495 秒停在 SYSIO 11264，WinUSB 重连后 PING 仍超时。中断时间接近 MCU 试验入口。没有 AS0、L2 或 MCU 操作完成的回执，无法把故障归因到具体步骤。
- 保留日志 108732 字节，无 WINDOW 和复位 CRC，未看到 panic、KSTATE、APPFAULT、APPTRAP、VMERR 或 NOSPACE。策略读取 690.59 MiB/s，GPT LBA 1 出现一次 UFSERR 0x60102，后续挂载正常，81 个共享缓存分卷均观察到读取。不能据此认定完成全窗口测试。
- 第 544 秒 ADB 恢复，557 秒 Android A 就绪，Enforcing，boot_b 回读匹配。Data 有 13 个有效检查点，事务号 3548 → 3624，五个基线文件对象和字节均一致，四份偏好可解析。下次用独立 MCUSTEP 标记区分 L2、缓存和 MCU 操作。

### F46az AS0 完成位触发 MCU 误退出

bc6acf4，K70U-F46az/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 b47f1141ce5ca4c7ac2722341020dd2b5a457fb5da1d47f99a223758af193e1a。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、目标窗口 120 秒，启用 --lab-mcu。

- ACM 在 82.020–82.025 秒记录 L2 就绪、缓存清理、MCU_CONTROL=2、MCU_STATUS=1。没有版本和 PING，随后禁用成功，阶段 3、flags=8、MMU_RAW=0x10000。AS0 恢复阶段 7，L2 关闭，steps=0x3f。最后收到步骤 20，未证实 GPUEB 归还成功。
- 原判断将任意 MMU 中断当成故障。[Panthor](https://codebrowser.dev/linux/linux/drivers/gpu/drm/panthor/panthor_mmu.c.html#654) 将高 16 位定义为请求完成。第 16 位对应 AS0。22b10b1 保留完整快照，仅按低 16 位判断 MMU 故障，另记录 GPU 故障和归还电源的进度。此次未能证明误退出是系统停顿的唯一原因。
- 保留日志 109307 字节，无窗口结束和复位 CRC。策略读取 690.12 MiB/s，LBA 1 一次 UFSERR 0x60102，Data 挂载成功，81 个缓存分卷都有读取。约 558 秒 Android A 就绪，Enforcing，boot_b 回读匹配。Data 13 个有效检查点，事务号 3624 → 3694。首次偏好回读中断，重读五份文件对象和字节一致，四份偏好可解析。

### F46ba 首次完成 G720 固件握手

ce6a508，K70U-F46ba/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 f5123b0d37509e5e266dbf2f475a574949cbefee3ebcfc5fda4c7106871f5280。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、目标窗口 120 秒，启用 --lab-mcu。

- 81.794 秒开始 GPUEB 操作。AS0 绑定后、MCU 启动前 MMU_RAW 已为 0x10000。81.806 秒 MCU_STATUS=1，首次读到版本 0x03060000。请求从 0 翻至 0x100，观察到应答后发出 0x101。阶段 7、flags=0xf，确认版本、PING、HALT 和禁用。GPU_RAW 累计 0xc0700，MMU_RAW=0x10000，AS0 故障状态为 0。
- 组 0 两份挂起区各需 0x6c00 字节，流 0 特性为 0x7107f。退出时缓存清理、恢复 AS0 和 L2 关电完成，阶段 7、steps=0x3f。81.811 秒最后一条 MCUSTEP 为 41，已发出退出激活请求，未观察到应答和最终关电。WinUSB 超时。此轮未提交计算任务。
- 保留日志 109691 字节，无完整窗口和复位 CRC。策略读取 690.45 MiB/s，LBA 1 一次 UFSERR 0x60102，81 个缓存分卷都有读取。545 秒恢复 ADB，560 秒 Android A 就绪，Enforcing，boot_b 回读匹配。Data 13 个有效检查点，事务号 3694 → 3757，五份文件对象和字节一致，四份偏好可解析。

### F46bb 首次 G720 实机计算

126b6b3，K70U-F46bb/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 0767fde726e0e8e42772c329349a97111dece023312c90c3002ba00b39060c61。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、目标窗口 120 秒，--lab-mcu 加 --lab-compute。

- 81.752 秒 csfstage=5，分配 933888 字节。81.984 秒读到 CSF 3.6，PING 确认后提交固定的单次 Valhall STORE.i64。全局应答 0x10e，观察到 shader 就绪位 1，流取出 168 字节，组终止确认。CPU 在执行前确认结果和计数初值为零，在 MCU 禁用、GPU 缓存清理后读回低字 0x43534631、高字 0x4b373055、独立计数 1。81.992 秒阶段 6，校验值 0x4b37305543534631 匹配。这证明离屏计算写回，未接入 Metal 或显示合成。
- MCU flags=0xf，AS0 故障 0、恢复阶段 7。关闭 L2 前 shader 和 tiler 就绪掩码均为零。软复位收到新中断 0x100，GPU_STATUS=0、AS0 配置为 1。等待 5 毫秒后退出，82.003 秒最后一次 MCUSTEP=41，尚未观察到退出激活应答。发出后一项关电命令和读取前一项应答在同次轮询，目前不能区分二者。USB 超时，未见完整窗口。用 scripts/entry/usb_summary.py 分别核对握手、计算和电源归还。
- 保留日志 110331 字节，缺少复位 CRC。策略读取 688.79 MiB/s，LBA 1 一次 UFSERR 0x60102，81 个缓存分卷都有读取。545 秒恢复 ADB，560 秒 Android A 就绪，Enforcing，boot_b 回读匹配。Data 13 个有效检查点，事务号 3757 → 3815，五份文件对象和字节一致，四份偏好可解析。

### F46bc 再次完成计算并隔离退出激活请求

a8dff7e，K70U-F46bc/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 11438108618918e28001a46b00bba6feb8e60f3055bab3107abfda8963d0c452。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、目标窗口 120 秒，--lab-compute。将 GPUEB 激活归还和关电拆到不同轮询周期。

- 81.826 秒再次完成阶段 6，取出 168 字节，组终止确认，着色器写回 0x4b37305543534631，计数 1。MCU flags=0xf、AS0 恢复阶段 7、软复位应答 0x100。82.059 秒系统卷读取推进至 11520 个请求，证明软复位后系统仍在运行。
- 82.315 秒最后一次 MCUSTEP=41。已发出 GPUEB 命令 7 的退出激活请求，没有观察到邮箱回复 47 或核对完成 32。代码此时尚未发送命令 6 关电。WinUSB 超时，ACM 中断。保留日志 110371 字节，无窗口结束或复位 CRC。触发边界已缩小，固件内部原因仍未知。
- 策略读取 690.55 MiB/s，LBA 1 一次 UFSERR 0x60102，81 个缓存分卷都有读取。545 秒恢复 ADB，560 秒 Android A 就绪，Enforcing，boot_b 回读匹配。Data 13 个有效检查点，事务号 3815 → 3856，五份文件对象和字节一致，四份偏好可解析。

### F46bd 计算与界面完成同一窗口

0296474，K70U-F46bd/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 381697fa960e3802fa332f5640dff8e43789c4ff69dbbecc90be67e06c262b1e。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data，启用 --lab-compute 和 --lab-gpu-hold。GPU 计算先于窗口开始，随后同次启动跑完 120 秒图形窗口。

- 81.954 秒再次校验 G720 写回 0x4b37305543534631、计数 1、取出 168 字节，组已终止。MCU 禁用，AS0 阶段 7、pinned=0、faults=0，GPU 软复位完成。MCUSTEP 48、state=12，power_count 和 active_count 各为 1，持有至整机复位。跳过 GPUEB 退出激活后 USB 与系统继续工作。尚未解决正常归还和功耗管理。
- 第 88.007 秒起 120.041659 秒，复位 CRC 正确，八核 29 组快照通过。ACTIVE 最大间隔 11.387493 秒。34 次非黑提交均有脉冲，首帧在第 153.515 秒。5 次 MREAD 均一致。普通帧间隔中位 783.460 毫秒，带回读 1438.767 毫秒。Setup PID 311 从窗口第 61.719 秒存活到结束，无 watchdog。FTHID result=15，未实触。USB 截屏 3 次，无坏包或丢包。
- 策略读取 689.15 MiB/s，LBA 1 一次 UFSERR 0x60102。KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR 为零，未见 NOSPACE。335 秒恢复 ADB，350 秒 Android A 就绪，Enforcing，boot_b 回读匹配。Data 13 个有效检查点，事务号 3856 → 4046。全局偏好文件的对象和内容变化，另外四份文件一致，四份偏好均可解析。

### F46be 同次启动对照两种显示复制路径

639b127，K70U-F46be/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 0836932d42a20d162348633bc2b88ea0d3506146d7ede578101766fc3e7ba8de。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、--lab-compute、--lab-gpu-hold，加 --lab-display-ab。ring=2，按 ACM 和 WinUSB 复核，不计为 CRC 通过。

- 前 24 帧交替使用从主帧缓冲逐像素读回的 mirror 和从同一份 IOSurface 向两层直写。按到达帧分类，仅计相邻序号、两帧非黑且到达帧未执行 MREAD 的间隔。前 24 帧中旧路径 10 个间隔中位数 789 毫秒，直写 10 个间隔中位数 251.5 毫秒，缩短约 68%。第 25 帧起只直写，ACM 中有 19 个连续间隔，中位数 241 毫秒。第 1、2、17、18 帧各回读两层，差异均为零。间隔包含上游等待，不能据此断言 mirror 自身用时。复算命令为 python scripts/entry/usb_summary.py ACM文件 WinUSB文件 --display-ab。
- 窗口 88.022–208.059 秒，ACTIVE 最大间隔 11.307 秒。ACM 观察到 45 次非黑提交，首帧 147.333 秒，WinUSB 最终帧号 75。Setup PID 298 至窗口第 117 秒仍有采样。八核各有 13 份有效快照，末两份 timer、SGI 均增长。第 207.696 秒 KSTATE、APPFAULT、APPTRAP、VMERR 均为零，UFSERR 仍为 LBA 1 一次 0x60102，未见 NOSPACE。G720 固定写回和同步计数正确，GPUEB 保留至复位。
- 第 768 秒 ADB 恢复，第 780 秒 Android A 就绪，未发现 pmsg，boot_b 回读匹配。Data 13 个有效检查点，事务号 4046 → 4249。全局偏好变化，其余四份基线一致，四份偏好均可解析。

### F46bf 双缓冲直写与分段计时

d06e710，K70U-F46bf/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 76e6031cc18bb042214182ab4a520b75984aa006f45b5312f70661e25325e066。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、--lab-compute、--lab-gpu-hold、--lab-display-ab。ring=0。分段计时从 WinUSB 与保留日志独立读取，48 份数据一致。

- 保留日志中前 24 帧按到达帧分类，排除回读帧，旧路径和直写各 10 个连续间隔，中位数分别为 769.916 和 246.574 毫秒，缩短 68%。第 25–48 帧仅直写，24 个连续间隔的中位数为 240.811 毫秒。MREAD 四次均一致。以上是提交间隔，未测量触控到出屏延迟。
- 旧路径 12 帧中位数，主写 127.360 毫秒，mirror 含像素统计 572.758 毫秒，总复制含统计 699.229 毫秒。直写 36 帧中位数，主写 125.785 毫秒、第二层写入 11.350 毫秒、源图统计 19.785 毫秒，总复制含统计 156.427 毫秒。总量按每帧求和再取中位数。直写时 DSI 提交 50.054 毫秒，含预览的尾段 10.186 毫秒，上次退出至本次进入 24.771 毫秒。后者包括等待与调度，不能等同于渲染。两种路径各抽两帧比较两层，分别额外耗时 751.096 和 774.539 毫秒。两层写入速度差异的映射原因待核实。
- 第 81.897 秒 G720 固定计算校验通过，保留 GPUEB 引用。第 87.922 秒开始计时，120.043347 秒结束，CRC 与八核 29 组快照通过。首帧 148.174 秒，前 48 帧非黑且有提交脉冲，WinUSB 最终帧号 116。ACTIVE 最大间隔 10.844857 秒。Setup PID 304 至窗口结束存活，无 watchdog。FTHID result=15，6 条上报中采到一次按下和抬起，未做真人确认。USB 截屏 3 次。
- 策略读取 691.00 MiB/s，LBA 1 一次 UFSERR 0x60102，KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR 为零，未见 NOSPACE。335 秒恢复 ADB，350 秒 Android A 就绪，Enforcing，boot_b 回读匹配。Data 13 个有效检查点，事务号 4249 → 4394。全局与 SpringBoard 偏好发生变化，其他三份一致，四份偏好均可解析。

### F46bg 主层映射与双层属性实测

e5c5a1c，K70U-F46bg/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 1c6d70d41a3b5f3b8633751bb10bb1804b501d8aca82cd7df9c7aff7d23329d3。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data，保留 F46bf 的 --lab-compute、--lab-gpu-hold 和 --lab-display-ab。ring=0。

- F46bf 的 SCANOUT 和 FBMAP 表明主层复用了控制台映射。对照固定的 XNU 源码和该轮产物，initialize_screen 给 ml_io_map_unmappable 的第三个参数是 7，即 VM_WIMG_IO。驱动仅在没有控制台映射时才自行映射主层。第二层经 ml_io_map_wcomb 请求 6，即 VM_WIMG_WCOMB。F46bf 没有直接测 PAR。0042 只在 N12 主层匹配时修改原始映射请求。F46bg 读到 FBATTR console=1 primary=68 packed=68，两层起始页属性均为 0x44。
- F46bf 和 F46bg 各有 48 帧的 MCPY 与 MTAIL，逐条对照 WinUSB 和保留日志，每轮 96 条完全相同。直写 36 帧的主层写入中位数由 125.785 降到 31.306 毫秒，第二层 11.016 毫秒，源图统计 19.755 毫秒，复制含统计 62.716 毫秒。DSI 提交 50.050 毫秒，含预览的尾段 10.184 毫秒，入口间隙 15.689 毫秒。入口间隙含渲染、调度和等待。旧路径 12 帧的 mirror 含统计由 572.758 降至 33.765 毫秒。不同阶段的中位数独立计算。
- 用 window_summary.py 按相邻成功非黑提交统计，排除到达帧执行 MREAD 的间隔。前 24 帧中旧路径和直写各 10 个间隔，中位数为 140.634 和 143.628 毫秒。改映射后这组样本没有显示直写更快。第 25–48 帧均直写，24 个间隔中位数从 F46bf 的 240.811 降到 133.616 毫秒，跨启动缩短约 45%。回读四次均一致。首帧 143.737 秒，前 48 帧及第 128 帧非黑，均为 pulse=5，表示发脉冲后仍忙。最后 USB 帧号 166。以上是提交时间，未验证物理刷新率或手势延迟。
- G720 固定计算结果 0x4b37305543534631，sync=1，保留 GPUEB 引用到复位。窗口自 87.439 秒起持续 120.041728 秒，CRC 正确，ACTIVE 最大间隔 10.776039 秒。八核共 29 组，均到 step=7、failure=0。**严格 SMP 检查未通过**。CPU7 最后两次 timer 均为 104734，SGI 116980 → 116997，两次匹配的 IPI 记录均为 ctl=1，剩余计数 48317028 → 11390909。采样时均未到期，不能据此判定停核。
- Setup PID 294 自窗口第 52.451 秒存活至结束，无 watchdog。FTHID result=15，未实触。ECM 截屏 3 次，无坏包或丢包。策略读取 692.60 MiB/s，LBA 1 有一次 UFSERR 0x60102。KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND 为零，未见 NOSPACE。335 秒恢复 ADB，351 秒 Android A 就绪，Enforcing，boot_b 回读匹配。Data 13 个有效检查点，事务号 4394 → 4611。全局偏好变化，另四份文件一致，四份偏好均可解析。

### F46bh USB 登录服务部署与默认显示路径

087f70e，K70U-F46bh/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 e60875025c5921569fa3dcd0febff8adade5e00848101739c70b0d1c062ca329。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、--lab-compute、--lab-gpu-hold、--lab-ssh。关闭 --lab-display-ab，ring=0。

- SSHLOAD 第 2 步写入 6 个文件，第 3–5 步的三个联合挂载均返回 0，检查到 stage=5。第 101、121、149、179、195 秒对 USB 端口 2222 的连接都收到 TCP 重置，未进入 SSH 握手。重启后确认 Data 上服务端、shell、任务缓存、签名及授权文件存在，服务日志为空，未见 PID 文件或 Ed25519 主机密钥。此前进程跟踪未覆盖该可执行文件路径，无法据此判断执行失败的阶段。
- 窗口从第 87.529 秒开始，持续 120.042250 秒。CRC、八核 29 组 timer 与 SGI 快照通过，ACTIVE 最大间隔 12.035635 秒。G720 固定计算写回正确，sync=1。第 145.942 秒首帧，49 次非黑提交采样，前 48 帧的 47 个间隔中位数 128.381 毫秒，无 MREAD。USB 最终帧号 204，截屏 2 次，未见坏包、丢包。Setup PID 303 自窗口第 55.211 秒存活至结束，无 watchdog，FTHID result=15。
- 策略读取 695.05 MiB/s。LBA 1 一次 UFSERR 0x60102，KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND 为零，未见 NOSPACE。335 秒恢复 ADB，350 秒 Android A 就绪，Enforcing，boot_b 回读匹配。Data 13 个有效检查点，事务号 4611 → 4870，全局偏好变化，其余四份一致，四份偏好均可解析。

### F46bi 首次派生进程前的诊断探针故障

2d6c039，K70U-F46bi/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 c7e84b047ea1edec18caaa1475626c4a8ec45ad8495fa9fe4777130466bc6cc7。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、--lab-compute、--lab-gpu-hold、--lab-ssh、--lab-keys。目标窗口 120 秒，未进入窗口。

- 读取策略 692.89 MiB/s，LBA 1 一次 UFSERR 0x60102。G720 CSF 3.6 握手成功，extract=168，写回 0x4b37305543534631，sync=1。SSHLOAD 第 2 步复用全部六个文件，随后三处挂载成功。第 83.900 秒 USB 故障计数仍为零。最后一条 KEVENT 为第 84.188 秒的 call=857，随后 KSTATE、K70PAN，保留日志 CRC 正确。
- 从本轮离线产物还原 fileset 的 com.apple.kernel，PC 对应 _copyinstr + 0x38。入口将第四参数 x3 保存在 x19，故障指令 str xzr, [x19]，ESR=0x96000045。0044 新增的服务路径采样把长度输出指针传成 NULL。a3890e2 改传局部 size_t 并匹配实际长度，147 份补丁重放通过，待复测。此轮没有验证按键、显示或 SSH 登录。
- ADB 第 210 秒恢复，Android A 第 226 秒就绪，Enforcing，boot_b 回读一致。Data 13 个有效检查点，事务号 4870 → 4871，五份基线文件均一致。

### F46bj 按键客户端与服务探针复验

810fca1，K70U-F46bj/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 bdb90aa6a3c39213ff09a1de38cf27ab7043d23aee021a0893fb67b6166d823e。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、--lab-compute、--lab-gpu-hold、--lab-keys、--lab-ssh。反汇编确认 copyinstr 长度参数指向栈上变量，已通过 F46bi 的故障点。

- KEYHID 第 3 步启动成功，第 4 步 result=15，出现独立 HID 客户端。第 5 步 result=1、detail=6939，MT6363 使能读取前后均为 0x1b。KEYSCAN 首次和每千次至 6000 均为 mux=1、volume_state=1，KPCOL0 在采样时松开。没有真人按键，未验证按下、松开和系统动作。触控 FTHID result=15。
- SSHLOAD 第 2 步复用 6 个文件，三个联合挂载均到 stage=5。PID 1 第 87.074 秒查找任务缓存。没有命中 PID 1 直接以服务路径发起的 SSHSTART。第 101、121、149、179、195 秒均收到 TCP 重置。Data 中服务日志为空，未见 PID 文件或 Ed25519 主机密钥。需要覆盖代理执行路径。此次 SSH 和按键事件来自保留日志，旧版主机 ACM 脚本未收录这两类。
- 计时从第 87.600979 秒起持续 120.037624 秒。CRC 与八核 29 组快照通过，ACTIVE 最大间隔 10.581681 秒。G720 CSF 3.6 计算写回正确，sync=1。首帧 145.884775 秒，49 次非黑提交采样，USB 最终帧号 214，截屏 2 次。前 48 帧连续间隔中位数 134.627 毫秒。第 49 帧后减少统计，48 至 128 的 80 个间隔合计 10.207471 秒，无法独立量化节省的耗时。Setup PID 302 至窗口结束存活，无 watchdog。
- 策略读取 691.41 MiB/s，LBA 1 一次 UFSERR 0x60102。KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND 为零，无 NOSPACE。ADB 第 335 秒恢复，Android A 第 350 秒就绪，Enforcing，boot_b 回读一致。Data 13 个检查点，事务号 4871 → 5023，全局偏好变化，另四份一致，四份偏好均可解析。

### F46bk 服务执行阶段与背光切换实测

60947e1，K70U-F46bk/boot.lab.bin，24B156、e759131、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 IOHIDFamily 共 264 个绑定。签名 SHA-256 为 bf277490b9b7a61ab6b61b4382112c3f1817768093047305d3acc9a10cd21adb。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、--lab-compute、--lab-gpu-hold、--lab-keys、--lab-ssh、--lab-backlight。ring=0。

- SSHLOAD 第 2 步复用 6 个文件，第 3–5 步三个联合挂载均返回 0（stage=5）。12 次启动重试（PID 96..381）全部命中 `SSHIMAGE step=2 error=1` 和 `SSHSTART step=3 error=1`，即 `xpcproxy` 已找到 Dropbear，但在 `exec_check_permissions` 返回 `EPERM`（`SSHEXIT=0`）。对照固定上游 `profiles/os/ipados-27.0.1-24A446/patches/xnu-12377/ios-auth-compat-addon-mount.patch`，`0043` 只挂载了 `shbin`、`daemons` 和 `xpc`，尚未把 `/private/var/ngpu/bin` 联合挂载到 `/usr/libexec`，下一步将按该标准系统路径修复并复核权限与签名策略（保持现有认证与信任策略不变）。
- DSILIGHT 三次预设（1500 → 512 → 1500）均返回 `result=3`、`intsta=0x800a5014`：拉低 `DSI_START=0` 后 `INTSTA[31]` 在 20 ms（260000 ticks）内未清零，已按保护逻辑在发送 DCS `0x51` 前中止，未改变实际亮度；画面继续正常提交。
- KEYHID 第 3 步 result=1、第 4 步 result=15、第 5 步 result=1 detail=6939（MT6363 使能前后均为 0x1b）。KEYSCAN 1..6000（每千次采样）均为 `mux=1`、`volume_state=1`（KPCOL0 松开）。未做真人按键。触控 FTHID result=15，未实触。
- 窗口自 102.499692 秒起持续 120.040594 秒，CRC 正确（`pmsg46bk.raw` 324,348 字节），ACTIVE 12 次、最大间隔 11.021136 秒，无 NOSPACE。**严格 SMP 检查未通过**：CPU7 最后两次 timer 均停在 98552，同期 SGI 增 12（112495），定时器未屏蔽且 `remaining_ticks=2143717151`（远未到期，不能判定停核）。
- G720 CSF 3.6（version=0x3060000）握手通过，extract=168，写回 `0x4b37305543534631`，sync=1，GPUEB 引用保留至复位。显示 `PANEL ink=51849 readback=51849 pulse=5`，MCOMMIT 49 次非黑采样（1..128 帧），47 个连续间隔中位数 **124.570 ms**，48→128 帧（80 个间隔）合计 11.172294 秒（均值 139.654 ms），无 MREAD，USB 最终帧号 211，ECM 截屏 2 次（in=22 out=35 drops=0 bad=0，两张预览均正常显示简体/繁体“向上轻扫以打开”）。Setup PID 302 自窗口 55.549759 秒存活至结束，无 watchdog。
- 唯一 UFSERR 为早期 GPT LBA 1 的 `0x60102`（已恢复）。K70PAN、K70DAT、KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND 均为零。VARSTORE 重开（read_blocks=51230、written_blocks=62262）。Android A 回退后确认 `boot_b` 回读匹配，Data 13 个有效检查点，事务号 5023 → 5204，`.GlobalPreferences.plist` 变化，其余四份基线文件一致。

### F46bl 第四个联合挂载与启动约束

e94c9f6，K70U-F46bl/boot.lab.bin，24B156、e759131。沿用 F46bk 的八核、2560 MiB 窗口、--lab-dram-12g、G4 x2、2 GiB 持久 Data、计时 120 秒、--lab-compute、--lab-gpu-hold、--lab-keys、--lab-backlight、--lab-ssh。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 共 264 个绑定。签名镜像 SHA-256 为 8da1a63807c651b0c07713aa22f38937c611d4fc82125f5ad78233f1bb65abd9。仅刷 boot_b。

- 重新打包后仅任务、合并缓存及其签名有变化，733 个原任务、服务端、shell 和授权公钥不变，旧路径包被校验器拒绝。SSHLOAD 第 2 步写入 3 项，第 3–6 步均为 error=0、stage=5。/usr/libexec 的两项可见性检查通过。12 次 SSHIMAGE 均为 step=4、error=0，随后 SSHSTART step=4、error=1，SSHEXIT 全为 status=9，原因 0x300000004。按固定 XNU bsd/sys/reason.h 解码为 OS_REASON_CODESIGNING / CODESIGNING_EXIT_REASON_LAUNCH_CONSTRAINT_VIOLATION。原 exec_check_permissions 阶段已通过。第 101、121、149、179、195 秒 USB 连接均收到 RST。服务日志为空，未见 PID 文件或主机密钥。未登录。保留约束校验，下一轮检查 process_signature 的输入与返回。
- 首次窗口从 87.957469 秒起持续 120.042761 秒，CRC 正确。保留记录 ACTIVE 13 次，最大间隔 10.126152 秒。ACM 仅收到 12 次，单看实时流会误报 20.100 秒间隔。严格八核 29 组通过。CPU7 最后两次 timer 115678 → 118898，SGI 135805 → 136209，最后剩余 6754224 ticks。MEMORY 最大 2617245696 字节（2496 MiB）。CSF 3.6 握手、extract=168、写回 0x4b37305543534631、sync=1。
- 首帧 150.974073 秒，49 次非黑采样，前 48 帧的 47 个连续间隔中位数 134.926 ms。USB 最终帧号 207，ECM 截屏两次，无坏包、丢包。Setup PID 323 活到窗口结束，无 watchdog。KEYHID 第 4 步 result=15，第 5 步 detail=6939。KEYSCAN 至 6000 均松开，无 KEYSEND，未验证实体按键。DSILIGHT 三次均为 3、0x800a5014，未发 DCS。
- 早期 LBA 1 有一次 UFSERR 0x60102。K70PAN、K70DAT、KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND 均为零，无 NOSPACE。335 秒恢复 ADB，350 秒 Android A 就绪，Enforcing，boot_b 回读一致。Data 的 13 个有效检查点中最新事务号 5204 → 5350。全局偏好对象和内容变化，其他四项一致，四份偏好可解析。

#### F46bl 内存交接复核

用 `python scripts/entry/check_memory_window.py PMSG` 读取同一份保留记录。要求单次启动、结尾 CRC、一次实测 EFISPAN、相符的 EFIHOLE、从 call=1 开始的 MEMORY 及一致的上限。F46bl 的 156 组样本均为 2496 MiB。用 `python scripts/entry/test_memory_window.py` 覆盖错误 CRC、混合启动、错位、丢失或重复空洞及中途变化的上限。

- e759131 的 `Platforms/Xiaomi/rothkoPkg/DarwinBoot-window.patch` 高窗口分支检查 floor=0x16c000000、size=0xa0000000、3 项排除容量和关闭自动选择。`Drivers/RothkoRamDiskDxe/RothkoWindow.h` 给出的两段为 [0x16c000000,0x1be000000) 和 [0x1c2000000,0x220000000)。实测 [0x16d004000,0x20d004000) 跨过 64 MiB DRAMC 保留区。修改 dram-size 不会扩大这两段。
- 候选跨度 2816 MiB 在相同基址时止于 0x21d004000。若仍只有该空洞，净上限为 2752 MiB。这是地址计算，尚无固件分配证据。需要在独立 Silicium 仓库复核 FDT、GCD、最终 EFI 内存图与基址变化，配套更新打包器的固件版本和尺寸检查，再做实机回读。本轮保留 e759131 和原窗口。

#### NativeMetal 接入前的源码核对

固定 UniXNU 988d8aff 的 `drivers/NativeMetal` 指向 [100be55d](https://github.com/UniXNU/NativeMetal/tree/100be55dc19f8387753a0dee00e3eee9fc9fedf5)。这里只核对源码，未在手机上运行 Metal。

| 位置 | 耦合点 | G720 需要保留或拆分的部分 |
| --- | --- | --- |
| [air_to_nir.cpp](https://github.com/UniXNU/NativeMetal/blob/100be55dc19f8387753a0dee00e3eee9fc9fedf5/cpp/air-to-nir/src/air_to_nir.cpp#L491) | AirToNirLowerer 接收 ir3_compiler。第 514、11536 行用 ir3_get_compiler_options 构建 NIR。 | 复用 AIR 解析。将目标编译选项作为输入，检查资源和系统值的转换，给 Mesa Valhall 提供独立编译入口。 |
| [air_to_nir_cabi.cpp](https://github.com/UniXNU/NativeMetal/blob/100be55dc19f8387753a0dee00e3eee9fc9fedf5/cpp/air-to-nir/src/air_to_nir_cabi.cpp#L254) | C 接口创建 IR3 上下文，公开接口包含 compile_air_entry_to_ir3。 | 在 NIR 阶段分流，分别处理着色器元数据、描述符和目标代码。 |
| [native-metal-v2-ffi](https://github.com/UniXNU/NativeMetal/blob/100be55dc19f8387753a0dee00e3eee9fc9fedf5/rust/native-metal-v2-ffi/src/lib.rs#L99) | Rust 入口实例化 XnuAdrenoBackend 和 IoKitAdrenoTransport，采用 A740、PM4 和 GMEM 参数。metal-plan 有 GMEM 和 UBWC 假设。 | 保留 Metal 对象和命令语义。为 G720 单独选择资源布局、CSF 提交和完成通知。不能只替换传输层。 |

验收顺序为固定离屏目标、完成栅栏与回读、可重复的电源退出，最后才接 IOSurface 与 DSI。回读要覆盖每行像素和边界保护区，并独立检查队列完成。现有 `CsfCompute.h` 只写一个 64 位常量，另由 CSF 写 sync。两者通过仍缺少图像证据。F46bc 的 runtime idle 曾造成 USB 中断，继续保留 --lab-gpu-hold。

### F46bm 低日志配置与签名阶段实测

546f4e6，K70U-F46bm/boot.lab.bin，24B156、e759131，签名 SHA-256 为 2a26abe6023061c3d0e546dd9bd05b0ac2893152baa2c9c6041c07dd919c4490。仅刷 boot_b。沿用 F46bl 选项，新增 --lab-low-log，单独输出目录全量构建。18 份 IIG 一致，严格预链接 0 未解析、0 存根，264 个绑定与基线相同。启用 ROTHKO_24B156、ROTHKO_N12，未定义 ROTHKO_CACHE_TRACE。0033 的 RT 覆盖收窄至 N12 两个扫描缓冲区。

- SSHLOAD 复用 6 文件，3–6 步均 error=0、stage=5。按 `python scripts/entry/window_summary.py PMSG` 统计，12 次 SSHIMAGE step=4 成功，SSHPOL 均为 mac_error=0、csflags=0x22022301，SSHSTART step=5 均在 process_signature 返回 EPERM，退出状态 9、namespace=3、reason32=4（启动约束违反）。101、121、149、179、195 秒 TCP 均被重置，日志为空，无 PID 和主机密钥。owner 模块登记 CDHash 与满足 platform 启动约束是两项独立条件。目前缺少满足原约束的服务签名或部署流程。保持公钥认证和原有校验，未启用跳过约束的参数。SSH 未登录。
- 单起点、CRC 正确、尾随 0，保留记录由 F46bl 的 326509 字节降至 87944 字节（减 73.1%）。87.909614 秒进入窗口，持续 120.037943 秒。ACTIVE 12 次，最大间隔 10.709906 秒，严格八核 29 组通过。CPU7 末段 timer 增 2099、SGI 增 42，剩余 2140153026 ticks。仅保留首个 MEMORY，2496 MiB，580121 页可用。LVTS 使用同机 Android 系数，171–183 秒四组各四个有效读数，34.069–39.226 °C。F46bl 同时段只有前三组有效（33.297–37.067 °C）。没有持续负载温控结论。
- CSF 3.6、extract=168、写回 0x4b37305543534631、sync=1，GPUEB 保持到复位。PANEL 51849/51849、pulse=5。首帧 147.500702 秒，49 次非黑采样，47 个连续间隔中位数 130.953 ms，48→128 帧共 10.000497 秒。USB 末帧 211，ECM in=22 out=34 drops=0 bad=0。第 11、42 帧预览可见状态栏、信息按钮和底部指示条，未见滑动提示文字。Setup PID 327 末次 LIVE 在窗口第 120 秒，低日志没有启动时间和线程明细。
- KEYHID 第 4 步 result=15、第 5 步 detail=6939，KEYSCAN 至 6000 均松开，未捕获 KEYSEND。FTHID result=15，无触控报告。DSILIGHT 1500、512、1500 仍为 3、0x800a5014，未发 DCS。两次 DSIEND 均为 650004 ticks。启动判定和 submit 各有独立的 650000 ticks（50 ms）上限。后者每 64 次读忙位检查时间，另有 250000 次轮询上限，pulse=5 不证明完成。
- G4GOOD，策略读取 693.41 MiB/s。唯一 UFSERR 是早期 LBA 1 的 0x60102。无 K70PAN、K70DAT、KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND 或 NOSPACE 记录。低日志关闭的事件不能据此排除。335 秒恢复 ADB，350 秒 Android A 就绪，Enforcing，boot_b 回读一致。2 GiB Data 重开，13 个有效检查点，最新事务号 5350 → 5552。全局偏好对象及内容变化，SpringBoard 偏好对象变化但字节不变，其他三项一致，四份偏好可解析。

后续 cace4bd 在主机上验证了 MT6989 空闲轮询预算。只将发亮度命令前的等待延至 100 ms，持续忙时仍禁止发送。命令完成等待保留 20 ms。测试包含 40 ms 后空闲、持续忙、时钟停滞以及 submit 的两个上限。F46bm 使用此前的 20 ms 空闲预算。

### F46bn 2816 MiB 窗口、逐核 PAC 与背光等待

移植源码 393710b，独立 [Silicium-Rothko ae66897](https://github.com/ikun514/Silicium-Rothko/commit/ae66897fc2531581caa671db7d973da1ab6ddb12)，DarwinBoot e27fa7b。RELEASE FD 为 2097152 字节，SHA-256 为 d7ae20b0683cc13f92cec0e731ef3b622e6e8c72552a7d0e806f70ae977e050b。K70U-F46bn/boot.lab.bin 签名镜像 SHA-256 为 e75edcecefd58eb6657b7639437aa2eb9715e1280d0f50a36ad412a3fd41d3f2。仅刷 boot_b。沿用 F46bm 的 24B156、低日志、8 核、120 秒、G4 x2、2 GiB 持久 Data 和各外设选项，改用 --window-mib 2816 并加 --lab-core-sample。18 份 IIG 一致，严格预链接 0 未解析、0 存根，264 个绑定相符。回读镜像中的固件摘要、/chosen、空排除表、空报告和启动参数均通过。主机检查另拒绝了错配窗口、错误 FD 摘要、截断载荷和错误核数。

- **XNU 上限从 2496 增至 2752 MiB**。用 `python scripts/entry/check_memory_window.py PMSG --window-mib 2816` 核对。EFISPAN 为 [0x16d004000,0x21d004000)，唯一 EFIHOLE 仍是 [0x1be000000,0x1c2000000)。MEMORY call=1 报告 max_bytes=2885681152、available_pages=644219。相同配置下首次可用页数比 F46bm 多 64098 页。窗口末端距离两段已发布内存上界 0x220000000 还有 48 MiB 减 16 KiB。要继续扩大，需先核对其他 GCD 区间、实际保留表和 DMA 使用情况。未测试全部内存压力。
- 单次启动，88404 字节，CRC 正确、尾随 0。窗口从 87.961795 秒持续 120.036994 秒。保留记录有 13 次 ACTIVE，最大间隔 10.265479 秒。ACM 仅收到 11 次，丢失第 9 和第 13 次。严格八核 29 组通过，CPU7 末段 timer 增 995、SGI 增 116，剩余 26564217 ticks。
- `python scripts/entry/check_smp.py PMSG --cpus 8 --core-sample` 通过。每核一次真实 IPI，PACIA 后固定值变化、AUTIA 后恢复。只验证这一次指令往返。PMUVer=7，周期计数已开启、无分频、计入 EL1，计时基准为 13 MHz。下表是各核独立短循环的估计值，采样窗口约 6.5–12.2 微秒。不能推断持续频率或最高频点。171–184 秒读取四组 LVTS，用本机校准系数得到 16 个有效样本，32.539–38.961 °C。未改电压、频点或温控策略。

| CPU | CNTVCT 增量 | PMCCNTR 增量 | 估计 MHz |
| --- | ---: | ---: | ---: |
| 0 | 107 | 8272 | 1005.01 |
| 1 | 115 | 8272 | 935.10 |
| 2 | 115 | 8282 | 936.23 |
| 3 | 116 | 8283 | 928.27 |
| 4 | 156 | 8264 | 688.67 |
| 5 | 159 | 8318 | 680.09 |
| 6 | 153 | 8253 | 701.24 |
| 7 | 84 | 8264 | 1278.95 |

- **背光未生效**。1500 → 512 → 1500 三次 setLight 耗时 100.044、100.036、100.041 ms，均为 result=3、INTSTA=0x800a5014，未发送 DCS 0x51。两次 DSIEND 为 650004 和 650001 ticks。单纯把空闲等待从 20 延长到 100 ms 无效。核对 MT6989 的 mtk_dsi.c，mipi_dsi_dcs_write_gce 在命令模式先保持显示电源并等待空闲，再写队列和执行条件式 PHY 复位。当前在等空闲这一步就中止。后续先确认电源保持、前一帧结束和命令状态机的先后关系。没有忽略 BUSY 或复位 PHY。
- PANEL 51849/51849、pulse=5，首帧 142.785915 秒。49 次非黑采样，47 个连续间隔中位数 133.326 ms，48→128 帧共 11.362303 秒。USB 末帧 211，ECM in=22 out=35 drops=0 bad=0，截屏第 19、110、204 帧，第 110 帧可见日文滑动提示。Setup PID 321 在窗口第 120 秒仍存活。KEYHID 第 4 步 result=15，第 5 步 detail=6939。KEYSCAN 至 7000 均松开，无 KEYSEND，FTHID result=15，无触控报告。CSF 3.6 握手、extract=168、写回 0x4b37305543534631、sync=1，GPUEB 保持至复位。仍为 CPU 合成。
- SSHLOAD 复用文件，四个联合挂载成功。12 次 SSHPOL 均为 mac_error=0、csflags=0x22022301，SSHSTART step=5 返回 EPERM，SSHEXIT 均为启动约束违反。101、121、150、176、196 秒连接均被重置。日志为空，无 PID 文件或主机密钥。未对启动约束增加例外，未登录。
- G4GOOD，策略读取 685.31 MiB/s，LBA 1 一次 UFSERR 0x60102。无 K70PAN、K70DAT、KSTATE、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、UTPEND 或 NOSPACE 记录。ADB 335 秒恢复，Android A 350 秒就绪，Enforcing，boot_b 回读一致。Data 重开，13 个有效检查点，最新事务号 5552 → 5760。全局偏好对象和内容变化，其他四项一致，四份偏好均可解析。

### F46bp 窄范围 CDHash 放行与 Dropbear 首启

a9b684b，K70U-F46bp/boot.lab.bin，24B156、ae66897（2816 MiB 窗口 / 2752 MiB 净上限）、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 共 264 个绑定，trust cache 3 → 4 模块（3 个 hash）。签名 SHA-256 为 9f8e2fe997a7afeced7456c91281f9690de231ce747f0cf87729b5b0fccc22fe。仅刷 boot_b。八核、G4 x2、2 GiB 持久 Data、低日志、--lab-compute、--lab-gpu-hold、--lab-keys、--lab-backlight、--lab-core-sample、--lab-ssh。

- `0046-usb-ssh-constraint.patch` 仅在 `--lab-ssh` 构建下编译，保持 `no-lc` 关闭、代码签名与 trust-cache 校验不变；仅当 `CS_VALID`、可执行文件路径匹配（`/usr/libexec/dropbear` 或 `/bin/sh` 及其底层 `/private/var/ngpu/...` 路径）且 20 字节 CDHash 与编译期从已校验 `NGPUADD2` 提取的哈希完全一致时放行。SSH 保留仅公钥认证、`-w` 禁 root 与 `mobile`（uid 501）。
- SSHLOAD 第 2–6 步全部成功，PID 96 记录 `SSHIMAGE step=4 error=0`、`SSHPOL mac_error=0 csflags=0x22022301`、`SSHLCOK pid=96 slot=1`、`SSHSTART step=6 error=0`。Dropbear 首次成功运行并监听 USB 端口 2222，在持久 Data 生成并保存 Ed25519 主机密钥，完成 SSH 密钥交换（6 个子进程均 `status=0`）。
- 公钥认证阶段失败：离线读取 `sdc93` 上 Dropbear `server.log` 确认报错 `/private/var must be owned by user or root, and not writable by group or others`。检查 APFS inode 发现 `/private/var`（Data 卷根目录）属主为 Linux `mkapfs` 构建时的 `1001:1002`，而 `/ngpu`、`/ngpu/auth`、`/ngpu/auth/authorized_keys` 均为 `0:0`，`/db/rothko-ssh/keys` 与 `ed25519` 为 `501:501`。
- 窗口 120.032586 秒，CRC 正确（`pmsg46bp.raw` 86,147 字节），严格八核 29 组通过，`ACTIVE=12`（max_gap 11.525794 秒），`MCOMMIT` 47 个连续间隔中位数 129.239 ms，ECM in=97 out=184 drops=0 bad=0，无 NOSPACE/KSTATE/APPFAULT/VMERR。Android A 350 秒就绪，Enforcing，`boot_b` 完整回读一致，Data 13 个检查点，事务号 5760 → 5906。

### F46bq / F46bq-r2 `/private/var` 属主修复与 USB SSH 实机登录打通

df5c7f6，K70U-F46bq/boot.lab.bin，24B156、ae66897、--lab-dram-12g。18 份 IIG 一致，严格预链接 0 未解析、0 存根，214 + 50 共 264 个绑定，trust cache 3 → 4 模块（3 个 hash）。签名 SHA-256 为 ad4c80db4c0e5e56483edfe089ac969b3b58754871c4d306ce5d96b6b120632f。仅刷 boot_b。

- `0047-var-root-owner.patch` 在挂载已核验的 Data 卷后，仅当 `/private/var` 属于该卷且属主非 `0:0` 时将其修正为 `0:0`（不改权限位、不放宽 Dropbear 校验）。首轮 **F46bq** 实证 `SSHLOAD step=7 error=0 detail=1001`，重启后 `sdc93` 根目录确认持久化为 `owner=0 group=0 mode=0o40755`，`server.log` 不再出现属主告警。首轮宿主测试脚本误调用 `k.fingerprint.hex()`（Paramiko `fingerprint` 为 `str`），未发起公钥认证；窗口 120.035101 秒、CRC 正确、严格八核 29 组通过，`MCOMMIT` 47 个连续间隔中位数 **114.198 ms**，ECM in=73 out=162 drops=0 bad=0。
- **F46bq-r2**（复用同一 `boot_b`，未重编未重刷，仅修复宿主测试脚本）：启动后 **97.6 秒** 一次通过 Ed25519 主机密钥验证与 `mobile` 公钥登录，通过 `/bin/sh`（`mksh`）执行命令返回 **`EXIT=0`、`stderr` 为空**。实测输出确认 `user=mobile home=/var/mobile shell=/bin/sh pwd=/private/var/mobile`，`/dev/disk7s1`（`2.0Gi`，已用 `1.1Gi`，可用 `936Mi`）及全部 4 个只读联合挂载（`/bin`、`/usr/libexec`、`/System/Library/LaunchDaemons`、`/System/Library/xpc`）均正常可见，`/bin/df -h` 与 `/bin/ps` 正常执行。保留日志同时捕获 `SSHLCOK pid=96 slot=1`（`dropbear`）与 `SSHLCOK pid=175 slot=2`（`/bin/sh`），`SSHEXIT status=0`。
- F46bq-r2 窗口 120.039144 秒，CRC 正确（`pmsg46bq-r2.raw` 85,983 字节），严格八核 29 组通过，`ACTIVE=13`（max_gap 10.116991 秒），`MCOMMIT` 47 个连续间隔中位数 133.070 ms，Setup PID 306 存活至窗口结束，ECM in=38 out=61 drops=0 bad=0，K70PAN/K70DAT/KSTATE/APPFAULT/APPTRAP/VMERR/VRERR/BIOERR/UTPEND 均为零，无 NOSPACE。唯一 UFSERR 为早期 GPT LBA 1 的 `0x60102`（已恢复）。Android A 350 秒就绪，Enforcing，`boot_b` 完整回读一致，Data 12 个有效检查点，事务号 5906 → 6260。云机 `k70u-f46a-1229` 已确认 `TERMINATED`，磁盘保留。

### F46br 高地址扩容的交接约束

目标为 24B156，复用 F46bq 的内核、持久 Data 和 SSH 参数。固件 [aa80428](https://github.com/ikun514/Silicium-Rothko/commit/aa8042806275d5f56a20b8f8fdca2e15c1392d36) 配合 6208 MiB 窗口。以下为上机前检查。

- Android A 实机 FDT 的 DRAM 为 [0x40000000,0x340000000)，reserve map 为空。小端 mblock_info 长 22552 字节，31 个空闲段，序号 28、29 分别为 [0xfffff000,0x1bfffe000) 和 [0x1c0000000,0x33d600000)。与 /proc/iomem 取交集后，第一段只取 0x16c000000 以上，避开低端的内核、CMA 和设备保留。第二段到 0x2f4000000 为止，低于高端首个嵌套保留 0x32d310000。四个动态池的 alloc-ranges 均结束于 0x140000000 或以下。
- 发布前同时检查两段 mblock 空闲覆盖、rank、静态 reg、动态 alloc-ranges 和 GCD NonExistent。只在高窗口路径按 WB 映射并发布。DarwinBoot e27fa7b 每次 DescribeWindow 都复核排除表，只接受 [0x1be000000,0x1c2000000) 一个空洞。保留原低地址 UEFI 表。F44 实际使用的 RothkoUfsEngine 检查 36 位 DMA 和 DRAMC 边界，独立 NativeMtkUfs 的旧容量常量未用于此路径。
- 主机通过 test_memory_window.py 五项检查，包括超过 32 位的长度、截断和错误排除表。旧 F46bq-r2 回放仍为 2752 MiB。实机需以 check_memory_window.py PMSG --window-mib 6208、严格八核检查和 Data 复开为准。

F46br 实机首轮使用 5fb62dc 打包、df5c7f6 的预链接内核，K70U-F46br/boot.lab.bin SHA-256 为 35240464d4f67d80fc3d26220af3a74f1e92b58a1921b48f12465b29845c143a。RELEASE FD 2097152 字节，SHA-256 为 b300948244d3079014783775ca8298632dbb80b6fb98e0c831bb98318be0cd14。AVB 和 check_window_image.py 通过，已核对 B 原镜像、父链、init_boot_b 和 A 可恢复状态，仅刷 boot_b。首次观察期内没有出现 ECM，不能据此确认分配成功或判定具体故障。构建机已停机留盘。

### F46bs 缩小单段映射并标记固件阶段

[13bc5be](https://github.com/ikun514/Silicium-Rothko/commit/13bc5becdfd126116e6c8b503259f4237c560ade) 把第二段顶端收至 0x274000000，单段小于 4 GiB。窗口 4160 MiB、预期净值恰好 2^32 字节。保留 F46br 的排除校验。增加 W 阶段记录，P/M/F/1/2/G/A/D/E/X 分别定位发布入口、mblock、FDT、两段映射入口、发布完成、头部分配、排除验证、EBS 完成和入口跳转前。沿用已有 pmsg，仅在有效、未回绕、前缀不超过 4 KiB 且没有 F44 起点时追加，避免破坏上次 CRC。六项主机测试通过。

### N12 送帧和背光探针

F46bn 物理入口、交接、提交后和晚期的 DBG6/7 均为 0x01000008 / 1，DSI_START=1，INTSTA=0x800a5014，DISP1 互斥器 enable=0。按 [MT6989 mtk_dsi.c](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/gpu/drm/mediatek/mediatek_v2/mtk_dsi.c) 的命令状态解码，0x8 是 type-1 等待 RDMA 数据，等待 TE 为 0x800。历史 FRAME_DONE 和 TE 标志不能给当前帧定时。RothkoDisplayDxe 每次先启用三个互斥器再发 START 0→1，末尾保留 1。是否每帧都重新进入等待数据状态仍待验证。

仅匹配原双层、命令头 0x002c3909、相同 INTSTA/DBG6 和 DISP1 互斥器已释放时，把送帧后对同一等待状态的观察缩到 16667 微秒，返回 5 仍为未证明完成。亮度实验在 START 置低后只补一次原有互斥器触发，用 DSIDRAIN 记录是否执行。等待 100 ms 上限不变，必须 BUSY 下降、寄存器与队列复核通过才允许 DCS。无 PHY、时钟或复位操作。主机 test_panel.cpp 覆盖等待数据、等待 TE、互斥器在用和延迟空闲，test_service_summary.py 八项通过。

### 移植记录复核和后续验收

porting.toml 同步 F46bn 八核各自的 PAC 往返、PMU 短采样、16 路 LVTS 和 F46bq-r2 的 Data、USB 登录证据。未改变 SSH 启动或认证策略。F46an 三域请求除以 26000 恰为 39、27、49，接近后续微秒级计数估计。Android A 的 mtk-cpufreq-hw 策略为 CPU 0–3、4–6、7，最高表项分别为 2000、2850、3400 MHz。现有 F44 构建未启用 InputProbe 的旧固定请求。对照 [MT6989 cpufreq](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/cpufreq/mediatek-cpufreq-hw_main.c) 和 [FDVFS](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/cpufreq/mediatek-cpufreq-hw_fdvfs.c)，须区分索引、kHz 和逐核 26 MHz 票值。只看 LUT 首项或请求回读都不能判定实际工作点。

后续保持 24B156，先用 CSF 固定小图逐行核验，再将提交、完成栅栏、缓存清理和电源引用分开验证。NativeMetal AIR → NIR 前端先对齐常量和资源布局，再接 Mesa Valhall 指令及 CSF 队列，最后做 IOSurface 格式、行距、所有权、同步与 CPU 回退。人工验收集中在画面实际刷新与调光、音量键和电源键单次按下/松开、屏幕轻扫与触点坐标。USB 截屏只能证明提交的源图像。

### F46br 返回与 CPU4–6 受限试验设计

F46br 第 557 秒 ADB 恢复，第 573 秒 Android A Enforcing 就绪，boot_b 全部回读一致。pmsg 96 字节，F44 起点数 0，无 EFISPAN，不能计入有效扩容。Data 的 marker、NXSB、UUID 通过，12 个有效检查点，xid 仍为 6260，五项对象和内容一致。再次从 Android A 读取有效 FDT，确认 fdvfs 三段资源和所有静态、动态保留范围。

增加 --lab-cpu-step，仅用于此机的 120 秒核心采样路径。CPU4–6 的 PERF_STATE 须为 702000 kHz，硬件状态 3，LUT 包含 1200 MHz，CSRAM scaling 与 FDVFS 支持均开启，三票原值均为 27 才请求 47 个 26 MHz 单位。保持 CCI、电源、使能、PLL、电压及温控配置不变。每 250 ms 读取 16 路 MCU LVTS，连续 9 次有效并确认有更新才允许试验。本机四组 golden 均为 61、系数上界 224000，使用保守原始值范围 15000–18000。采样异常、两秒全组不变、票值被其他方更改或工作线程第 155 秒退出投票，只恢复仍等于试验值的票。

CPUVOTE mode 的位 0 和 1 分别代表频率模式、FDVFS 魔数，vote4 只报告有限范围内的 CPU4 票。phase 0 等待，1 已请求，2 模式不满足，3 域不匹配，4 温度样本不符，5 数据不变，6 LUT 或旧请求不匹配，7 初始票不匹配，8 外部变化，9 结束。主机 test_cpu_step.cpp 覆盖 12 条路径。实际频率看独立 CORECHECK 采样。

### F46bs 实机返回和两次固件增量构建复盘

F46bs 的 RELEASE FD SHA-256 为 87fa29f3fcf756f0fb4d19ba30fa5287371902477376657fa3b91d1b6466f0bf，boot.lab.bin 为 e58f8ec4230be224f912f061bfb425d0bfac292301d95f89f3bf77dab8348e0f。556 秒 ADB、574 秒 Android A Enforcing，boot_b 全量一致。pmsg 96 字节，无 W 或 F44。Data 12 个有效检查点，xid 6260，五项未变。

解包对照发现 F46br 和 F46bs 的 RothkoRamDiskDxe FFS 文件均与 ae66897 的版本完全相同，缺少 mblock_info。前者仍只发布到 0x220000000，后者的协议号与已更新的 DarwinBoot 不同，LocateProtocol 位于 W:P 前。这两次都不能用于推断 XNU 容量上限。构建时移开旧 RELEASE_CLANGDWARF 目录后重新生成。check_window_image.py 对这两档额外解开 LZMA，按各自 FFS GUID 查验两个驱动的协议号和特征串。历史 br、bs 均被拒绝，干净构建的 bu 通过。

### F46bt 离屏逐行校验与 DSI 首次完成

仅刷 boot_b，移植源 4a79dce，FD ae66897，K70U-F46bt/boot.lab.bin SHA-256 为 5e1ae96bc6b6ea4ce491115e0a8ee59b2a723cf2b2e4910281832004dfe0ac99。保留 24B156、原 USB SSH 与 GPU 电源引用。严格预链接、AVB、解包及板上父链检查通过。

- 2816 MiB 窗口扣除 64 MiB，实测 2752 MiB。CRC 正确，严格八核 29 组，120.043380 秒。八核 PAC 均通过。PMU 短样本按核为 949.81、1022.17、925.24、1022.17、692.44、687.83、706.53、1294.36 MHz。CPUVOTE mode=3，CPU4 票 27 → 47 → 27，phase=4 表示至少一个原始采样越界或无效，不能确定是哪一路或是否过热。后续三组实时读数中有效温度 36.346–42.618 °C。没有持续提频证据。
- check_offscreen.py 以 CRC、队列终止、extract=2480、独立 sync=1 和行保护掩码 4095 验证 G720 输出。逐行对照 16×12 BGRA8 全部 192 像素和 24 个保护值通过。PNG 从回读值导出。当前是固定计算任务，未接 IOSurface。
- N12 继承的 START=1、DBG6 低位 8 与互斥器已释放同时出现。首次 START=0 后仅补互斥器，DSIDRAIN armed=1，DBG6 低位转 1，BUSY 消失。DCS 0x51 按 1500、512、1500 顺序均获得新的 CMD_DONE，INTSTA=0x000b5016，耗时 6.108、0.095、0.088 ms。后两次无需补触发，恢复后的提交均为状态 3，约 6.015 ms。等待 RDMA 的旧命令是先前超时的直接线索。实际亮度仍需目视确认。
- 首次 MCOMMIT 在 143.023 秒，47 个连续间隔中位数 90.018 ms，混合了补触发前后的帧。Setup 存活至 120 秒。USB SSH exit=0，ECM 两次截屏、无丢包。早期 LBA 1 一次 UFSERR 0x60102，后续可读。335 秒 ADB，350 秒 A 就绪，Enforcing，boot_b 全量一致。Data marker、NXSB 和 UUID 通过，12 个有效检查点，xid 6260 → 6385。严格指纹比较报告 .GlobalPreferences.plist 对象与内容变化，其余四项一致。

### F46bv 试验条件

沿用 F46br 的 aa80428 与 6208 MiB 参数，干净重建，并在本地逐模块检查。F46bt 和 bu 的 USB 采样都曾看到 LVTS 第 0 组四路 VALID 同时消失而低 16 位仍在区间内。只对这种原始计数正常但 VALID 暂缺的情况限时重读，整轮预算 2 ms，每路最多 256 次。越界不重试，仍须全组有效且有更新。VOTELVT 报告工作线程相对毫秒、累计进入重读的次数和最近失败样本（高位为通道号加一，低 17 位为原值）。投票上限及退出条件不变。

仅首次实时提交、无亮度请求且完全匹配旧等待状态时，在 START 置低后使能原有互斥器，最多观察一个 60 Hz 周期，再走原提交路径。DSIDRAIN level=0 表示无 DCS。主机通过 15 条 CPU 路径、首次送帧的延迟空闲、超时、TE 等待和互斥器占用检查。

### F46bu 4 GiB 实机通过

固件 13bc5be 干净重建，FD SHA-256 为 ffe2c3dc5a8d2a85459e939819025529fe822ffb464684a3a968f2b03e9b5972。使用 F46bt 的 4a79dce 内核与 SSH 配置，仅刷 boot_b，K70U-F46bu/boot.lab.bin SHA-256 为 5be3ae76ae4aee3a1e0f62d169421d457238de6b4774b016551bfe8784ba1afd。云机构建后已停机留盘。

- W 阶段依次 P M F 1 2 G A D D E X。check_memory_window.py PMSG --window-mib 4160 通过，实测 [0x16d004000,0x271004000)，仅排除 [0x1be000000,0x1c2000000)，XNU 首次 max_bytes=4294967296，available_pages=982916。未做全容量压力测试。
- 120.033254 秒，CRC、八核各 29 组和逐核 PAC 通过。CPU4 的票值仍因 phase=4 回退，八核短样本 1004.77、958.29、1003.07、966.92、674.94、675.18、687.92、1277.71 MHz。LVTS 六轮 96 个读数中 84 个有效，32.373–43.981 °C。第一次提交 133.879 秒，前三帧全黑，第 4 帧 140.832 秒首次非黑。47 个连续间隔中位数 83.966 ms。仅取相邻提交均为状态 3 的 22 个间隔，中位数 77.2105 ms。三次 DCS 均完成，6.131、0.091、0.094 ms。
- G720 192 像素和 24 个保护值再次通过，sync=1，逐行回读导出的图与 F46bt 一致。SSH 登录退出码 0，ECM 两次截屏，无丢包，Setup 存活到 120 秒。早期 LBA 1 一次 0x60102，未见后续存储或应用错误。335 秒 ADB，350 秒 A 就绪，Enforcing，boot_b 回读一致。Data marker、NXSB、UUID 和偏好解析通过，13 个有效检查点，xid 6385 → 6535。严格指纹比较仍只有 .GlobalPreferences.plist 对象及内容变化。

### F46bw 逐通道 LVTS 新鲜度与 GPU 停机前观测

[厂商实现](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/thermal/mediatek/soc_temp_lvts.c#L145-L177) 读取 MSR 的[低 16 位](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/thermal/mediatek/soc_temp_lvts.h)，零值无效。实验仍要求连续九轮全通道有效才能投票，每次读数都检查原始值 15000–18000。运行中若转换后 VALID 暂时消失，仅允许同一通道最后一次有效读数距今不足一秒，每路有效计数须在两秒内变化。任意通道超限就撤回自己的票。VOTERAW 给出累计原始计数范围和短暂等待转换的样本数。主机 18 条路径通过。

为区分 MCU 关闭、AS0 恢复、复位和 GPUEB 释放，新增 GRESET、GASEND、GQUIET 和 GREF 保留记录，仍保持两个引用。GREF 取共享区的电源与激活计数，阶段 48 代表保留。此前 F46bc 在命令 7 后没有得到回复，不能把本轮复位完成当成电源释放。

### F46bv 运行期观察与 F46bw 验收工具

移植源 c196677，aa80428 干净构建 RELEASE FD SHA-256 为 892b3764e5a3f8dd5cd0bf435ceb6e218272e95f09943e374be5310b3d9e4148，K70U-F46bv/boot.lab.bin 为 e9e7b67424aec481bd14b1363c9c8d80e773ea7910482f03413e2f0b5ce6fdc5。仅刷 boot_b。解包确认两个驱动、6208 MiB ADT 和八核。第 22.667 秒起 ring=2、armed=0，缺少有效日志签名，保留原保护行为。无法用本轮 USB 状态代替 MEMORY、CRC 和逐核采样。

- 第 28.695 秒 CPU4 的 PERF_STATE 为 1222000 kHz，第 64.773 秒恢复 702000 kHz。只能证明请求生效。SSH exit=0。WinUSB 截取第 3、147 帧，后续第 331 帧。1500 和 512 两档上一次命令的回读均为 result=5，INTSTA=0xb5016。第 200 秒 AS0 phase=7、pinned=0、faults=0，CSF 3.6 phase=7、flags=0xf，Setup 在第 112 秒仍有样本。
- F46ba、bb、bc 的旧日志重新按 MGS、MGV 配对，三次都停在 41。bb 和 bc 此前的步骤 43、44、45 依次为 0x100、0、1，步骤 20 为 0x3f。bd、bf 有相同的四项结果，随后进入 48，保留引用。依照 [gpufreq_v2.c](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_mt6989/blob/oneplus/mt6989_v_15.0.2_ace5_race/kernel/kernel_device_modules-6.1/drivers/gpu/mediatek/gpufreq/v2/gpufreq_v2.c)，启用 GPUEB 时 active_sleep 由固件处理。AP 路径中 DVM、时钟和电源操作的先后顺序无法证明固件内的停点。
- check_offscreen.py PMSG --power held 要求图像校验通过、复位中断 0x100、GPU 和 MMU 无待处理状态、AS0 和 MCU 复原，最后引用为 1/1。--power released 要求观察到 40、41、32、33、34 的状态和对应计数，验证 1/1 → 1/0 → 0/0。当前只有合成数据覆盖后者。window_summary.py 增加逐阶段投票、转换失败通道、首次排空和相邻非黑帧 pulse=3 的间隔。check_varstore.py --diting DITING --validate-plists 可独立解析设置字典，--compare 仍严格检查对象和内容，不豁免全局偏好变化。

F46bv 第 764 秒 ADB、第 779 秒 Android A Enforcing，boot_b 全量回读一致，仅有 console-ramoops，无 pmsg。Data 13 个有效检查点，xid 6535 → 6784，四份偏好可解析，仅全局偏好的对象及内容变化。

[2412052f](https://github.com/ikun514/Silicium-Rothko/commit/2412052fd5dd1071a0a4e4bad9ab04235b79f3ee) 新增固件主机测试，以真实 PublishBanks 验证完整发布顺序和 14 条拒绝路径。仅变更测试与说明。移植仓库新增 [Metal 对照任务](../scripts/entry/fixtures/rothko_gradient.metal) 与 960 字节逐行对照入口，见 [Linux 构建说明](linux-build.md#G720-离屏渐变与回读)。用 C++ 模拟线程号与向量类型，覆盖 16×16 超出有效区的分派，结果与 F46bu 实际回读和保护字一致。本机未用 Metal 编译器生成 AIR。

### F46bw 6 GiB、CPU4–6 提频与首帧排空

保持 24B156、8 核、G4 x2、2 GiB 持久 Data、USB SSH 和 GPU 引用保留。移植源 10f1e41，固件 aa80428，复用 F46bv 的干净 FD。18 份 IIG、严格预链接、AVB、FD、两驱动、ADT 和现场父链检查通过，仅刷 boot_b。K70U-F46bw/boot.lab.bin SHA-256 为 c48a46f8b8425fdb1bcb56bd4e84b7c1129953e7588e2b5b5a5ed33934477300。云机已停机留盘。

- check_memory_window.py PMSG --window-mib 6208 通过。EFISPAN [0x16d004000,0x2f1004000)，仅排除 [0x1be000000,0x1c2000000)。MEMORY call=1，max_bytes=6442450944，available_pages=1498522。实测上限 6144 MiB，未做全容量写入。日志环正常，复位 CRC 通过。八核 29 组，120.033670 秒，PAC 全部通过。
- FDVFS mode=3，工作线程第 5004 毫秒从 27 投到 47，第 108869 毫秒撤回，持续 103.865 秒。USB 第 28.855 至 127.969 秒十次请求回读均为 1222000 kHz。CPU0–7 短样本依次为 993.78、1032.00、1022.17、1032.00、1166.61、1247.41、1205.93、1277.71 MHz。CPU4–6 的低频与继承的 27 票请求一致，按厂商路径变更投票后实际周期计数升高。16 路实时采样共 243 个有效值、29 个暂缺，33.412–50.450 °C。退出信号为通道 3、VALID=1、原始计数 14999，确实越过实验下限 15000。第 140.747 秒恢复 702000 kHz。没有触碰电压和 PLL。
- DSIDRAIN level=0 首次排空后 DBG6=0x01000001，前三次全黑提交和后续采样均为 pulse=3。首提交 128.910 秒，首非黑 133.584 秒。47 个连续间隔中位数 74.453 ms，其中 44 个两端均非黑且观察到完整 BUSY 升降沿的间隔中位数 72.606 ms。ACM 只收到 44 条提交，统计口径不同。1500、512、1500 的 DCS 耗时 0.097、0.100、0.109 ms，随后三次提交 6.014、6.019、6.024 ms。亮度实际效果待目视确认。
- check_offscreen.py PMSG --power held 与主机候选对照均通过，192 像素、24 个保护值、sync=1，回读图与 bt、bu 一致。复位后 GPU_RAW=0x100，GPU_STATUS=MMU_RAW=0，AS0 配置 1、状态 0，MCU_STATUS=0，steps=63，AS0 已恢复，未固定分配。GREF 31、38、39、48，最终 power=active=1。命令 7 尚未恢复，不能认定已关电。
- USB SSH exit=0，ECM 两次截屏无坏包或丢包。Setup 存活至 120 秒，ACTIVE 12 次。LBA 1 一次已恢复的 0x60102，无后续存储或应用错误。335 秒 ADB，350 秒 Android A Enforcing，完整 boot_b 回读一致。Data marker、NXSB、UUID 和四份设置字典通过。13 个有效检查点，xid 6784 → 6936，严格比较仅全局偏好对象和内容变化。

### F46bx 高窗口与较低 CPU 工作点

再次只读核对 Android A 的 FDT、mblock 和 /proc/iomem。动态池的最高上界为 0x140000000，低端最后一项保留 [0x13d000000,0x140000000)，高端嵌套保留始于 0x32d310000。选择 [0x144000000,0x1be000000) 和 [0x1c2000000,0x32a000000)，保留两端余量，继续要求完整 mblock 覆盖、FDT 和 GCD 无冲突、最终单一 DRAMC 排除。[23052cf](https://github.com/ikun514/Silicium-Rothko/commit/23052cfd69f01968f11b223ed9d117e755cf2049) 使用独立协议标识，窗口 7744 MiB，目标净值 7680 MiB。打包、解包和运行期检查统一从 window_profiles.py 取参数。固件主机测试和 21 个入口脚本测试通过。

Android policy4 公开的频率表中有 1000 MHz。以 39 个 26 MHz 单位申请该档，保留原准入、热保护、退票和时限。F46bw 的 47 票在 103.865 秒后已触发热保护，本轮比较较低档能否持续到预定退出。因同时更换内存窗口，启动时间与提交间隔不能单独归因于频率。

### F46bx 7.5 GiB 实机通过与 39 票定时退出

移植源 fc24a5e，Silicium-Rothko 23052cf，DarwinBoot e27fa7b 加该版补丁。继续使用 iOS 27.2.1 / 24B156，八核、G4 x2、2 GiB 持久 Data、低日志、USB SSH、G720 固定离屏任务、GPU 引用保留，图形窗口 120 秒。18 份 IIG 一致，严格预链接 0 缺失、0 存根、264 个绑定。RELEASE FD SHA-256 为 287d36d8f413f6c7667a2b3176825dc350b5a6f9ac9e7ce8b658c46d596ade08，K70U-F46bx/boot.lab.bin 为 76a78ff2ba81c3aab991f7eda508c87eb0a7d19c1d2ed695139bcc123980aa13。AVB、双 FFS、稀疏卷、ADT 和现场父链均通过，仅刷 boot_b。云机已确认 TERMINATED 留盘。

- 新的 check_android_banks.py CORE --window-mib 7744 在 A 上核对 31 个 mblock、61 个保留节点（含 4 个动态池）与嵌套 iomem。B 上 W 阶段依次 P M F 1 2 G A D D E X。check_memory_window.py PMSG --window-mib 7744 通过，EFISPAN [0x145004000,0x329004000)，唯一排除 [0x1be000000,0x1c2000000)，MEMORY call=1，max_bytes=8053063680、available_pages=1886687。XNU 可用上限 7680 MiB。两段之间只有 DRAMC 空洞，外侧的动态池与嵌套保留区约束了连续窗口。没有全容量压力测试或 8 GiB 结论。
- 严格八核检查通过，29 组，120.035744 秒，CRC 正确，八核 PACIA/AUTIA 全部通过。按 CPU 编号排序的 PMU 短样本为 1032.00、993.78、933.29、958.29、958.17、966.22、1031.88、1281.12 MHz。工作线程第 5.006 秒 CPU4–6 从 27 投到 39，第 155.004 秒 phase=9 正常退票，持续 149.998 秒。第 28.697 至 168.913 秒回读 1014000 kHz，第 177.951 秒已恢复 702000 kHz。VOTERAW 范围 15502–16823，16 路 USB 采样共 242 个有效值、30 个暂缺，25.592–41.588 °C。本轮起始温度低于 F46bw，不能单独归因于频率。工作线程的投票时段与图形窗口的起止不同，未覆盖整个 120 秒图形窗口。
- 首次提交 134.534 秒，首个非黑帧 142.755 秒，首帧排空后 50 个采样的 pulse 均为 3。47 个连续间隔中位数 78.357 ms，44 个非黑完整 BUSY 周期间隔中位数 76.844 ms。DCS 0x51 按 1500、512、1500 依次完成，用时 0.091、0.098、0.100 ms，随后提交为 6.014、6.019、6.020 ms。Setup 存活至窗口结束。ACM 部分采样缺失，以有 CRC 的 pmsg 为准。
- check_offscreen.py PMSG --power held 复核队列 2480、独立同步 1、192 个像素和 24 个保护值，导出图与 bt、bu、bw 一致。复位、AS0、MCU 状态与 bw 相同，GPUEB 两个引用仍各为 1。主机 test_gpueb.cpp 在普通、MCU 和 MCU 加保留三种构建下通过。命令 7 超时后迟到、错误命令号、负返回值或激活计数未清零均未继续发送命令 6。此测试只确认主机状态机行为。
- SSH exit=0，ECM 截屏两次无丢包。ACTIVE 12 次，最大间隔 11.342330 秒。GPT LBA 1 一次已恢复的 UFSERR 0x60102，未见后续存储或应用错误。第 341 秒 ADB，第 356 秒 Android A Enforcing，boot_b 完整回读一致。Data marker、NXSB、UUID、13 个有效检查点，xid 6936 → 7055。严格比较全局偏好和 SpringBoard 偏好两份对象与内容变化，另外三项未变。四份偏好可解析。以回到 A 后的新指纹做第二次独立复读，五项均一致。

后续保留 F46bx 作为大内存基线。先在同样的冷机条件下复测并做内存压力验证。GPU 仍需在可观测 GPUEB 内部停点的条件下核对命令 7、DVM 和电源应答，未归还时不声称运行时关电。NativeMetal 先比对固定 960 字节候选，再接 IOSurface。人工项目集中验收面板实际刷新与亮度、音量及电源键按下和松开、触屏滑动与坐标。没有更改 SSH 策略。

### F46by 内存压力试验条件

以 F46bx 的 23052cf 固件及原 CPU、显示、GPU 引用和 SSH 参数为对照，移植源 d7d576f 只额外开启 `--lab-ram-sweep`。目标在系统启动期间用 XNU 分配器同时持有 5 GiB，逐字写入后再独立回读。保留 1.5 GiB 空闲页门限。主机回放 151 个补丁，缩小规模的 C 测试覆盖正常完成、容量不符、余量不足、分配失败、耗时超限、DRAMC 空洞、别名冲突和无效页，所有路径归还已取得的页。上机前 Android A 复核 Data 13 个有效检查点，xid 7055，五项指纹均与 bx 返回后相同。方法和记录字段见 [大内存回读](linux-build.md#f46by-大内存回读)。

### F46by 构建后的主机检查

`check_smp.py PMSG --cpus 8 --core-sample --timed-vote` 增加 F46bx 工作点验收，要求三组有序投票与 LVTS 记录、模式 3、CPU4 的 27 → 39 → 27、150 秒上下 1 秒、预期退出时间和有效原始范围。F46bx 回放通过，F46bw 的高档热回退按预期被拒绝。时间以工作线程为准，PMU 短样本单列。

复核 F46at、av 的成功路径，最后一次退出激活和关电的返回值与各自计数都为 0。旧代码允许命令 7 返回正数而共享计数为 0 时继续向命令 6 推进，也可能在 500 ms 等待期间计数变化后继续发送。现在核对单一持有者的返回值和共享计数，发送前再查一次。L2 开启请求发出后即使未到 MCU 握手，保留模式也继续持有引用。普通、MCU、MCU 加保留三个主机配置通过，后两者各覆盖 6 个获取异常、6 个退出激活异常和 4 个关电异常。上述改动晚于 F46by 镜像，仍待实机回归。F46bc 没有命令 7 的应答证据，这些检查无法解释其失联原因。

### F46by 5 GiB 同时驻留与双段回读通过

24B156，内核源 d7d576f，沿用 23052cf 的 RELEASE FD。18 份 IIG 一致，严格预链接 0 缺失、0 存根、264 个绑定。AVB、双 FFS、ADT 和现场父链通过。仅刷 boot_b，K70U-F46by/boot.lab.bin 的 SHA-256 为 f555a351c551e106694dd4ed4fff17e234ac5bfd145f065ea2892ed96a840369。已确认构建云机 TERMINATED 留盘。

- W 阶段 P M F 1 2 G A D D E X。EFISPAN [0x145004000,0x329004000)，排除 [0x1be000000,0x1c2000000)。XNU max_bytes=8053063680，首次 available_pages=1886687。带 CRC 的 `check_memory_window.py PMSG --window-mib 7744 --sweep` 通过。第 32.364491 秒开始，RAMCHECK 的申请、写完、逐字回读均为 1,310,720 页，空洞前 133,800 页，空洞后 1,176,920 页。合计 5120 MiB，同时持有至校验结束。RAMEND fault=0，含归还 3.306315 秒。空闲页 1,880,732 → 采样最低 568,756 → 1,879,732。数字包含其他线程的并发用页。此轮只覆盖分配器给出的页面，未验证全部 7680 MiB、长时负载或外设 DMA。
- 八核 29 组，120.032434 秒。CRC、逐核 PAC 和 `--timed-vote` 均通过。按 CPU0–7 排序的 PMU 短样本为 1022.17、1003.07、958.29、966.92、925.13、967.50、978.51、1327.77 MHz。工作线程第 5.004 至 155.206 秒投 39 票，持续 150.202 秒，phase=9 退回 27，无传感器故障。CPU4 第 28.968 至 169.423 秒回读请求 1014000 kHz，第 178.446 秒已恢复 702000 kHz。16 路 LVTS 原始计数 15469–16793。USB 221 个有效值、51 个暂缺，25.832–43.201 °C。首组有效值为 25.832–27.505 °C，bx 为 25.592–27.076 °C。两次起温接近，压力负载和 SSH 重试次数不同。
- 首次 MCOMMIT 在 130.960 秒，首个非黑帧 136.902 秒。47 个相邻提交间隔中位数 78.018 ms，44 个非黑完整 BUSY 周期间隔中位数 77.764 ms。DCS 0x51 依次 1500、512、1500，耗时 0.096、0.098、0.099 ms，随后提交 6.014、6.019、6.019 ms。Setup 在窗口末仍存活。G720 逐行核验 192 像素、24 个保护值，队列 2480，sync=1，主机候选匹配。MCU 关闭、AS0 恢复、复位检查通过，GREF 48 两个引用均为 1，仍未运行时关电。
- ECM 截屏两次，无丢包。SSH 前两次已登录但主机等待退出码超时，第三次收到 exit=0，三条 SSHEXIT 状态均为 0。未改变 SSH 策略。ACTIVE 12 次，最大间隔 11.025957 秒。G4GOOD 一次，G4FAIL 零次。早期 GPT LBA 1 有一次已恢复的 UFSERR 0x60102，未见其余存储及应用错误。
- 第 338 秒 ADB，353 秒 Android A Enforcing，boot_b 全量回读一致。Data marker、NXSB、UUID 通过，13 个有效检查点，xid 7055 → 7264。严格指纹比较仅 .GlobalPreferences.plist 对象和内容变化，四份偏好均可解析。回到 A 后独立复读五项一致。

### F46bz 首个 GPU 图层试验条件

内核源 062348a，保留 23052cf、24B156、5 GiB 内存回读、CPU4–6 的定时投票、GPU 保留和原 SSH 配置。增加 `--lab-gpu-tile`。G720 以固定 Valhall 程序写出 32×24 BGRA8，单次 CSF 队列 9392 字节。新的 384 组常量从现有只读队列页偏移 0x4000 开始，不增加映射。启动前后分别记录 8 核 FDVFS 初始请求和 GPU 活动引用期间的两次 MFG37、DVM 请求和应答、常开时钟及 GPUEB 进度字。仅在供电和路径状态符合条件时读取，GDVM 的 4 表示未取样。

只有队列提取、组终止、独立同步、标记、逐行像素及保护值全部正确，且 MCU 停止和 AS0 恢复后，才允许显示线程一次性取得回读数据。首个采样到的非黑帧沿用单个只读 IOSurface。CPU 将 G720 的 32×24 图层按四倍最近邻复制到两份扫描缓冲的 (64,256) 处。两份各回读 12288 个像素再走正常 DSI 提交。失败时重新复制原帧。主机要求同一帧出现合格的 BGRA 交换、两份回读、完整 BUSY 周期和交换完成记录。USB 预览仍取自原 IOSurface，无法证明最终面板发光。尚未由 AIR 编译此程序。

### F46bz 实机首次提交 G720 图层

iOS 27.2.1 / 24B156，内核源 062348a，沿用 23052cf RELEASE FD。18 份 IIG、双 FFS、AVB 和父链检查通过，严格预链接 0 缺失、0 存根、264 个绑定。仅刷 boot_b，K70U-F46bz/boot.lab.bin 的 SHA-256 为 493568f3c13dc78c37e8d5028601ada5cac6b471a80d3b274b9bb42f8186b369。

- `check_offscreen.py PMSG --scanout --power held --compare-bgra HOST` 通过。固定 Valhall 程序在 G720 写出 32×24 BGRA8，队列 9392 字节，sync=1。768 个像素及 48 个保护值全部通过，含行边界的 3456 字节与主机参考一致。第 4 次 IOSurface 提交为首个非黑帧。CPU 将已验证的 GPU 图层放大四倍，叠在两个扫描缓冲的 (64,256)，各回读 12288 个像素。MCOMMIT pulse=3，完成交换后 GSCAN 序号 4、mask=1、complete=1。原始 IOSurface 保持只读，USB 截屏取自原图。该测试验证了混合提交路径，未验证面板光学输出、GPU 直接写 IOSurface 或 Metal 编译器生成的程序。
- MCU 前后 GDVM 均为 MFG37=0xc000000d、request_ack=3，AO 时钟 0x40，GPUEB footprint 从 0xb3c10155 变为 0x2a030186。GREF 31、38、39、48 两个引用均为 1。本次未发命令 7，仍不能定位关电卡点。
- XNU 上限 7680 MiB，初始可用 1886172 页。5 GiB 同时驻留压力测试再通过，空洞两侧 130379 + 1180341 页，写入与回读 1310720 页，含归还 3.307608 秒，fault=0。空闲页 1879961 → 采样最低 567985 → 1878961。
- 八核 29 组 120.036096 秒、CRC 和逐核 PAC 通过。CPU0–7 PMU 短样本 1022.17、1032.00、958.29、958.29、994.98、958.87、901.92、1292.95 MHz。FDVFS 初始读数按 CPU0–3、4–6、7 分组为 39、27、49，对应请求 1014、702、1274 MHz。Android 三组策略范围分别为 300–2000、550–2850、600–3400 MHz，不能据此认定 XNU 已达到对应频率。
- 第 3000 ms 投票前首个传感器 VALID=0、raw=16520、重试 1 次，尚无计入极值的读数。第 5507 ms 通过准入，第 155003 ms 恢复 27，39 票持续 149.496 秒。两次 fault=0，16 路计数 15354–16663。USB 有效 230 个、暂缺 42 个，27.344–44.465 °C。修正主机检查器，仅接受有完整空范围标记且重新积累准入时间的首通道转换暂缺。设备温控逻辑未改。复放 bx、by、bz 通过，bw 提前退出仍失败。
- 首次 MCOMMIT 130.068145 秒，首个非黑帧 134.246186 秒。47 个相邻间隔中位数 63.869 ms，44 个非黑完整 BUSY 周期间隔中位数 62.053 ms。单轮相较 by 的差值无法归因于 GPU。DCS 0x51 的 1500、512、1500 分别耗时 0.088、0.093、0.103 ms，随后提交 6.014、6.015、6.021 ms。Setup 存活，ACTIVE 12 次最大间隔 10.482344 秒。ECM 两次无丢包，SSH 首次 exit=0，沿用原启动策略。
- 早期 GPT LBA 1 一次 UFSERR 0x60102 已恢复。第 338 秒 ADB，351 秒 Android A Enforcing，boot_b 全量回读一致。Data 有效检查点 13 个，xid 7264 → 7553。四份偏好均可解析，仅 .GlobalPreferences.plist 对象及内容有变，回到 A 后独立复读五项一致。

### F46ca 主机编译与队列试验条件

手写 `tile.ll` → LLVM 14 typed pointer bitcode → NativeMetal 100be55d 的 bitcode、metadata、AIR 降低 → NIR → Mesa 85fda3b3 Panfrost v12 Valhall。复现见 [固定程序编译说明](../kits/rothko/metal/README.md)。未引入 metal2vulkan，未经过 Apple MSL 编译器。主机 LLVM 执行覆盖越界线程，与 bz 实机 3456 字节回读一致。两次生成相同的 384 字节程序，SHA-256 为 38068cfc85b01e9857f866f5ed188edc304ec64bdc09afba4cf5dbf444fc1252。编译后云机已停机留盘。

新增 `--lab-gpu-air`，须同时选择 `--lab-gpu-tile`。仅允许固化的着色器，SSBO 0 绑定到原结果页内的 3456 字节。r55、r57、r58 预载，32 个工作寄存器。图层从 384 次派发改为一次，工作组 8×4，网格 2×6 组。保留独立标记和完成计数。主机三种队列回放、错误长度拒绝和 28 项入口工具测试通过。实机判据为 `check_offscreen.py PMSG --air --scanout --power held --compare-bgra tile.bgra`，要求 224 字节队列。沿用 bz 的 CPU、内存、SSH 和电源设置，等待实测。

### F46cb 三组 FDVFS 主机试验条件

在 ca 退回 Android 前准备下一次独立测试。MT6989 的 fdvfs 驱动按每个策略的全部 CPU 写入向上取整的 26 MHz 票数，XNU 基线分别为 39、27、49。可选 `--lab-cpu-all` 复用现有 16 通道温控与 155 秒退出点。三组固件表首项须为 2000、2850、3400 MHz，状态为 3，表内必须分别出现 1100、1000、1400 MHz。核对八个初始票数和三组请求后才可写入 43、39、54。预期请求 1118、1014、1404 MHz。固件仍负责 PLL、电压和 CCI。退出只还原仍由本次试验持有的票。

主机 18 个原始用例和 46 个三组路径通过。新增 `check_smp.py PMSG --cpus 8 --core-sample --all-votes`，核对八核初始值、调档与还原后各延迟 250 ms 的读数、温控和定时退出。读数反映请求，实际工作频率仍须和 PMU 样本分开记录。尚未验证三组同时提高时的实机温度、启动和帧间隔。

### F46ca 实机 NativeMetal → NIR → Valhall → CSF → 显示提交通过

内核源 e699f67，24B156，23052cf RELEASE FD。双内核均核对编译程序前缀，18 份 IIG、双 FFS、AVB、父链、严格预链接 0 缺失和 0 存根、264 个绑定通过。仅刷 boot_b，K70U-F46ca/boot.lab.bin 的 SHA-256 为 ddddb54c43f06f6b4394872f12c6787ba0ca3a744fc76162df1db0d389418dad。构建后已确认云机 TERMINATED 留盘。

- `check_offscreen.py PMSG --air --scanout --power held --compare-bgra tile.bgra` 通过。G720 一次派发完成图层，整条队列从 9392 减至 224 字节。独立标记、sync=1、24 行共 768 个 BGRA8 像素和 48 个保护值逐项通过，与 LLVM 主机执行结果一致。第 3 帧为首个非黑帧，两份扫描缓冲各回读 12288 个放大后的图层像素，MCOMMIT pulse=3，交换结束 GSCAN 序号 3、mask=1、complete=1。输入是手写 AIR，CPU 在提交 IOSurface 时合入已验证的 G720 图层。未实现 GPU 直接写 IOSurface、通用 Metal 框架或系统级 GPU 合成。
- GDVM 和 GCLK 两阶段读数与 bz 相同，DVM request_ack=3，MCU 和 AS0 恢复通过。GREF 48 两引用均为 1，未尝试运行时退出。SSH 首次 exit=0，ECM 截屏两次无丢包。
- 首次提交 130.370280 秒，首个非黑帧 136.847347 秒。47 个提交间隔中位数 68.218 ms，45 个非黑完整 BUSY 周期间隔中位数 65.864 ms。DCS 1500、512、1500 分别为 0.089、0.094、0.097 ms，重提交 6.015、6.014、6.018 ms。窗口末 Setup 仍存活，ACTIVE 12 次最大间隔 11.114310 秒。此轮显示阶段 CPU4–6 已恢复，不能用与 bz 的时间差衡量渲染开销。
- 八核 29 组 120.034200 秒，CRC 和逐核 PAC 通过。CPU0–7 PMU 短样本为 1022.17、1032.00、958.29、1022.17、925.13、959.79、917.89、1327.93 MHz。`--timed-vote` 未通过。工作线程 5.006 秒投票、93.026 秒 phase=4 恢复，持续 88.020 秒。传感器 3 的 raw=15608 在带内但 VALID=0，超过每通道 1 秒有效读数期限。USB 235 个有效值，27.371–42.964 °C，暂缺 37 个。未放宽保护。
- 7680 MiB 上限，5 GiB 同时驻留通过，130097 + 1180623 页，含归还 3.298335 秒，fault=0，空闲页 1879705 → 567473 → 1878449。早期 GPT LBA 1 一次 UFSERR 0x60102 已恢复。第 338 秒 ADB，353 秒 Android A Enforcing，boot_b 全量回读一致。13 个有效检查点，xid 7553 → 7687。四份偏好可解析，.GlobalPreferences.plist 对象和字节变化，com.apple.springboard.plist 仅对象变化。回到 A 后独立复读五项一致。

### F46cc 运行时退出试验条件

将 GPU 内部关停从 LabLog.cpp 拆到 CsfShutdown.h。主机验证 17 条关停路径、6 个独立复位字段、32 种时间和准入组合。对照 MT6989 参考驱动，tTIx_r0p0 表的 TITANHW_2922 条目位于禁用分支，不能据此交换 MCU 和 L2 关闭顺序。AP 侧 DVM、时钟、VSTACK 顺序也不能直接当作 GPUEB 固件内部进度。

单独启用 `--lab-gpu-release`，与保留引用互斥。仅在新复位中断为 0x100、各引擎及过渡状态均为空、AS0 已恢复时清除该完成位并复读。要求 GPU 图层已回读、IOSurface 交换完成、两个引用仍唯一、定时复位有效。工作线程第 160–165 秒才允许命令 7。MCUSTEP 64 为完成位确认，65、66 为请求前后 SPM 信号量第 3 位及 MFG0 两个电源应答位，67 为邮箱收发位，68 为 GPUEB 记录值。请求后先等 2 ms，不再访问 GPU、RPC 或 TCU。命令 7 回复或引用有误时禁止发送命令 6。要求完整 CRC、GSCAN 早于 GREF 41 和 `check_offscreen.py PMSG --air --scanout --power released`。同时改变了中断收尾与时序，需要独立对照才能定位原因。

### F46cb 三组 FDVFS 调档、恢复与第二次 AIR 图层通过

d172d55，iOS 27.2.1 / 24B156，23052cf RELEASE FD。18 份 IIG、严格预链接 0 缺失和 0 存根、264 个绑定、AVB、父链检查通过。仅刷 boot_b，K70U-F46cb/boot.lab.bin 的 SHA-256 为 ff74dff373bd4b94a6d3e92995cbd5db8b7ce564e19fe899d1bfd5ff829a8332。云机已确认 TERMINATED 留盘。

- `check_smp.py PMSG --cpus 8 --core-sample --all-votes` 通过，29 组 120.035666 秒，CRC 和八核 PAC 通过。CPU0–7 PMU 短样本为 1062.65、1118.00、1118.00、1084.12、949.69、984.54、951.19、1414.26 MHz。FDVOTE、FDAPPLY 和 FDRESET 分别核对了八个票数及三组请求，1014/702/1274 → 1118/1014/1404 → 1014/702/1274 MHz。工作线程 5.006–155.231 秒，持续 150.225 秒。USB 第 170.48 秒仍处高档，179.50 秒已恢复。
- 16 路温控计数 15161–16476，353 个短时暂缺采样，phase=9。USB 240 个有效值，30.107–47.902 °C，暂缺 32 个。最低计数距离退出界限仅 161，先重复现档，不再提高请求。5 GiB 申请、写入、回读均 1310720 页，分段 121758 + 1188962，含归还 3.022091 秒，fault=0。空闲页 1879466 → 567008 → 1878240。
- G720 AIR 图层再次通过 224 字节队列、sync=1、768 个像素、48 个保护值和主机参考。第 4 帧两份扫描缓冲各匹配 12288 像素，BUSY 周期及交换完成。DVM 仍连接，GPUEB 两引用保留。首次提交 125.654952 秒，首个非黑帧 126.663975 秒。47 个相邻间隔中位数 60.115 ms，44 个完整非黑 BUSY 间隔中位数 58.557 ms。起温、触控和前一轮的提前退票都会影响比较。DCS 1500、512、1500 分别 0.089、0.090、0.097 ms，重提交 6.014、6.014、6.019 ms。Setup 窗口末存活，ACTIVE 12 次最大间隔 10.449983 秒。ECM 两次无丢包，SSH 首次 exit=0。
- FTSCAN 在 6000 次轮询时累计接受 11 个报告。FTSEND 记录了第 213–216 帧之间按下、7 个移动样本和抬起，返回值均为 0。RothkoTouch.cpp 对前 8 个成功报告之后的正常移动做了抽样。未记录 KEYSEND。仍需真人确认滑动产生的界面效果、亮度变化与物理按键。
- 早期 GPT LBA 1 一次 UFSERR 0x60102 已恢复。第 335 秒 ADB，347 秒 Android A Enforcing，boot_b 全量回读一致。Data 13 个有效检查点，xid 7687 → 7888。.GlobalPreferences.plist 和 com.apple.springboard.plist 对象及字节变化，四份偏好均可解析，回到 A 后独立复读五项一致。

### F46cc 定位 IDLE 无回复，F46cd 补齐 MFG2 通知

462afa0，iOS 27.2.1 / 24B156，23052cf RELEASE FD，18 份 IIG，预链接 0 缺失、0 存根，264 个绑定。仅刷 boot_b，签名镜像 SHA-256 为 66ac4e20b06be82d52c4e24eccb1fa49bd4247ceee84dd1a60cb50d27be39302。构建后关机留盘。

- 这一轮记录未封口。队列 224 字节、sync=1、24 行保护掩码完整，第 4 帧双缓冲各匹配 12288 像素，GSCAN 完成。复位及 AS0 恢复，步骤 64 确认清中断。前后 MFG37 应答均为 3，AO 时钟值 0x40，GPUEB 记录由 0xb3c10155 变为 0x2a030186。5 GiB 检查 fault=0，3.021514 秒，首帧 126.405712 秒，CPU 票数恢复，USB SSH exit=0。
- 182.419 秒发出 IDLE，前后 SPM 信号量第 3 位为 0、MFG0 应答齐全。约 2 ms 后邮箱发送位和接收位均为零，固件进度 0x2a03014b，GREF 41 仍为 1/1。未见回复和关电，约 24 秒后 ACM 离线。延后请求和清复位中断均未解决。约 643 秒 ADB 返回，Android A Enforcing，boot_b 全量回读一致。Data 13 个有效检查点，xid 7888 → 8132，仅 .GlobalPreferences.plist 变化，4 份偏好可解析，独立复读 5 项一致。
- 只读比对 gpueb_b 前 798720 字节与同机型固件完全一致。固件写进度 0x4b 后检查 POST_ACTIVE 计数，未先 PRE_SLEEP 就进入错误路径，检查早于 SMMU 和 DVM 退出。机上 Mali r44 两处调用与 GPUFREQ 封装核对为命令 17、参数 18 和 -1。参考 kbase 电源状态机在 L2 就绪且无过渡时先通知 MFG2_BEFORE_OFF。
- cd 沿用 cc 的 --lab-gpu-release 和延迟窗口。仅在 shader、tiler、MCU 和 AS0 收尾通过、L2 仍就绪时配对一次通知。必须有匹配回包、进度低字节 0x86 → 0x87、两个引用均为 1，且共享状态无 SLEEP 或 POWEROFF。配置回复不能充当引用计数。失败时不再发 IDLE。主机新增 17 条邮箱路径及 4 条 L2 拒绝路径，released 检查要求 GPRE 在队列完成和复位之间。需实机验证。

### F46cd 区分 L2 开关前后的 active_count

8466d36，签名 boot_b 的 SHA-256 为 ba574158e6b19382d9907d1fff78d54b70e28d757c70af34329f8339001cb5a0。严格预链接、AVB 和父链通过，构建后已停机留盘。

- G720 计算及行校验完成、AS0 已恢复，步骤 69 为 0x2a030186。未到步骤 70，步骤 20 只完成 31。WinUSB 多次观测 power_count=1、active_count=2、dvfs=0，GPU 和 STACK 为 260000 kHz。应用侧 ACTIVE 请求的返回值仍为 1。cd 将此前 L2 关闭后的计数条件提前到了关闭前，因此拒绝发命令 17，未发布图层。SSH exit=0。
- ce 把 L2 开启、通知完成和关闭后分开检查。开启时有额外的活动引用，不用命令 7 代为释放。步骤 74 和 75 分别采集通知前后的 active_count。后续 IDLE 仍要求 L2 关闭、1/1 及 0x87。主机检查补充了过早退引用和 GSCAN 丢失路径。

#### F46cd 回收结果与复测方法

- 保留记录 CRC 通过，GREF 40 和 48 均为 1/2，GQUIET 为 31/7/0。未发 IDLE，无图层回读或 GPU 复位证据。普通 IOSurface 路径首帧 128.033805 秒，首个非黑帧 135.892901 秒，47 个相邻间隔中位数 73.708 ms，44 个非黑 BUSY 间隔中位数 73.134 ms。ECM 两次截屏无丢包，Setup 窗口末存活。
- 八核 29 组 120.036096 秒，逐核 PAC 通过。八个原始、升档和恢复票数及三组请求读回均符合预期。16 路计数 15125–16448，USB 237 个有效温度 30.323–47.754 °C。调档起止 9.013–155.234 秒，146.221 秒未达到 150 秒试验下限，保留 --all-votes 失败。未提高温控界限。7680 MiB 中同时检查 5120 MiB，129461 + 1181259 页，3.028663 秒，fault=0。
- 启动早期 LBA 1 一次 UFSERR 0x60102 已恢复。332 秒 ADB，348 秒 Android A Enforcing，boot_b 全量回读一致。Data 13 个检查点，xid 8132 → 8265，.GlobalPreferences.plist 内容及对象变化，com.apple.springboard.plist 仅对象变化。4 份偏好可解析，独立复读五项一致。
- 复测时核对 boot_b 完整摘要，保存两次独立启动的保留记录。用 `python scripts/entry/check_offscreen.py FIRST --air --scanout --power released --repeat SECOND --compare-bgra tile.bgra` 同时检查两份记录，拒绝重复文件。仍需另查每轮的 CPU、内存及持久 Data。

### F46ce 首次完成 GPUEB 运行时退出和关电

9d34d5d，iOS 27.2.1 / 24B156，23052cf RELEASE FD。18 份 IIG、严格预链接 0 缺失和 0 存根，264 个绑定，AVB 和父链检查通过。仅刷 boot_b，签名镜像 SHA-256 为 1c6681fb38650d2be6019058bf8339ec518a8fea1482694ee33004da219f7742。构建后已确认 TERMINATED 留盘。

- ACM 与 WinUSB 对照。CSF 3.6、队列 224 字节、独立存储、sync=1、两个 24 行掩码均通过。82.391 秒 L2 仍就绪时，记录为 0x2a030186、active_count=2。发送命令 17，收到匹配应答，进度转到 0x2a030187、dvfs=0x100，active_count 仍为 2。L2 关停后引用才回到 1/1，步骤 64 确认复位中断清除。
- 182.370 秒发命令 7，约 3 ms 后邮箱 tx=0、rx=1，SPM 信号量第 3 位由 0 变 1，MFG0 应答仍为 3，固件到达 0x2a030156。步骤 47 读回命令 7，182.375 秒步骤 32 接受 IDLE。182.875 秒发命令 6，182.877 秒步骤 34 确认关电。WinUSB 第 183.96 和 195.99 秒复读 state=4、idle_result=off_result=0、active_count=power_count=0，dvfs=0x122。共享页频率字段为 26000 kHz，不能据此推断实际关电后的时钟。205.009 秒仍能查询 USB，206.689 秒收到 WINDOW 结束。SSH exit=0。
- 与 cc 对照，关停主流程和晚退出窗口相同。补齐 L2 断电前的 MFG2_BEFORE_OFF 后，命令 7 越过 0x4b 的 POST_ACTIVE 检查。此前卡点在进入后续 SMMU 和 DVM 处理之前。未直接改写 DVM、时钟或电源寄存器。此结论限于该板的 GPUEB 固件和单次定时任务。

#### F46ce 首次回收与第二轮 USB 复测

首次 ADB 在第 761 秒恢复，第 776 秒 Android A Enforcing，boot_b 全量回读一致。pstore 只剩 Android console，未找到 F44 或 GQUEUE，原因未定。首轮两路 USB 证据不计入保留日志的 --power released 通过次数。Data 13 个有效检查点，xid 8265 → 8507，仅 .GlobalPreferences.plist 对象及内容变化，四份偏好可解析，独立复读五项一致。

第二轮未重刷，复核同一 boot_b 全量摘要后启动。ACM 再次确认预休眠、清复位中断、进度 0x56 和命令 7 回复，182.181 秒确认 IDLE，182.683 秒确认 OFF。WinUSB 在 192.92 秒再次读到两个引用为 0、dvfs=0x122。窗口 120.033 秒，12 次 ACTIVE，最大间隔 10.605 秒，SSH exit=0。usb_summary.py 仅统计步骤 34 之后成组的 gpupower、gpuactive 和 gpuclock，首轮两组、第二轮一组。缺项、时序重叠或返回值矛盾单独报告。

#### F46ce 无签名日志环与独立 GPU 记录

回查两轮 USB 的 boot 样本，分别从第 22.858 和 22.730 秒起即为 tries=5、ring=2、armed=0、wdt_ready=1。此时尚未启动 GPU。日志环起始签名无效时，inspectPrevious 放弃写入，finishSample 不封口也不触发快速复位。这解释了缺少 pmsg 及回退耗时，签名为何缺失仍待查。保留该保护行为。

F46cf 在 --lab-gpu-release 下新增独立的 GPU1 记录。仅保存 13 种固定的数值事件，最多 384 条。槽位冲突或溢出时禁止导出。仅 GREF 34 且两个引用都归零时计算 CRC 并冻结。WinUSB 命令 150 复用预览传输缓冲，不读取 pmsg，不接受地址和长度。USB 证据只用于 GPU 窗口，不作为复位、CPU 或内存验证。

F46ce 第二轮回到 Android A Enforcing，boot_b 全量回读一致，没有 pmsg。Data 13 个有效检查点，xid 8507 → 8696，4 份偏好可解析，独立复读 5 项一致。F46cf 主机端新增 `gpucheck` 取回和 `--match-usb` 双路核对，见 [GPU1 采集与验收](linux-build.md#f46cf-独立的-gpu-提交与关电记录)。设备侧、USB 回环和主机解码分别覆盖容量、竞争、分包尾部清零、CRC 损坏、重复输入及不同轮次误配。

### F46cf 首次双路完整验证 G720 图层与运行时退出

6f4a406，iOS 27.2.1 / 24B156，23052cf RELEASE FD。18 份 IIG、严格预链接 0 缺失和 0 存根、264 个绑定，AVB 和父链通过。只刷 boot_b，签名镜像 SHA-256 为 7ac772ad4e5ea9457dbbd82151acf7b5934b5ac07f1abdf628aa740638b0d87e。云机已确认 TERMINATED 留盘。

- ring=0、armed=5。186.456 秒通过 WinUSB 读取 11596 字节，耗时 5.0 ms。带独立 CRC 的 GPU1 与带复位 CRC 的 pmsg 在步骤 34 以前及该步骤的全部 362 条事件一致。队列 224 字节，sync=1，32×24 图层的 768 像素、48 个保护值和主机 AIR 参考通过。第 4 帧为首个非黑帧，两份扫描缓冲各匹配 12288 像素，DSI pulse=3，交换完成。CPU 仍负责图层搬运。GPRE 为 0x2a030186 → 0x2a030187，dvfs=0x100，GREF 40 为 1/1。182.372 秒接受 IDLE，182.873 秒确认 OFF，192.49 秒 USB 读回 0/0 和 0x122。
- 首次提交 124.319144 秒，首个非黑帧 131.381979 秒。47 个相邻间隔中位数 79.979 ms，44 个非黑 BUSY 间隔中位数 73.987 ms。DCS 1500、512、1500 分别 0.094、0.099、0.088 ms。ECM 截屏两次无丢包，SSH 客户端首次未建立可用会话，重试 exit=0。Setup 窗口末存活，无实按或滑动记录。
- SMP 29 组 120.037896 秒，八核 PAC 通过，PMU 短样本依次为 1073.28、1073.28、1073.28、1084.12、925.13、984.54、933.17、1470.07 MHz。8 票和三组请求确认升到 1118/1014/1404 MHz。工作线程第 7.010–104.267 秒，通道 3 的 VALID=0、原始计数 14990，触发 phase=4，不能把无效值换算成温度。USB 243 个有效样本 33.343–49.429 °C，29 个暂缺。131.58 秒三组请求均已恢复。未记录每核 FDRESET，--all-votes 未通过。
- 7680 MiB 上限，内存检查 125414 + 1185306 页，写入和回读共 5 GiB，3.044418 秒，fault=0。早期 LBA 1 一次 UFSERR 0x60102 已恢复。332 秒 ADB，347 秒 Android A Enforcing，boot_b 全量回读一致。Data 13 个有效检查点，xid 8696 → 8955，.GlobalPreferences.plist 内容和对象变化，com.apple.springboard.plist 仅对象变化。四份偏好可解析，独立复读五项一致。
- 后续代码将恢复观测绑定到实际退出调档状态，包括提前退出。未成功调档时不记录虚假的恢复。保持原始温控和时间验收条件。

### F46cg 三组调档对照条件

Android A 只读确认 CPU4–6 的表中有 900 MHz 档。F46cf 首轮在调档约 97 秒后触发 LVTS 保护。保留 CPU0–3 的 43 票和 CPU7 的 54 票，单独把中间组从 39 票降为 35 票。对应请求为 1118/910/1404 MHz，均高于继承的 1014/702/1274 MHz。保留 16 路 LVTS 全部检查、退出时间和 150 秒验收范围。额外构建参数 `--lab-cpu-mid-900` 必须与 `--lab-cpu-all` 配套，主机验收明确指定 `check_smp.py PMSG --cpus 8 --core-sample --all-votes --mid-900`。默认检查仍只接受 39 票。两个配置各通过 46 个主机准入、温控与恢复用例，交叉使用两个配置的票数会被拒绝。

### F46cf 第二轮与双轮验收

未重刷。启动前后回读同一份 64 MiB boot_b 并核对摘要。第二轮 ring=0、armed=5，184.697 秒取回独立 GPU1，11596 字节、6.8 ms。GPU1 和 pmsg 各自运行 `check_offscreen.py FIRST --repeat SECOND --air --scanout --power released --compare-bgra tile.bgra` 均通过。两轮分别用 `--match-usb` 对照，直到最后的 GREF 34，每轮 362 条全部相符。

- 第二轮首次提交 124.727116 秒，第 5 帧 129.324044 秒出现首个非黑画面。两份扫描缓冲各匹配 12288 像素，GSCAN 完成。182.336 秒确认 IDLE，182.838 秒确认 OFF，190.73 和 202.76 秒 USB 读回 0/0、dvfs=0x122。47 个相邻间隔中位数 76.947 ms，43 个非黑 BUSY 间隔中位数 76.891 ms。DCS 1500、512、1500 分别 0.107、0.107、0.099 ms。ECM 截屏两次无丢包，SSH exit=0，窗口末 Setup 存活。验证范围是每次启动一个固定任务的运行时退出，未验证同次启动连续电源循环。
- 八核 PAC，29 组 120.033910 秒。PMU 样本依次 1118.00、1073.28、1118.00、1106.47、958.17、966.80、925.80、1415.46 MHz。工作线程第 5.006–104.081 秒投票，99.075 秒再次触发 phase=4，通道 3 的 VALID=0、原始计数 14988。USB 225 个有效样本 34.574–49.944 °C，47 个暂缺。两次 39 票均未通过 150 秒全程条件，不能作为当前起温下的稳定档。
- 7680 MiB 复核通过，122504 + 1188216 页，共 5 GiB，3.027225 秒，fault=0。早期 LBA 1 一次 UFSERR 0x60102 已恢复。第 332 秒 ADB、第 347 秒 Android A Enforcing。Data 13 个有效检查点，xid 8955 → 9163，仅 .GlobalPreferences.plist 内容及对象变化，四份偏好可解析，独立复读五项一致。

### F46cg 首次完成 35 票对照、全核恢复和 GPU 关电

bd7fcf4，iOS 27.2.1 / 24B156，23052cf RELEASE FD。18 份 IIG、严格预链接 0 缺失和 0 存根，264 个绑定，AVB 和父链通过。仅刷 boot_b，签名镜像 SHA-256 为 6d93f3d9c10f86b84d9c27c15607de899be18febd12f710644e4d4dce056c248。云机已确认 TERMINATED 留盘。

- `check_smp.py PMSG --cpus 8 --core-sample --all-votes --mid-900` 通过，原 39 票检查正确拒绝。八核 PAC 全部通过，29 组 120.034690 秒。CPU0–3 短样本均为 1073.28 MHz，CPU4–7 分别为 895.16、890.02、902.57、1413.07 MHz。工作线程第 5.006–155.234 秒调档，持续 150.228 秒，phase=9 正常退出。FDVOTE、FDAPPLY 和 FDRESET 核对 8 票和三组请求 1014/702/1274 → 1118/910/1404 → 1014/702/1274 MHz。
- LVTS 原始计数 15152–16429，295 个暂缺采样。USB 226 个有效值 30.854–47.712 °C、46 个暂缺。首次 USB 采样 9 路有效，30.854–32.476 °C，低于 cf 首轮 33.343–35.046 °C 与次轮 34.574–35.933 °C。起温较低可能延长调档，先保留两组配置。
- 7680 MiB 窗口验证通过，5 GiB 共 1310720 页同时取得、写入和回读，分段 122247 + 1188473，最低空闲 567750 页，fault=0，3.018191 秒。G720 图层在第 4 帧通过验证。182.444 秒确认 IDLE，182.946 秒确认 OFF。184.806 秒取回 GPU1，362 条事件与 pmsg 一致，193.84 秒复读计数 0/0。
- 首次提交 126.975085 秒，首个非黑帧 132.565839 秒。47 个提交间隔中位数 69.078 ms，44 个非黑 BUSY 间隔中位数 57.357 ms。DCS 1500、512、1500 分别 0.095、0.096、0.095 ms。ECM 两次截屏无丢包，SSH exit=0，Setup 窗口末存活。早期 LBA 1 一次 UFSERR 0x60102 已恢复。
- 第 335 秒 ADB，第 347 秒 Android A Enforcing，boot_b 全量回读一致。Data 13 个有效检查点，xid 9163 → 9321，仅 .GlobalPreferences.plist 对象及内容变化，四份偏好均可解析，独立复读五项一致。

### F46cg 第二轮与四次启动对照

复用同一份签名 boot_b，未重刷。第 22.700 秒 GPU 启动前已见 `ring=2 armed=0`。保留日志签名保护，未触发快速复位。ACM 和 WinUSB 窗口为 83.136–203.170 秒，SSH exit=0。GPU1 自带 CRC，只用于证明显示与关电。本轮不计入整机 CRC、逐核 PAC、内存扫测或全程调档通过次数。

- G720 运行固定 AIR 经 NativeMetal、NIR 和 Mesa 编译的 Valhall 程序，CSF 队列 224 字节，sync=1。32×24 共 768 个像素和 48 个行保护值全部相符。CPU 将结果放入 IOSurface 提交路径的两份扫描缓冲，分别读回匹配 12288 像素。第 4 帧完成 DSI BUSY 周期与 GSCAN。尚未实现 GPU 直接写 IOSurface 或通用 Metal 合成。
- L2 就绪时先完成命令 17 的 MFG2_BEFORE_OFF 通知，活动计数 2，L2 关闭后为 1。命令 7 到达 0x56，第 182.173 秒确认 IDLE，命令 6 在第 182.675 秒确认关电。第 185.804 秒取回 11596 字节 GPU1，耗时 6.5 ms。两次复查均为 0/0，末次在 194.840 秒，dvfs=0x122。两轮各有 362 条事件，双轮 `--air --scanout --power released --timing --compare-bgra` 通过。重复范围为不同启动各一个任务。
- 16 路 LVTS 首次全有效，33.246–34.865 °C。17 组共 227 个有效值，最高 49.938 °C，45 个暂缺。第 28.732 秒起采到升档，167.733–167.735 秒仍为 1118/910/1404 MHz，179.775–179.777 秒已恢复 1014/702/1274 MHz。采样间隙内的准确退出时间和原因未知。
- 第 758 秒 ADB，第 770 秒 Android A Enforcing，64 MiB boot_b 全量回读与首轮签名镜像一致。无 pmsg。Data 13 个有效检查点，xid 9321 → 9531。跨启动比较中，`.GlobalPreferences.plist` 对象和内容均变化，`com.apple.springboard.plist` 仅对象变化。四份偏好均可解析，回切后独立复读五项的对象和内容全部一致。

| 启动 | 中间组票数 | 首次提交（秒） | 首个非黑帧（秒） | 47 个间隔中位数（ms） | 三组调档证据 |
| --- | ---: | ---: | ---: | ---: | --- |
| F46cf 首轮 | 39 | 124.319144 | 131.381979 | 79.979 | 97.257 秒触发保护 |
| F46cf 第二轮 | 39 | 124.727116 | 129.324044 | 76.947 | 99.075 秒触发保护 |
| F46cg 首轮 | 35 | 126.975085 | 132.565839 | 69.078 | 150.228 秒，8 票恢复 |
| F46cg 第二轮 | 35 | 123.226070 | 130.268447 | 73.045 | USB 确认请求恢复 |

以上均取前 48 次连续提交，排除后续稀疏样本。起温和首屏内容可能影响间隔。保留 35 票作为候选，维持温控门限，默认档不变。后续在相近起温下复核封口日志，再评估同次启动第二个 GPU 任务。实机观感仍待集中确认亮度变化、实体按键和触控滑动。

### F46cg 跳过 Setup 助手实测（oobe1–oobe6）

复用现有 `F46cg` `boot_b`（`6d93f3d9c10f86b84d9c27c15607de899be18febd12f710644e4d4dce056c248`），零内核重编、零重刷、零 dylib 注入、未启用 `no-lc`、未修改 `/private/var/root/Library/Lockdown/data_ark.plist`。仅通过已有 USB SSH（`mobile` / uid 501）备份并修改 `/private/var/mobile/Library/Preferences/com.apple.purplebuddy.plist`（原 90 字节文件已备份为同目录 `.bak-f46` 并拉回本地，随时可恢复）。

| 轮次 | 操作 | 窗口与返回 | Setup 状态 | 关键结果 |
| --- | --- | --- | --- | --- |
| oobe1 | 92s 写入新 XML plist（此时 `SpringBoard` 已起） | `CRC ok`，120.036s，ADB 331s | `pid=292` 仍启动 | `Setup` 将文件覆写回 `lastPrepareLaunchSentinel`（`14:20:07`, `1`）；Data `xid=9709` |
| oobe2 | 165.5s 晚写新 XML plist（`Setup` 写完之后） | `CRC ok`，120.033s，ADB 332s | `pid=303` 仍启动 | 回 Android A 直读 `sdc93` 确认落盘 405 字节（`501:501`, `0600`）；`102.7s` 见 1 次 `VMERR error=10`（`pid=85`）；Data `xid=9871` |
| oobe3 | 冷启动复测持久化 plist，多帧抓图 | `ring=2 armed=0`，无 pmsg，ADB 757s | 全程 `pid=0` | `Setup.app` 未启动；iOS 27.2.1 将 plist 转为 208 字节二进制并保留全部 5 个跳过键，`lastPrepareLaunchSentinel[1]` 由 `1` 改为 `0`；`frame=53` 截获真实锁屏（`Tue 29 Dec` / `6:20` / `Swipe up to unlock`）；`reports=168`、`frame=77`（未抓到末帧）；机主反馈上滑进入 `passcode` 页；Data `xid=10617` |
| oobe4 | 冷启动观察（UFS 退至 `gear=1`） | `ring=3 armed=0`，USB 176s 超时，ADB 632s | 全程 `pid=0` | SSH 读回 `com.apple.springboard.plist` 证实 `oobe3` 使 `SBCoverSheetGesturalDismissalCount` 由 `2` 增至 `4`、`SBCoverSheetGrabberSuccessfulPullCount=1`；Data `xid=10703` |
| oobe5 | 1.5s 变化帧连抓（无人触摸，`reports=0`） | `ring=2 armed=0`，无 pmsg，ADB 757s | 全程 `pid=0` | `gear=4`；抓到 `frame=9`（亮屏锁屏+控制中心提示）、`frame=46`（提示渐隐）、`frame=80`（暗屏待机锁屏）；Data `xid=11003` |
| oobe6 | 1.5s 变化帧连抓（无人触摸，`reports=0`） | `CRC ok`，120.039s，ADB 331s | 未观测到 Setup | `gear=4`、`MCOMMIT 48/48` 非黑、`K70PAN/KSTATE/APPFAULT/APPTRAP/VMERR=0`；`AKSSTATE` 记录 `sel=7`（15）、`sel=0`（14）、`sel=17`（13）、`sel=35`（3）、`sel=14`（1）、`sel=10`（1, `0xe00002c7`）、`sel=107`（1, `0xe00002c7`）；Data `xid=11180` |

**当前边界与下一步：**
- `com.apple.purplebuddy.plist` 写入键为 `SetupDone=True`、`SetupFinishedAllSteps=True`、`SetupVersion=11`、`SetupState=SetupUsingAssistant`、`ForceNoBuddy=True`。
- 直读 `sdc93`（`xid=11003`）已确认 `/mobile/Library/SpringBoard/IconState.plist`（992 字节，含 `buttonBar`、`iconLists`、`today`）已生成；`/keybags` 存在但无 `systembag.kb` 与 `backup`；`/root/Library/Lockdown/data_ark.plist` 仍无 `-ActivationState`。
- **尚未拍到解锁后的桌面或 `passcode` 实机截图。** 机主回忆 `oobe3` 上滑进入 `passcode` 页，源码核查发现 `drivers/RothkoRamMedia/NativeLegacyDisplay.cpp` 的 `native_aks_lock_state()` 仍返回 `0`（已解锁），而非 `NativeKeyStoreEvents.cpp` 注释中对应“无密码”的 `3`（`kMobileKeyBagDisabled`）。下一步优先拍实 `passcode` 页确认文案，并评估将 `native_aks_lock_state()` 改为 `3` 做单变量验证（同时留意 `data_ark.plist` 未激活状态及 `kIOHIDDigitizerEventFromEdgeTip`）。
- 手机已恢复 Android A（Enforcing），`boot_b` 保持 `F46cg`，云机未启动（保持 `TERMINATED` 留盘）。

### F46ch 无密码状态（`sls=3`）首进 iOS 27.2.1 桌面与 `Settings`

基于 `06c3bc1`，单变量改动 `drivers/RothkoRamMedia/NativeLegacyDisplay.cpp`（提交 `f49ee92`）：仅将 `native_aks_lock_state()` 由 `0` 改为 `3`（`kMobileKeyBagDisabled` / 无密码）。未改 `no-lc`、未注 dylib、未绕过 AMFI、未改 `data_ark.plist`。复用 `23052cf` RELEASE FD，主机测试 `test_trace.py gcc` 与 `test_closed_boundary.py` 通过，18 份 IIG 一致，严格预链接 0 缺失、0 存根、264 分支。离线载荷 SHA-256 为 `5d7dc933a6a00df2fddc601e4cc39655e0a8794175c54445dc3bc3fe2bdc8888`，本地签名镜像 `boot.lab.bin` SHA-256 为 `f4b4b3b26e78fe6e8d36d9592428f1da2ccc892699de09baba72f47c832fb268`（AVB 校验通过）。仅刷 `boot_b`（保留 `K70U-F46cg` 镜像可供回退），云机 `k70u-f46a-1229` 已确认 `TERMINATED` 留盘。

| 轮次 | 窗口与返回 | 锁屏 / 交互 | 故障与数据 | 调档（保护退出） |
| --- | --- | --- | --- | --- |
| F46ch 首轮 | `CRC ok`，120.035s，ADB 341s | `reports=0`；底部文字由 `Swipe up to unlock` 变为 **`Swipe up to open`**（`frame=10/42/75`）；该帧右上角电池图标暂未画出 | `Setup not observed`、`MCOMMIT 48/48` 非黑、47 间隔中位数 76.248 ms、`K70PAN/KSTATE/APPFAULT/APPTRAP/VMERR=0`、`UFSERR=1`、八核 PAC 通过；Data `xid=11333` | `phase=4`（102.246s，`sensor=13 valid=0 raw=15268`），`check_smp.py` 退出码 2 |
| F46ch-r2（复用 `boot_b`） | `CRC ok`，120.038s，ADB 331s | 机主上滑直达 **iOS 27.2.1 桌面**（`frame=113/190`：状态栏 `6:21` 与电量图标恢复，`Settings`、`Search`、Dock `Phone`）；负一屏小组件（`frame=145/186`）；Spotlight + 全键盘（`frame=160/179`）；点开完整 **`Settings` 主界面**（`frame=203`） | `HID reports>=218`（down=21, up=20, err=0）、`MCOMMIT 49/49` 非黑、47 间隔中位数 79.375 ms、`K70PAN/KSTATE/APPFAULT/APPTRAP/VMERR=0`、`UFSERR=1`、八核 PAC 通过；Data `xid=11565` | `phase=4`（108.479s，`sensor=10 valid=1 raw=14999`），`check_smp.py` 退出码 2 |

**当前边界与已知现象：**
- **桌面仅显示 2 个应用（`Settings`、`Phone`）**：`core` 已有 `patches/xnu-12377/zzy-staged-system-apps.patch`（`staged-apps=1`）用于将 OS 卷 `/private/var/staged_system_apps` 拷入 Data，当前 K70U 构建尚未启用。
- **`Settings` 视觉瑕疵**：`frame=203` 中各行左侧图标呈蓝色虚线 `[?]` 占位符，底部 `Privacy & Security` 过渡帧与 `Search` 条短暂重叠；`frame=198` 启动过渡帧出现短暂白屏横线撕裂。
- **调档与 GPU**：两轮 `F46ch` 因温控保护提前退票（未跑满 150s），首次整理时未复跑 `check_offscreen.py`，r2 补验见下文。
- **设备状态**：手机已自动回到 Android A（Enforcing），`boot_b` 全量回读与 `F46ch` 签名镜像一致，Data 13 个有效检查点且 `check_varstore.py` 校验通过。

**F46ch-r2 GPU 补验**　从 Android A 读取本轮保留的 pmsg，`boot_b` 仍与上面的签名镜像一致。用 `check_offscreen.py PMSG --air --scanout --power released --timing --compare-bgra tile.bgra` 验证，CRC 正确、无尾随字节，单次 EXTRACT=224，sync=1，768 像素和 48 个行保护值全部匹配。首次非黑提交为第 1 帧（126.449393 s），两层各回读 12288 像素，BUSY 周期完成，GREF 34 为 0/0。47 个相邻间隔中位数为 79.375 ms。仅有 pmsg 证据，未补取当轮 USB 记录。

### F46ci 同队列双提交预检

源码 [04c6223](https://github.com/ikun514/K70U-UniXNU-Port/commit/04c62233468075f1be5066c29dcb99853b47b531)。[构建选项与验收命令](linux-build.md#f46ci-同一-cs0-的两次提交)。本节记录 CPU 执行的布局测试和总线模型测试。XNU 下的真机提交需要单独的启动记录。

| 环境 | 验证结果 |
| --- | --- |
| Windows，Zig 0.14.1 | `test_csf` 和 `test_csf_submit` 在窄图、宽图、单 AIR 和双提交配置下通过。双提交模型覆盖首段超时与越界、第二段回退与停滞、流错误、标记错误以及独立计数缺失和重复。 |
| 日志 | `python -m unittest discover -s scripts/entry` 共 32 项通过，`test_trace.py` 通过。BootTrace 低日志模型在 pmsg 和 GPU1 分别保留 195 条计算记录，最后一条 GPIXEL 的 pair 为 382。旧版 F46cg 两路 362 条事件仍匹配。 |
| K70U，Android A，普通 shell | ARM64 静态程序读取本机 `/vendor/firmware/mali_csffw.bin`，识别 9 段、180 个普通页、64 个排除页、12 个共享页。计算布局使用 11 个表页，共 933888 字节。`test_csf_submit`、`test_gpu_capture`、`test_csf_shutdown` 和 `test_scanout_tile` 均通过。测试只写进程内存，临时程序已移除。 |

ARM64 测试使用以下参数交叉编译，保留 assert。仅对 `csf` 传入参数 `stdin` 并从本机固件重定向标准输入。它打印的 `insert=168` 来自最先执行的基本计算布局，随后断言双提交终点为 480。该值没有读取硬件 EXTRACT。

```sh
for t in csf csf_submit gpu_capture csf_shutdown scanout_tile; do
  zig c++ -target aarch64-linux-musl -static -std=c++17 -Wall -Wextra -Werror \
    -DROTHKO_LAB_GPU_TILE=1 -DROTHKO_LAB_GPU_AIR=1 -DROTHKO_LAB_GPU_PAIR=1 \
    -DROTHKO_LAB_GPU_RELEASE=1 -fno-exceptions -fno-rtti -O1 -UNDEBUG \
    kits/rothko/test_$t.cpp -o /tmp/android-ci-$t || exit 1
done
```

### F46ci 同队列双提交实测

[da4859b](https://github.com/ikun514/K70U-UniXNU-Port/commit/da4859bf8b3fd2b28a0811b1ed7693e223ddfbd4)，UEFI 23052cf，24B156，八核，4 KiB，7744 MiB 窗口。严格预链接缺失与存根均为 0，264 个分支与基线相同。

| 产物 | SHA-256 |
| --- | --- |
| F46ci.offline.bin | 9876b3b98069f4c63ab1ed800ce1c302fb0558fbc3f3fc771977e58e00040071 |
| K70U-F46ci/boot.lab.bin | e311cd6fb7adf0ad14b3033054850b59a200418b65d0817dae74bc637af8dc6f |

- 真机 CS0 在同一次上电中消费首段 168 字节，再从对齐位置 256 执行第二段 224 字节。两个独立标记和计数 1 均在 HALT、清缓存后读回。此次两段已预先放入环形缓冲，尚无运行中等待完成的证据。
- 第二段 AIR 生成的 32×24 BGRA8 与参考输出逐像素一致，48 个行保护值完整。第一个 IOSurface 交换的两份扫描缓冲各匹配 12288 个像素，DSI 状态 3，图块已退场。GPUEB 引用均归零。pmsg 和 WinUSB 直到 POWER_OFF 共 361 条事件一致。
- 第一帧非黑提交在 127.430793 秒，前 48 个提交均完成 BUSY 周期。相邻间隔中位数 72.859 ms，仅覆盖该段。USB 第 61 帧为锁屏，最后一次状态为第 72 帧、0 份触摸报告。未在本轮复验解锁。桌面合成仍走 CPU。
- 120.035586 秒窗口 CRC 正确，八核 29 次快照，5 GiB 内存校验完成。唯一 UFSERR 在最早的 GPT LBA 1 读取，stage 5、0x60102，sense 6 后重试成功。VST 2、VARMNT error 0 flags 24、RAMVAR 8/0/197。Data 有效检查点 13 个，最新 xid 从 11565 增至 11712。四个设置字典可解析，GlobalPreferences 与 SpringBoard 偏好对象和内容有变化，其余三项指纹一致。
- 仅刷 boot_b。自动回到 Android A，ADB 332 秒，系统就绪 347 秒，SELinux Enforcing，boot_b 完整读回匹配。复验见[构建与验收](linux-build.md#f46ci-同一-cs0-的两次提交)。

### N12 单次读取与两层写入预检

F46cj 打包后的改动。正常显示路径从 IOSurface 一次取出最多 64 字节，按 4992 和 4880 字节的行距写入两层，抽样时直接统计 RGB 非黑数。每行最后 16 字节独立处理，填充区不写入。保留原有显示 A/B 对照逻辑。DSI 未观察到完整 BUSY 周期时不发 GSCAN，不向 GPU 电源试验报告图块退场。

Windows 和真机 Android A 普通 shell 下的 ARM64 静态程序都通过 test_panel.cpp，覆盖 1220×2712、非对齐源、两种行距、尾像素、层间重叠、无效长度、地址溢出和写入范围。测试目标是普通进程内存，实际写合并映射耗时和连续交互仍需在 XNU 下测量。

~~~sh
zig c++ -target aarch64-linux-musl -static -std=c++17 -O2 -Wall -Wextra -Werror -UNDEBUG -fno-exceptions -fno-rtti drivers/RothkoRamMedia/Test/test_panel.cpp -o /tmp/rothko-layers
~~~

### F46cj 运行中同步与五个原版应用

[51b6035](https://github.com/ikun514/K70U-UniXNU-Port/commit/51b60354f8b587a7192cdae57c5c8a76223fe4c6)，UEFI 23052cf，八核，4 KiB，24B156。与 F46ci 相比加入运行中同步、0049 和 --lab-staged-apps。严格预链接缺失和存根均为 0，264 个分支与基线一致。后来的 N12 单次读取优化尚未进入该镜像。

| 产物 | SHA-256 |
| --- | --- |
| F46cj.offline.bin | dcc49432158d31389f5f76abee8afc2fb434fc02574bde13789855365dbdb0bf |
| K70U-F46cj/boot.lab.bin | cbaa2a0ed446ccb4aefc83a653ef2a738250373b83842125e3b715c19b330321 |

- GFENCE 在 EXTRACT 168 后首次观察到计数 1。之后才更新第二次 INSERT 到 480。两段命令仍为启动前放入。最终两个标记与计数、768 像素和 48 个行保护值正确，交换 1 的两层各匹配 12288 像素，DSI 状态 3，图块退场，关电后引用归零。pmsg 和 GPU1 匹配 363 条事件。使用[同步校验](linux-build.md#cs0-运行中同步)。
- 120.035551 秒窗口 CRC 正确。八核 29 份快照，5 GiB 内存校验通过。首个非黑提交 127.251140 秒，前 47 个相邻间隔中位数 50.942 ms，不等于桌面持续帧率。USB 第 78 帧为锁屏，第 127 帧显示桌面、Settings、Search、Phone，第 178 帧为白底带黑色短线，来源未定。最后观测到第 183 帧。两次电源键按放，117 份触摸报告，抽样按下与抬起各 18 次，无上报错误。
- APPSEED 2/0/17818063，APPFILES 595/126/0。Data 重开，xid 从 11712 增至 11862。Android A 读回五个包的标识与原版程序 SHA-256 均一致，全部仍在 staged_system_apps。没有 containers/Bundle/Application 和 datamigrator/migrate。四份设置字典可解析。现有迁移偏好存在，单凭存在无法判断迁移是否完成。下一步对照 [diting 的同版本初始化](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/patches/xnu-ios27/ios27-data-init-from-os.patch)，补安装目录和一次性迁移触发，保留已有桌面布局。
- 仅写 boot_b。自动回 A，ADB 335 秒，系统就绪 347 秒，SELinux Enforcing，boot_b 全量回读一致。首次 GPT LBA 1 读取 sense 6，重试后成功。未记录 APPFAULT、APPTRAP、KSTATE、VMERR、VRERR 或 BIOERR。

### F46ck 运行中追加命令与应用迁移

[7146f9f](https://github.com/ikun514/K70U-UniXNU-Port/commit/7146f9f64ebe1198b117df0609748f3867e95824)，UEFI 23052cf，24B156，八核，4 KiB，7744 MiB 窗口。包含 N12 单次读取、运行中追加 AIR 命令和 0050 一次性迁移请求。此镜像仍使用 2 GiB Data，早于后续 64 位容量改动。

| 产物 | SHA-256 |
| --- | --- |
| F46ck.offline.bin | 022c1d1200bb6ed8b77775e0e4aaa25a308c9f6e29e9507932a5b520bc6e24b6 |
| K70U-F46ck/boot.lab.bin | 87a525e7784bcc8bd9b76c5deb468d008149656bbc4b30ca5e658a606f86d863 |

- G720 首段 EXTRACT 168，首次轮询读到计数 1。此后 CPU 才在偏移 256 写入第二段 224 字节并发布，最终 EXTRACT 480。AIR 输出 768 个 BGRA8 像素和 48 个行保护值全部匹配。交换 1 的两层分别命中 12288 像素，DSI 状态 3，图块退场，GPUEB 两项引用归零。仍为两次固定计算，桌面由 CPU 合成。
- 首次非黑提交在 127.767490 秒，前 47 个相邻间隔中位数 50.516 ms。上一轮为 50.942 ms，单次短样本不足以归因于复制路径变化。USB 第 84 帧为锁屏，最后一次状态仍为第 84 帧、0 份触摸报告。本轮未验证解锁及应用交互。
- pmsg 与 USB 到 POWER_OFF 的 363 条记录逐项一致。八核 29 份快照，120.036461 秒窗口 CRC 正确，5 GiB 内存校验通过。48 次非黑提交都观察到 BUSY 周期。唯一 UFSERR 出现在最初的 GPT LBA 1 读取，stage 5、0x60102，之后挂载成功。未记录 APPFAULT、APPTRAP、KSTATE、VMERR、VRERR 或 BIOERR。
- APPSEED 3/0/0，APPFILES 0/0/0，未重复复制。APPMIG 2/0/0，已保存旧偏好并写入一次触发文件。Android A 回读时，Data 最新 xid 从 11862 增至 12052，有效检查点 13 个，四份设置字典可读。保存的偏好、重新生成的偏好和 migrate 均存在。IconState 和 DesiredIconState 仍在，找到一份 LastBuildInfo 和一个 LaunchServices 缓存，未找到 SystemAppState。五个包及主程序均验证通过，全部仍在暂存目录。下一步检查迁移进程与原版安装服务是否启动，区分请求未消费与安装失败，避免反复触发或清空桌面。
- 只刷 boot_b，332 秒 ADB 回来，348 秒 Android A 就绪，Enforcing，整分区回读一致。见[复验命令](linux-build.md#256-gib-持久卷接口与-f46ck-复验)。

### F46cl G720 读取与混合

[720f4ef](https://github.com/ikun514/K70U-UniXNU-Port/commit/720f4ef6b500a4b4048ca13166bf7c4ae1417740)，UEFI 23052cf，24B156，八核，4 KiB，7744 MiB 窗口。包括 64 位容量查询、0051 服务跟踪和 --lab-gpu-blend，仍为旧的 2 GiB Data。严格预链接无缺失和存根，264 个分支与基线一致。

| 产物 | SHA-256 |
| --- | --- |
| F46cl.offline.bin | e7f0f7e24ab14875f4660a75eba692ab7c2610ca4903996bd140ec4bc4350b4c |
| K70U-F46cl/boot.lab.bin | f570d4a1b7acedce03219e01d9ed6420ff78bb53d688a128b0312d677bd98d1a |

- 镜像里包含完整的 512 字节 [AIR 混合程序](../kits/rothko/metal/README.md#in-place-opaque-blend)。G720 从同一页读入 CPU 预填的两色棋盘格，与渐变色逐通道求平均并写回。首次运行中同步在 EXTRACT 168 观察到计数 1，随后在偏移 256 发布第二段。最终 EXTRACT 480，GPU1 与 LLVM 的 768 像素及 48 个边界值逐项一致。第一帧两层各读回 12288 个匹配像素，DSI 状态 3，退场后 GPUEB 两项引用归零。输入仍为合成图，尚未采样真实 IOSurface 的像素参与计算。
- 第 94 帧为锁屏，第 164 帧可见屏幕使用时间小组件，第 179 帧白底有短线。最后状态为第 198 帧，103 份触摸报告。USB 预览直接取自 IOSurface。两次启动的半分辨率预览按行检查，排除顶部 100 行和底部 50 行，取两端红色通道为 255、中间红色通道为 0 的连续段，忽略左右各 16 列。F46cj 第 178 帧、F46cl 第 179 帧分别有 457 和 417 段，起点和长度都是 8 个采样像素的倍数，折合 64 字节。将连续段拆为 8 像素单位后，本次 511 个位置有 510 个与上次重合。尚不清楚是否来自应用快照、绘制过程或缓存。下一轮用 usb_debug.py watch --settled 补采静止画面。
- 首次非黑提交 124.111211 秒，前 47 个间隔中位数 38.849 ms，不能外推为持续桌面帧率。49 条 MCOMMIT 均非黑且 BUSY 周期完整，364 条 GPU 与显示记录直到关电全部与 USB 匹配。触摸抽样 12 次按下和 12 次抬起，上报错误为零，电源键一对。
- APPMIG 3/0/0，已有保存的偏好，未重复发出请求。APPEXEC 记录 SpringBoard、datamigrator、installd、MobileInstallationHelperService、installcoordinationd 和 Preferences 的镜像激活均返回 0。没有 migrationpluginwrapper 或 datamigratorhelper 的匹配记录。插件本身可由进程加载，单靠这些事件无法确认其运行。设置能启动，未确认页面完整绘制。
- Data 从 xid 12052 推进到 12196，有效检查点 13 个，四份设置字典可解析。原有和新生成的迁移偏好、触发文件、两份桌面布局、LastBuildInfo 和一份 LaunchServices 缓存仍在。五个应用仍在暂存区，标识及主程序摘要正确。应检查 SystemAppMigrator 是否加载及何时访问暂存目录。
- 120.035157 秒窗口 CRC 正确，八核 29 份快照，5 GiB 内存校验通过。首次 GPT LBA 1 读取出现一次 0x60102，随后正常挂载，无 KSTATE、APPFAULT、APPTRAP、VMERR、VRERR 或 BIOERR。仅刷 boot_b。332 秒 ADB 恢复，347 秒 Android A 就绪，Enforcing，分区回读一致。

~~~sh
python scripts/entry/check_offscreen.py PMSG --pair --append --air --blend --scanout --power released --timing --match-usb GPU1 --compare-bgra blend.bgra
python scripts/entry/check_staged_apps.py PMSG --migration --services
python scripts/entry/check_varstore.py --diting ../UniXNU-diting --after 12052 --staged-apps --migration-state --validate-plists
~~~

### F46cm 首次混合真实 IOSurface 图块

构建于 `08e82de44811b102de637b4de2a95901e1343a14`，UEFI `23052cf`，24B156 arm64e，4 KiB 页，7744 MiB 窗口。F46cl 参数增加 `--lab-gpu-surface`。只写 boot_b，332 秒后恢复 ADB，347 秒后 Android A 就绪，B 镜像回读一致。

| 产物 | SHA-256 |
| --- | --- |
| F46cm.offline.bin | 2b8b5eafbac43e6fa4e01f560c813fd849d0892bb331d3aca56c24af9e8751bb |
| K70U-F46cm/boot.lab.bin | 534c94aab67d3f55b686a7f749f79be159087cdc22ce56691e2f560a9088a80c |

第 1 帧取到 32×24 图块，223 个非黑像素。G720 在 EXTRACT 168 同步后继续到 480。GBLEND 的两项掩码均为 0xffffff，768 个像素与 48 个保护值通过设备端检查。未记录原始像素。

**首个失败点**为显示端没有消费结果。MCOMMIT 1 在 123.891862 秒，早于 GQUIET 和 GREF 40，之后没有 GTILE 或 GSCAN。GREF 48 保留两项引用各 1，未封存 GPU1。缺少后续帧的逐次比较记录，无法确定哪一处像素变化。下一轮只在原始帧等待就绪，记录 GWAIT 并保留超时回退。没有把本轮计入送显成功。

- 第 102 帧为锁屏，本轮无触摸报告。窗口 120.036047 秒，CRC 正确，48 次非黑提交均观察到 BUSY，47 个间隔中位数 38.593 ms。八核 29 次采样、5 GiB 内存扫描通过。调频请求从 7.761 秒持续至 155.131 秒，147.370 秒未达 149 秒下限。八核 FDRESET 均与基线相同。
- 首次 GPT LBA 1 出现一次 0x60102，之后 Data 重新挂载。无 KSTATE、APPFAULT、APPTRAP、VMERR、VRERR 或 BIOERR。APFS 最新有效事务 12348。五个应用仍在暂存区，标识与可执行文件校验通过。重建的迁移偏好文件与保存件字节相同，触发文件仍存在。
- 观察到 SpringBoard、datamigrator、installd、MobileInstallationHelperService 和 installcoordinationd 激活。APPLOOK 只捕获应用目录和迁移偏好文件各两次成功查找。相对路径、缓存命中或其他访问方式可能绕开此观察点，不能据此断言插件从未运行。

~~~sh
python scripts/entry/boot_trace.py PMSG
python scripts/entry/window_summary.py PMSG
python scripts/entry/check_smp.py PMSG --cpus 8 --core-sample
# 以下两项预期失败，分别缺少送显和足够长的调频时间
python scripts/entry/check_surface.py PMSG
python scripts/entry/check_smp.py PMSG --cpus 8 --core-sample --all-votes --mid-900
python scripts/entry/check_staged_apps.py PMSG --migration --services
python scripts/entry/check_varstore.py --diting ../UniXNU-diting --after 12196 --staged-apps --migration-state --validate-plists
~~~

### F46cn 首帧 IOSurface 混合与送显

构建于 `9ebdff82239e3a63dd4378aeb1d68f35cf884688`，UEFI `23052cf`，24B156 arm64e，4 KiB 页，7744 MiB 窗口，参数同 F46cm。仅刷 boot_b，335 秒 ADB 恢复。原采集进程在记录 ADB 恢复后结束，随后单独确认 Android A 完成开机、SELinux Enforcing、B 槽完整回读一致并取出本次 pmsg。

| 产物 | SHA-256 |
| --- | --- |
| F46cn.offline.bin | 50f541f2a7f17d349a54f6c11849fa9ece64de32fcbbd65892a184f54ca51170 |
| K70U-F46cn/boot.lab.bin | 96b45fe4c054a712ce74122b374c533093a898f786d039614e4f7282bb8ef380 |

- 第 1 帧的 32×24 图块含 83 个非黑像素。G720 先完成同步标记，再执行混合。24 行结果与 48 个保护值全部通过。显示端在普通复制之后等了 18426 微秒，GWAIT 标志为 3，表明结果已就绪且原图块内容未变。该时间包含调度和复位，不能作为着色器执行时间。
- 第 1 帧两份显存各读回 768 个匹配像素。127.146007 秒完成 DSI BUSY 周期，队列确认 GSCAN。GPUEB 引用最终为 0/0，至 POWER_OFF 为止的 174 条 GPU 和显示事件与 USB 完全一致。USB 屏幕预览只采集源图，不能用来确认最终面板颜色。
- 48 次非黑提交，47 个间隔中位数 52.396 ms。只加速了第一帧的小图块，其余仍为 CPU 合成。下一步在同一个活跃队列连续提交多帧，分别测量等待时间与送显情况。
- 八核 29 次采样，调频持续 150.095 秒并恢复。120.034310 秒窗口 CRC 正确，5 GiB 内存扫描通过。首次 GPT LBA 1 一次 0x60102 后挂载成功，无 KSTATE、APPFAULT、APPTRAP、VMERR、VRERR 或 BIOERR。没有触摸报告。Data 最新有效事务 12555，五个应用仍在暂存区，迁移偏好与保存件字节相同。

~~~sh
python scripts/entry/check_surface.py PMSG --match-usb GPU1
python scripts/entry/check_smp.py PMSG --cpus 8 --core-sample --all-votes --mid-900
python scripts/entry/check_memory_window.py PMSG --window-mib 7744 --sweep
python scripts/entry/check_varstore.py --diting ../UniXNU-diting --after 12348 --staged-apps --migration-state --validate-plists
~~~

### F46co 三帧共用一个命令组

构建于 `fdd18b5332ed9384ec6cd05b19100b74a9115b7e`，UEFI `23052cf`，24B156 arm64e，4 KiB 页，7744 MiB 窗口，F46cn 参数加 `--lab-gpu-stream`。只刷 boot_b，332 秒恢复 ADB，347 秒 Android A 就绪，B 槽读回一致。

| 产物 | SHA-256 |
| --- | --- |
| F46co.offline.bin | 6b59f3b6e2e897f476dcea9aa386fd8ee030de513af193f8a79525c4d6319c1c |
| K70U-F46co/boot.lab.bin | 77d3f6f178b076e7a747557c912661b10563c84e284194b0fea4845539a248c9 |

| 帧 | 输入非黑像素 | EXTRACT | 累积同步计数 | 主层与紧凑层匹配数 | MCOMMIT 秒 |
| --- | --- | --- | --- | --- | --- |
| 1 | 104 | 480 | 1 | 768 / 768 | 123.427703 |
| 2 | 292 | 736 | 2 | 768 / 768 | 123.716531 |
| 3 | 292 | 992 | 3 | 768 / 768 | 123.890947 |

- 三份 GBLEND 均为双 0xffffff，三个 GWAIT 均为 0 微秒、标志 3。显示线程完成整帧复制时结果已可用，零等待不代表 GPU 零耗时。三帧均有 GSCAN。仅处理 32×24 的区域。
- **首次失败在收尾**。第三份结果已校验，等待第三次送显确认时 GSTREAM 报 completed=2、reason=6、450859 微秒。GQUEUE 已到 992 且终止，状态为 7。GREF 40 后才出现第三次 GSCAN，GREF 48 持有 1/1，没有 USB 封存。下版先结束命令组，最终供电释放仍须等三次 GSCAN，保留 450 ms 的工作预算。
- 120.036474 秒窗口 CRC 正确，八核 29 份快照，5 GiB 内存扫描通过。48 个非黑 BUSY 周期，间隔中位数 38.227 ms，本轮没有触摸输入。最初 GPT LBA 1 一次 0x60102 后挂载成功，无 KSTATE、APPFAULT、APPTRAP、VMERR、VRERR 或 BIOERR。Data 最新有效事务 12715，五个应用仍在暂存区。回到 Android A 后另用静态 AArch64 版 test_panel.cpp 在普通内存验证增量复制，未访问面板。

~~~sh
python scripts/entry/boot_trace.py PMSG
python scripts/entry/window_summary.py PMSG
# 本轮未关电，预期失败
python scripts/entry/check_surface.py PMSG --stream
python scripts/entry/check_varstore.py --diting ../UniXNU-diting --after 12555 --staged-apps --migration-state --validate-plists
~~~

### F46cp 三帧送显后关电

源码 `290bb97ca5ebc53b70d79d8f778c9cdde05c94af`，UEFI `23052cf`，24B156 arm64e 4 KiB，7744 MiB 窗口。沿用 F46co 参数，增加 `--lab-damage`。第三份结果校验后结束命令组，释放供电前仍要收到全部三次显示确认。仅更新 boot_b，332 秒后 ADB 返回，347 秒 Android A 就绪，回读匹配，SELinux Enforcing。

| 产物 | SHA-256 |
| --- | --- |
| F46cp.offline.bin | 62a6a195dbbed8222ee183e4a0b79984ce892c3bedb8a5186759369cf24e48f5 |
| K70U-F46cp/boot.lab.bin | daad295efc9cbe8fa83ba031a6586a2f1f3ba5ec1c4746d52172beb68e18dd08 |

| 帧 | 输入非黑像素 | EXTRACT | 累积同步计数 | 两层匹配像素 | MCOMMIT 秒 |
| --- | --- | --- | --- | --- | --- |
| 1 | 103 | 480 | 1 | 768 / 768 | 124.284867 |
| 2 | 292 | 736 | 2 | 768 / 768 | 124.414460 |
| 3 | 292 | 992 | 3 | 768 / 768 | 124.484232 |

- PMSG 与 USB GPU1 截至 POWER_OFF 的 189 条事件一致。每帧 48 个边界值及 GSCAN 通过。GSTREAM completed=3、reason=0，耗时 224051 微秒，包含等帧时间。三次 GWAIT 均为零，只表示 CPU 复制后无需再等。GREF 34 为 0/0。G720 只将实时 IOSurface 的 32×24 区域与测试渐变混合，CPU 负责桌面合成与两层写入。
- 第四帧全量建立历史，第五帧开始按块比较。前 48 帧每层合计写入 53105728 字节，两层省去 1164306304 字节写入（91.64%），不含历史维护开销。第 5 至 48 帧复制耗时中位数 17.216 ms。47 个 BUSY 周期间隔中位数 45.741 ms，F46co 为 38.227 ms。两次启动负载不同，尚无加速结论。
- 窗口 120.033087 秒，CRC 正确。八核 29 份快照，CPU4 投票 27 → 35 → 27，5 GiB 扫描通过。USB 在 201.857 秒记录到第 311 帧、342 份输入报告。源图预览可见桌面和应用资源库，菜单和键盘一度重叠。Preferences 的三个 PID（381、394、423）均在 exec 成功后出现 CHILD status=5、namespace=2、reason32=5，三次均以 SIGTRAP 退出。旧探针未覆盖设置，不能从缺失 APPTRAP 推断正常。触摸到显示延迟尚未测量。
- 最早一次 LBA 1 的 0x60102 仍在，随后 Data 挂载成功，最新有效事务 12871。datamigrator、installd、MobileInstallationHelperService 和 installcoordinationd 均有 exec。迁移偏好与备份相同，触发文件和五个暂存应用仍在，未证实安装。

~~~sh
python scripts/entry/check_surface.py PMSG --stream --match-usb GPU1
python scripts/entry/window_summary.py PMSG
python scripts/entry/check_smp.py PMSG --cpus 8 --core-sample --all-votes --mid-900
python scripts/entry/check_memory_window.py PMSG --window-mib 7744 --sweep
python scripts/entry/check_staged_apps.py PMSG --migration --services
python scripts/entry/check_varstore.py --diting ../UniXNU-diting --after 12715 --staged-apps --migration-state --validate-plists
~~~

### F46cq 设置闪退定位

源码 `991e97ca147fba6f7890dc82ad375ac5f6fbc5ab`，UEFI `23052cf`，启动参数同 F46cp。加入 0053，增量路径复用已统计的非黑像素数。仅更新 boot_b，332 秒后 ADB 返回，347 秒 Android A 就绪，完整回读匹配，SELinux Enforcing。

| 产物 | SHA-256 |
| --- | --- |
| F46cq.offline.bin | d9f981266e87cbd54d25a87d374bff3ad374ab7510f781d04ffedee896b5ae93 |
| K70U-F46cq/boot.lab.bin | bd290383c5c0eb9d6ae6124a1ae32bee070d3e26467552d14d40a5e47323c66d |

- **首个已定位的设置故障**。PID 317、351 分别在 129.368145 和 134.853175 秒完成 exec，均以 SIGTRAP 退出。两次 ESR 0xf2000001。两份系统报告各有 186 帧，前 16 帧与各自退出栈全部匹配。共看到九份 Preferences 报告均指向 `_IconServices_SwiftUI + 0x5eec`。用本轮报告的映射基址，不借用其他启动的偏移。0054 在此版之后才加入。
- 24B156 的调用路径经过 SwiftUICore 的 Image.ImageViewChild.updateValue()。图像尺寸或缩放不同时，先得到非空原图，再请求 IFGraphicsContext 的 bitmapContextWithSize:scale:derivePixelFormatFromCGImage:。两份寄存器快照均为原图非空、上下文及重绘后图像为空。+0x5e5c 处的空值分支抵达 +0x5eec。尚未查清上下文创建失败的原因。下一步需要记录重绘尺寸、比例、像素格式与创建结果。保留原始异常行为。
- 188 条 PMSG 与 USB 事件逐条匹配。三帧输入非黑像素 83、292、292，EXTRACT 480、736、992，两层各 768 像素和 48 个边界值通过。GWAIT 6950、0、0 微秒，GSTREAM 3/0、254015 微秒。三次 GSCAN，GPUEB 正常释放。此版为 32×24 渐变混合。后续双层 source-over 程序未参与本次启动。
- 125.152466 秒首个非黑提交，前 48 帧跨度 2.440012 秒，47 个间隔中位数 39.124 ms。增量复制中位数 15.684 ms，双层省去 1162005120 字节写入。仅比较启动期样本，未测到持续桌面帧率。窗口末 USB 记录第 101 帧、19 份触控报告，源图可见桌面设置、电话图标。
- 120.037903 秒窗口，CRC 正确，八核 29 次快照，CPU4 投票恢复，5 GiB 扫描通过。启动早期一次 LBA 1 错误 0x60102，Data 成功重开，最新有效事务 13074。五个应用仍在暂存区。

~~~sh
python scripts/entry/check_surface.py PMSG --stream --match-usb GPU1
python scripts/entry/window_summary.py PMSG
python scripts/entry/check_memory_window.py PMSG --window-mib 7744 --sweep
python scripts/entry/check_smp.py PMSG --cpus 8 --core-sample --all-votes --mid-900
python scripts/entry/check_staged_apps.py PMSG --migration --services
python scripts/entry/check_varstore.py --diting ../UniXNU-diting --after 12871 --preferences-pmsg PMSG --migration-state --staged-apps --validate-plists
~~~

最后一项只从 Android A 读取项目 Data，需保留对应的系统崩溃报告。仅比较本次记录内的进程号、信号、异常地址和全部已采集栈帧。重名旧报告不能单独证明当前启动遇到了相同问题。

### F46cr G720 实时画面混合

源码 `5986bf1c747e1b2dd9fe96350263a7f782114686`，UEFI `23052cf`，在 F46cq 的配置上启用 `--lab-gpu-over`。仅更新 boot_b。

| 产物 | SHA-256 |
| --- | --- |
| F46cr.offline.bin | 001eef954daae01f26913435ef98082ffe1a6ba3859a13c9f777ebe27a836f5a |
| K70U-F46cr/boot.lab.bin | 24dbc9fe46616a1733797a544f9c6b3bd1f903471d1314cbfb34aac4f3e61965 |

取同一位置的 32×12 像素。首帧背景为黑色，后两帧背景取上一次提交时保存的原始画面。CPU 给当前 IOSurface 的 RGB 预乘指定透明度。G720 在独立工作页上做 source-over。CPU 校验、回写并送显。此路径仅测试三次小区域淡入，尚未接入系统图层合成或应用 Metal 请求。

| 帧 | 前景 alpha（满值 255） | 与背景不同的输出像素 | 复制后额外等待 |
| --- | ---: | ---: | ---: |
| 1 | 96 | 47 | 0 µs |
| 2 | 160 | 89 | 0 µs |
| 3 | 224 | 86 | 0 µs |

- 每帧核对 384 个结果、384 个只读前景像素、48 个边界值及两份送显副本。三次派发完成，GSTREAM reason=0，耗时 272347 µs，含等待后续画面的时间。零额外等待不代表 GPU 零耗时。
- PMSG 与 USB GPU1 截至关电的 191 条显示及 GPU 事件一致。GREF 34 的 power 和 active 均为零。首帧非黑提交在 126.622000 秒。前 48 次提交跨度 3.084715 秒，47 个间隔中位数 40.159 ms，第 5 至 48 帧复制耗时中位数 20.418 ms。没有测量触摸延迟，也没有证明性能提升。
- 窗口 120.039225 秒，CRC 正确。八核 29 份快照，CPU4 投票 27 → 35 → 27，5 GiB 扫描通过。0054 成功记录一次共享缓存布局。未操作设置，不能据此判定闪退已修复。
- 启动早期 LBA 1 一次 0x60102。335 秒 ADB 返回，347 秒 Android A 就绪，boot_b 完整回读匹配，SELinux Enforcing。Data 最新有效事务 13208，四份设置字典可读。迁移触发文件仍在，五个应用的身份与可执行文件摘要匹配，均留在暂存区。

~~~sh
python scripts/entry/check_surface.py PMSG --stream --over --match-usb GPU1
python scripts/entry/window_summary.py PMSG
python scripts/entry/check_memory_window.py PMSG --window-mib 7744 --sweep
python scripts/entry/check_smp.py PMSG --cpus 8 --core-sample --all-votes --mid-900
python scripts/entry/check_varstore.py --diting ../UniXNU-diting --after 13074 --migration-state --staged-apps --validate-plists
~~~

### F46cs 只读应用目录

源码 `43a3c9d162913972b499e6bafd333859321ca88f`，UEFI `23052cf`。F46cr 的构建配置保留 G720 混合，打包时改用 `--lab-app-view`，不启用 `--lab-staged-apps` 或 `--lab-app-migration`。仅更新 boot_b，335 秒 ADB 返回，347 秒 Android A 就绪，boot_b 完整回读匹配，SELinux Enforcing。

| 产物 | SHA-256 |
| --- | --- |
| F46cs.offline.bin | a1e93fd652252ec6a68d85eab7bf3883ee34b14b5d02bd341f16989390cea6d6 |
| K70U-F46cs/boot.lab.bin | de889794f223109eb9f0ff00a6fd4ddcf13d72f5ff58e48786672674acaf7078 |

- 在 Data 挂载前，用只读 bindfs 将原始 OS 的 staged_system_apps 叠加到 /Applications。原始目录的 52 个应用与 /Applications 的 222 个条目无忽略大小写的同名项。没有使用可写的 Data 暂存目录作为挂载源。
- APPVIEW 5/0，挂载 Data 后 APPLIVE 127/0。Preferences 和 MobilePhone 来自下层只读 APFS，五个待测应用的主程序来自上层只读 bindfs。installd PID 293 在 130.654080 秒开始成功查找 Calculator.app，在 130.655712 秒首次成功查找其 Info.plist。未观察到五个目标主程序的 APPEXEC。触控后的应用资源库和搜索列表仍只显示电话、设置。下一步查 installd 枚举后的注册决定及 LaunchServices 更新，不根据目录可见性判定安装成功。
- APFS 最新有效事务 13208 → 13341。前后对照均为单份 LaunchServices 缓存，Preferences、MobilePhone 路径分别出现 4、8 次，五个目标应用均为零。此前缓存中已有五个 bundle ID，因此它们不能单独证明注册。Data 中五份原有暂存应用仍然可读。启动早期 LBA 1 的 0x60102 仍在。
- 第一帧非黑提交 126.584451 秒，47 个间隔中位数 38.826 ms，至少 256 份输入报告。USB 和 PMSG 关电前的 192 条事件一致。三帧通过读回、双份送显及关电检查，但完整的 `--over` 检查失败。三帧与背景相异的像素为 0、89、89。第一帧有 49 个非黑输入，可能在乘以 96/255 时全被舍入为零。原始像素未记录。主机回归使用 49 个通道值为 1 的像素复现这一边界，修复见 `2c4fd78`，待真机复验。

~~~sh
python scripts/entry/check_staged_apps.py PMSG --view --services
python scripts/entry/check_varstore.py --diting ../UniXNU-diting --after 13208 --app-paths --validate-plists --staged-apps
python scripts/entry/check_surface.py PMSG --stream --over --match-usb GPU1
~~~

最后一个命令在 F46cs 应拒绝首帧零变化。F46cs 未包含之后的 GWORK 计时、格式限制和首帧选择修复。

### F46ct 应用注册与 G720 计时

源码 `6b38638ebdc9db86eaa84e0b2a68512fe924f29b`，UEFI `23052cf`。沿用 F46cs 的 `--lab-app-view` 与 G720 双层混合，打包时加 `--lab-ls-rebuild`。仅在 Data 重新挂载、七项路径检查全通过、目标唯一且元数据符合预期时，尝试将旧缓存排他改名到同一卷的保留位置。保留文件存在时跳过，不循环重建。实验代码不改图标布局、同意记录和迁移偏好。首次仅刷写 boot_b，第二次直接选择同一 B 槽。

| 产物 | SHA-256 |
| --- | --- |
| F46ct.offline.bin | dd040e3913617a4ea57ba2f8599cfe6bfb1c424ad4b03e6b1ac98f5ba23010d3 |
| K70U-F46ct/boot.lab.bin | 69e0df2fb9cd63cdd12fb0b3af840ac5cc66992bb3d5a3cc11ed891b599ea805 |

**首次启动**　APPVIEW 5/0、APPLIVE 127/0、APPLS 2/0。installd 在 99.593333 秒成功查找计算器 Info.plist，PID 120 在 107.627677 秒成功查找主程序。Data 事务 13341 → 13736。同一检查点保留原来 10,108,928 字节的缓存，另有一份 11,489,280 字节的新缓存，内容不同。

| /Applications 下的路径命中次数 | Preferences | MobilePhone | Calculator | Contacts | Files | MobileCal | MobileTimer |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 原缓存 | 4 | 8 | 0 | 0 | 0 | 0 | 0 |
| 新缓存 | 4 | 8 | 3 | 2 | 1 | 7 | 4 |

五个应用的 Data 暂存副本仍在。路径计数不能证明图标已展示或主程序已启动。锁屏首帧提交于 176.897049 秒，GWAIT 等待 32,420 微秒后超时，未见 GSOURCE 或 GWORK。此时已超出工作线程的 140 秒绑定窗口，未触发 G720 核验。保留失败记录。332 秒 ADB 返回，347 秒 Android A 就绪，boot_b 回读匹配，SELinux Enforcing。

**第二次启动**　同一镜像，无重新刷写。锁屏首帧 128.075753 秒，前 47 个相邻提交间隔中位数 44.768 毫秒。这一采样只覆盖启动动画。

| 帧 | 透明度（255 为不透明） | 与背景相异的像素数 | 提交至观察到同步（微秒） | 刷新及校验（微秒） | 送显端等待（微秒） |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 | 96 | 317 | 134 | 191 | 1162 |
| 2 | 160 | 335 | 113 | 172 | 0 |
| 3 | 224 | 335 | 122 | 187 | 0 |

G720 在同一指令流组内完成三次前后帧局部混合。每帧 384 个输出像素、384 个保留像素、48 个保护值以及两份送显副本均通过校验。GSTREAM 总计 223,257 微秒，包含等待下一帧。GWORK 是 CPU 侧分段计时，包含调度、轮询与校验。它不能直接给出着色器耗时。桌面主合成仍由 CPU 完成。

首次启动因首帧过晚，等待了一次没有机会启动的任务。`b14a13c` 让采样和工作线程共享首次绑定时间范围，已开始的流可完成余下各帧。`d97517e` 将 3,456 字节小块按缓存行批量失效，仍检查每个像素和保护值。这两项都晚于 F46ct，只有主机结果。

USB GPU1 与封存 PMSG 截至 GPUEB 关电的 194 条显示和 GPU 事件完全一致。MDIRTY 的 48 次复制中位数为 25.712 毫秒。启动期未收到触控报告，最后一次状态为第 99 帧。本轮只看到锁屏，没有目标应用的 APPEXEC。

**持久性失败**　第二次启动的 APPLS 3/0 表明旧缓存仍受保护、重建请求已跳过。installd 在 135.279334 秒再次找到计算器 Info.plist。但事务 14086 的活动缓存降至 10,158,080 字节，上表七项计数回到 4、8、0、0、0、0、0。同目录中与之配对的 SystemDataOnly 缓存为 11,461,864 字节，七项计数仍为 4、8、3、2、1、7、4。两份缓存的文件名后缀相同，inode 各自独立。IconState 和 DesiredIconState 各包含全部七个标识，每个一次。不能把已存布局当作显示证明，也不能把首次缓存重建当作安装完成。尚不能从两份快照确定更改发生在哪个进程。下一步查找系统安装服务与缓存更新的顺序。保留两份缓存，不在每次启动时强制重建。

**共同检查**　两轮均通过 5,120 MiB 内存扫描及 8 核采样。首次调频持续 147.846 秒，未通过 149 到 151 秒的验收，第二次为 150.051 秒。两次均恢复原请求。各有一次启动早期 LBA 1 错误 0x60102。未见 KSTATE、APPFAULT、APPTRAP、VMERR、VRERR 或 BIOERR。第二次同样在 332 秒 ADB 返回、347 秒 Android A 就绪，boot_b 回读匹配且 SELinux Enforcing。

以下 GPU 验收命令使用第二次的两份记录，首次没有 GPU1。布局和缓存配对统计由 `82450f9` 和 `f785263` 的主机工具补充。

~~~sh
python scripts/entry/check_staged_apps.py PMSG --view --rebuild --services
python scripts/entry/check_varstore.py --diting ../UniXNU-diting --after 13341 --migration-state --app-paths --validate-plists --staged-apps
python scripts/entry/check_surface.py PMSG --stream --over --work --match-usb GPU1
~~~

### F46cu 批量读取与应用缓存访问

构建版本 `0d3a60a464f4eb2f85f151cf5520a28cdde12e9f`，UEFI `23052cf`。沿用 F46ct 的 120 秒窗口、八核和双层合成，保留 `--lab-app-view`，不启用重建或迁移。只更新 boot_b。

| 产物 | SHA-256 |
| --- | --- |
| F46cu.offline.bin | 1b89af65408064345f39d9a245e6c920f96d7b3d9cee1080a9fe76d5d331beae |
| K70U-F46cu/boot.lab.bin | 63fffdb88e1db8447f87ace9e31ca6b5568eb6f79c0c30400d88f8d679cdaa9a |

| 帧 | 提交至同步（微秒） | 刷新及校验（微秒） | 送显等待（微秒） | 与背景相异的像素 |
| --- | ---: | ---: | ---: | ---: |
| 1 | 123 | 57 | 0 | 53 |
| 2 | 119 | 35 | 0 | 89 |
| 3 | 132 | 50 | 1 | 89 |

工作线程在 GPU 刷新并核对完成标志后，对 3,456 字节结果区按缓存行做失效操作，最后统一等待一次屏障。旧路径读取 432 个 64 位值时每次都执行屏障。两轮都核对 384 个输出像素、384 个保留像素、48 个保护值和两份送显副本。

F46ct 第二轮与 F46cu 的刷新及校验中位数分别为 187 和 50 微秒，提交至同步为 122 和 123 微秒。两轮输入不同，各三帧。127.032626 秒首帧，47 个相邻提交间隔中位数 40.410 毫秒。局部校验省下的 137 微秒无法解释整帧间隔的差异。

USB GPU1 与重启后 PMSG 在关电前共有 194 条一致的显示和 GPU 事件。MDIRTY 48 帧中位数 16.372 毫秒，末次 USB 状态为第 101 帧，未见触控报告或目标主程序启动。本次运行的仍是内核线程，主机开发的独立用户态请求路径未进入此镜像。

| 启动秒数 | 进程与操作 |
| ---: | --- |
| 91.018302 | lsd 成功执行，PID 123 |
| 91.083804 | lsd 找到 SystemDataOnly 缓存 |
| 91.101021 | lsd 找到用户缓存 |
| 97.674328 | lsd 查找改名目标，用户缓存 |
| 121.431727 | installd 成功执行，PID 294 |
| 125.993855 | lsd 再次查找改名目标，用户缓存 |
| 130.189914 | installd 找到计算器 Info.plist |

APPVIEW 5/0、APPLIVE 127/0，未请求 APPLS。记录来自 namei，RENAME 指目标查找意图，不能确认最终提交或者内容改变。每类最多六条，用户缓存普通查找达到这个上限。仅凭可执行路径不能区分 lsd 的两种会话。

Data 事务 14086 → 14227。配对缓存长度和七项路径计数与 F46ct 第二次一致。五个目标应用仍只在系统缓存中有路径，在两份桌面布局中各出现一次。下一步需要对照系统与用户会话的实际注册结果，验证图标展示和应用激活。

八核 29 次快照与 5,120 MiB 内存扫描通过。调频从 8.013 秒至 155.188 秒，持续 147.175 秒，低于 149 秒下限。三个频率域均已恢复原请求。启动早期一次 LBA 1 错误 0x60102，未见 KSTATE、APPFAULT、APPTRAP、VMERR、VRERR 或 BIOERR。332 秒 ADB 返回，347 秒 Android A 就绪，boot_b 完整回读一致，SELinux Enforcing。

~~~sh
python scripts/entry/check_surface.py PMSG --stream --over --work --match-usb GPU1
python scripts/entry/check_staged_apps.py PMSG --view --services
python scripts/entry/check_varstore.py --diting ../UniXNU-diting --after 14086 --app-paths --validate-plists --staged-apps
~~~

### F46cv 独立 IOKit 服务的空闲基线

构建版本 `24f569d6d3681a4ff62c7ee28926071714ba1adf`，UEFI `23052cf`，iOS 27.2.1 24B156，arm64e，4 KiB 页。沿用 F46cu 的定时 CPU 合成、脏行复制、八核和只读应用视图。保留 `--lab-gpu-blend`，用 `--lab-gpu-client` 取代 surface、stream 和 over 三个选项。只刷 boot_b。独立客户端未装入此镜像。

| 产物 | SHA-256 |
| --- | --- |
| F46cv.offline.bin | d609042b1f7920d1528ff9f40aff127c6ea5abd0b743075ab13bc364b9f29cbf |
| K70U-F46cv/boot.lab.bin | 2d9583f9f90200b0e106b7df26a030b28545409d34f82d6a5dc626d3cbdfb897 |

使用 `7bf9215` 的 `python scripts/entry/check_gpu_client.py PMSG --idle` 复核。单次启动，87516 字节，CRC 通过，无尾部数据。CPUDISP 四步完成。在 22.391416 秒，RothkoOverService 启动并调用 registerService。162.232090 秒关闭接收窗口，暂存状态与回收标记均为 0。无队列、像素或 GPU 电源切换记录。22.9 至 192.7 秒间 15 组 WinUSB 样本均显示电源和活动引用为 0，AS0 和 CSF 启动步骤均为 0。没有请求时不会产生以关电事件封口的 GPU1 文件。

SpringBoard 在 84.093684 秒激活。125.721969 秒首个非黑提交。47 个相邻提交间隔中位数 40.243 毫秒，48 次复制中位数 15.918 毫秒。第 104 帧预览显示锁屏。FTSCAN 累计 6500 次，未收到触控报告。没有应用陷阱或内核崩溃。仍出现一次 LBA 1 的 UFSERR，错误码 0x60102。八核 29 份样本，调频试验 150.122 秒，八核请求恢复。5120 MiB 扫描已通过。

lsd 在 96.235399 和 126.440960 秒查找用户缓存改名目标。installd 在 121.821572 秒激活，132.991915 秒首次观察到计算器 Info.plist 查找。改名意图无法证明写入完成。332 秒 ADB 返回，347 秒 Android A 就绪，Enforcing，boot_b 全量回读一致。Data 有 13 个有效检查点，最新 xid 14448。五个包的标识和主程序摘要通过，系统缓存中路径命中分别为 3、2、1、7、4，当前与保留的用户缓存均为零。两份图标列表中各有五项，未见相应的主程序激活。

本轮只证明服务启动与空闲行为。还需要在有权限的独立进程中实测服务匹配、打开、提交和取回，核对 384 个像素、关电与进程退出。锁屏提交间隔没有覆盖滑动、桌面切换或日常应用。

### F46cw 客户端启动受阻，用户缓存改名成功

构建版本 `6f5137be5f60be0cc8d1f9167114426d1de9bdb8`，UEFI `23052cf`，24B156 arm64e 4 KiB。沿用 F46cv 的只读应用视图、CPU 合成和独立服务。新增 0058 的改名返回值与 0059 的可选程序文件，使用相同的六个原始文件和 mobile 登录服务。没有新增启动任务、放宽权限或修改内核启动策略。仅刷 boot_b。

| 产物 | SHA-256 |
| --- | --- |
| F46cw.offline.bin | 694a3256eb6ad9c70d6292498fc9907cad1be33675ab9e5d6f0cc280d59cebd3 |
| K70U-F46cw/boot.lab.bin | 6d4ab8aa7a44a793b796dc2a9179d0ccde12b3b14e4bf32a56733ff944c13f94 |
| rothko-over | 5e8c2a33a89f83af3eba68084e98f4a60dec32a2ac1d4a59a1d57b21e3cd3b6e |

#### 独立进程

SSHLOAD 2/0/1，新写入一个文件。22.602545 秒调用服务注册。101.830 秒开始连接，主机公钥与保存值一致，mobile 认证通过。执行 `/private/var/ngpu/rothko-over` 得到 shell 退出码 126，标准错误为 `Operation not permitted`，无标准输出。PMSG 没有该程序的 APPEXEC，也没有 GCLIENT 2 至 4。162.423544 秒截止时暂存和回收值都为零。14 次 USB 采样电源和活动引用全为 0。186 秒之后 USB GPU1 请求报告记录不完整。PMSG 共 87563 字节，单次启动，CRC 正确且无尾部数据。

`cdeb27b` 的 check_gpu_client.py 仅通过空闲检查，提交检查因缺少成功的程序激活失败。没有用户态匹配、打开、提交或像素回读的证据。不能由 shell 返回码认定 IOKit 拒绝访问，也不能定位到某一项系统策略。后续需要有正常执行权限的独立开发程序，保留现有检查。

Android A 在 332 秒重新连接，347 秒就绪，Enforcing，boot_b 全量回读一致。Data 最新 xid 14595，共 13 个有效检查点。使用 `c5ddcb9` 的 check_varstore.py 加 `--over-program` 读回 50352 字节，0:0、0755、常规文件、单个链接、父目录正确，完整摘要匹配。程序保留在实验 Data 上。

#### 应用视图与显示

| 启动秒数 | 事件 |
| ---: | --- |
| 88.932634 | lsd 激活，PID 118 |
| 90.448887 / 90.452229 | lsd 查到系统及用户缓存 |
| 107.121517 / 107.121800 | 用户缓存改名目标查找，最终返回 0，调用 vn_rename 一次 |
| 118.821523 | installd 激活，PID 279 |
| 126.682659 / 126.682832 | 用户缓存再一次改名，最终返回 0，调用 vn_rename 一次 |
| 132.958308 | 首次观察到 installd 查找计算器 Info.plist |

两条 LSRENAME 的 PID 和类别均与紧邻的绝对路径 APPLOOK 一致。最后一条早于上述计算器查找 6.275476 秒。没有观察到更晚的改名记录。不能由此排除原位更新或其他进程注册。五个包及主程序摘要正确，系统路径命中数仍为 3、2、1、7、4，用户及保留缓存均为 0。未观察到相应主程序执行。后续应检查安装服务的枚举和注册结果，避免重复重建缓存。

126.021550 秒首次非黑提交，第 105 帧预览为锁屏。47 个相邻提交间隔中位数 39.733 毫秒，48 次复制中位数 17.200 毫秒。未收到触控报告，没有应用陷阱或内核崩溃。保留一次 LBA 1 的 UFSERR 0x60102。八核 29 份样本通过，5120 MiB 内存扫描通过。调频试验从工作线程第 7.760 秒至 155.169 秒，147.409 秒未达到 149 秒下限，八核请求均已恢复。后续的复制循环内联改动不在本镜像中。

### F46cx 首次验证 1220 像素宽的 G720 合成

构建版本 `0ec6379599aa3bf4f7b7878f5fa3e5f90a932bed`，UEFI `23052cf`，24B156 arm64e、4 KiB 页。启用 `--lab-gpu-surface --lab-gpu-stream --lab-gpu-over --lab-gpu-band --lab-damage`，沿用 6 项 USB 包。只写入 boot_b。整宽程序 896 字节，结果区 29 页，命令组的计算核心上限为 1。本次包括 b3ab17c 的行内复制，不含 1b109b2 的合成后缓存修复。

| 产物 | SHA-256 |
| --- | --- |
| F46cx.offline.bin | 125632dfb8deed43d79937dfa6b2b7339191351110f0cae18491b4dd82735f8c |
| K70U-F46cx/boot.lab.bin | 31dbf080f52acd0ef2d87e33a5611fece54eaf47876c77b4451baefcd97244fb |

打包检查首次仍查找原有 32 像素版，更新私有脚本里的预期程序后，原生内核和预链接内核都匹配。最终卷仅找到一份整宽程序，未发现旧程序。AVB 实验签名与设备父镜像布局检查通过。

| 提交序号 | 前景透明度值 | 非黑输入 | 输出变化 | 提交至同步 µs | 刷新与检查 µs | 显示等待 µs |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 2 | 96 | 145 | 141 | 2467 | 140 | 9225 |
| 3 | 160 | 145 | 143 | 2507 | 197 | 0 |
| 4 | 224 | 145 | 124 | 2521 | 165 | 0 |

每次对 1220×12 的 IOSurface 区域做预乘合成，核对 14640 个结果、14640 个未变的前景像素以及 48 个保护值。两份送显缓冲各 14640 个像素匹配，三次完成 GSCAN。整组 206483 微秒，含等待后续帧，队列终止于 992，最终同步值 3。提交至同步时间含门铃、轮询和调度。USB 与 PMSG 截至关电共有 194 条显示和 GPU 事件一致。GPU 电源与活动引用均归零。任务由内核发起，其余画面沿用 CPU 合成。还需测量提高计算核心上限和保留已验证色带的效果。

```sh
python scripts/entry/check_surface.py PMSG --stream --over --band --work --match-usb GPU1
python scripts/entry/window_summary.py PMSG
```

125.071923 秒首次非黑提交，第 101 帧预览为锁屏。47 个相邻提交间隔中位数 38.495 毫秒。前五帧均整屏写入，48 次复制中位数 15.933 毫秒。轮询 6000 次，未收到触控报告。lsd 两次用户缓存改名成功，末次在 125.788062 秒，installd 于 132.688060 秒首次查到计算器 Info.plist。未验证桌面交互或用户态 GPU 调用。

PMSG 共 90620 字节，单次启动，CRC 正确且无尾部数据。八核 29 组采样与 150.123 秒调频检查通过，5120 MiB 扫描通过。仍有一次 LBA 1 的 UFSERR 0x60102。Android A 在 335 秒重新连接，348 秒就绪，Enforcing，boot_b 全量回读一致。

#### 触摸后提交计时的读法

后续启用 `--lab-damage` 的版本在 HID 成功接收按下报告后记录时间。显示回调获得复制锁后读取最近一次按下时间，两秒内最多采集 16 次提交，整轮最多 48 条 MTOUCH。新一次按下开启新一组。移动、抬起和错误报告不会开启计时。MTOUCH 不含触摸位置或画面数据。

用 `python scripts/entry/window_summary.py PMSG` 检查第一帧进入复制路径和完成提交时距离按下的时间，以及本组相邻间隔中位数。需要成功的 FTSEND、连续序号与完整 BUSY 周期。无匹配输入、丢帧或时序倒退时不报告该组耗时。计时不覆盖触摸控制器采样之前的延迟。提交可能来自无关动画，仍需另行确认内容变化和可见响应。

### F46cy 整宽多核合成与第 27 帧日志缺口

构建版本 `80c37aab9f1d2a76f469e449522651e674ecd647`，UEFI `23052cf`，24B156 arm64e、4 KiB 页。沿用 F46cx 的 896 字节着色器和 1220×12 区域。增加 `--lab-gpu-all-cores` 并启用 1b109b2 的历史更新。仅刷 boot_b。后续的触摸时间、64 位成对回读和首条采集失败原因均未编入此镜像。

| 产物 | SHA-256 |
| --- | --- |
| F46cy.offline.bin | d52b7128273d98cc2fa9300c179904c9362f0e92df16621ec33d42799b686040 |
| K70U-F46cy/boot.lab.bin | 3200b975af7ef7bbd08a1e925e6c3b11ed485ad6510e26be622e409844a10060 |

| 帧 | 非黑输入 | 变化像素 | 提交至同步 µs | 刷新与校验 µs | 每层 CPU 写入字节 | 提交时刻 s |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 1627 | 1547 | 301 | 160 | 13234560 | 127.066885 |
| 2 | 1684 | 1684 | 250 | 227 | 246400 | 127.221616 |
| 3 | 1684 | 1684 | 239 | 216 | 243904 | 127.328707 |
| 4 | — | — | — | — | 190208 | 127.440667 |

GCORES 请求上限为 12，轮询并集与单次最大就绪掩码均为 `0x7700bb`，共 12 位。就绪不代表每核都执行了指令。GWORK 提交至观察到同步的中位数从 F46cx 的 2507 微秒降到 250 微秒。两轮各三次，输入、首帧序号与 CPU 缓存策略有变化。整个流含等帧时间，F46cx 为 206483 微秒，F46cy 为 282567 微秒。不能外推桌面帧率。

三次 GWAIT 均为 0，标志 3。每次 14640 个输出、14640 个保留前景和 48 个行保护值通过，两份送显缓冲均逐像素匹配。每次 MBAND 在 GTILE 之后、MCOMMIT 之前，更新非黑计数分别为 41377、42928、42931。三次 GSCAN 完成。队列终止位置 992，最终同步 3，复位后引用归零。第 2 至 4 帧均未重写整屏。上表的写入量只统计 CPU 基础复制，不包括合成后覆盖、历史维护或面板传输。

**严格验收未通过。** 第 183 秒 USB 返回采集不完整，没有 GPU1 文件。PMSG 90939 字节，单次启动，CRC 正确且无尾部数据。主机 `check_surface.py` 的三次调度、回读和关电检查通过，随后 48 帧检查报错。PMSG 中的 48 条 MDIRTY 完整，MCOMMIT 仅 47 条。第 27 帧附近缺少 MQUEUE 和 MCOMMIT，实时 ACM 仍有第 27 次提交，非黑计数 42930，时间 128365 毫秒。ACM 缺少 BUSY 标志，未用于补齐 PMSG。仅有 45 个可配对的相邻间隔，中位数 38.346 毫秒。`--history` 同样未通过，不能证明整轮历史一致。后续版本增加 GLOSS，需再取一轮完整双路记录。

```sh
python scripts/entry/check_surface.py PMSG --stream --over --band --work --core-limit 12
python scripts/entry/check_surface.py PMSG --stream --over --band --work --core-limit 12 --history
python scripts/entry/window_summary.py PMSG
```

第 112 帧 USB 预览为锁屏，6000 次轮询无触控报告。两次 lsd 用户缓存改名成功，最后一次在 126.082282 秒，installd 首次查到计算器 Info.plist 在 133.257287 秒。未验证用户态 GPU、应用交互或持续合成。八核 29 份快照与 5120 MiB 扫描通过。调频持续 147.002 秒，低于 149 秒下限，请求已恢复。保留一次 LBA 1 的 UFSERR 0x60102。Android A 在 332 秒重新连接，347 秒就绪，Enforcing，boot_b 全量回读一致。

### F46cz 三槽位回收 24 帧 G720 合成与首测触摸提交耗时

构建版本 `ffbfaf41048ee1cee6f7805a0c7d91534e17164f`，UEFI `23052cf`，24B156 arm64e、4 KiB 页。在 F46cy 整宽 12 核配置上增加 `--lab-gpu-recycle`，并包含 `975cab5`（`MTOUCH`）、`e0e76dc`（对齐 64 位回读与 `MBLIT` 历史校验）和 `e3db7a9`（`GLOSS` 丢事件诊断）。不含随后的 `7031257`（`0060` 其余四应用查找）和 `920215d`（`--ramp` 前景透明度递增）。仅刷 boot_b。

| 产物 | SHA-256 |
| --- | --- |
| F46cz.offline.bin | 5afc0c5be180be05b972b08ba9db016489811b806efc2115492cbbddc9b2c7f3 |
| K70U-F46cz/boot.lab.bin | f2559ae1a3e2f0f1c99f4f87da7fff5a6376cb1c9566db9b1b957ff050d87b34 |

- **24 帧回收合成通过双路严格验收**：`check_surface.py --stream --over --band --recycle --core-limit 12 --work --history --match-usb GPU1` 全部通过（未传 `--ramp`）。PMSG 103,141 字节，单次启动，CRC 正确且无尾部数据，`GLOSS=0`。USB GPU1 与 PMSG 至 `GPUEB` 关电（`GREF step=34 power=0 active=0`）共 **364 条事件完全一致**。
- **调度与核心**：`GCORES limit=12 ready_union=0x7700bb ready_peak=0x7700bb`；`GSTREAM completed=24 reason=0 elapsed_us=1127140`；`GSTEP sequence=2..25 extract=480..6368 count=1..24`。24 帧每帧核对 14,640 个输出像素、14,640 个保留前景像素、48 个行保护值及两份送显缓冲。第 2、3 帧 alpha=96/160（`changed=141/143`），第 4 至 25 帧按本版设计保持 alpha=224（`changed=0`），故需在包含 `920215d` 的下一版复验静态黑屏下的 24 份前景区分度。
- **耗时分布**：`GWORK`（24 帧）提交至观察到同步为 234–279 µs（中位数 **248.5 µs**），刷新及校验为 107–231 µs（中位数 **207.0 µs**）；`GWAIT` 22 帧为 0 µs、2 帧为 1 µs（`flags=3`）。`MBLIT`（24 帧）`copies_and_readback_us` 为 231–2812 µs（中位数 **270.5 µs**，第 2/4/5/10/13/15/20/22/23 帧达 ~2.7 ms），`history_us` 为 10–23 µs（中位数 **18.0 µs**）。
- **整屏与触摸**：`MCOMMIT=49/49`（首帧 39.631584 s 见于报告窗口，非黑 `pulse=3`，47 个相邻间隔中位数 **40.546 ms**）；`MDIRTY=48`（1 次全写，跳过 **1,242,753,024 B** CPU 写入，复制中位数 **17.433 ms**）。HID 至少 337 份报告（采样 down=32、up=32、err=0）。6 组 `MTOUCH` 显示按下至进入复制/提交结束最快分别为 **4.434 ms / 35.003 ms**（seq=138），最慢 1377.624 / 1401.597 ms（seq=104）。预览第 150 帧为主屏（`Settings` 与电话，黑底），第 198 帧进入 `Settings` 并滚至 `Privacy & Security`（`APPEXEC Preferences pid=365`，零 `APPFAULT`/`APPTRAP`，列表图标仍为 `[?]`，底部搜索栏与文字重叠）。
- **平台与 Data**：8 核 29 份快照、`CPU4` 27 → 35 → 27 持续 **150.098 s**（8 核请求均恢复）、`5120 MiB` 内存扫描（3.018 s，min_free=564,455 页）均通过。保留启动早期 1 次 `LBA 1 UFSERR 0x60102`。`lsd` 两次用户缓存改名均 `error=0`（95.429 s / 130.575 s），`installd` PID 296 于 131.573 s 查到计算器及 Info.plist（132.571 s 查到设置 Info.plist）。`Data` 13 个有效检查点，`xid=15103`，4 份设置字典可读；活动/保留用户缓存仍为 0，系统缓存仍为 4/8/3/2/1/7/4。Android A 332 s 连接、347 s 就绪，Enforcing，`boot_b` 全量回读一致。

```sh
python scripts/entry/check_surface.py PMSG --stream --over --band --recycle --core-limit 12 --work --history --match-usb GPU1
python scripts/entry/window_summary.py PMSG
python scripts/entry/check_memory_window.py PMSG --window-mib 7744 --sweep
python scripts/entry/check_smp.py PMSG --cpus 8 --core-sample --all-votes --mid-900
python scripts/entry/check_staged_apps.py PMSG --view --services
python scripts/entry/check_varstore.py --diting ../UniXNU-diting --after 14448 --app-paths --validate-plists --staged-apps
```

### F46da 24 档透明度区分与单次 `installd` 枚举全部五应用

构建版本 `e4f75822571226e8c9fb4a4da8e7d6036f199816`，UEFI `23052cf`，24B156 arm64e、4 KiB 页。包含 `920215d`（第 4 至 24 帧前景透明度递增 `225..245`）、`7031257`（`0060` 补追踪其余四应用 `Info.plist`）以及 `e4f7582`（将 `0060` 补登 `scripts/resolve-iphone.py`）。仅刷 boot_b，云机 `k70u-f46a-1229` 已确认 `TERMINATED` 留盘。

| 产物 | SHA-256 |
| --- | --- |
| F46da.offline.bin | e2b66fec859efc3c4408925e694785fe18a47dab84ac0f908b118c311e0f6de1 |
| K70U-F46da/boot.lab.bin | e745e630254151b95bb2220b7079e48548ccb5b8c01113253771f16696bc0fe2 |

- **24 帧递增前景双路严格验收通过**：`check_surface.py --stream --over --band --recycle --ramp --core-limit 12 --work --history --match-usb GPU1` 退出 0。PMSG 97,593 字节，单次启动，CRC 正确且无尾部数据，`GLOSS=0`。USB `gpu46da.bin`（11,628 字节）与 PMSG 截至 `GPUEB` 关电（`GREF step=34 power=0 active=0`）共 **363 条事件完全一致**。
- **核心与耗时**：`GCORES limit=12 ready_union=0x7700bb ready_peak=0x7700bb`；`GSTREAM completed=24 reason=0 elapsed_us=1186555`；`GSTEP sequence=1..24 extract=480..6368 count=1..24`；`GOVER` 覆盖 `alpha=96, 160, 224..245`（第 1–3 帧 `changed=1547/1684/1684`，第 4–24 帧为 `0`）。每帧核对 14,640 个输出像素、14,640 个保留前景像素、48 个行保护值及两份送显副本。`GWORK` 提交至观察到同步为 233–302 µs（中位数 **252.5 µs**），刷新及校验为 125–256 µs（中位数 **177.0 µs**）；`GWAIT` 仅 1 帧为 1 µs、其余 23 帧为 0 µs。`MBLIT` `copies_and_readback_us` 呈双峰分布（约 233–283 µs 或 2683–2847 µs，中位数 **2700.5 µs**），`history_us` 中位数 **20.5 µs**。
- **关键定位（`0060` 全部五应用已被 `installd` 枚举）**：`check_staged_apps.py --view --services --installer` 退出 0。`lsd` PID 123 两次用户缓存改名均 `error=0`（96.727 s / 127.520 s）。`installd` PID 279（118.365 s 启动）在单次生命周期内依次查到全部五个 `Info.plist`：`Calculator`（128.116 s）、`MobileTimer`（128.233 s）、`Contacts`（128.320 s）、`Files`（128.345 s）、`MobileCal`（128.426 s），随后 130.197 s 查到 `Preferences`。但 `Data`（`xid=15244`，13 个有效检查点，4 份设置字典可读）中 `SystemDataOnly` 缓存（11,461,864 B）仍为 `4/8/3/2/1/7/4`，而活动与保留用户缓存（10,158,080 B）仍为 `4/8/0/0/0/0/0`——说明**五应用缺失发生在 `installd` 枚举之后的用户态 LaunchServices 缓存更新/过滤阶段**。
- **`xid=15244` 两份 `csstore` 只读全量集合差**：`SystemDataOnly-com.apple.LaunchServices-35651614-v2.csstore`（11,461,864 B，`bdsl`）含 **263** 个 `/Applications/*.app`；用户态 `com.apple.LaunchServices-35651614-v2.csstore`（10,158,080 B）含 **213** 个；`ONLY_IN_USER=0`，**`ONLY_IN_SYSTEM_DATA_ONLY=50`**——恰好覆盖整批被挂在 `staged_system_apps` 上的系统应用（`Calculator`、`Camera`、`Contacts`、`Files`、`Maps`、`MobileSafari`、`Photos`、`AppStore` 以及 `EmojiPoster`、`GradientPoster`、`WeatherPoster` 等壁纸扩展，同时解释了主屏黑底）。同时 `/containers/Bundle/Application` 与 `/mobile/Containers/Bundle/Application` 均为空；`/installd/Library/MobileInstallation/{LastBuildInfo,MigrationInfo,RoleUserMigration}.plist` 全为 `24B156`，`Journal`/`BackedUpState`/`LaunchServicesOperations` 全空；`com.apple.LaunchServicesAppProtectionStore.plist` 的 `hiddenBundleIDs`/`lockedBundleIDs` 均空。`com.apple.migration.plist` 的 `DMUserDataDisposition` 为 `buildVersion=24B156, SyntheticDidUpgrade=False, EraseIsRapidReturnToService=False`。`MBLIT` 在 `F46cz`（9/24 帧）与 `F46da`（13/24 帧）均呈离散 `~250 µs` vs `~2.7 ms`（+2.5 ms 阶跃）双峰分布，无中间值。
- **整屏与平台**：`MCOMMIT=48/48`（40.866447–43.976995 s，47 个间隔中位数 **42.245 ms**）；`MDIRTY=48`（跳过 **1,242,725,504 B** CPU 写入，复制中位数 **23.737 ms**）。本轮未触控（`HID reports=0`）。8 核 29 份快照、`CPU4` 27 → 35 → 27 持续 **150.046 s**（全恢复）、`5120 MiB` 内存扫描（3.010 s，min_free=564,432 页）全部通过。零 `K70PAN/K70DAT/KSTATE/APPFAULT/APPTRAP/VMERR/VRERR/BIOERR/NOSPACE`，保留 1 次启动早期 `LBA 1 UFSERR 0x60102`。Android A 332 s 连接、347 s 就绪，Enforcing，`boot_b` 全量回读一致。

```sh
python scripts/entry/check_surface.py PMSG --stream --over --band --recycle --ramp --core-limit 12 --work --history --match-usb GPU1
python scripts/entry/window_summary.py PMSG
python scripts/entry/check_memory_window.py PMSG --window-mib 7744 --sweep
python scripts/entry/check_smp.py PMSG --cpus 8 --core-sample --all-votes --mid-900
python scripts/entry/check_staged_apps.py PMSG --view --services --installer
python scripts/entry/check_varstore.py --diting ../UniXNU-diting --after 15103 --app-paths --validate-plists --staged-apps
```

### F46db 上线独立旁路 `IOService("RothkoMaliCsf")`（Phase 1）

在 F46da 全部配置上新增 `--lab-mali-csf`（`drivers/RothkoMaliCsf/RothkoMaliCsfService.h`、`RothkoCPUDisplay.cpp`、`drivers/RothkoRamMedia/Ufs/build.py`、`scripts/build-iphone-linux.py`），并将 `RothkoMaliUserClient` 内部 `kmd_`/`meta_`/`tables_` 移至内核堆（满足 `IOUserClient <= 16 KiB`）、强制校验只读导入 BO 禁止写映射与 `kIOMapReadOnly`、完善 `lpae_alloc_cb` `prepare()/complete()`。仅刷 `boot_b`。

| 产物 | SHA-256 |
| --- | --- |
| F46db.offline.bin | 7d87a5da6914e94a96f42e8b7ec713c893a90862fc68da2cff198d0aa8e59f6c |
| K70U-F46db/boot.lab.bin | 90bffa313413c9368a2ce6168e396056d6e2eb190d3860a549461415a8c37384 |

- **服务注册**：`pmsg46db.raw`（98,172 B，单次启动，CRC 正确无尾数据）记录 `[S]MALISVC: 0x0 0x1 0x8 0x1`（`ok=1`, `hw_flags=ROTHKO_MALI_DEV_FLAG_HOST_IMPORT`, `abi_version=1`）。严格预链接保持 `0 missing, 0 stubbed, 214 + 50 = 264 branches`。注：`scripts/entry/boot_trace.py` 尚未内置 `MALISVC` 格式化规则，原始 `pmsg` 已核验。
- **GPU 与显示双路回归**：`check_surface.py --stream --over --band --recycle --ramp --core-limit 12 --work --history --match-usb GPU1` 退出 0，`gpu46db.bin`（11,628 B）与 PMSG 至 `GPUEB` 关电（`GREF step=34 power=0 active=0`）共 **363 条事件完全一致**，`GLOSS=0`。`GSTREAM completed=24 reason=0 elapsed_us=1335480`，`GCORES limit=12 ready_union=0x7700bb ready_peak=0x7700bb`，`GWORK` 中位数 **249.5 / 179.5 µs**，`MBLIT` 仍呈 `249–288 µs` vs `2705–2990 µs` 双峰（中位数 **2775.0 µs**），`history_us` 中位数 **21.0 µs**。`MDIRTY=48` 跳过 **1,242,223,616 B**，47 个相邻间隔中位数 **48.888 ms**。实时 WinUSB 抓屏 `frame=98`（1,654,320 B，368.9 ms）。
- **平台与 Data**：`MEM_RC=0`（5120 MiB 扫描 `fault=0`, `3.027 s`, `RAMEND free_pages=1,874,147`）、`SMP_RC=0`（八核 PAC/PMU/严格快照全过）、`APPS_RC=0`（`installd pid=282` 枚举全部五应用 `Info.plist`）、`VAR_RC=0`（`Data xid=15571`, 13 个有效检查点, 4 份设置字典可读）。零 `K70PAN/K70DAT/KSTATE/APPFAULT/APPTRAP/VMERR/VRERR/BIOERR/NOSPACE`，保留启动早期 1 次 `LBA 1 UFSERR 0x60102`。Android A 331 s 连接、347 s 就绪，Enforcing，`boot_b` 全量回读一致。

### F46dc–F46df 用户态 `RothkoMaliCsfService` 直连实机 G720 CSF 3.6 提交与完整断电回收

在 `70e3e43` 基础上新增 `--lab-mali-live`（`drivers/RothkoMaliCsf/{RothkoMaliCsfABI.h,RothkoMaliCsfDispatch.c,RothkoMaliCsfLpae.h,RothkoMaliCsfService.h,test_rothko_mali_csf.c}`、`drivers/RothkoRamMedia/{RothkoCPUDisplay.cpp,Ufs/LabLog.cpp}`、`kits/rothko/{CsfShutdown.h,Gpueb.h,metal/mali_csf_smoke.c,ssh/package.py}`、`patches/xnu/ios27/0061-rothko-mali-smoke-constraint.patch`、`scripts/{build-iphone-linux.py,resolve-iphone.py,entry/fileset_volume.py}`）。全程仅刷 `boot_b`，保留 `24B156` 原有 launch constraint 机制（无全局 `no-lc`），未新增任何自定义 XNU 沙盒绕过补丁（直接复用上游 `zzw-native-adreno-sandbox-grant.patch` 的 `NativeSandboxGrantProcess` 机制，且仅限定 `RothkoMaliCsfService` 与 16 字符进程名 `rothko-mali-smok`）。

关键修复过程：
1. **LPAE 只读权限缺陷**：修正 `RothkoMaliCsfLpae.h` 中 `ROTHKO_LPAE_AP_RO`（`0x2ULL << 6` → `0x3ULL << 6`，即 `AP_UNPRIV | AP_RDONLY = 0xC0`，与 `CsfTables.h` 一致），补全 `ROTHKO_MALI_USER_VA_MIN = 0x10000000ULL`（256 MiB CSF 保护区）与 `uniform_va > 0xFFFFFFFFULL` 越界拒绝。主机 `zig cc/c++ -Wall -Wextra -Werror -fsanitize=undefined` 双测试集全过。
2. **F46dc**（`offline` `ffd1767a9486af2b8d37d9a0a8ae42800b18671bd9110b67d6f8be2659343913`，`boot` `76a707d68e8b2fc252e055a886a8bb2197e4ee2280cd106dcc66966b8d0cec73`）：干净全量构建 `~/out46live`，严格预链接 `0 missing / 0 stubbed / 264 branches`；`pmsg46dc.raw`（102,202 B）与 `pmsg46dc-r2.raw`（101,541 B）均记录 `[S]MALISVC: 0x0 0x1 0xb 0x1`（`HW_LIVE | MCU_READY | HOST_IMPORT`）。`r2` USB SSH 登录成功，但直接执行 `/private/var/ngpu/rothko-mali-smoke` 报 `MALI_RC=126`（`Operation not permitted`）。
3. **F46dd**（`offline` `8bd63d9b786408d81133e3816323f773e4fb1238e26f6c5bd69e9f634369c14b`，`boot` `2796ed010a0fe9512691ef8c4e398e9f26fdb858b9876d63ac68448fddd63e4d`）：将第 7 个 owner 文件移入 `/private/var/ngpu/bin/rothko-mali-smoke`（经 `0043` 只读 bindfs 挂载到 `/usr/libexec/rothko-mali-smoke`）并补 `0061`（`ssh_slot = 3`）；`pmsg46dd.raw`（101,973 B）确认 `[S]SSHLCOK: 0x0 0x89 0x3 0x0`、`[S]SSHLCOK: 0x0 0x13c 0x3 0x0`，两次成功通过信任缓存、启动约束与 `dlopen(IOKit)`。但 `ROTHKO_MALI_SERVICE_NAME` 写为 `"RothkoMaliCsf"` 而实际注册类名为 `"RothkoMaliCsfService"`，返回 `MALI_RC=3`（`RothkoMaliCsf absent`）。同轮实机 `/sbin/mount` 采得全部 5 处 `bindfs`（含 `/private/var/staged_system_apps on /Applications`）均带 `nobrowse`（对应 XNU `bsd/miscfs/bindfs/bind_vfsops.c:216` 无条件写入 `MNT_DONTBROWSE | MNT_MULTILABEL | MNT_NOSUID | MNT_RDONLY`）。
4. **F46de**（`offline` `1bd8100cc6ecdb80bd3f4c677695ec96aae4f1602b5ed7b0cd3700584fdfb00c`，`boot` `675b50df0ecf0e409bdcae79cf5de1a532266e193a68223928f540540fc8fd2c`）：修正 `ROTHKO_MALI_SERVICE_NAME` 为 `"RothkoMaliCsfService"`，重建 `rothko-mali-smoke`（50,336 B，SHA-256 `180833d6b1178db20066f345ceefe160b5ab5bc970405245cdeaa18f6f74d0a2`，CDHash `bb1a78e971b16904f23426adfce46187aa9b98be`）并重打 `usb-de.private`（706,112 B）。`IOServiceOpen` 命中 `RothkoMaliCsfService` 并完成 `newUserClient` + `start`，随后被 `IOUserClient.cpp` `mac_iokit_check_open` 拒绝返回 `open=e00002e2`（`kIOReturnNotPermitted`）并触发 `[S]MALICLOSE: 0x0 0x0 0x0 0x0`。
5. **F46df**（`offline` `6e46b0f33cf86fa5b234079d2b92efd4357c23cafd457baf32e640ab6bb60cc9`，`boot` `cd426fe5dbbb745b986d968ceaad26684208092d846a6ce54391f4e5ccb31c15`）：确认上游 `zzw-native-adreno-sandbox-grant.patch` 已在 `24B156` XNU 补丁栈中，直接在 `service->init()` 成功后调用 `service->setProperty("NativeSandboxGrantProcess", "rothko-mali-smok")`（无新增 XNU 补丁）。严格预链接 `0 missing / 0 stubbed / 214 + 50 = 264 branches`。

| 验收项 | F46df 实机结果 |
| --- | --- |
| USB SSH（第 14 次，`t=91 s`） | `rc=0`，`MALI_RC=0`（一次通过，无重试） |
| `QUERY_DEVICE_INFO` | `INFO ok ver=1 id=0xc8700008 arch=12 pg=4096 cores=0x7700bb flags=0xf nc=1` |
| `GROUP_SUBMIT` + `GROUP_WAIT` | `PASS mali_csf_submit marker=0x4b37305543534631 sync=1 fence=1 state=0` |
| 闭环与回收 | `PASS mali_csf_smoke sub=1 cmp=1 faults=0 q=0 def=0` |
| `pmsg46df.raw`（102,859 B） | `MLIVE 1 (gid=1, 168 B)` → `MLIVE 3 (196 页, pgd=0x284a33000)` → `GREF 40 (1,1)` → `MLIVE 6 (0xa8, 1)` → `GQUIET (0x1f, 7, 0)` → `MLIVE 5 (7, 0xc0700)` → `GRESET (0x100, 0, 0)` → `GASEND (1, 0, 0)` → `MLIVE 7 (1, 7)` → `GREF 41 (1,0)` → `GREF 42 (0,0)` → `MLIVE 8 (1,0)` → `MLIVE 9 (0, 0xf)` → `MLIVECMP (0, 1, 0)` → `MALICLOSE (0, 1, 1)` |
| 稳定性与回切 | 单次启动 180 s 窗口完整，零 `K70PAN/K70DAT/APPFAULT/APPTRAP/VMERR/NOSPACE`（仅 1 次早期 `LBA 1 UFSERR 0x60102`）；Android A `Enforcing`，`boot_b` 64 MiB 全量回读一致 |

- **交叉编译审计（M4b）**：见 `patches/native-mali-v12/README.md`——使用 `clang 24` + `zig` Darwin 头文件在 `arm64e-apple-ios27.2` 目标下已通过 `26/31` 编译单元（其余 `5/31` 分别为 `pan_kmod.h` 引入 `xf86drm.h` 的 3 个 `csf_v13_*.c` 与 `pan_compiler.h:295` `-Wpadded` 触发的 2 个 `va_*.cpp`）。
- **M5b 观测记录**：`xid=15571` 只读 `csstore` 核对显示 `SystemDataOnly` 含 263 个 `/Applications/*.app`（含 `Calculator`/`EmojiPoster`/`GradientPoster` 及 `staged_system_apps/WeatherPosterApp.app`），用户 `csstore`（`u32[1]=0xe4670002`）含 213 个且 50 个 `bindfs` 应用全为 0；结合 `F46dd` `/sbin/mount` 实测 `nobrowse` 与 `bind_vfsops.c:216` 无条件 `MNT_DONTBROWSE`，已定位出明确的待验证方向（尚未刷机验证去 `MNT_DONTBROWSE`）。

### F46dg–F46dj 连续动态 VA `over_bo`（Mesa Valhall `v12`）、BO 缓存一致性修复与 M5b 用户 `csstore` 重建

全程仅刷 `boot_b`，Android A `Enforcing`，每轮均完成 64 MiB `boot_b` 全量回读校验。

| 轮次 | `offline` / `boot` SHA-256 | 关键改动与实机结果 |
| --- | --- | --- |
| `F46dg` | `e051ba62…7c6a3` / `2e364ae1…fae89`（`pmsg` 104,600 B） | 修复 `LabLog.cpp` `gMaliWorkState` 连续提交竞争（在 `rothkoMaliLiveComplete` 前清零或锁存状态 `4`），并加 `0062-rothko-apps-bindfs-browsable.patch`（仅对 `/Applications` 去除 `MNT_DONTBROWSE`）。单句柄三次连续提交（`0x10000000 → 0x10010000 → 0x10000000`）全部通过：`marker=0x4b37305543534631/32/33`, `sync=1`, `fence=1/2/3`, `sub=3 cmp=3 faults=0 q=0 def=0`, `MALI_RC=0`, `MALICLOSE(0,3,3)`。 |
| `F46dh` | `6c47dbec…0ed44` / `d3c39978…a8225`（`pmsg` 104,941 B） | 新增 `0063-rothko-ls-v2.patch`（`rothko-ls=2` 一次性改名旧 10,158,080 B 用户 `csstore`）并在 `mali_csf_smoke.c` 嵌入 Mesa `61a4146` 编译的动态 VA `kOverBoV12[64]`（`512 B`, `32 regs`, `preload=0x3000000000000000`, `u0:u1=tile_va`）。**M5b 验证通过**：实机 `/sbin/mount` 确认 `/Applications` 去除 `nobrowse`（其余 4 处 `bindfs` 保留 `nobrowse`），`sdc93`（`xid=18017`）用户 `csstore` 从 `10,158,080 B`（`4/8/0/0/0/0/0`）重建为 **`11,489,280 B`（`4/8/3/2/1/7/4`）**，与 `SystemDataOnly` 吻合（`Calculator=3`, `EmojiPoster=3`, `GradientPoster=3`, `DocumentsApp=15`, `mobilecal=32`, `mobiletimer=42`, `MobileAddressBook=22`, `staged_system_apps=3`）。`over_bo[1]` 报 `sync=1 fence=2 bad_px=40 bad_fg=0 bad_g=0`（`344/384` 命中）。 |
| `F46di` | `c8882ec2…2ad37` / `6f32ccf6…d2279`（`pmsg` 104,355 B） | 仅增 `MISS[1]` 诊断打印，同一着色器返回 `bad_px=384 bad_fg=0 bad_g=0`，全部 `got == bg`（如 `(0,0) bg=ff28131f fg=a0001da0 got=ff28131f want=ff0f24ac`），暴露缓存一致性问题而非算术误差。 |
| `F46dj` | `ada4866e…977` / `567db3fb…bb2c`（`pmsg` 104,411 B） | **根因修复**：`RothkoMaliCsfService.h` 此前在 `hw_cache_sync_cb` 中对 `WRITE_COMBINE` 标记的 BO 跳过 `dc cvac`/`dc civac`（仅 `dsb oshst`），且 `clientMemoryForType` 在 `IOBufferMemoryDescriptor` 的 Normal-WB 内核映射上叠加了 `kIOMapWriteCombineCache`（ARM64 异属性别名），`alloc_bo_cb` 仅做 `dc cvac` 而非 `dc civac`。改为统一 `kIOMapDefaultCache` + `CTR_EL0.DminLine` 步长 + 分配清零后 `dc civac` + 无条件执行 `dc cvac`（`TO_DEVICE`）/ `dc civac`（`FROM_DEVICE`），同步修正 `RothkoMaliCsfClient.hpp` 与 `mali_csf_smoke.c`（校验 `sync_from` 返回值）。**实机一次全过**： |

完整 SHA-256：
- `F46dg`: `offline` `e051ba624f70f1b24c73a046c82ea29808101d41a37adaf58b3baa332e47c6a3`, `boot` `2e364ae1c2da50f4931b5150cb66ac4c83c6b36f012fb7836107e7983f4fae89`
- `F46dh`: `offline` `6c47dbec8062adbb4f7f0d48c0cf6d49158745918c4fc648abaf9151d680ed44`, `boot` `d3c399789547313c88a25f8ba581cd2593b4c176efca103c6cb7bf0a483a8225`
- `F46di`: `offline` `c8882ec23ced0220937fee5075871f1aedd9f0face14e51859aff5ba8e72ad37`, `boot` `6f32ccf665f8f555b323140c89aeb274ffa1cd370220624195b9ca9f04dd2279`
- `F46dj`: `offline` `ada4866e18d56127732d6bb1a24f64e77c09686c837c1a5038e0011a41f63977`, `boot` `567db3fb8c8301943fcc8a48f1a637c8c5429e8edcaa70c9cd0518cae0c9bb2c`

`F46dj` 实机输出（USB SSH 第 14 次，`MALI_RC=0`，`boot_b` 回读一致）：
- `INFO ok ver=1 id=0xc8700008 arch=12 pg=4096 cores=0x7700bb flags=0xf nc=1`
- `PASS mali_csf_submit[0] va=0x10000000 marker=0x4b37305543534631 sync=1 fence=1 state=0`
- `PASS mali_csf_over_bo[1] tile_va=0x10012200 alpha=160 px=384/384 fg=384/384 guards=48/48 sync=1 fence=2 state=0`
- `PASS mali_csf_over_bo[2] tile_va=0x10002200 alpha=96 px=384/384 fg=384/384 guards=48/48 sync=1 fence=3 state=0`
- `PASS mali_csf_smoke sub=3 cmp=3 faults=0 q=0 def=0`
- `pmsg46dj.raw`（104,411 B）：`MLIVE 1/3/6/5/7/8/9`、`GQUIET(0x1f,7,0)`、`GRESET(0x100,0,0)`、`GASEND(1,0,0)`、`MLIVE 8 (pwrOffOk=1, faults=0)` 与 `MLIVECMP(0, 1..3, 0)` 全部三次通过，`MALICLOSE(0,3,3)`；`GREF` 受 7 条预算限制记录前两次 `40/41/42` 及第三次 `40`。零 `K70PAN/K70DAT/APPFAULT/APPTRAP/VMERR/NOSPACE`（仅 1 次早期 `LBA 1 UFSERR 0x60102`）。
- 预览截屏 `shot-1.png` / `shot-2.png`（6,217 B）为存活锁屏（`8:49`），用户 `csstore` 图标在主屏的肉眼确认仍需物理上滑解锁。
- **M4c / M4d 进展**：见 `patches/native-mali-v12/README.md` 与 `drivers/RothkoMaliCsf/README.md`——`arm64e-apple-ios27.2` 交叉编译通过 **`30/30` Mali 编译单元**（`-DHAVE_FUNC_ATTRIBUTE_PACKED=1` 修复 `ENUM_PACKED` 静默失效，`LAYOUT_ASSERT_OK`、`ZERO_DRM_SYMBOLS`）；新增 `0003-rothko-v12-core-range.patch`（`csf_v13_formats_desc.c:36,1556,1572` 在 `PAN_ARCH==12` 下将 `core_id_range` 从 G925 `27` 修正为 G720 `23`，`patch -p1 --dry-run` 通过）及 `drivers/RothkoMaliCsf/RothkoMaliCsfTransport.hpp`（`test_transport_loopback.cpp` 与 `test_client_loopback.cpp` 在 `-Wall -Wextra -Werror` 下均通过）。

### F46dk 多页零拷贝 `BO_IMPORT` 与只读导入写保护实机验收

在 `198b474` 基础上扩展 `kits/rothko/metal/mali_csf_smoke.c`（`50,512 B`, SHA-256 `01e0540310d6482d0807ed57ce16a3b8f07ae9e2b3271bc9d041145f1764f44f`, `usb-dk.private` `708,408 B`, CDHash `43271692a843a3fc88d7a384609fd9ee6d63c81f`），新增只读 `PROT_READ` 导入写映射拒绝测试（`ROTHKO_MALI_METHOD_VM_MAP` 含 `WRITE` 须拒，仅 `READ` 须过）以及第 4 次提交：对 `mmap(8192, PROT_READ|PROT_WRITE)` 用户态双页缓冲执行 `BO_IMPORT` 零拷贝映射（`0x10022000..0x10024000`，`sync` 位于第 0 页 `+0x8`，`over_bo` 图块位于第 1 页 `+0x1200` / `0x10023200`，`alpha=224`），并补齐 `scripts/entry/boot_trace.py` 的 `MALISVC/MLIVE/MLIVECMP/MALICLOSE` 解码。

- 产物：`F46dk.offline.bin` `920a991cb7970b9cad046b2211d17ea74d23ee3979e69436df3bc0b328cf5f0c`，`K70U-F46dk/boot.lab.bin` `6c2a530c9d2186992f2a81f78d9e231172a75d96babf1cd9c51d22de0d2a8b5f`。严格预链接 `0 missing / 0 stubbed / 214 + 50 = 264 branches`。仅刷 `boot_b`，Android A 411 s 就绪，`Enforcing`，`boot_b` 64 MiB 全量回读一致。
- USB SSH 第 14 次一次通过（`MALI_RC=0`）：
  - `INFO ok ver=1 id=0xc8700008 arch=12 pg=4096 cores=0x7700bb flags=0xf nc=1`
  - `PASS mali_ro_import_guard`
  - `PASS mali_csf_submit[0] va=0x10000000 marker=0x4b37305543534631 sync=1 fence=1 state=0`
  - `PASS mali_csf_over_bo[1] tile_va=0x10012200 alpha=160 px=384/384 fg=384/384 guards=48/48 sync=1 fence=2 state=0`
  - `PASS mali_csf_over_bo[2] tile_va=0x10002200 alpha=96 px=384/384 fg=384/384 guards=48/48 sync=1 fence=3 state=0`
  - `PASS mali_csf_import_over_bo[3] tile_va=0x10023200 alpha=224 px=384/384 fg=384/384 guards=48/48 sync=1 fence=4 state=0`
  - `PASS mali_csf_smoke sub=4 cmp=4 faults=0 q=0 def=0`
- `boot_trace.py` 解析 `pmsg46dk.raw`（104,747 B）：`MALISVC ok=1 hw_flags=11 abi_version=1`，4 次提交均完成 `MLIVE 1/3/6/5/7/8/9`（`step=8 arg0=1 arg1=0` 即 `pwrOffOk=1, faults=0`）与 `MLIVECMP error=0 fence=1..4 fault_flags=0`，`MALICLOSE error=0 submissions=4 completions=4`；`GREF`/`GQUIET`/`GRESET`/`GASEND` 受单次启动预算上限约束记录前 2–3 次。零 `K70PAN/K70DAT/APPFAULT/APPTRAP/VMERR/NOSPACE`（仅 1 次早期 `LBA 1 UFSERR 0x60102`）。
- 主机测试：`scripts/entry/test_*.py` 全部 9 份测试套件（59 项用例）通过。

### F46dl 动态线性 `over_linear`（`1220×64` / `78,080` 像素 / `256` 档透明度 / 154 页零拷贝 `BO_IMPORT`）

在 `d35c023` 基础上使用 Mesa `61a4146` 编译任意尺寸与步幅的 `over_linear` Valhall `v12` 计算着色器（`512 B`, `32 regs`, `preload=0x3000000000000000`, SHA-256 `011ba7e86f9c49d9bd721a1198d6dd6373d36c2f6ef5807603d73a50228f9074`, 32 字节 FAU：`dst_va/fg_va/width_pairs/height/dst_bpr/fg_bpr`），并扩展 `mali_csf_smoke.c`（`67,136 B`, SHA-256 `d6c75eca4228c31156e8ab190254b2a20f6f759df260b3e1bbc404464b48e13e`, `usb-dl.private` `711,776 B`, CDHash `2ca8bec457bfa2ea7d7fbf3b53817a2b6871f390`）新增第 5 次提交：尝试通过 `dlopen` 调用 `IOSurfaceCreate` 创建 `1220×64` `BGRA` `bpr=4928`（`315,392 B = 77 × 4 KiB` 页）缓冲；若返回 `NULL` 则诚实回退 `mmap` 并打印实际 `backing`。前景层 `fg` 同样经 `BO_IMPORT` 零拷贝导入（`77` 页），合计 **154 个非连续 4 KiB 用户态页**；派发 `77×16` 个 `8×4` 工作组（覆盖 `616×64` 以实测 `x=610..615` 越界裁剪），每行尾 `48 B`（共 `3,072 B`）填入 `0xA5` 哨兵。

- 产物：`F46dl.offline.bin` `a8f88316033860d107a9b0a55b7bda66fcda80d17951aab61cbbdaea7c0814a7`，`K70U-F46dl/boot.lab.bin` `a266d9430077744c1ca55de9a69d9738487519f9f7eb6ef6a6ff66ab52f6a8a8`。严格预链接 `0 missing / 0 stubbed / 214 + 50 = 264 branches`。仅刷 `boot_b`，Android A 411 s 就绪，`Enforcing`，`boot_b` 64 MiB 全量回读一致。
- USB SSH 第 14 次一次通过（`MALI_RC=0`）：
  - `INFO ok ver=1 id=0xc8700008 arch=12 pg=4096 cores=0x7700bb flags=0xf nc=1`
  - `PASS mali_ro_import_guard`
  - `PASS mali_csf_submit[0] va=0x10000000 marker=0x4b37305543534631 sync=1 fence=1 state=0`
  - `PASS mali_csf_over_bo[1] tile_va=0x10012200 alpha=160 px=384/384 fg=384/384 guards=48/48 sync=1 fence=2 state=0`
  - `PASS mali_csf_over_bo[2] tile_va=0x10002200 alpha=96 px=384/384 fg=384/384 guards=48/48 sync=1 fence=3 state=0`
  - `PASS mali_csf_import_over_bo[3] tile_va=0x10023200 alpha=224 px=384/384 fg=384/384 guards=48/48 sync=1 fence=4 state=0`
  - `NOTE iosurface_create=NULL`（`mobile` SSH 进程下 `IOSurfaceCreate` 返回 `NULL`，待排查参数/权限）
  - `PASS mali_csf_iosurface_over_linear[4] backing=mmap 1220x64 bpr=4928 pages=77 px=78080/78080 pad=3072/3072 sync=1 fence=5 state=0`
  - `PASS mali_csf_smoke sub=5 cmp=5 faults=0 q=0 def=0`
- `boot_trace.py` 解析 `pmsg46dl.raw`（106,397 B）：`MALISVC ok=1 hw_flags=11 abi_version=1`，5 次提交均完成 `MLIVE 1/3/6/5/7/8/9`（`step=8 arg0=1 arg1=0` 即 `pwrOffOk=1, faults=0`）与 `MLIVECMP error=0 fence=1..5 fault_flags=0`，`MALICLOSE error=0 submissions=5 completions=5`。零 `K70PAN/K70DAT/APPFAULT/APPTRAP/VMERR/NOSPACE`（仅 1 次早期 `LBA 1 UFSERR 0x60102`）。
- 限制：本轮为 `mmap` 双平面 154 页零拷贝（非真 `IOSurface` 对象）；`IOSurfaceCreate=NULL` 需进一步检查是字典属性还是 `mobile` SSH 会话权限所致。

### F46dm–F46dn 全屏 `1220×2712`（`3,308,640` 像素 / `6,526` 页零拷贝 `BO_IMPORT`）与 `CLOCK_MONOTONIC` 实测

在 `ec020eb` 基础上将 `over_linear` 扩展至原生全屏分辨率 **`1220×2712`**（`kBpr=4928`, `kPlaneBytes=13,365,248 B = 3,263 × 4 KiB` 页/平面，双平面合计 **`6,526` 个非连续 4 KiB 页**，`52,206` 个 `8×4` 工作组，行尾 `48 B × 2712 = 130,176 B` `0xA5` 哨兵），增加 `IOSurfaceCreate` 精简字典重试与 `IOSurfaceGetPropertyMaximum(kIOSurfaceWidth)` 诊断，以及 `CLOCK_MONOTONIC` 分段耗时。

- **`F46dm`**（`offline` `a04ea3a54e1aaf307f1889d2dced379930656203e9106041849c13f49f52f524`, `boot` `1e6964dae7e8527eab438c8d9153896ad4e874484ba73e83cbd2522ff476f475`, `pmsg` 105,256 B）：`kDstVa=0x10200000..0x10EBF000`（12.75 MiB）与 `kFgVa=0x10300000` 重叠，`RothkoMaliCsfLpae` 按预期拒绝 `vm_map[4]`（`MALI_RC=80`，`MALICLOSE error=0 submissions=4 completions=4`，零故障）；同时定位 **`NOTE iosurface_create=NULL max_w=0`**，仅凭创建失败和属性最大值为零，无法判定 `mobile` SSH 会话的访问权限。还需区分服务查找、打开和方法调用的返回值。
- **`F46dn`**（`offline` `b3c2584b102bba4e4df5a479ed2c18002efe72499275724e81f197f9103dcbfd`, `boot` `fe23f7be7c6cc3caff8a4e6d7bbd330d9f08703805e514cb4d4d7662c24cad6d`, `mali_csf_smoke` `67,184 B` SHA-256 `6bb279de70a80a49c45433d69220e3d1d3f5f350649a7507d15f98f2fdd97b07`, `usb-dn.private` `712,176 B`, CDHash `a644760df6ddff890ccf33916664558cbe410714`）：将 `kFgVa` 移至 `0x12000000`（17 MiB 间隔）。严格预链接 `0 missing / 0 stubbed / 214 + 50 = 264 branches`。仅刷 `boot_b`，Android A 411 s 就绪，`Enforcing`，`boot_b` 64 MiB 全量回读一致。
- USB SSH 第 14 次一次通过（`MALI_RC=0`）：
  - `INFO ok ver=1 id=0xc8700008 arch=12 pg=4096 cores=0x7700bb flags=0xf nc=1`
  - `PASS mali_ro_import_guard`
  - `PASS mali_csf_submit[0] va=0x10000000 marker=0x4b37305543534631 sync=1 fence=1 state=0`
  - `PASS mali_csf_over_bo[1] tile_va=0x10012200 alpha=160 px=384/384 fg=384/384 guards=48/48 sync=1 fence=2 state=0`
  - `PASS mali_csf_over_bo[2] tile_va=0x10002200 alpha=96 px=384/384 fg=384/384 guards=48/48 sync=1 fence=3 state=0`
  - `PASS mali_csf_import_over_bo[3] tile_va=0x10023200 alpha=224 px=384/384 fg=384/384 guards=48/48 sync=1 fence=4 state=0`
  - `NOTE iosurface_create=NULL max_w=0`
  - `PASS mali_csf_iosurface_over_linear[4] backing=mmap 1220x2712 bpr=4928 pages=3263 px=3308640/3308640 pad=130176/130176 sync=1 fence=5 state=0 sync_to_us=29933 wait_us=971486 sync_from_us=17347`
  - `PASS mali_csf_smoke sub=5 cmp=5 faults=0 q=0 def=0`
- `boot_trace.py` 解析 `pmsg46dn.raw`（105,663 B）：`MALISVC ok=1 hw_flags=11 abi_version=1`，5 次提交均完成 `MLIVE 1/3/6/5/7/8/9`（`step=8 arg0=1 arg1=0` 即 `pwrOffOk=1, faults=0`）与 `MLIVECMP error=0 fence=1..5 fault_flags=0`，`MALICLOSE error=0 submissions=5 completions=5`。注：`wait_us=971,486 µs` 含 `runMaliLiveJob` 固定 `IOSleep(500)`、GPUEB/CSF 冷启停及 10 ms 轮询周期；`sync_to_us=29,933 µs`（25.5 MiB）、`sync_from_us=17,347 µs`（12.75 MiB）。零 `K70PAN/K70DAT/APPFAULT/APPTRAP/VMERR/NOSPACE`（仅 1 次早期 `LBA 1 UFSERR 0x60102`）。

### F46do 常驻 12 核 GPU 会话、毫秒级全屏连续提交、48 位高地址 Tiler Heap 与双子队列实机验收

在 `4c46d25` 基础上一次性打通 `RothkoMaliCsf` 的常驻会话模型与 `NativeMaliMetal` 所需的 Phase-2 内核接口，消除 `F46dn` 中每次提交冷启停 GPUEB/CSF MCU、`IOSleep(500)` 冷却等待以及单着色器核上限导致的 `971.49 ms` 瓶颈：

1. **常驻 12 核 `MaliLiveSession` 与延迟关电（`LabLog.cpp` / `RothkoCPUDisplay.cpp` / `RothkoMaliCsfService.h`）**：
   - 首次提交执行冷启动：`GREF 40(1,1)` 上电 GPUEB，一次性将 196 页 CSF 固件与 `CSG0` 共享区映射入客户端 4 KiB LPAE `PGD`，上电 L2、绑定 `AS0`、启动 CSF 3.6 MCU（`0x03060000`）并完成 `PING` + `GLB_CFG`（`0x7700bb`），随后保持 MCU 常驻运行（`MCU_STATUS == 1`）。
   - 每次热提交前执行 `flushAs0()`（`MALI_AS_CMD_LOCK` `0x2F` → 清 `GPU_IRQ_CLEAR` bit 17 → `0x3304` `CACHE_CLN_INV_L2_LSC` → `MALI_AS_CMD_UNLOCK`）与 `csg0Cpu` 16 页清零 + `cleanToPoc`，保留固件 `CS0`/`CSG0` 翻转位重启流，按组 `core_mask` 解锁全部 **12 个着色器核（`0x7700bb`，`coreLimit = 12`）**，以 `2 µs` 间隔轮询流推进，完成后按“先停 `CS0`（`waitSh(so, 7, 0)`）→ 再终止 `CSG0`（`waitSh(go, 7, 0)`）→ 刷 L2/LSC（`0x3304`）”顺序收口，**全程零 `IOSleep`**。
   - 客户端关闭（`RothkoMaliUserClient::clientClose()` → 无锁 `drainAndCloseLiveSession()` → `rothkoMaliLiveClose()`，或窗口退出兜底）时统一执行单次关电：`HALT`（`steps=31`）→ `AS0` 恢复（`checks=15, pinned=0`）→ `RothkoCsf::Shutdown`（`beforeL2Off`、关 L2、软复位 `0x100`）→ `50 ms` 静置 → `GREF 41(1,0)` / `GREF 42(0,0)` → 解除 196 页固件映射并释放。
2. **扩展 18 选择器 ABI、`WAIT_SYNC` 阻塞唤醒与 48 位高地址 `TILER_HEAP`（`RothkoMaliCsfABI.h` / `Kmd.{h,c}` / `Dispatch.c` / `Transport.hpp`）**：
   - 选择器由 15 个扩展至 **18 个**（`1..7`, `12..22`，`INFO flags = 0x3f`），新增 `TILER_HEAP_CREATE`（`19`）、`TILER_HEAP_DESTROY`（`20`）与 `READ_TIMESTAMP`（`21`）。
   - 预留 `[0x0000FC0000000000, 0x0000FE0000000000)` 作为内核托管 Tiler Heap 高地址区（`ROTHKO_MALI_USER_VA_MAX = 0x0000FC0000000000`，单堆 256 MiB 步长，落于 48 位 LPAE `L0[504..507]`），在内核中分配并写入 Valhall `v12` 32 字节 `TILER_HEAP` 描述符 `{size, base, bottom=base+64, top=base+size}` 与 `chunk[i]` 单链表头 `next_va | (chunk_size >> 12)`（PoC 刷写），并按最近提交 `fence` 延迟回收。
   - `READ_TIMESTAMP` 直接读取 `CNTPCT_EL0`（`13 MHz`，`latest_flush=0`），避免在 GPUEB 断电态或 `meters.mali` 4 KiB 映射外（`USER_LATEST_FLUSH = +0x10000`）触发异常。
   - `RothkoMaliUserClient` 新增 `IOLockSleepDeadline` / `IOLockWakeup` 完成唤醒，支持 `GROUP_WAIT` 微秒级阻塞超时与 `ROTHKO_MALI_SUBMIT_FLAG_WAIT_SYNC` 单系统调用同步提交+等待。主机 3 份 C11/C++17 测试套件（`-Wall -Wextra -Werror`）与 9 份 Python 测试套件（59 项）全过。

| 产物 | SHA-256 |
| --- | --- |
| `rothko-mali-smoke`（`67,216 B`，CDHash `a90188f9fdb0231fb3dd481da898e5e4e9274279`，`usb-do.private` `714,512 B`） | `8752c51a1ff1574312c42438617660e5b7924645fd1e5b43c2647a45f7173ab3` |
| `F46do.offline.bin`（`50,765,824 B`） | `3f2bb0a7948355c124f5cbbff1fe619ecc047af47b3bbff7c673fc2882828bad` |
| `K70U-F46do/boot.lab.bin`（`67,108,864 B`） | `dd47c8f3ff6648833132cfc184f6bb8efaec9b9b31171c2de87975dbcaba0258` |

- **构建与刷写**：严格预链接 `0 missing, 0 stubbed, 214 + 50 = 264 branches`（`kernel.macho` `95526000ea7e496ca7a14a023b4694f8fab8761ee169d1b35de034b2d50fad35`）。仅刷 `boot_b`，Android A `411 s` 自动回切，`Enforcing`，`boot_b` 64 MiB 全量回读一致。
- **USB SSH 实机 8 连发验收（第 14 次连接一次通过，`MALI_RC=0`，单组双子队列 `subqueue_count=2` 交替提交）**：
  - `INFO ok ver=1 id=0xc8700008 arch=12 pg=4096 cores=0x7700bb flags=0x3f nc=1`
  - `PASS mali_read_timestamp t0=1612542904 t1=1612999948 dt=457044 hz=13000000`
  - `PASS mali_ro_import_guard`

| 序号 / 子队列 | 负载与验证目标 | 用户态等待耗时 | 内核 `exec_us` / `peakCores` | 结果校验 |
| --- | --- | --- | --- | --- |
| `[0]` `subq=0` | 冷启动 GPUEB+CSF 3.6 + `0x10000000` 标记写回 | `wait_us=22,689 µs`（`22.69 ms`） | `875 µs` / `0x3` | `marker=0x4b37305543534631`, `sync=1`, `fence=1` |
| `[1]` `subq=1` | 热态 `over_bo`（`0x10012200`, `alpha=160`） | `wait_us=620 µs`（**`0.62 ms`**） | `438 µs` / **`0x7700bb`（12 核）** | `384/384 px`, `384/384 fg`, `48/48 guards`, `fence=2` |
| `[2]` `subq=0` | 复用 VA `0x10002200` `over_bo`（验证 `flushAs0` TLB 刷新，`alpha=96`） | `wait_us=1,724 µs`（`1.72 ms`） | `488 µs` / `0x7700bb` | `384/384 px`, `384/384 fg`, `48/48 guards`, `fence=3` |
| `[3]` `subq=1` | 双页 `mmap` 零拷贝 `BO_IMPORT` `over_bo`（`0x10023200`, `alpha=224`） | `wait_us=3,158 µs`（`3.16 ms`） | `704 µs` / `0x7700bb` | `384/384 px`, `384/384 fg`, `48/48 guards`, `fence=4` |
| `[4..5]` `subq=0/1` | 48 位高地址 `TILER_HEAP`（`2 × 2 MiB` chunk，`WAIT_SYNC`）GPU DMA 读回 | `wait_sync_us=1,116 / 1,649 µs` | `496 / 576 µs` / `0x7700bb` | `ctx_va=0xfc0000000000`, `chunk0_va=0xfc0000010000`, `hdr0=0xfc0000210200`, `fence=5,6` |
| `[6]` `subq=0` | 全屏 `1220×2712` `over_linear`（`6,526` 页 `BO_IMPORT`，`52,206` 工作组） | `wait_us=35,837 µs`（**`35.84 ms`**，较 `F46dn` `971.49 ms` 提速 **`27.1×`**） | `35,131 µs` / `0x7700bb` | `3,308,640/3,308,640 px`, `130,176/130,176 pad`, `sync_to=38.03 ms`, `sync_from=17.61 ms`, `fence=7` |
| `[7]` `subq=1` | 全屏 `1220×2712` 二次热提交（二次翻转数据 + 单调用 `WAIT_SYNC`） | `wait_sync_us=35,442 µs`（**`35.44 ms`**） | `35,045 µs` / `0x7700bb` | `3,308,640/3,308,640 px`, `130,176/130,176 pad`, `sync_to=45.34 ms`, `sync_from=35.57 ms`, `fence=8` |

  - `NOTE iosurface_create=NULL max_w=0`（诚实报告 `backing=mmap`）
  - `PASS mali_csf_smoke sub=8 cmp=8 faults=0 q=0 def=0`

两次全屏测试的同步至设备、等待和同步回 CPU 三段合计分别为 91.476 ms 和 116.352 ms。未计入图像生成、结果校验及显示。27.1 倍仅比较等待字段，包含常驻模式省去的冷启停开销。两次使用 mmap，未验证 IOSurface 或系统桌面帧率。
- **保留日志 `pmsg46do.raw`（`108,634 B`，单次启动，CRC 正确）**：`MALISVC ok=1 hw_flags=11 abi_version=1`。用户态 `INFO flags=0x3f` 在桥接标志 0x0b 上增加了非一致性、Tiler Heap 和时间戳能力；整轮 8 次提交仅触发 **1 次** `GREF step=40 power=1 active=1` 与 `MLIVE step=4 version=0x03060000 cores=0x7700bb`，连续完成 `MLIVECMP error=0 fence=1..8 fault_flags=0`，并在句柄关闭时一次性完成 `GQUIET(31,7,0)` → `GRESET(0x100,0,0)` → `GASEND(1,0,0)` → `MLIVE 7(1,7)` → `GREF 41(1,0)` → `GREF 42(0,0)` → `MLIVE 8(pwrOffOk=1, submitCount=8)` → `MLIVE 9(0,15)` → `MALICLOSE(0,8,8)`。`SpringBoard`、`backboardd`、`lsd` 存活至 `180 s` 窗口结束（`287` 进程），零 `K70PAN/K70DAT/APPFAULT/APPTRAP/VMERR/NOSPACE`（仅 1 次早期 `LBA 1 UFSERR 0x60102`）。

### F46dp 全屏导入映射复用和等待时间差

源码 `fb0e30675ec6a6a6a5a930ba086277f37959571a`，UEFI `23052cf`，24B156，4 KiB 页。沿用 F46do 的 180 秒窗口、常驻队列和同一个用户态测试程序。只刷 boot_b。构建通过原有严格预链接检查，含 MSYNCMAP。

| 产物 | SHA-256 |
| --- | --- |
| F46dp.offline.bin | 513e6beff7a22d0cdbfc1e4ac823520f8c3f27cfb143d2defd039c7edc12f378 |
| K70U-F46dp/boot.lab.bin | d56c965861d74a754c7cbb88e887a40c357a3e527e3afebdfd21a125b5a8292b |

首次完整同步时保留导入缓冲的内核映射。只缓存 1 至 16 MiB 的整块导入，所有客户端总上限 32 MiB。每次仍对请求范围进行缓存维护。MSYNCMAP 实测保留 2 次，命中 3 次，释放 2 次。两次 1220×2712 全屏计算均核对 3308640 个输出像素和 130176 个填充字节。仍为 mmap，IOSurfaceCreate 返回空，未走桌面送显链。

| 镜像与 fence | 同步至设备 µs | 提交等待 µs | 其中 executeStream µs | 同步至 CPU µs | 三段合计 µs |
| --- | ---: | ---: | ---: | ---: | ---: |
| F46do 7 | 38027 | 35837 | 35131 | 17612 | 91476 |
| F46dp 7 | 31960 | 36016 | 34429 | 1951 | 69927 |
| F46do 8 | 45339 | 35442 | 35045 | 35571 | 116352 |
| F46dp 8 | 614 | 229473 | 34462 | 641 | 230728 |

第二次双向同步合计从 80910 降到 1255 µs，三段合计却增加到 230728 µs。等待比 executeStream 多 195011 µs。后者含硬件命令与轮询。现有记录无法分辨排队、执行前准备、锁竞争及唤醒。只有各一次对照，不据此估算持续帧率。

```sh
python scripts/entry/check_mali_resident.py PMSG CLIENT_LOG --reuse
```

第 14 次 USB 连接完成测试，MALI_RC=0。单次启动，PMSG 103594 字节，CRC 正确，无尾部数据。服务标志 11，客户端能力 0x3f。两条逻辑子队列交替使用 CSG0，8 次提交和完成，零故障、隔离、延迟回收。单次 GREF 40 → 41 → 42，复位、AS0 恢复和关电成功。保留 LBA 1 UFSERR 0x60102。Android A 在 399 秒重新连接，411 秒就绪，Enforcing，boot_b 全量回读一致。

### F46dq 常驻队列的计时缺口

源码 `8f8c63e6da1e9e15087dd120c44f33140e997fd4`，24B156，4 KiB，UEFI `23052cf`，180 秒窗口。只刷 boot_b，沿用 F46do 的独立 C 客户端。F46dq 增加分段计时并修正工作线程关闭期间的客户端引用。

| 产物 | SHA-256 |
| --- | --- |
| F46dq.offline.bin | 8f2caf37e63e61feb15f1ad2e09a53b7533723ed666306bf808852f8b4605099 |
| K70U-F46dq/boot.lab.bin | 5a691edf4ad96d6e120a4c3a56da693aa79460d0b6f22dcc84bbb09bf74f497d |

第 14 次 USB SSH 连接完成。客户端 8 次提交、8 次完成，故障、隔离和延迟回收均为零。两次全屏均为 mmap，逐像素 3308640/3308640，填充 130176/130176，IOSurfaceCreate 仍为空。

| fence | 同步至设备 µs | 等待 µs | 同步至 CPU µs | 三段合计 µs |
| --- | ---: | ---: | ---: | ---: |
| 7 | 25292 | 35061 | 684 | 61037 |
| 8 | 644 | 35044 | 596 | 36284 |

严格检查 `check_mali_resident.py PMSG CLIENT_LOG --reuse --latency` **未通过**。单次启动，103571 字节，CRC 正确，无尾部数据。fence 1 用户态等待 510564 µs，内核 MPOST 到 MRETURN 只有 16716 µs。该区间不含发布前及观察后返回用户态的时间。fence 1 至 6 有完整计时，fence 7 只留下 MLIVE 第 1 步，随后缺失计时、关闭和映射计数。原通用事件共用 64 条配额，独立的 GQUIET、GRESET、GASEND、GREF 41/42 仍存在。保留 LBA 1 UFSERR 0x60102。Android A 在 396 秒重新连接，411 秒就绪，Enforcing，boot_b 全量回读一致。

### F46dr 常驻队列分段计时

源码 `deb7fbbd08a9323f760c55efdb3960904bf1be28`，UEFI `23052cf`，iOS 27.2.1 24B156，4 KiB。预链接检查通过，缺失和桩均为零，264 条分支核对通过。仅写 boot_b。F46dq 的通用日志配额在第七次提交时耗尽，本轮分别限制常驻记录、关闭记录和电源记录为 80、8、16 条。

| 产物 | SHA-256 |
| --- | --- |
| F46dr.offline.bin | a78d9952d5dc4e430b80d1541a882ad4c5b0797f5f4b05733411d9a40ee35fe7 |
| K70U-F46dr/boot.lab.bin | f7559024a89262d867245e5d5662ea536c14914eaea2c037623ba0e6d032f606 |

沿用独立 C 客户端，USB SSH 第 14 次连接成功，MALI_RC=0。G720 核心掩码 0x7700bb，两条逻辑子队列交替使用同一硬件队列。客户端报告 8 次提交、8 次完成，故障、隔离和延迟回收均为零。两次 1220×2712 全屏合成都核对 3308640 个像素及 130176 个填充字节。IOSurfaceCreate 仍返回空，实际使用 mmap。此镜像未包含 MSURFIO 和 C++ 后端。

```sh
python scripts/entry/check_mali_resident.py PMSG CLIENT_LOG --reuse --entry
```

计时单位为微秒。入口到锁包含参数和调用者检查。执行段包含 executeStream 轮询。差值为用户态 CLOCK_MONOTONIC 等待减去内核入口至首次成功观察完成的时长，包含两端未观测的开销及计时误差。

| fence | 入口到锁 | 派发 | 排队 | 准备 | 执行 | 完成处理 | 观察完成 | 客户端等待 | 差值 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 0 | 2 | 693 | 14470 | 919 | 24 | 36 | 17815 | 1671 |
| 2 | 0 | 2 | 382 | 11 | 493 | 21 | 28 | 979 | 42 |
| 3 | 0 | 2 | 1093 | 9 | 449 | 17 | 30 | 1642 | 42 |
| 4 | 0 | 3 | 1128 | 12 | 421 | 22 | 27 | 1655 | 42 |
| 5 | 0 | 2 | 193 | 13 | 428 | 20 | 23 | 731 | 52 |
| 6 | 1 | 2 | 855 | 8 | 463 | 15 | 17 | 1401 | 40 |
| 7 | 1 | 4 | 775 | 12 | 35121 | 23 | 24 | 36024 | 64 |
| 8 | 1 | 3 | 641 | 10 | 35112 | 24 | 33 | 50144 | 14320 |

第 7 次同步至设备、等待、同步至 CPU 分别为 54574、36024、420 µs，合计 91018 µs。第 8 次分别为 667、50144、1179 µs，合计 51990 µs。两次执行段只差 9 µs。第 8 次从进入 externalMethod 至观察完成是 35824 µs，用户态单次 WAIT_SYNC 等待还有 14320 µs 在这个区间之外。无法据此区分进入内核前和返回用户态后的时间，也不能回推 F46dp 的 195011 µs。下一轮用同一时间基准同时测用户态调用前后和内核边界。上述合计不含 CPU 填充与校验，不能作为桌面帧率。

严格验收通过。单次 F44 启动，105010 字节，CRC 正确，无尾部数据。MSYNCMAP 保留 2 次、命中 3 次、释放 2 次。MALICLOSE 0/8/8，单次 GREF 40 → 41 → 42，复位、AS0 恢复和关电成功。仍有 LBA 1 UFSERR 0x60102。Android A 在 397 秒重新连接，413 秒就绪，Enforcing，boot_b 全量回读一致。正常关闭不覆盖强制中断时的竞争情况。

### F46ds 首次在真机运行 arm64e C++ 计算后端

内核与打包源码 `49d165f577d666e449e7f80b37010b9c424f57a6`，用户态探针 `55f704e`。实验机使用原有 USB 服务中的第七个程序，签名与构建方法见 [计算后端](../kits/rothko/metal/README.md#offscreen-nativemalimetal-compute)。

| 文件 | SHA-256 |
| --- | --- |
| F46ds.offline.bin | `e026e26ba4ca390a034f80c9edcbee2ae5860ae306326385f6f936ad846d4455` |
| K70U-F46ds/boot.lab.bin | `1295205e728baddd312c56fcdc40f49a101a16ed84fcf817ded8b916022374bc` |

USB SSH 第 14 次连接成功，mobile 运行 `rothko-mali-smoke --submit`，返回 0。设备 ID 为 0xc8700008，12 核，核心编号范围 23，CS 寄存器 128。先后使用驱动分配和进程导入的页，两次标记值与同步字均正确。第三次在逻辑子队列 1 提交 1220×2712 BGRA 混合，步幅 4928。3308640 个像素和 130176 个行尾填充字节全部一致，同步字为 1。

两次 IOSurfaceCreate 分别使用 4 项和 6 项属性，均返回空，max_width=0。实际后备为 mmap。F46ds 使用 --lab-low-log，0014 中的 IOKit 记录依赖 ROTHKO_CACHE_TRACE，故本轮没有 MSURFIO。仅凭这一点无法判断是否存在访问限制。后续用 0064 验证，先确认 RothkoMaliCsfService 的 IOOPEN 成功，再解释同一客户端的 IOSurfaceRoot 结果。

| fence | 子队列 | 测试 | 执行段 µs |
| --- | --- | --- | --- |
| 1 | 0 | 驱动分配页 | 826 |
| 2 | 0 | 导入页 | 414 |
| 3 | 1 | 全屏混合 | 35000 |

第三次从进入内核到观察完成共 36068 µs，其中排队 1003 µs。用户态提交至等待返回 36140 µs，差额 72 µs。未计 CPU 填充、导入或结果回读，未接入应用 Metal 和桌面送显。

验收命令为 `python scripts/entry/check_compute_backend.py PMSG CLIENT_LOG --backing mmap`。期望使用 IOSurface 时必须指定 `--backing iosurface`，两种结果不可互换。单次 F44 启动，106130 字节，CRC 正确，无尾部数据。一次 GPUEB 周期，3 次完成，无故障，MALICLOSE 0/3/3，MSYNCMAP 2/1/2，复位、AS0 恢复和关电均通过。仍有 LBA 1 的 UFSERR 0x60102。仅刷 boot_b。ADB 在 396 秒重连，Android A 在 411 秒就绪，Enforcing，boot_b 64 MiB 全量回读一致。

### F46dt 低日志模式下的 IOSurface 调用

源码 7488a2f08690d60a4c512034c2af332f3340c6b4。沿用 F46ds 的 arm64e C++ 程序。新增 0064，未包含后续按别名同步及上游错误传递补丁。

| 文件 | SHA-256 |
| --- | --- |
| F46dt.offline.bin | e313c90c2611b702cec71ba9f821b2b25c10c0e0e90e488d786e406aaf542473 |
| K70U-F46dt/boot.lab.bin | 49b90e281cad9edcfb520ee902ac4f8609429aa226c56de22a88181040112b73 |

USB SSH 第 14 次连接成功。mobile 运行 rothko-mali-smoke --submit，返回 0。两次标记测试均通过。4 项与 6 项属性的 IOSurfaceCreate 均返回空，max_width=0。全屏 mmap 混合的 3308640 个像素和 130176 个填充字节均正确。

三次执行段分别为 763、475、22620 µs。全屏混合从进入内核到观察完成 23413 µs，用户态提交等待 33527 µs。单次 F44 启动，103592 字节，CRC 正确，无尾部数据。MALICLOSE 0/3/3，MSYNCMAP 2/1/2。仅写 boot_b，ADB 在 396 秒重连，Android A 在 412 秒就绪，Enforcing，64 MiB 全量回读一致。

```text
MSURFIO provider=RothkoMaliCsfService operation=IOFIND argument=0 result=0x00000000
MSURFIO provider=RothkoMaliCsfService operation=IOOPEN argument=0 result=0x00000000
MSURFIO provider=IOSurfaceRoot operation=IOOPEN argument=0 result=0xe00002e2
```

验收命令为 `python scripts/entry/check_compute_backend.py PMSG CLIENT_LOG --backing mmap --require-io`。该命令核对计算结果、同步和 Mali 打开的阳性对照。IOSurface 的返回值需要单独解释。

原始记录中，Mali 查找与打开均成功。第二次提交后，IOSurfaceRoot 类型 0 打开返回 `0xe00002e2`。[锁定版本的 IOReturn.h](https://github.com/apple-oss-distributions/xnu/blob/ac9718fb1af618d5ce8678d0dc6e8a58f252216f/iokit/IOKit/IOReturn.h) 对应 `kIOReturnNotPermitted`。没有记录到 IOSurface 用户客户端方法调用。两次创建尝试只观察到一次打开失败。当前证据限于通过 USB SSH 启动的 mobile 进程，不能据此确定是哪项策略，也不能推断所有应用同样失败。下一轮应使用正常具备 IOSurface 访问条件的图形客户端或由已有显示路径管理的表面，保留原有权限检查。

第三次执行段为 22.620 ms，用户态等待 33.527 ms，内核记录覆盖 23.413 ms，区间外仍有 10.114 ms。这一次计时未包含前两次标记之后到全屏提交前的约 7.1 秒，不能换算为桌面帧率。LBA 1 的 UFSERR 0x60102 仍在。

### F46du 真实 IOSurface 双层复制对照

源码 6efb8a5de0b4d697fb9b357237689d481120f449，实验画像与 F46dt 相同。仅刷 boot_b。固件、页面大小与 SSH 测试程序均保持不变。MDCOMP 记录是否启用了新的 64 字节比较，以及上帧画面和 RGB 计数是否可复用。

| 文件 | SHA-256 |
| --- | --- |
| F46du.offline.bin | fa651a07c571e96a3a9db82916677eb1328ad785f6b0cd6f7192ba7557121d1f |
| K70U-F46du/boot.lab.bin | 0adc11b4b1aebfd0a08b3b6c3f11b6776371103fb1c364500231cfa46f78e364 |

显示侧由 NativeLegacyDisplay 持有并只读映射系统原本提交的 IOSurface。前 48 帧全部有非黑像素且 pulse=3。首帧写满两层，第 2 帧起有有效的历史画面。前 4 帧预热，5 至 48 帧按原版、新版、新版、原版重复 11 组。两种路径都检查全部可见像素，行尾 16 字节沿用同一处理。

| 路径 | 样本 | 复制中位数 µs | 每层写入中位数 B | 提交间隔中位数 µs |
| --- | ---: | ---: | ---: | ---: |
| 原版 | 22 | 18370.5 | 1120 | 40598.5 |
| 新版 | 22 | 18348.5 | 960 | 40814.5 |

按每组原版两帧均值减去新版两帧均值，差值中位数为 1494 µs，6/11 组用时下降。相邻帧内容和调度可能不同，提交间隔包含应用与系统等待，不能直接视为面板刷新率。这里改动的是 CPU 向两层扫描缓冲复制的路径。

独立 G720 测试完成 3/3，执行段 802、404、34893 µs，用户态全屏提交等待 35676 µs。mmap 目标的 3308640 个像素与 130176 个填充字节全部通过。此镜像未使用后续的共享所有权工厂或别名回读代码。

单次 F44，112038 字节，CRC 正确，无尾部。Android A 在 399 秒重连、412 秒就绪，Enforcing，64 MiB boot_b 全量回读一致。

~~~sh
python scripts/entry/check_scanout_copy.py PMSG
python scripts/entry/check_compute_backend.py PMSG CLIENT_LOG --backing mmap --require-io
~~~

这次新路径的复制中位数仅减少 22 µs，11 组中只有 6 组更快，最差一组反而增加 14025.5 µs。没有稳定收益，后续源码恢复原有复制路径。此结果只适用于本轮前 48 帧，不能用来推断其他应用的性能。

### F46du 设置图标重绘故障

用 `python scripts/entry/check_varstore.py --diting ../UniXNU-diting --preferences-pmsg PMSG` 只读核对 Data，最新事务为 21115。Preferences 的 PID 346 和 360 均成功 exec，随后出现 ESR 0xf2000001，CHILD status=5，namespace=2，reason32=5。各自的系统 SIGTRAP 报告与退出栈前 16 帧逐帧一致。两份报告前三帧均为 _IconServices_SwiftUI +0x5eec、+0x553c、+0x240c，随后进入 SwiftUICore 与 AttributeGraph。该故障点在 F46cq 已出现。仍缺少真实输入图像格式、请求的重绘尺寸及 IFGraphicsContext 失败原因。不能由此断定与独立进程打开 IOSurfaceRoot 失败存在因果关系。

独立 mobile 进程仍然在打开 IOSurfaceRoot 时得到 0xe00002e2。系统本身持有的 IOSurface 与该客户端的 mmap 路径是两个独立测试。仍有 LBA 1 UFSERR 0x60102。

### F46dv 图标重绘与 G720 回读

镜像源码 080d30f51b57e9220d2070a58bd64ffd29ef069a。独立 arm64e 客户端来自 57f79a5，签名后 112432 字节。USB SSH 的 mobile 会话先运行 `--submit`，再用独立进程运行 `--icon`。

| 文件 | SHA-256 |
| --- | --- |
| F46dv.offline.bin | cf14078cc15617ee3dfe77522bcf912fa00ec9046f8fbe5e1fcbc5d6eed0d1bb |
| K70U-F46dv/boot.lab.bin | 4f6f9cb9e93481a8dc4a467ee5d5546e2c4c264ea1e4e160817cb281990d347a |
| rothko-mali-smoke | 7f658f354161cf607a2b92c1e835c11b3f9b4543d4f63672046fb511303c89c4 |

**图标矩阵失败，60/70，退出码 4。** 七种源图均可创建。所有直接 CoreGraphics 位图对照均成功。仅 DeviceGray 的 10 组 IFGraphicsContext 创建全部返回空，未取得 CGContext 和输出图像。输入为独立合成的 60×60 位图，每种格式检查 28、29、29.5、30、32 点和 2×、3× 两种倍率。

| 输入 | 成功数 | 29.5 点 × 3 | 输出 bitmapInfo、每分量和每像素位数 |
| --- | ---: | --- | --- |
| DeviceRGB BGRA8、sRGB BGRA8、线性 RGBA16F、alpha8 | 40/40 | 89×89 | 0x1，8，32 |
| Display P3 BGRA8、Display P3 RGBA16F | 20/20 | 89×89 | 0x1101，16，64 |
| DeviceGray gray8 | 0/10 | 无 | 无 |

gray8 和 alpha8 的源图日志都为 bitmapInfo=0、8 位分量、8 位像素。仅凭这些字段不能区分两种情况。尚无证据表明 Preferences 出错时传入了 DeviceGray。后续提交 13cef28 的颜色空间、掩码和灰度转 BGRA 对照尚未在本机运行。

**独立离屏 G720。** 通过共享所有权工厂创建后端，按导入页地址同步输出。普通和导入内存标记均通过。全屏 mmap 目标逐像素通过 3308640 项，130176 个填充字节无变化，sync=1，退出码 0。三次执行段为 843、529、34864 µs，末次用户态等待 35740 µs。MALICLOSE 0/3/3，MSYNCMAP 2/1/2，关电完成。mobile 客户端打开 IOSurfaceRoot 仍返回 0xe00002e2。此流程未使用 Metal 应用提交或桌面 GPU 合成。

CPU 送显前 48 帧均有非黑像素且 pulse=3，复制中位数 19.133 ms。F44 日志 103339 字节，单次启动。ADB 在 399 秒重连，Android A 在 411 秒就绪，Enforcing，boot_b 全量回读一致。Data 只读检查 xid=21337。LBA 1 仍有一次 UFSERR 0x60102。180.054 秒观察窗口内无触摸样本、APPFAULT、APPTRAP 或内核 panic，未验证设置启动。

~~~sh
python scripts/entry/check_compute_backend.py PMSG CLIENT_LOG --backing mmap --require-io
python scripts/entry/check_icon_context.py CLIENT_LOG --reproduce-gray8
python scripts/entry/window_summary.py PMSG
~~~

默认图标检查要求 70/70，本轮会失败。复现模式仅确认与上述故障一致。

## F46dw 存储与交互实测

构建 41a0beb751427be286e3715c05bf422872f35736，客户端 2dff935，未包含后续 bd1f899。F46dw.offline.bin 的 SHA256 为 `b24b4df0a1fa19505d80e5516ee2db8c9f4312a4e9e16d5b1d35b9868551a64b`，K70U-F46dw/boot.lab.bin 为 `1cea4ecdd31e6558f9c7abc12effa2b9c7c74fe3a55118f450dfecf9a8db810d`。boot_b 64 MiB 回读一致。399 秒 ADB 返回，411 秒 Android A 就绪，Enforcing。一次 F44 记录 111262 字节，CRC 正确。早期 LBA 1 一次 UFSERR 0x60102。

Data 共 13 个有效检查点。最新 xid 21491 的空间管理器报告空闲 149483/524288 块，612282368 字节。24B156 的全量暂存树逻辑长度 1243458174 字节。0049 已复用上游 zzy-staged-system-apps 的遍历器，限定 5 个包共 17818063 字节。剩余空间不足以直接复制全树，仍不能单独解释 F46da 中连已枚举的 5 个也缺失。先验证更大 Data 上的全量迁移，暂停修改 LS 缓存。Android A 只读扫描 sdc93 相对区间 [16383,17408) 与 [19457,20480) MiB，完整内容均与等长零流一致。

180.056 秒窗口中 HID 按下及抬起各 14 次，错误为零。49 个非黑采样 pulse=3，前 48 帧 CPU 复制中位数 19.300 ms。触摸到提交抽样 621.085、86.983、104.498、69.331、81.258、213.162、172.346、212.157、67.508 ms。设置进程 361、368 均在 _IconServices_SwiftUI+0x5eec 触发 SIGTRAP，各自的系统报告均匹配 16/16 帧。独立图标测试 60/70，退出 4。DeviceGray 的 10 个上下文均为空，Alpha8 均成功。DeviceGray 转 BGRA 对照的两处采样精确匹配，29.5 pt ×3 产生 89×89 画布。真实崩溃的输入格式仍未知。

移动用户 SSH 进程打开 IOSurfaceRoot 仍返回 0xe00002e2。mmap 上两次标记与六次混合执行时间依次为 832、381、34881、34611、34700、34873、2179、773 微秒。全屏 X Task Increment 按 1/4/4/1 测量，未见明显收益。最后一帧连续更新 (0,71,1220,128) 和 (1098,2587,122,125)，期间 CPU 未重写目标。六次均检查 3308640 像素与 130176 个填充元素，零差异。MALICLOSE 0/8/8，MSYNCMAP 2/9/2。尚未接入桌面送显。

~~~sh
python scripts/entry/check_varstore.py --space --diting DITING --preferences-pmsg PMSG
python scripts/entry/check_compute_regions.py PMSG CLIENT_LOG --backing mmap
python scripts/entry/check_icon_context.py CLIENT_LOG --gray-control
python scripts/entry/window_summary.py PMSG
~~~

## F46dy IOSurface 映射复用

源码 0895b9fe36025c5278116291439d6ccef87060c4，沿用 F46dw 的 2 GiB 持久 Data 与 180 秒限时配置。只更新 boot_b。本轮不运行 SSH 图标和 GPU 程序。F46dy.offline.bin 的 SHA256 为 `18b675cda5412e3d09016fe16d11515a39a25619030843e5fb5c8a9dd53678eb`，K70U-F46dy/boot.lab.bin 为 `f821155d7e00c9a66a4203184656c53d45bb16768dded2d96eaaa73ed9e0b9d6`。

每次呈现都在验证请求及单层 BGRA 格式后调用原 IOMemoryDescriptor::map。第 13–36 帧期间额外保留至多 3 个只读映射，每个不超过 16 MiB。仅当 IOKit 返回相同的映射对象时计为命中。旧映射从不直接用作下一帧像素来源。首帧双层全写耗时 45080 µs，另计。

| 帧 | 数量 | 映射 µs | 复制 µs | 释放 µs | 每层写入 B | 提交间隔 µs |
|---|---:|---:|---:|---:|---:|---:|
| 2–12 逐帧释放 | 11 | 137 | 20052 | 1113 | 960 | 51176 |
| 13–36 保留 | 24 | 12 | 2914.5 | 2 | 960 | 22324.5 |
| 37–48 恢复逐帧释放 | 12 | 135.5 | 24235.5 | 1213 | 10048 | 46699 |
| 其中复用成功 | 22 | 11.5 | 2910 | 2 | 960 | 22028.5 |

各列为中位数。第 13、14 帧首次取得两个映射，之后 22 帧连续命中。合并第 2–12、37–48 帧的 23 个基线样本，复制中位数 21407 µs。不同帧的内容和调度存在差异。测量覆盖启动时的 CPU 双层送显，没有测量游戏、Metal 渲染或日常操作帧率。48/48 非黑且 pulse=3，USB 最后报告第 109 帧。未观察到触摸输入。

180.056825 秒，单条 F44 共 103224 字节，CRC 正确无尾部。无 K70PAN、APPTRAP、VMERR、VRERR、BIOERR、NOSPACE，仍有一次 LBA 1 UFSERR 0x60102。ADB 于 396 秒重连，Android A 在 411 秒就绪，Enforcing，boot_b 全量回读匹配。旧 Data 从 xid=21491 推进到 21666，165287/524288 块可用。此版本不包含后续的核心掩码校验和增量 USB 预览。

~~~sh
python scripts/entry/check_scanout_copy.py PMSG --maps
python scripts/entry/window_summary.py PMSG
python scripts/entry/check_varstore.py --space --after 21491
~~~

## F46dz 持续复用显示映射

构建 52699fd698801651d7472868042e8bb2a62008e9。F46dz.offline.bin 的 SHA256 为 `5b35632f45e3345252b4be6d43692a5706acbfeb85be2cf678a7442e66c50a66`，K70U-F46dz/boot.lab.bin 为 `111c4126c2ccd8a657d78d107f18630107aeb5cd4d862221b1830f9251ef6843`。boot_b 全量回读一致。继续用原有 Data、只读应用视图和 180 秒低日志采样。未开启常驻或改动 LS 缓存。

两次启动按相同口径重放。除首帧外各列均统计第 2–48 帧。复制耗时是 CPU 处理双层送显的时间。每层写入量、提交间隔与帧内容和调度有关。

| 构建 | 首帧全写 ms | 复制中位数 ms | 每层写入中位数 B | 提交间隔中位数 ms | 最长提交间隔 ms |
|---|---:|---:|---:|---:|---:|
| F46dw | 44.489 | 19.285 | 1536 | 42.012 | 949.062 |
| F46dz | 14.376 | 2.923 | 960 | 17.854 | 217.449 |

F46dz 同时引入映射保留与 USB 增量预览，已移除 MMAPIO，无法分离两项改动的贡献或单独计算映射命中率。49 个送显采样均非黑且 pulse=3，含第 128 帧。USB 收到第 47 帧完整的 1654320 字节预览，131 种 RGB565 值，10817 个非零像素，后续帧号到 215。HID 已绑定，未采到按下或抬起。本轮不代表触摸延迟、应用帧率或桌面已使用 GPU。

移动用户打开 Mali 成功，打开 IOSurfaceRoot 仍返回 0xe00002e2。mmap 离屏提交两次标记、四次全屏及两次局部更新。后六次各检查 3308640 像素和 130176 个填充元素，均无差异。GPU 执行段依次为 35237、34973、35008、35222、2066、634 µs。MALICLOSE 0/8/8，MSYNCMAP 2/9/2。

180.056557 秒，单条 F44 共 105154 字节，CRC 正确无尾部。末次 SpringBoard PID 30，backboardd PID 65。无 K70PAN、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR、NOSPACE。早期 LBA 1 仍有一次 UFSERR 0x60102。399 秒 ADB 返回，411 秒 Android A 就绪，Enforcing。2 GiB Data 从 xid 21666 推进至 21870，13 个有效检查点，可用 160889/524288 块，628.47 MiB。补丁 0066 在本轮之后提交。

~~~sh
python scripts/entry/check_scanout_copy.py PMSG --steady
python scripts/entry/check_compute_regions.py PMSG CLIENT_LOG --backing mmap
python scripts/entry/window_summary.py PMSG
python scripts/entry/check_varstore.py --space --after 21666
~~~

## F46eb 全量暂存真机验证

源码 `46d0512c9da3dbf4e92c0f0f073b7e57ec1c1a0f`，校验脚本 `86a0677`。K70U B 槽 `K70U-F46eb/boot.lab.bin`（SHA-256 `6a6e8bf4a32dfe4214aa0de663c12de9bfa2a6f62e969104ee6843cc28fd392b`）。8 核，7744 MiB 窗口，`--ram-var-mib 4096 --lab-full-apps --graphics-seconds 180`，未启用持久化及常驻。用空的稀疏内存盘检查首启，不改写原卷。

| 检查 | 结果 |
| --- | --- |
| 内存 Data | RAM4G!，197 个初始目录，挂载成功。峰值驻留 501008 页（1957.06 MiB），无 NOSPACE |
| 完整暂存树 | APPSEED stage=2 error=0，14692 个目录，6016 个文件，1243458174 字节，failed=0，匹配 24B156 的 52 包清单 |
| 后续处理 | installd PID 162 与 lsd PID 122 查找 app-root 均成功。没有逐包枚举记录，不能由此推算安装、注册或可见图标数量 |
| 画面 | 53 个送显采样，前 4 个为黑，第 5 帧在窗口第 130.292 秒出现非黑像素。49 个非黑样本 pulse=3，末个样本为第 640 帧。USB 第 4 帧全黑与日志一致 |
| 进程 | 窗口约第 171 秒，SpringBoard 30 与 Setup 371 相隔约 73 ms 收到信号 9，均为 namespace=10、reason32=0x5bc1ea44。lsd 122 正常退出。末次采样 SpringBoard 489、Setup 544、lsd 490、backboardd 65。退出触发原因待查 |
| 回到 A 槽 | 420 秒 ADB 返回，433 秒 Android 就绪，Enforcing，boot_b 整体回读匹配。原 Data 含标记区共 2049 MiB 的 SHA-256 前后一致，13 个有效检查点，xid 21870，余 628.47 MiB |

单条 F44 109681 字节，CRC 正确无尾部，窗口 180.055287 秒。早期 LBA 1 一次 UFSERR 0x60102。新卷的 SSH 主机密钥与持久卷不同，严格校验拒绝连接，保留原信任记录。本轮没有用户态 GPU 测试。内存盘驻留页数与持久 APFS 剩余空间不是同一指标，不能据此断定 2 GiB 新卷够用。现有持久卷的剩余空间小于整批文件总量，尚不能将图标缺失归因于空间。

~~~sh
python scripts/entry/check_staged_apps.py PMSG --full --volatile --services
python scripts/entry/window_summary.py PMSG
python scripts/entry/check_varstore.py --space
~~~

## F46ec 真机触控与 G720 缓存对照

源码 `4689dee65c2bec6a1b82f72bad7aec5139569bec`，K70U B 槽 `K70U-F46ec/boot.lab.bin`，SHA-256 `588ae538348961cebff9e0da7592c1c9ada20f389c5bbad8b75c8c66609353b9`。沿用 F46dz 的 2 GiB 持久卷和 180 秒窗口，USB SSH 固定主机密钥，mobile 运行 `rothko-mali-smoke --cache`。

### 触控

HID 至少 258 条报告，采到按下和抬起各 28 次，无采样错误。MTOUCH 的 48 个记录覆盖 8 组按下后的首次提交，按下时刻取成功发送 HID 后的时间戳。提交结束不代表屏幕已完成扫描，也不能认定该帧内容由这次按下触发。

| 首帧序号 | 按下至复制入口 (ms) | 按下至提交完成 (ms) |
| --- | ---: | ---: |
| 214 | 52.248 | 60.702 |
| 219 | 13.628 | 22.487 |
| 264 | 2.704 | 11.119 |
| 271 | 69.834 | 83.954 |
| 277 | 252.941 | 266.511 |
| 282 | 12.985 | 26.432 |
| 283 | 207.116 | 221.140 |
| 287 | 216.127 | 224.658 |

按下至提交完成中位数 72.328 ms。三组超过 200 ms 的间隔中，进入显示复制后的耗时只有 13.570、14.024、8.531 ms。需要检查输入投递、主线程处理和合成调度。第 2–48 帧启动样本的 CPU 复制中位数 2.886 ms，不能用作触控延迟。送显采样 53/53 非黑且 pulse=3，USB 预览第 647 帧 104027 个非零像素，状态计数后续到 653。

### G720

MALISVC 能力 0x4b 含 GPU_WB，旧 0x0b 仅适用于无需写回的测试。检查器要求缓存模式携带该位，继续拒绝未知位。两个标记后，独立分配的 NC 和 WB 缓冲均用 4928 字节步长、X 增量 4。每次验证 3308640 个像素和 130176 个行尾字节，无差异，sync=1。未走 IOSurface，也未改动桌面合成器。

| Fence | 缓存 | 区域 | 执行 (µs) | 客户端等待 (µs) |
| --- | --- | --- | ---: | ---: |
| 3 | NC | 全屏 | 34743 | 35048 |
| 4 | WB | 全屏 | 30544 | 31017 |
| 5 | WB | 全屏 | 30558 | 31380 |
| 6 | NC | 全屏 | 34755 | 35209 |
| 7 | WB | 1220×128 | 1893 | 2134 |
| 8 | WB | 122×125 | 639 | 2021 |

全屏每组仅两次，平均执行时间减少 12.1%，客户端平均等待减少 11.2%。局部更新沿用第 5 次结果。MALICLOSE 0/8/8，MSYNCMAP 0/0/0。窗口 180.056079 秒，单条 F44 110351 字节，CRC 正确。末次 SpringBoard 30、backboardd 65。一次早期 UFSERR 0x60102，无 K70PAN、APPFAULT、APPTRAP、VMERR、VRERR、BIOERR 或 NOSPACE。399 秒 ADB 返回，411 秒 Android A 就绪，Enforcing，boot_b 回读匹配。Data xid 21870 → 22046，余 628.48 MiB。

~~~sh
python scripts/entry/check_compute_regions.py PMSG CLIENT_LOG --backing cache
python scripts/entry/window_summary.py PMSG
python scripts/entry/check_scanout_copy.py PMSG --steady
python scripts/entry/check_varstore.py --space --after 21870
~~~

## F46ed 首次真机常驻验证

源码 `4689dee65c2bec6a1b82f72bad7aec5139569bec`。相对 F46ec 仅在内核配置增加 `--resident`，保留 `--graphics-seconds 180 --lab-low-log --ram-var-mib 2048 --lab-varstore`，打包仍用 `--lab-app-view`。未改动分区布局，未启用全量暂存或 LS 重建。原卷启动前 xid 22046。

严格预链接 0 缺失、0 存根，214 + 50 分支匹配。检查 systemcalls.o 引用 rothkoResidentSample 和 rothkoResidentPolling，预链接前后均有 RESIDE。F46ed.offline.bin 共 50794496 字节，SHA-256 `8fca622cc166fb714d57379f194a881492daa44e28ced3e901bb3dfaaa91d2c1`。本地签名和 AVB 校验通过，核对真机 b17201 父布局及上一版后只写 boot_b。K70U-F46ed/boot.lab.bin 共 67108864 字节，SHA-256 `f9d07480c5d5fa9ada60f3b30398fdf0362d2d2fef2510a32d09358fd74f93d6`。B 为试启动，未标成功，未复位回读。

| 观察 | 真机结果 |
| --- | --- |
| 启动 | USB tries=5 armed=5 ring=0 wdt_ready=1，Data vst=2 stage=8 error=0 dirs=197 |
| 窗口结束 | 设备计时约 271.76 秒，SpringBoard PID 30、backboardd PID 65 同时采到 sample_s=180 |
| 常驻 | 同一 USB 连接 39 组连续检查，历时 152483 ms，两项采样从 180 推进至 330，PID 未变，vrerr、bioerr、nospace 均为 0。ufserr 启动时已为 1 |
| 后续复查 | 重新连接 USB，设备计时 465.79 秒时两项采样均为 370，PID 保持。预览第 218 帧共 1654320 字节，10401 个非零像素。越过启动窗口后未观察到新的帧号 |
| 常驻后 G720 | 首次连接已固定主机密钥的 SSH 即成功，mobile 运行 --cache。两次标记、四次全屏和两次局部更新客户端均通过，MALI_RC=0。六次等待 35625、30985、30977、35380、2434、1032 µs，每次像素和行尾均无差异 |

常驻不产生定时复位的 CRC 记录，不能由客户端结果推出内核执行时间、完成数寄存器或关电顺序。下列检查分别核对同一次观察中的连续进程采样和另存的 USB SSH 输出。两份日志的先后关系由采集过程确认。常驻会抑制 FTSCAN 等高频记录。进程存在和既有画面均无法证明主线程响应，仍需常驻后的实际交互和长时间温控验证。

~~~sh
python scripts/entry/usb_debug.py watch --wait 200 --seconds 405 --processes --health > WATCH.log
# Release the USB interface before starting the pinned SSH client.
python scripts/entry/check_resident.py WATCH.log --cache-log CLIENT_LOG
~~~

### F46ed 常驻后桌面和设置

继续观察同一次 B 槽启动。设备计时 1317.99 秒仍为第 218 帧，1330.04 秒推进至 325，1350.31 秒为 326，1471.11 秒为 419。第 419 帧 USB 预览共 1654320 字节，有 321 种 RGB565 值、9741 个非零像素。该页可见 Settings、搜索和 Dock 中的电话图标。设备计时 1556.32 秒为第 420 帧，SpringBoard 30 与 backboardd 65 均采到 sample_s=1460。触控报告计数从第 10000 次扫描后不再更新，不能把这些帧对应到特定手势。

通过固定主机密钥的 USB SSH 只读检查移动用户的 Preferences 系统报告。以 bootSessionUUID 分组，结合 launchd 的启动时间、报告进程时间与 uptime 区分同名旧报告。近期同组五个进程 PID 887、942、945、948、950，启动后分别约 1.755、1.314、1.220、1.218、1.280 秒出现 SIGTRAP。五份均为 159 帧，头三帧均为 _IconServices_SwiftUI +0x5eec、+0x553c、+0x240c。磁盘上其他启动的报告不能按文件名时间合并。保留摘要，不提交原始报告。

常驻后 USB faults 中 apptrap=0。原有异常钩子经过 rothkoWindow() 判断，常驻模式返回 0。系统退出报告证明这个读数会漏报，不能据此判断应用稳定性。现有报告未给出原图的像素格式。

同次启动超过 35 分钟后，USB 仍有应答。设备计时 2113 秒时 SpringBoard 30 与 backboardd 65 均采到 sample_s=2020，帧号 423。通过固定密钥的 SSH 在 mobile 下执行已签名的 `rothko-mali-smoke --regions`。四键和六键 IOSurfaceCreate 均为空，max_width=0。实际使用 mmap。两项标记通过，四次全屏和两次局部更新各检查 3308640 像素和 130176 字节行尾，差异均为 0，sync 均为 1。客户端等待 36227、35333、34990、35403、2419、952 µs，MALI_RC=0。结束后设备计时 2148 秒，帧号仍为 423。只用 check_compute_regions.verify_client 复核该输出。没有内核时间线，也未向屏幕提交帧。

设备计时 2675.6 秒时，两个进程采样均为 2580 秒，PID 未变。帧号 423。用同机 Android 的 LVTS 系数换算，16 路中 15 路有效，33.719–35.476 °C。第 4 组第 3 路无效。CPU 0、4、7 的请求值分别为 1014、702、1274 MHz。这是静态桌面的一次采样，未测持续负载。

### 设置图标重绘的尺寸判据

同一次启动的五份报告匹配 24B156 的 _IconServices_SwiftUI，UUID 为 `f4a6a477-1b2e-3459-95bc-d42ba3ef3f38`。PC 在 +0x5eec，LR 在 +0x5e5c，ESR 为 0xf2000001。五次 X19 都非零，X20、X21、X0 都为零。源图非空，创建上下文已经返回空。对照该映像的调用顺序，+0x5dd8 和 +0x5ddc 保存请求宽高至 D8 和 D9，+0x5df0 和 +0x5df4 在调用工厂前取回。后续抵达断点的路径未覆盖这两个被调用者保存的值。系统报告没有相应浮点寄存器，不能从报告恢复实际尺寸。

0068 只在本机开发版进入常驻、进程名为 Preferences 且异常及寄存器特征相符时记录最近一次候选尺寸。USB 151 通过 `python scripts/entry/usb_debug.py iconsize` 读取。sampled=0 表示尚无采样，数值按点向下取整到 1/256，零单独保留，超出范围显示 invalid。无新定时器，不读取用户内存，不改写异常或持久日志。需要同时核对同次启动的系统报告才能归因。尺寸不包含倍率、色彩空间或位图格式。F46ed 和 F46ee 均不含此改动。

## F46ef 常驻触控、设置和独立图层

F46ed 退出前观察到第 1094 帧，人工进入 fastboot，切回 Android A。旧 Data 13 个有效检查点，xid 22489，余 137802 块（538.29 MiB）。系统缓存仍有 Calculator、Contacts、Files、MobileCal、MobileTimer 路径，用户缓存这五项均为零。布局与期望布局各有七个条目。未改写 LaunchServices。F46ee 未上机，已清除产物。

源码 `6bc4f0952e51a13d1e37f4a888a4ad86de49fc07`，K70U-F46ef/boot.lab.bin，SHA-256 `07b885c783efea23d2b7bbedaa89b477c1e0987f984088bf40e41eb9581f8471`。沿用 F46ed 常驻、原 2 GiB 持久卷、只读 app view。新增常驻触控计数、0067、0068 和签名的独立图层客户端。只写 boot_b，确认 A 成功且可启动，B 未标成功。真机 USB 22.95 秒 tries=5 armed=5 ring=0，VST=2 stage=8 error=0 dirs=197。第 343 和 466 帧预览都是黑色背景、设置和电话。不能由这两帧推断新卷的 Setup 流程。

第二段 USB 连续 128585 ms，33 个完整周期，SpringBoard 30 与 backboardd 65 的采样推进 120 秒。常驻区间 116537 ms 内扫描 13016 次，平均 8.953 ms，无零增量周期。收到 84 条 HID 报告，帧号增加 86。两者不能逐一对应。apptrap 从 2 增至 4，appfault 始终为 0。启动时已有单次 ufserr，未增加。384.695 秒首次采到设置请求 28×28 pt，431.533 秒再读相同，apptrap 已达 5。按 bootSessionUUID 分组，Preferences PID 345、428、482、484、489 均为 159 帧 SIGTRAP，前三帧偏移 0x5eec、0x553c、0x240c，X19 非零而 X20、X21、X0 全零。常驻后的尺寸落在合成矩阵已覆盖范围内，仍缺实际图像的颜色空间和倍率。

通过固定主机密钥 USB SSH 以 mobile 单独运行 --layer 和 --cache。G720 报告 0xc8700008、12 核。90×89 贴图局部读回、整屏逐像素校验和行尾保护均为零差异，客户端等待 762 µs。--cache 两项标记和六轮均通过，依次等待 34940、30587、31601、35626、2304、1042 µs。两者均未提交屏幕。主机核对命令为 `python scripts/entry/check_resident.py WATCH --layer-log LAYER --cache-log CACHE`。各次客户端输出须带独立的 MALI_RC 行。

## F46eh 首次持久 4 GiB 全量暂存与真机 G720 彩色三角形

源码 d81684ba229bce35d09cf22b3d0e095d7a38dd39。K70U-F46eh/boot.lab.bin，
SHA-256 faa895a4a168ee187c1e51896b30c98b8dcb574bd52162a8682087c9ba2701b9。
签名 arm64e 客户端 61948e40e6799710e773844eb6aec2731fa0e5aee12f4eaa627286cc8a80fdb2。
解包复核同一固件、8 核、7744 MiB、rothko-apps=2、RESIDE、持久卷 v2 和客户端。
F46eg 旧容量候选未上机。F46eh 不含后续独立 256 GiB 入口或 LU2 就绪检查。

在指定 Android A 上核对旧卷 13 个有效检查点，xid 22779，余 538.28 MiB。
新卷覆盖范围内的前后空隙全零。清空 sdc93 相对 [17408,19457) MiB
的旧 iOS 标记和 Data，未留副本，读回确认 [16383,20480) MiB 全零。
只刷 boot_b，不改 Android 数据、GPT 或 LK。旧 2 GiB 镜像不能重用当前布局。

启动 22.76 秒 USB 连通。约 74 秒 vst=1 stage=8 error=0 dirs=197。
在新卷独立固定直连 USB 主机密钥。mobile 只读确认完整标记及
/private/var/staged_system_apps 中 52 个目录名与 FULL_SYSTEM_APPS 完全一致。
尚未验证二进制摘要、迁移、LaunchServices 注册及桌面可见数量。
约 269 秒第 159 帧，278.34 秒第 502 帧为黑底首次设置页，有底部上滑提示。
315 秒第 758 帧，SpringBoard 30、backboardd 65、lsd 114、Setup 382。
早期 LBA 1 仍为 UFSERR 0x60102，VRERR、BIOERR、NOSPACE、APPTRAP、VMERR 均零。

同次启动两个独立进程先后运行。--metal-triangle 取得 RothkoCPUDisplay，
IOServiceOpen 失败，客户端返回 66，未返回具体 IOReturn。
--triangle 经 RothkoMaliCsfService 成功完成一次顶点、分桶、光栅和片元提交。
基于 Mesa 44945d7 的 v12 编译器生成 512 字节顶点和 128 字节片元着色器。
BGRA8 目标初始全为 0xcc，清屏为不透明黑色，逐像素核对内部线性插值和外部清屏，
边缘窄带只核对 alpha 和总覆盖数。没有计算着色器或 CPU 绘制回退。

~~~text
TRIANGLE FAIL path=IOAcceleratorES rc=66 IOServiceOpen failed
MALI_RC=66
TRIANGLE VT=376 FRAG=152 heap=fc0000000000
TRIANGLE covered=4608 wrong=0 corner=0,0,0,255 center=126,66,63,255
TRIANGLE PASS path=CSF rc=0
MALI_RC=0
~~~

这是 BO 上的硬件渲染。F46eh 沿用 CPU 送显，没有安装 NativeMaliMetalV2.bundle，
未验证系统进程的 IOSurface 导入或 CoreAnimation 合成。

### F46eh 的触控和首次设置

同次启动 602 秒时触控报告为 0。人工上滑后第 787 帧显示语言列表，
简体中文行高亮。第 842 帧出现正在设置语言的提示，第 912 帧进入外观。
第 2275 帧显示数据与隐私的详情列表，标题栏有彩色横纹。
第 2858 帧返回数据与隐私页，底部能看到进一步了解。
外观和隐私两页均未看到继续按钮。未证实命中区域或缺画原因。

928.505 秒累计 72379 次扫描和 2291 条报告，帧号 2815。
apptrap、appfault、kstate、vmerr、vrerr、bioerr 和 nospace 均零，
ufserr 仍为 1。SpringBoard 采样 PID 从 30 变为 690，随后为 822，
backboardd 仍为 65。计数只覆盖部分异常，不能据此断定进程更换原因。
尚未确认首次设置完成或桌面图标数量。

### F46eh 年龄段停帧和随后发生的合成进程退出

机主确认进入年龄段，点击后停住。1049 到 1103 秒间帧号保持 2919，
触控报告从 2670 增至 2963。mobile 下 ps 确认 Setup PID 849，启动阶段的
USB setup 读数已过期。1103 秒核对可执行文件路径后仅向 849 发送 TERM。
1107 秒 Setup 1109，帧号 3036。随后 backboardd 65 退出。
1125 秒 backboardd 1117、SpringBoard 1122、Setup 1131，帧号 3179。
没有重启整机或改写设置。后续崩溃不能直接证明先前停帧的原因。

系统报告为 SIGABRT。com.apple.coreanimation.display.primary 线程从
AsynchronousNode::retain_surface 经 Context::push_surface 进入 __assert_rtn。
24B156 QuartzCore UUID 1fbacb38-cbcd-39cd-8d9a-d064392654f7，
返回地址偏移 +0x7ba68，调用点 +0x7ba64。匹配本机共享缓存可定位到
ogl-context.cpp 第 1309 行，条件为 `found != slist->end ()`。
常驻 appfault、apptrap 未覆盖 SIGABRT。

参考 UniXNU-violin 6e95d7e 的 PRJ-067，0069 在开发版打包时通过
`--lab-ca-sync` 选择 `rothko-ca-sync=1`。仅为 /usr/libexec/backboardd
请求 CA_DISABLE_ASYNCHRONOUS=1。已有同名设置优先，不修改系统库或断言。
用 `python drivers/RothkoRamMedia/Test/test_ca_sync.py clang` 检查选择条件、
参数空间和重复键。CASYNC 只证明传入环境，是否被框架采用及其影响须真机对照。

## F46ei 0069 同步渲染策略实测与 Setup 配置记录

源码 `e76719663f25b7260601b479cd893bce51ac280d` 叠加 `scripts/resolve-iphone.py`
补齐 `0069-rothko-ca-sync.patch`（原提交漏写独立列表项，Linux 校验器会拦截）。
`test_ca_sync.py` 通过 `zig cc` 主机测试。`F46ei.offline.bin`（50798592 字节）
SHA-256 为 `69e211d1eca6318434ec08ea35ef286f4c2fb42fc460a48a489230ddc7deca88`，
`K70U-F46ei/boot.lab.bin` SHA-256 为
`c54326d6ad310b43c102235af655fd22042d74111a6c2085806905669fb171cd`。
相比 `F46eh` 仅增加 `--lab-ca-sync`（`rothko-ca-sync=1`），沿用同一固件、8 核、
7744 MiB、常驻模式、4096 MiB 持久 APFS v2、52 个全量暂存应用及签名客户端。

| 检查 | 结果 |
| --- | --- |
| 构建与严格预链接 | 原生内核 25375080 字节（`kern_exec.o` 已链接 `_rothkoTrace35`），预链接 95928320 字节，0 缺失、0 存根、214 + 50 = 264 分支，`rothko-ca-sync`、`CASYNC`、`CA_DISABLE_ASYNCHRONOUS=1` 标记均在位 |
| 4 GiB `sdc93`（零写入） | 刷前只读核对 18 个检查点，`xid=2260`，剩余 1811.16 MiB；仅刷写 `boot_b`（65536 KB，1.519 s） |
| 启动健康 | 22.816 s 连通 USB；`vst=2 stage=8 error=0 dirs=197`、`gear=4`、`kstate=0 appfault=0 apptrap=0 vmerr=0 nospace=0`、早期单次 `ufserr=1`；8 核 `step=7 fail=0`；135.442 s 进入第 3 帧 |
| 外观与数据与隐私 | 机主反馈两页的 `继续` 按钮仍然缺失 |
| 年龄段页面 | 停留在「年龄段」页面，但整机未冻结：帧号从 `1506` 推进至 `1507`（状态栏时钟 `08:55` → `08:56`），触控报告 `284 → 312 → 415` |
| `backboardd` 稳定性 | 全程 `pid=65`、`SpringBoard pid=30`、`Setup pid=293`；`CrashReporter` 仅保留 `F46eh` 的旧 `backboardd-2026-12-30-090605.ips`，无新增崩溃报告 |

`usb_debug.py` 暂未解码 `CASYNC` 轨迹项，因此本轮未在常驻模式下独立读回内核轨迹，
仅核对刷入镜像和 `unixnu.toml` 参数。由于本轮未强杀 `Setup`，尚未触发 `F46eh` 中
那种 `retain_surface` 退场断言。因此 `0069` 的 `SIGABRT` 防护仍待退场场景复验，
而缺失的 `继续` 按钮和「年龄段」卡住问题已证实与 `0069` 无关。

按机主指示，已通过 `mobile` SSH 备份原有两份文件到本地及同目录 `.bak-f46ei` 后，
合并写入 `com.apple.purplebuddy.plist`（254 字节，保留 `UserChoseLanguage` 等原键，
增加 `SetupDone`、`SetupFinishedAllSteps`、`SetupVersion=11`、`SetupState=SetupUsingAssistant`、
`ForceNoBuddy`、`daemonizeNeedsToRun=false`）及 `com.apple.purplebuddy.notbackedup.plist`
（804 字节，补充 `UniXNU-diting` 的 7 项 `MiniBuddy`/`SilentICDPUpgrade=false` 键）。
两份文件均已逐字节回读校验一致，随后冷启动 `F46ei` 验证。

### F46ei 冷启动跳过 Setup 进入中文桌面与 2 图标现象

Android A 只读复核 `sdc93`（`xid` `2260 → 2450`，18 个检查点，剩余 `1834.73 MiB`）确认两份合并
plist 已完整落盘（254 B 与 804 B）。随后 `device46ei.py boot` 免重刷冷启动 `F46ei`（槽位 B，不写 `sdc93`）：

- `setup pid=0`、`SpringBoard pid=30`、`backboardd pid=65`、`lsd pid=117`、`vst=2 stage=8 error=0 dirs=197`、`gear=4`、`kstate=0 appfault=0 vmerr=0 nospace=0`。
- 第 118 帧与第 280 帧实机截图均为**中文桌面**（`设置`、`搜索`、Dock `电话`），`reports=346`。
- `apptrap` 在 `frame=280` 时增至 `6`（`CrashReporter` 存在 4 份旧/新 `Preferences-2026-12-30-085022*.ips`；`iconsize` 当次采样 `sampled=0`）。
- 当时的暂存与桌面记录如下。
  - `/private/var/staged_system_apps` 已有全部 52 个暂存包（`STAGED_APPS=51` 加含空格的 `Image Playground.app`），`/Applications` 有 212+ 项；
  - `DesiredIconState.plist`（2959 B）包含 Safari、信息、音乐、日历、天气、计算器、文件等，后续核对为 43 个目标应用加设置和电话；
  - `IconState.plist`（992 B）仍仅登记 `buttonBar=['com.apple.mobilephone']` 与 `iconLists=[['com.apple.Preferences']]`；
  - `F46eh`/`F46ei` 仅启用了 `--lab-full-apps`（`rothko-apps=2`），未启用视图和 LaunchServices 重建。旧打包器禁止两条路径同时工作。具体缓存代次和后续实测见 F46ej。

当时还需核实 4 GiB 卷的用户缓存长度并复测桌面。独立的 `NativeMaliMetalV2` 接入仍待推进。

## F46ej 从双图标恢复到两页桌面

### 4 GiB 实机路径与 0070 的区别

以 `25fbe51` 的 F46ei 为基线，设备使用 Silicium-Rothko `k70u-ios27@23052cf`、
8 核、7744 MiB 窗口、常驻模式和原 4096 MiB APFS v2。回到 Android A 读取
检查点 3154，18 个有效检查点，空闲 1693.50 MiB。原有 52 个暂存包全部通过
24B156 标识与可执行文件 SHA-256 核验。另保存相对 `sdc93` 的
[16383,20480) MiB，包含 v2 标记，手机与本地摘要相同。

修正上节推断。0055 在挂载 Data 前把系统卷原有的暂存目录作为
`/Applications` 的只读联合挂载层。0062 只给这个启动挂载去掉
`nobrowse`。0056 和 0063 仍要求启用视图、七个探针通过、原用户缓存的
属主与权限、链接数和长度精确匹配。0063 同时保留了两种长度。
这次实测用户缓存为 10108928 字节，501:501、0660、单链接，应选
`rothko-ls=1`。10158080 字节只适用于第 2 代缓存。缓存代次与卷容量相互独立。

本次只在 FAT 文件系统中的 `unixnu.toml` 把
`rothko-ca-sync=1 rothko-apps=2` 换成
`rothko-ca-sync=1 rothko-view=1 rothko-ls=1`。
打包逻辑见 `9df55ef` 的 `app_arguments`。复用了原有文件，未再次暂存应用。
与 F46ei 的内核、ADT、信任缓存、AppOS、固件和 shim 逐字节一致。
F46ej **不含 0070**。AVB 验证通过，只刷 `boot_b`。通过硬件 fastboot
选槽，Android A → iOS B → 人工回 fastboot → Android A。回 A 后读回
整个 `boot_b` 与已签名镜像摘要一致。

| 产物 | 字节数 | SHA-256 |
| --- | ---: | --- |
| `F46ej.offline.bin` | 50798592 | `d69b445cca5b836286c8f918424043eeebe42cde1ff17f46812b49ab46bc7d74` |
| `K70U-F46ej/boot.lab.bin` | 67108864 | `81d7314b94222bf7a7a92f7ac55e6f6f57d78ba5d3a29b1d8480cc068638fd1e` |

### 实机与回读证据

- 启动达到 `vst=2 stage=8 error=0 dirs=197 gear=4`，Setup 0，
  SpringBoard 30，backboardd 65，lsd 117。早期 `ufserr=1` 仍需跟踪。
  第二段独立常驻观察通过 `check_resident.py`，181605 ms、46 个周期、
  帧号增加 369、HID 增加 243，未见 apptrap、appfault、VMERR、BIOERR、
  VRERR 或 NOSPACE。未由此推断所有程序稳定。
- 在设备上确认 `/Applications` 为只读 bindfs 联合挂载，不带 `nobrowse`，
  可枚举 52 个目标目录。第 1764 和 2913 帧为两页桌面，第 3121 帧为计算器。
- 回到 Android A，原 v2 卷仍有 18 个有效检查点，最新 xid 4206，剩余
  1512.43 MiB。保留的 `.rothko-24B156-ls-v1` 与旧用户缓存逐字节相等，
  没有覆盖原备份。两份新缓存均可见全部 52 个目标路径。
  路径计数不证明每项都经 LaunchServices API 查询成功或能启动。

| 记录 | F46ei | F46ej |
| --- | --- | --- |
| 用户 csstore | 10108928 B，1/52 | 11489280 B，52/52 |
| SystemDataOnly | 10093912 B，1/52 | 11461864 B，52/52 |
| IconState | 992 B，0/52 | 2245 B，41/52 |
| DesiredIconState | 2959 B，43/52 | 2959 B，43/52 |

桌面计数仅包括 Dock、页面和文件夹内的已知标识。加上设置和电话，实际共
43 个。11 个未进入布局的目标分成三组。

- Camera、Bridge、News 仅在期望布局出现。前两者的 `SBAppTags` 分别为
  `still-camera`、`watch-companion`。News 的 `LSSupportedRegions`
  仅列 US、GB、AU、CA。回读的系统地区不在此列表内。具体筛选路径仍待验证。
- TVRemote 在两份布局的 `ignored` 里。
- AegirProxyApp、EmojiPoster、GradientPoster、KaleidoscopePosterApp、
  PridePosterApp、UnityPosterApp、WeatherPosterApp 均未列入期望布局。
  除 WeatherPosterApp 外的五个 Poster 包未声明 `CFBundleIcons`。
  尚未证明这些包支持独立的桌面入口。

AppleVisionProApp 只在实际布局出现。没有伪造系统能力、变更地区或强写图标。
下一项实机验证为保留视图的冷启动复测，逐项核对缺失应用的可见性及启动结果。

### 新卷首启的代码边界

旧打包器要求 CA 同步搭配全量暂存，又将全量暂存与视图互斥。0065 只在
关闭视图时暂存，容量条件 `selected << 31` 也不能匹配 256 GiB。
`9df55ef` 新增 0070，并更新两份补丁列表。使用
`--lab-full-apps --lab-app-view` 须有新内核标记，生成
`rothko-view=1 rothko-full-view=2`。持久 4 或 256 GiB 可选该组合，
与 LS 移动严格分次。已有 4 GiB 卷可像 F46ej 一样仅开视图加 CA 同步，
必要时单独选择与实际旧缓存匹配的一代重建开关。
0070 在 Linux 对 F46ei 内核源文件通过预检和应用。主机 C 策略测试覆盖
3584 个组合，并通过打包参数、轨迹、缓存回读测试。新组合未编入实机镜像。

## 512 GiB 实验机的独立 Data 预检与回退

### 保留原表的原因

Android A 只读核对 LU2，4096 字节扇区共 129155072 个。首部和分区数组
CRC 通过，原有 93 项。磁盘 GUID 为零，首个分区在 LBA 8，表头声明
首个可用 LBA 34，最后八块全零且无可用备份 GPT。userdata 后仍有两个分区。
本机不符合[通用双系统分区流程](https://unixnu.com/zh/porting/dual-system-partition)的前提。
禁止通用修表或整盘重建。前后两次 LBA 1 至 5 与末八块内容相同。
原始校验片段与离线候选均只留机主本地。

下表采用 4 KiB LBA 和左闭右开区间。**仅为离线候选，未写入设备。**

| 项 | 原范围 | 规划范围 |
| --- | --- | --- |
| 91 userdata | [2963712,123907840) | [2963712,56798464)，205.363281 GiB |
| 94 unixnu_data 保留区 | 无 | [56798464,56798976)，2 MiB |
| 94 APFS | 无 | [56798976,123907840)，256 GiB |
| 93 unixnu | [123907840,129150968) | 保留 |
| 92 flashinfo | [129150968,129155064) | 保留 |

候选表只涉及 LBA 1 的两个 CRC 及 LBA 4 的第 91 项终点、第 94 项。
新项用独立 GUID、与 93 相同的分区类型及零属性。
`dual_boot_budget.py --compare-tables` 和 `VarStore.h` 的
`DedicatedData::layout` 离线检查通过，后者拒绝原表。
`6a13996` 的 `check_varstore.py --data-mib 262144 --original-gpt`
要求原始 13 块片段，验证当前 GPT 及内核分区边界后才能读取第 94 项。
实机原表按预期被拒，离线候选与模拟系统几何通过。18 项主机测试通过。

`87f2831` 增加 `dual_boot_budget.py --segments`。首次实测映射 F2FS
可用 457.297 GiB，待收回的主区段 [104561,235634) 有 73 个非空段、
35828 个有效块。回 A 时可用 457.296 GiB，72 个非空段、36303 个有效块
（141.81 MiB）。在线统计会变化，不能据此直接改分区终点。

### 已完成的离线演练

仅在指定构建机的临时 Linux 回环设备和合成文件上运行。
使用 4096 字节逻辑扇区、F2FS 特性 0x1499 和相同段几何，
`f2fs-tools 1.16.0-1` 安全缩容后再扩回，块数
120944128 → 53834752 → 120944128。第二轮将 5091328 字节测试文件
的前 1024 块移至 [63214080,63215104)，确认尾部内容后再缩容。
缩后首块迁至 53834751。各阶段检查文件系统、只读挂载和内容比较均通过，
`--check-roundtrip --sector-bytes 4096` 核验三对头部。
另建稀疏 256 GiB APFS，固定容器与卷标识，执行 apfsck 与种子页检查通过。
上述结果不覆盖 Android 加密、硬件密钥可用性或写表中断恢复。

### 本地备份验收

回到 A 后确认 `sdc93` 无挂载和持有者，按序读取 41 个分块。初次长传输发生
短读，隔离残块并改用短请求补齐。重新解压全部分块共 21475852288 字节，
本地整卷 SHA-256 与手机独立计算相同，备份前后均为 xid 4206。
从备份另行提取含标记的 4097 MiB，独立打开 APFS，52 个包标识和执行文件
摘要通过，缓存统计与回读相同，两份桌面布局与实机逐字节相同。
未向手机恢复镜像。以上备份不含 Android 加密数据。

### 放行条件、首启和回退顺序

1. 保持 Android A 可用。先核实独立存储及恢复环境。成对保全 Android
   映射卷、对应 metadata、文件级数据、原 GPT 片段和现有 iOS 分区，
   校验长度及摘要。Android 映射卷单份 495387148288 字节。空闲段
   12 个 1 MiB 抽样均无明显压缩收益。未读取 raw sdc91。
2. 先在隔离副本上验证恢复环境可离线重建正确映射、保留密钥和文件策略、
   解锁并校验文件。当前 `/data` 与 `/metadata` 在线挂载。仅有映射卷副本
   不能证明可恢复，见 [Android 元数据加密](https://source.android.com/docs/security/features/encryption/metadata)。
   还要验证主表两处写入中途失电后能独立恢复，不能依赖不存在的备表。
3. 上述验证完成后，在已验证的离线环境重新取样，先迁移尾部并安全缩小
   F2FS，验证文件、两份头和新边界。只要有一项不符就保留原表并回退。
   仅在全部通过后提交最小 GPT 差异，重新读取表、内核几何和映射范围，
   核对 Android 可解锁且文件完好。防止首次启动触发自动重建或格式化。
4. 只初始化新 94 项。预留 512 块，APFS 从相对块 512 开始，容量
   67108864 块。检查容器和卷标识、NXSB、检查点、apfsck、空闲区
   及持久化回读，最后在相对块 0 提交补零至 4096 字节的
   `K70U-VAR-3/unixnu_data/512/262144/24B156`。
   XNU 只重开已验证的卷，不能创建分区、自动格式化或回退到原卷。
5. 用 `--lab-dedicated-data --ram-var --lab-varstore --fast-reset`
   构建，省略 `--ram-var-mib`。首启打包选择 0070 的视图加全量暂存及 CA
   同步，核对镜像和签名后只刷 `boot_b`。仅迁移核实过的个人文件及设置，
   不整卷覆盖或移植旧缓存。按 A → B → A → B 核验首次初始化、再次打开、
   APFS 事务号、应用和 Android 解锁。
6. B 启动异常时从硬件 fastboot 选回 A。需要旧 iOS 时只恢复与原 4 GiB
   卷匹配的已验证 `boot_b`。如需撤回分区，先另存新 94 数据，离线恢复
   原分区几何并回读，再扩回 F2FS 或按已验证的成对恢复流程还原。
   只恢复 GPT 无法恢复被覆盖的数据。保留原 93 分区和 Android 启动链。

## F46ek 实机缩容与第 94 项

本节取代上节关于尚未分区的状态。机主已明确允许重建 userdata，并取消
470 GiB 全备要求。此轮在现有系统上完成在线缩容。未清除 Android 用户数据，
保留原始 GPT 校验片段、原 4 GiB Data 及已验收的第 93 项完整备份。
没有制作 Android 全量备份，不能承诺还原历史 Android 数据。

### Android A 与 GPT

- 只连接指定设备，确认原表和已有备份。Android A 内核 6.1.162、KernelSU、
  4096 字节映射扇区，初始 F2FS 可用 457.298 GiB。待收回范围还有 72 个非空段，
  35938 个有效块。确认内核含 `f2fs_resize_fs`，用原容量进行一次等长试调。
- 在已挂载的 `/data` 上使用 [F2FS 在线缩容接口](https://github.com/torvalds/linux/blob/v6.1/fs/f2fs/gc.c#L1943)
  迁出尾部并提交，约 16 秒。两份映射卷头一致，块数 120944128 → 53834752，
  主区段数 235634 → 104561，末段序号 104560。重新检查 statfs 和映射卷头
  后才提交 GPT。没有直接写入原始 userdata 块设备。
- 保持原磁盘 GUID、首可用 LBA、所有原分区的起点和原有机型布局例外。
  第 91 项仅缩短终点，新增第 94 项。主表更改 LBA 4 与 1。
  末八块的前三块保持零，备表数组占 [129155067,129155071)，
  备表头位于 129155071。按 [GPT 更新顺序](https://uefi.org/specs/UEFI/2.10/05_GUID_Partition_Table_Format.html)
  先落备表并回读，再提交主表。原有厂商例外仍在，不能据此宣称完全符合通用 GPT。
- Android A 正常重启后，主表、备表和离线候选逐字节一致。两份表头 CRC、
  数组 CRC、相互指向、数组镜像及保留区都通过。第 91 项映射长 220507144192
  字节，F2FS 保留用户和设置。ADB、KernelSU 3.3.1、Enforcing、用户解锁
  及 Nexus Launcher 前台实测通过。原 93 项仍为 18 个有效检查点、xid 4206。
- 实际起止按 4 KiB LBA 计。Android [2963712,56798464)，新 94 项
  [56798464,123907840)，原 93 项和 92 项不动。新项长 274880004096 字节，
  其中 APFS 274877906944 字节，前 2097152 字节保留。核实 94 无挂载、
  无持有者、物理对齐后仅对该分区执行 discard 与全长读零核验。
- `5827b7c` 的独立卷驱动和 Android 校验器要求末端备表通过。
  原 93 项基准仍要求空尾。成对片段用
  `dual_boot_budget.py --compare-tables ORIGINAL CURRENT --mirrored` 校验。
  不能将旧零尾候选、原表或分区片段作为整盘镜像恢复。

### 256 GiB 内核与打包

F46ek 内核基于 `5827b7c`、Silicium-Rothko `23052cf` 和 0070。
增量构建首次因旧生成文件 RamVar.h 被拦截，移除旧 RAM 种子后重建。
原生内核 25326880 字节，严格预链接 95961088 字节，0 缺失、0 存根、
214 + 50 分支。第一次打包要求内嵌种子中的卷 UUID，独立卷不含这个文件。
`fce9be5` 对独立卷校验 v3、容器 UUID、备表检查和目录读取标记，
卷 UUID 在外部 APSB 页检查。旧配置继续要求内嵌卷 UUID。

与 F46ej 比较，固件、shim、AppOS 和信任缓存一致，ADT 仅更新随机种子。
启用 `rothko-ca-sync=1 rothko-view=1 rothko-full-view=2`。
新卷首启没有旧缓存，保留 LS 重建的独立触发和长度保护。
F46ej 的内核没有 TURUA 字符串，F46ek 有该标记。需结合新启动的
首个 I/O 计数判断效果。

| 产物 | SHA-256 |
| --- | --- |
| F46ek.offline.bin | `89446d40f48729904fb0818f7827ef3609918223c9ac57a835a419195549f0b5` |
| K70U-F46ek/boot.lab.bin | `494e90171c1975db42b81852c709c946becc62755e0bd8d9153fc0b85001e90b` |

### F46ek 初次引导与 F46el 续期范围

在第 94 项全长读零后，先写入 35 个非零页，逐页回读、核对容器和卷标识、
末块以及主备 GPT。最后提交相对块 0 的 v3 标志。
有效检查点 1，xid 1，空闲 67074692 块。仅把签名引导镜像写入
64 MiB 的 boot_b，全长回读匹配上表。切 B 后重读槽位和重试预算。

F46ek 首次实测启用 0070 和独立 Data。USB 诊断见 gear 4、VST2、
197 个目录，SpringBoard 和 backboardd 启动。到 145 秒的
UFSERR、VRERR、VMERR、BIOERR、NOSPACE、APPFAULT、APPTRAP 均为零。
本次 ring=2、armed=0，仅限时运行，没有常驻资格。尚未捕获桌面帧。
最后 RELOAD 在约 111 秒，121 秒 ACTIVE 1，随后 SYSIO 从 81920
推进到 147456，未再观察到 ACTIVE，约 145 秒 USB 消失。时间与看门狗
到期相符，缺少复位原因，不能断言。

BootTrace 原来只在稀疏 RAM Data 构建中允许 SystemOS 成功读取触发
限时续期。F46el 将同一条件扩展到独立 Data，保留 CPU 合成、快速复位、
PID 1 进度门槛、初期 60 秒、最小间隔 10 秒、共用次数和常驻准入。
不改看门狗硬件超时。主机 test_trace.py 用 180 秒独立卷和 300 秒
稀疏卷各验证一次 IOFEED、同周期去重及超时拒绝，常驻模拟也通过。

### F46ek 自动回 A 及 F46el 镜像

F46ek 限时引导后自动回到 Android A。ADB、root、Enforcing、桌面进程、
用户解锁、两份 GPT 和 boot_b 回读正常。未留 pmsg。第 94 项现在有
140 个有效检查点，最新 xid 153，剩余 260522.29 MiB。完整复制标记存在，
无临时目录。逐项读回 52 个包的 Info.plist、标识、可执行文件大小及
SHA-256，全部符合。此时没有用户或系统 csstore，没有桌面布局和 Setup 偏好。

新卷上的 AegirProxyApp 和此前列出的六个 Poster 包逐个查到
`com.apple.posterkit.provider` 扩展，五个不含 CFBundleIcons。
这七个是壁纸提供方，不能因对应路径存在而计为独立桌面图标。
check_varstore 的 app-paths 报告把两份布局里的 ignored 单独列出，
只输出已知标识。F46ej 两份原布局回放均只检出 TVRemote，
43 和 45 的总数未变。test_varstore.py 的 19 项通过。

F46el 使用 `39f7e7d`。原生内核 25326896 字节，严格预链接
95961088 字节，0 缺失、0 存根、264 个分支。内核确认包含独立卷、
0070、TURUA 和 IOFEED。签名和引导链校验通过，64 MiB boot_b 已全长回读。
云端两份临时输入、生成头文件、离线镜像和六个包含私有载荷的编译产物均清理。

| 产物 | SHA-256 |
| --- | --- |
| F46el.offline.bin | `4519f9cf3f076437d1695e63b4146e700acccdf0cef1233b7d0c9da32f6f33ee` |
| K70U-F46el/boot.lab.bin | `0f755b4472a1201ecd46f1f7357c332ebaf644b4780b2e47f1ca5edf5da6364b` |

### F46el 独立卷常驻和返回 A

- 本轮未重新初始化第 94 项。起点 xid 153。硬件 fastboot 读回 B，
  第一次 USB 观测为 tries=5、ring=0、armed=5。约 27 秒见 VST=2、
  stage=8、error=0、197 目录，gear=4。189 秒 ACTIVE 已到 11。
- 经 USB SSH 检查，只读 bindfs 挂载 /Applications，没有 nobrowse。
  52 个目标均可枚举。初始采样 SpringBoard 30、lsd 116，后续为
  SpringBoard 515、lsd 509。第 1287 帧为中文 Setup 年龄段页面。
  常驻阶段 backboardd 65，check_resident.py 检查 94189 ms、25 轮，
  UI 采样推进 100 秒，10146 次触控轮询、66 条报告、帧号增加 2。
  该段 APPTRAP、APPFAULT、UFSERR、VRERR、BIOERR 和 NOSPACE 均为零。
  没有连续记录启动中段，不能排除早期进程重启。
- 在 mobile 下保留既有键，按 F46ei 合并 Setup 偏好。两份原文件
  115、596 字节，新文件 254、804 字节，分别读回一致。
  机主按键回到硬件 fastboot 后，复核设备、目标和 A 状态，选 A，
  重新进 bootloader 核实再启动。Android A 前台桌面、ADB、root、
  Enforcing、用户解锁、boot_b、GPT 镜像和映射长度均通过。
- 第 94 项 140 个有效检查点，最新 xid 2211，空闲 259610.35 MiB。
  两份偏好 6/6、7/7 键落盘。两份布局与在线读数逐字节一致。
  IconState 3576 字节，DesiredIconState 2959 字节，已知条目
  分别是 41 和 43 个目标加上设置和电话，名单与 F46ej 一致。
  两边均显式忽略 TVRemote。系统地区存在，未匹配 News 支持列表。
- 新卷直接生成 11489280 字节用户缓存与 11461864 字节系统缓存，
  两份均命中 52 个目标路径。未出现旧缓存备份。0070 联合视图生效，
  没有需要迁移的旧 csstore，未强行触发 0062 或 0063。
  此轮没有保留 pmsg，缺少 TURUA 的 ASC/ASCQ 及 IOFEED 逐次轨迹。

### F46el 免刷冷启动与 F46em 的 TUR 观测

用同一份 F46el 再次从 Android A 切到 B，未刷新镜像，未清卷。
22.93 秒即见 ring=0、armed=5、VST=2、stage=8、197 目录、
gear=4、error=0。第 195 帧为中文锁屏，Setup PID 0。
新卷首启和返回后的两次 F46el 采样均未见早期 UFSERR。
仅凭这个结果不能确定早期 0x60102 对应的附加状态码。

发现 rothkoHex32 只写三个标签字节。历史 TURUA、TURC 和 TURF 都变成
TUR，历史记录只能标为歧义。F46em 改用 TUA、TUC 和 TUF 分别保留
每次 UNIT ATTENTION、传输失败和状态异常。未改变 CDB、重试或 GPT 读取。
成功时单独发布 TURUA，记录成功前的次数及两组有序 ASC/ASCQ。
通过 `python scripts/entry/usb_debug.py tur` 读取只读操作 152。
pending 不能计为零次，ready=1 且 ua_count=0 才是直接就绪。
另看 firstio 和 ioerrors，不能以就绪状态取代错误计数。

主机 test_ufs_ready.py、test_trace.py、test_usb_debug.py 均通过。
15 条合成 UPIU 路径包含连续两次不同的附加状态，验证旧日志歧义、
启动时发布、进入常驻后保留、USB 回环及无效输入拒绝。
模拟给出的 29/00 与 2a/01 不作为本机实测。

### F46el 复启常驻、G720 与 F46em 诊断程序

F46el 同镜像免刷复启，ACM 首次 MCOMMIT 在 134.599 秒。
check_resident.py 记录 96319 ms、24 轮，采样推进 90 秒，
SpringBoard 30、backboardd 65，Setup 未运行。触控轮询推进
9350 次，无零增量间隔。屏幕停在第 195 帧锁屏，没有触控报告。
无 APPTRAP、APPFAULT、UFSERR、VRERR、BIOERR、NOSPACE。

| mobile 独立进程 | 结果 |
| --- | --- |
| --metal-triangle | 取得加速器，IOServiceOpen 失败，退出 66。现有客户端没有具体 IOReturn |
| --triangle | G720 CSF，VT 376、FRAG 152，覆盖 4608、错误 0，中心 BGRA 126/66/63/255 |
| --submit | 两项标记通过，IOSurface 四键与六键创建均失败、最大宽度 0。mmap 全屏 3308640 像素、130176 填充字节，错误 0，等待 34807 µs |
| --layer | 90×89 图层局部和全平面复核都通过，等待 979 µs |
| --icon | 合成矩阵 60/70，灰度转 BGRA 对照通过，退出 4。未捕获本轮真实设置崩溃 |

上述 GPU 测试均为离屏。未发布 Metal 插件，桌面仍由 CPU 送显。
F46el 内核含两个 RothkoCPUDisplay::newUserClient 重载，但旧客户端
仍为 61948e40，仅含通用失败字符串。F46em 从当前传输层重建，
保留服务、类型与 IOReturn。新增 --app-state 单独只读查询 52 项
LSApplicationProxy 和两项功能标签，缺失接口返回未知。
没有增加权限。主机解析器已回放全量、缺项、顺序、无效数据和退出码。
新程序尚需上机验证。

- Mesa 44945d7 与 v12 主机对象生成固定三角形，VS 512、FS 128，
  VT 376、FRAG 152。arm64e 客户端未签名 125128 字节、四个依赖。
- 签名后 131280 字节，SHA-256 `3265546c91ce50739ab4c380d898f30208a1399792d17575d8bbbb43ab082dd4`。
  仅更换第七个文件，六个原文件及其余三个签名散列未变。

### F46el 解锁后仅有双图标

第 195 帧锁屏不能验收桌面。机主解锁后，第 264 帧只有设置和电话。
同次启动的只读 /Applications 挂载存在，bindfs 未设 nobrowse，
52 个目标目录均可枚举，计算器的包信息和主程序可读。
IconState 与上次在 Setup 内取得的 3576 字节文件完全相同，
目标条目 41/52，DesiredIconState 2959 字节，43/52。
两份文件只描述存盘布局，不能代替当前 SpringBoard 的实显或代理查询。

在固定主机密钥的 USB SSH 会话中，以 mobile 身份逐次复核 UID 501、
PID 和可执行文件绝对路径后，向对应用户进程发送 SIGTERM。未改写缓存。

| 操作 | 进程复核 | 实际画面 |
| --- | --- | --- |
| 单独重启 SpringBoard | 30 → 1083 | 409 帧，仍为双图标 |
| 重启用户 lsd，随后再重启 SpringBoard | 115 → 1137、1083 → 1150 | 535 帧，仍为双图标 |

backboardd 保持 65。1486 秒时没有 UFSERR、VRERR、BIOERR 或 NOSPACE。
APPTRAP 由 0 到 1，iconsize 已采到 28×28 pt。现有计数无法确定触发者。
USB 只读监控中 lsd 仍为 180 秒的旧样本，重启判断采用实时进程表。
这一镜像未提供整机重启的调试命令。用户会话重启不会切换 A/B。

### F46em 制品

源码 `6526439`，原生内核 25326944 字节，严格预链接 95961088 字节，
0 缺失、0 存根、264 个分支。固件、shim、AppOS 与 F46el 相同，
ADT 仅变更种子，原有三个信任模块相同。仅变更实验模块内的诊断程序。
已核对签名和引导链，临时固件和带私有载荷的构建产物已从云端清理。

| 制品 | 字节 | SHA-256 |
| --- | --- | --- |
| F46em.offline.bin | 50814976 | `69986119d59822c788b9c06de52d022e1683093bc3e3219e92115270eba0720e` |
| K70U-F46em/boot.lab.bin | 67108864 | `c5d85dbdcfded08f19c94dd5d640d4340d687d9e17205ae9ee036493f57e94c2` |

### F46el 回到 Android A 后的实证与 F46em2

再次经硬件 fastboot 返回，Android A 桌面及用户解锁正常，ADB、root、
SELinux Enforcing、GPT 双表、F2FS 长度及 boot_b 整体摘要均匹配。
仍无 pmsg。第 94 项最新检查点从 2211 推进至 3399，
空闲 259422.29 MiB。52 个暂存包、完整标志和跳过 Setup 的 13 项键均在。

| 记录 | xid 2211 | xid 3399 |
| --- | --- | --- |
| SystemDataOnly | 11461864 字节，52/52 | 11461864 字节，52/52 |
| 用户 csstore | 11489280 字节，52/52 | 10158080 字节，1/52，仅 MobileSMS |
| IconState 中的目标 | 41 | 0 |
| DesiredIconState 中的目标 | 43 | 43 |

前两项仅按包路径计数。已定位到用户缓存退化，仍需排除安装服务过滤、
重建时机及只读联合挂载在复启时的识别差异。磁盘上的单份用户缓存
为普通文件，501:501、0660、单链接，无保留的 v1 或 v2。符合 0063 的
第二代重建条件。0062 只取消指定 /Applications 挂载的 nobrowse，
不会重建数据库。使用 0070 的视图，重建与全量复制分开启动。

独立卷上首次取得一份 Preferences 系统报告，uptime 约 1300 秒，
故障线程 186 帧，匹配目标镜像。ESR 0xf2000001，PC +0x5eec、
LR +0x5e5c，前 3 帧偏移 0x5eec、0x553c、0x240c。X19 非零，
X0、X20、X21 均为零。与本轮 28×28 pt 样本一致。尚无实际色彩空间证据。

F46em 原始制品未上机。基于同一 `6526439` 制品在本地重封 F46em2，
沿用原 Android v4 头并重算压缩长度。唯一的内部文件变化是 unixnu.toml
将 `rothko-full-view=2` 改为 `rothko-ls=2`，保留视图和 CA 同步。
校验所有载荷、签名、B 父链、GPT 与写入端点后，仅写 boot_b，
64 MiB 整体回读成功，临时文件已删除。硬件 fastboot 复核 A 可用、
B 剩余 6 次后启动。

| 制品 | SHA-256 |
| --- | --- |
| F46em2.offline.bin | `b53caa8e98fa3121e00e3b882a7e1f6c9b2a8454912b4951d920788f44ec0ed1` |
| K70U-F46em2/boot.lab.bin | `1b18f2259d41634e59c1067b2dce535fc67faefd6190f2e84c188d9e97937e62` |

启动 22.693 秒的首组采样见 tries=5、ring=2、armed=0、wdt_ready=1，
只允许限时运行。VST=2、stage=8、error=0、197 目录，gear=4。
USB 152 首次在本机观测到 ready=1、ua_count=1、ua1=29/02。
[T10 ASC/ASCQ 定义](https://www.t10.org/lists/asc-num.htm)中该值对应
SCSI 总线复位。TEST UNIT READY 先收到一次 UNIT ATTENTION 再就绪。
这一轮没有 LBA 1 读错。无法回填历史 0x60102 的具体 ASC/ASCQ。

### F46em2 首次实测 52 个应用代理与两页布局

F46em2 在同一第 94 项上启动。ACM 首次 MCOMMIT 的设备时标为
193.284 秒。通过已固定主机密钥的 mobile 会话运行签名客户端
`--app-state`，再由 `kits/rothko/metal/check_app_state.py` 严格回放。
52/52 返回代理、正确的包标识和预期 /Applications 路径，
isInstalled=1、isPlaceholder=0、isRemovedSystemApp=0，退出 0。
仅 News 的 isRestricted=1。isHidden 和 isLaunchProhibited 未获得
结果，均保留未知。只读 bindfs 未设 nobrowse，目标目录 52/52。

IconState 为 2245 字节，两页含 41 个目标及电话、设置，
DesiredIconState 为 2959 字节，含 43 个目标及电话、设置。
第 314 帧已进入 Safari 起始页。未截获两页桌面或计算器，本轮不据布局
推算实际渲染个数。未更改系统地区、能力、偏好、布局或应用清单。

| 未进入实际布局的应用 | 本轮能证明的情况 |
| --- | --- |
| Camera、Bridge | 都已安装且未受 LS 限制。各自 SBAppTags 指定的 still-camera、watch-companion 经 MobileGestalt 查询均为 0 |
| News | 已安装，唯一返回 isRestricted 的目标。系统地区不在支持清单中 |
| TVRemote | 已安装，期望布局明确列入 ignored |
| AegirProxyApp 及六个 Poster | 都已安装，未列入期望布局，LS 未报受限。是否有独立桌面入口仍需其他证据 |

同次 `--metal-triangle` 定位到 RothkoCPUDisplay，连接类型 0x4147，
IOServiceOpen 返回 0xe00002e2，退出 66。失败发生在打开服务期间。
此前直接 CSF 三角形成功，不能代替这一条路径。未放宽全局访问权限。

USB 最后完整采样 262.877 秒，SpringBoard 30、backboardd 65、
lsd 116、Setup 0。帧号 361，触控报告 336，轮询 6635 次。
TUR 仍为一次 29/02，UFSERR、VRERR、BIOERR、NOSPACE、APPFAULT、
APPTRAP 和 VMERR 均为零。未进入常驻。下一项核实保留缓存和第二次启动，
区分开机重建成功与跨重启保持。

### F46em2 返回 A 后的缓存和海报提供方

自动回退后 Android A 前台桌面、用户解锁、ADB、root、Enforcing 及
两份 GPT、映射卷和 boot_b 复核通过。第 94 项 140 个有效检查点，
xid 4351，空闲 259279.77 MiB。布局逐字节等同本轮实时读数，
13 个 Setup 键保留。v2 缓存备份已出现，和活动缓存内容不相同，
二者均为 10158080 字节，仅命中 MobileSMS。系统缓存仍为
11461864 字节，52/52。此前实时代理有 52 个，说明不能把缓存里的路径
数直接当作代理数。自动回退包含后续 B 尝试，缺少缓存写入的确切时刻。

逐个只读检查 52 个包内 Extensions 和 PlugIns 的 .appex 声明，
恰好只有未列入期望布局的七个宿主声明 `com.apple.posterkit.provider`。
UnityPosterApp 有 4 个，AegirProxyApp、EmojiPoster、GradientPoster、
KaleidoscopePosterApp、PridePosterApp、WeatherPosterApp 各有 1 个。
共 10 个海报提供方。TVRemote 声明意图服务和小组件，另有显式 ignored。
这些是用途和布局证据，尚未观察到 SpringBoard 内部作出筛选决定的代码。

`check_varstore.py --staged-apps --app-paths` 联合检查增加同一统计，
只打印通过原身份及主程序校验的宿主和计数，不输出扩展路径。
20 项 test_varstore.py 通过，覆盖两种声明、同一扩展去重、别名、错误类型、
超限和无效元数据。上述真机数据由提交前的独立读取取得。

### F46em2 免刷冷启动复现占位，F46en 受限恢复

同一 boot_b 和第 94 项从 A 再选 B，22.9 秒 ring=2、armed=0，
VST=2、stage=8、197 个目录、错误 0。TUR 第二次观测到单次 29/02。
读取到第 205 帧锁屏，本次没有触控报告。168 秒后和 230 秒后分别
运行 `--app-state`，两次均 52 个标识相符、52 个 isInstalled=0、
isPlaceholder=1、系统路径不匹配，confirmed=0、退出 84。52 个目录可见，
视图仍为只读可浏览的 bindfs。两份布局分别保有 41 和 43 个目标。
230 秒监控未见存储错误、NOSPACE 或进程故障。可复现的是 LS 占位回退，
未采到本次解锁后的桌面。尚缺用户服务把缓存降级时的具体调用栈。

新增 0071 及 `--lab-ls-refresh`，配合 `--lab-ca-sync --lab-app-view`，
不同时暂存，生成 `rothko-ls=3`。仅供有过第二代重建的 256 GiB 实验卷。
需完整挂载校验、首次选 B 的 tries=5、暂存完成标记和第二代原备份。
只有唯一的 v2 用户缓存匹配普通文件、同一挂载、501:501、0660、单链接、
10158080 字节时才移动。尺寸是本机观测条件，不能证明任何同尺寸缓存
必然已退化。保留 v1/v2。只滚动一个固定的 ls-last，首次排他创建，
后续仅在同样校验已有目标后原子替换。未触及 SystemDataOnly、布局、
应用数据、分区表或回退重试。普通模式及 0063 的一次性行为维持原样。
ACM 新增 APPLS 阶段和错误、LSRENAME 类别和 PID，设备时间为毫秒。
离线应用审计分别读取 ls-last 和早期备份，不允许别名。

在 0070 的实际 XNU 树副本上应用补丁，用 GCC 和 UBSan 运行
test_ls_refresh.py。64 组容量、试启动、标记、备份、旧目标及唯一性组合，
三处文件元数据异常、写入失败、错误后缀及 v2 原策略均通过。
test_app_arguments.py 5 项、test_varstore.py 20 项通过。待验证真实启动开销、
两次 LS 结果及 ls-last 落盘。

### NativeMaliMetalV2 原生部分的 arm64e 链接

在指定构建机上从 Mesa 44945d7 的 v12 构建清单提取 16 个库重新交叉编译。
本地展开归档逐个核对 462 个成员均为 arm64e MH_OBJECT。使用
NativeMaliMetal 7445c69 加 0001 至 0007，原生 C/C++ 30 个编译单元
全部重编。libc++ 的包装头须排在 Darwin C 头之前，使用 ABI 版本 1 和
命名空间 __1。保留 pan_get_model 等 C 符号的原有链接方式。

用 24B156 导入存根、经典 ld64 和 `-undefined error` 临时链接，未启用
死代码消除。原生 MH_BUNDLE 7693328 字节，无链接警告，导入文件已移除。
本轮链接使用独立分步脚本，整理后的 check_native_link.py 已回放全部
归档和 5 组破损或类型不符的对照。完整目标还缺 iPhoneOS 的框架头文件，
未编译 4 个 Objective-C++ 单元，未安装或发布插件。不作为设备图形验收。

### F46en 第一次从退化缓存恢复 52 个应用

从 F46em2 第二次启动自动回到 Android A，桌面、CE、ADB、root、
SELinux Enforcing、主备 GPT 及映射长度正常。检查点 5158，空闲
259201.13 MiB。v2 原备份和当前用户缓存各 10158080 字节，各自只有
MobileSMS 路径。SystemDataOnly 仍有 52 个目标路径。尚无 ls-last。
留存两份用户缓存的摘要用于下一次只读比对。

源码 `dc5afa48db7b73a8c8b3777fdbb21c8acfcb36ae`，内核 25327528 字节，
严格预链接 95961088 字节，无缺失或存根，264 个分支。与 F46em2
对比，固件、shim、AppOS 和信任模块未变，ADT 只更换种子，配置只将
`rothko-ls=2` 改为 `rothko-ls=3`。校验下载、签名、B 槽引导链与
实际设备后，仅写 boot_b 的 4 KiB LBA 445696 至 462079，全长回读一致。
指定构建机的临时固件及本次工作目录已清理，三台实例均已确认停机。

| 制品 | 字节 | SHA-256 |
| --- | --- | --- |
| F46en.offline.bin | 50814976 | `0461007e5217ed5a06aa63af86e1c149e32ac40cba67e71566fcc15c5cc621a2` |
| K70U-F46en/boot.lab.bin | 67108864 | `58dbd87371be607151a30749d29df87f2adcec7557d357f30a3c4f178a3663e8` |

经硬件 fastboot 核对 A 可用，显式选择 B 并回读 6 次试启。
首次启动 tries=5、ring=0、armed=5，VST=2、stage=8、197 目录。
ACM 在设备时间 182.471 秒和 182.657 秒分别记录到 lsd 的
SystemDataOnly 与用户库改名，首帧提交时标 197.150 秒。未采到早期
APPLS 行，不能从 LSRENAME 反推 0071 的返回码。

实时查询及主机严格回放结果如下。三次启动的 IconState **逐字节相同**，
即使启动后 52 个全是占位也保留了上次的两页。按唯一目标标识统计，
另有设置和电话。DesiredIconState 的内容有变化，计数相同。

| 镜像与启动方式 | 已安装且路径正确 | 占位 | IconState | DesiredIconState |
| --- | --- | --- | --- | --- |
| F46em2 首次重建 | 52 | 0 | 41 | 43 |
| F46em2 原镜像再选 B | 0 | 52 | 41 | 43 |
| F46en 首次选 B | 52 | 0 | 41 | 43 |

F46en 仍为单个可浏览的只读 bindfs。所有目标目录均可读，News 受限，
两个能力仍为 0，TVRemote 仍在两份忽略列表。第 204 帧是锁屏。
276 秒时未见 UFSERR、VRERR、BIOERR、NOSPACE 或应用故障计数增加，
TUR 单次 29/02 后就绪。需要再查第 94 项落盘及同镜像复启结果。

### F46en 解锁实显与设置异常

第 325 帧实显第二页，可见健康、播客、App Store、预览等，以及实用工具
文件夹。第 443 帧设置主界面已打开，列表多处显示问号。第 3807 帧
实显第一页，可见备忘录、地图、邮件、游戏、照片和电视等。
图像仅在本地保存。未逐一打开文件夹中的应用。按布局计两页和 Dock
合计 41 个目标，加设置和电话。第 481 秒后再次运行签名客户端，
52/52 仍为安装状态，0 占位。两份在线布局各自和锁屏时逐字节相同。

`check_resident.py` 在首次查询后取得 212588 ms、50 周期的连续窗口，
UI 采样推进 210 秒，触控平均 9.054 ms，333 条报告、帧号增加 1182。
在 399.820 至 404.051 秒间，APPTRAP 从 0 变为 1，随后读到
28×28 pt。只读核对两份 Preferences SIGTRAP 系统报告，一份为此前
约 1300 秒、186 帧的报告。新增一份 uptime 约 400 秒、111 帧。
后者故障镜像为 `_IconServices_SwiftUI`，偏移依次为 0x5eec、0x553c、
0x240c，LR 相对 0x5e5c，ESR 0xf2000001。X19 非零，X0、X20、X21
为零。0068 的进程、指令页内偏移、寄存器及 ESR 筛选与此相符。
这次没有用 pmsg 栈逐帧关联报告，未取得该图像的实际像素格式。

第二次查询以后的独立 USB 窗口连续 226091 ms、51 周期，UI 推进
230 秒，APPTRAP 保持 1、APPFAULT 保持 0。728 秒时四个存储错误
计数仍全为零。两段都处于同一次整机启动，不能据此声称复启通过。

### NativeMaliMetalV2 0008 失败帧与 IOSurface 导入

检查 7445c69 的 `finish_with_status`，成功和错误都会执行完成回调，
调用前已写入最终状态。此前展示回调在两种状态都调用 present。
0008 仅对 v12 且 24B156 的目标要求 Completed。应用回调和运行时的
表面引用归还不变。常规线性导入现在检查读锁和解锁结果、备用平面偏移
及行距和宽高的 32 位转换。原生层仍会验证跨度。单独的 YCbCr 路径未变。

八个补丁按序应用，源集检查通过。Zig 0.14.1 的 Clang 前端、C++20
和 UBSan 执行 test_surface_failures.py，目标及两组独立条件对照通过。
测试直接提取补丁后的逻辑，用计数器代替 Objective-C 枚举，用模拟对象
返回锁定结果。这里只验证分支，不包含框架编译、插件加载或实机送屏。

### 24B156 的 NativeMaliMetalV2 完整合编

源码基线 `8f317dd663e5066a710f6d13f1e667af41a06733`，NativeMaliMetal
7445c69，0001 至 0008，Mesa 44945d7。使用机主放在构建机的 iPhoneOS
27.2 SDK，只作外部输入。Clang 24 编译 30 个原生单元和 4 个
Objective-C++ 单元，目标 arm64e-apple-ios27.2，ARC 和 blocks 已开启。
存在部分 Metal 废弃接口警告。16 个 Mesa 库中 462 个成员均为 arm64e。

本机 ld64-956.6 无法从 SDK 的文本导入文件找到 Foundation。沿用
24B156 导入存根生成临时链接库，保留 SDK 的框架头文件和 libc++。
指定 `-bundle -fixup_chains -dead_strip -undefined error`，链接无警告。
新加入 build_metal_bundle.py 的 classic 路径在同一组已暂存的源上重新
编译和链接，所得主程序逐字节一致。验证九个安装名、MH_BUNDLE、
CPU 子类型 0x80000002、iOS 27.2 以及 NativeMaliMetalV2Device 类导出。
临时导入库已经清理。

| NativeMaliMetalV2.bundle 内的主程序 | 字节 | SHA-256 |
| --- | --- | --- |
| 未签名 | 8277016 | `8ace6fd8d4a00eddf9e5b4d2161cccab99f3baa256957ef3235db9f63cf9261a` |
| 本机 ad hoc | 8347680 | `2fdb2aeadc7854933f55d354f4572ea1d683c85ca7f1d7976569a1e7c8d96293` |

本地 rcodesign 生成无附加权限的临时签名。其 verify 子命令尝试解析
空 CMS 后报错。独立检查确认为空 CMS 包装、ad hoc 标志和 SHA-256
CodeDirectory，2021 个代码页及 Info.plist、requirements、CodeResources
三个特殊槽全部匹配。不能替代手机端的签名和加载判断。

本轮尚未把插件安装进系统或发布发现属性。RothkoComputeBackend 的
scanout_write_begin 和 end 仍返回 false，上游未取得写入同步时仍可
继续执行。必须验证与 NativeLegacyDisplay 读取表面的先后关系，不能
把离屏成功当作显示控制器锁存成功。

### F46eo `IOAcceleratorES` `0x4147` 实机三角形首通

基于 `9a667fa` 新增 `--lab-mali-metal` 阶段 1 配置（仅限 `rothko-mali-smok,metal_surface` 访问 `RothkoCPUDisplay` `0x4147`，保留 `backboardd` 隔离），同步补入 `0073-rothko-metal-plugin-view.patch`、`kits/rothko/metal/metal_surface.m`（ad-hoc 无额外权限，`CDHash20` `46e397856333e15449a5e659ad0ac7b78bae51ba`）、`RothkoMaliUserClient` `NativeSandboxGrant = kOSBooleanTrue` 以及薄 8 文件 owner 包（`usb-eo-thin.private`，741,760 B，避免 2.44 MiB 压缩插件超 110 MiB FAT32 预算）。仅刷 `boot_b`。

| 制品 | 字节 | SHA-256 |
| --- | --- | --- |
| F46eo.offline.bin | 50823168 | `ade879b645b62bc4b426efbab8a277dc67f11c7278dfa83ac83fb2a339035d02` |
| K70U-F46eo/boot.lab.bin | 67108864 | `52ee40140aec9690278d0d67a60203b11841ba708ff9a67c201440c6141fddbe` |

- `rothko-mali-smoke --metal-triangle` **首次通过真实 `IOAcceleratorES` `0x4147` 渲染**：`TRIANGLE VT=376 FRAG=152 heap=fc0000000000`、`covered=4608 wrong=0 corner=0,0,0,255 center=126,66,63,255`、`TRIANGLE PASS path=IOAcceleratorES rc=0`。
- `/usr/libexec/metal_surface` 通过信任缓存、AMFI 与 slot 4 启动约束；因 `/private/var/mobile/nmm` 目录尚未建立且插件未上传，按预期返回 `MTLSURFACE rc=10`。
- 43 图标桌面与控制中心正常（`frame=336`、`spring=30`、`backboard=65`、`kstate=0 appfault=0 apptrap=0 vmerr=0`、`ufserr=0 vrerr=0 bioerr=0 nospace=0`）。

### F46ep `NativeMaliMetalV2.bundle` 实机加载与队列建立

在 `F46eo` 基础上仅于 `0073` 增加三个 `rothko_var_directory` 调用，内核启动时自动创建 `/private/var/mobile/nmm/NativeMaliMetalV2.bundle/_CodeSignature`（`501:501`, `0755`），并将 `/private/var/mobile/nmm` 只读 union 挂载到 `/System/Library/Extensions`。仅刷 `boot_b`（256 GiB `sdc94` 检查点 140、`xid=6517`、`free_MiB=258821.82`）。

| 制品 | 字节 | SHA-256 |
| --- | --- | --- |
| F46ep.offline.bin | 50823168 | `8aed83ad67e4a4291b954efd5b044b88e9575ed9c0bef10ffc6f508616fe737f` |
| K70U-F46ep/boot.lab.bin | 67108864 | `b9487b01bb6778bbcbd59bf5f702ef68b0845397402e5772f252d680d91190b7` |

- 经 `mobile` SSH 上传已签名 `NativeMaliMetalV2.bundle` 三文件并逐字节读回核对 SHA-256 全部一致：`Info.plist`（620 B）、`_CodeSignature/CodeResources`（1,798 B）、`NativeMaliMetalV2`（8,347,680 B，`2fdb2aeadc7854933f55d354f4572ea1d683c85ca7f1d7976569a1e7c8d96293`）。
- 实机 `/sbin/mount` 确认 `/private/var/mobile/nmm on /System/Library/Extensions (bindfs, local, nosuid, read-only, union, nobrowse)` 已生效，插件即时可见，无需重启。
- `/usr/libexec/metal_surface` 通过 `rc=10`（`MTLCreateSystemDefaultDevice()` 加载系统路径 `NativeMaliMetalV2.bundle`）、`rc=11`（返回 `NativeMaliMetalV2Device`）及 `rc=12`（`[dev newCommandQueue]` 建立真实 G720 命令队列与 `RothkoComputeBackend`）；最终返回 **`MTLSURFACE rc=13`**（`IOSurfaceCreate` 返回 `NULL`）。
- 同轮 `rothko-mali-smoke --metal-triangle` 复验 `TRIANGLE PASS path=IOAcceleratorES rc=0`；`--submit` 通过 `PASS linear backing=mmap bpr=4928 pixels=3308640 bad=0 padding=130176 corrupt=0 sync=1 wait_us=36121`，且显式打印 `SURFACE keys=4 created=0`、`SURFACE keys=6 created=0`、`SURFACE max_width=0 backing=mmap`，定位 `rc=13` 源于无额外权限的 `mobile` SSH 进程无法打开 `IOSurfaceRoot`（沿袭 `F46dt` `0xe00002e2`）。
- 桌面存活健康（`frame=276`、控制中心模糊层正常、`reports=60`、`kstate=0 appfault=0 apptrap=0 vmerr=0`、`ufserr=0 vrerr=0 bioerr=0 nospace=0`、`tur ready=1 ua1=29/02`）。三台云机均已确认 `TERMINATED`。
- 下一步：为 `metal_surface` 签入 `platform-application` 与 `com.apple.private.security.no-container` 权限（不修改内核 `IOSurfaceRoot` 权限检查）复验 `MTLSURFACE rc=0`；随后设计 `scanout_write_begin`/`end` 同步并推进 Stage 2 `backboardd` 接入。

### F46eq `metal_surface` 权限验证

为 `metal_surface` 签入 `platform-application` 与 `com.apple.private.security.no-container`（XML slot 5 + DER slot 7，`CDHash20` `6dd101858afdc3d3e2fa66da5d52fc01f5d6cf10`），并更新 `kits/rothko/ssh/package.py` 支持 `METAL_PROBE_ENT_SHA256`。

| 制品 | 字节 | SHA-256 |
| --- | --- | --- |
| F46eq.offline.bin | 50823168 | `60fd12317e2d119c2867ccacddffd0671bc05b4e2371275be39d86b54b1740c2` |
| K70U-F46eq/boot.lab.bin | 67108864 | `6a74ed9f2bbbf0813540f54558c6f252a560eefe3e0643431cf1fda764c6fd00` |

- `NativeMaliMetalV2.bundle` 重启持久化，`TRIANGLE PASS path=IOAcceleratorES rc=0`，桌面健康（`frame=19`、`faults=0`）。
- `/usr/libexec/metal_surface` 仍返回 `rc=13`：确认 `dropbear` 子进程受 `Sandbox.kext` 限制无法打开 `IOSurfaceRootUserClient`，因此改走 Stage 2 直接让拥有完整 `IOSurfaceRoot` 权限的 `backboardd` 接入 `0x4147`。

### F46er Stage 2 `backboardd` 首通 Immortalis-G720

将 `NativeSandboxGrantProcess` 扩展为 `rothko-mali-smok,metal_surface,backboardd`，在 `RothkoMaliCsfService.h` 允许 `kIOClientPrivilegeAdministrator` 与 `Foreground` 并行并补充 `MLIVE 90/91` 诊断。

| 制品 | 字节 | SHA-256 |
| --- | --- | --- |
| F46er.offline.bin | 50823168 | `5a2d998a787b6bb469c3552c878ec7ffacf97d94e4de0c952eaab45254b2b652` |
| K70U-F46er/boot.lab.bin | 67108864 | `aea927dcaf419caae52dfe414c3521ebe685925db70cb12f2a3fdfe6897da7b5` |

- `pmsg` 实证 `backboardd`（`pid=65`, `fg=1`）成功打开 `0x4147` 并完成真实 G720 硬件提交：`MENTRY fence=1` → `MLIVE 1 (648 B)` → `MLIVE 3 (196 pages)` → `GREF 40 (power=1 active=1)` → `MLIVE 4 (0x7700bb, 12 核)` → `MLIVE 6 (787080)` → `MRUN 3.635 ms` → `MLIVECMP error=0 fence=1 fault_flags=0`；无 `UFSERR`/`K70PAN`/`APPFAULT`/`APPTRAP`，8/8 核在线，安全关停（`GQUIET steps=31 as_phase=7 pinned=0`、`GRESET=0x100`、`GASEND=1/0/0`）。
- 定位 `frame=0` 根因：`QuartzCore` 在 Metal 启用后输出 `MSWAP pid=65 check=2 format=1380411457`（`0x52476841` = `'RGhA'`，即 `RGBA16F` 8 B/px）。

### F46es 整数查表 `'RGhA'` → `BGRA8888` 实机出帧

新增预计算 64 KiB `drivers/RothkoRamMedia/RothkoFp16Srgb.h`（纯整数 LUT，零内核浮点/NEON 指令），并在 `RothkoSwap.h`、`NativeLegacyDisplay.cpp`、`RothkoPanel.h`（`RecentScanouts` 上限 `16 → 32 MiB`、BSS 行缓冲）、`BootFrame.cpp` 与 `scripts/build-iphone-linux.py` 接入 `'RGhA'` 转换；主机 UBSan 校验通过（`HOST_RGHA_PASS`）。

| 制品 | 字节 | SHA-256 |
| --- | --- | --- |
| F46es.offline.bin | 50814976 | `6b13b5b7005ec9bd8e086668f169ca1847474e2e5517b544050e96c3609aa9d2` |
| K70U-F46es/boot.lab.bin | 67108864 | `46d547f7913b76ed593dbd29660c2a4d34dbfba9bd06f587ae3ac47bc1e61432` |

- `frame` 由 `0 → 21 → 127 → 169 → 298`（`290 → 298` 约 10.7 FPS），`gpupower power_count=1`、`gpuactive active_count=2`、`reports=418`、`faults=0`、`ioerrors=0`。
- `frame=127` 文字与图标步幅正确；`frame=298` 出现 FaceTime/日历斜切、时钟 45° 拖影与缺失 Dock/图标，同时确认存在 4 KiB 命令流上限（`RothkoComputeBackend::run()` 超限锁存 `failed_`）。随后断开 USB，`pmsg` 未保留。

### F46et / F46eu / F46ev 64 KiB 命令流扩容与桌面渲染打通

将命令流上限从 `4096 B` 扩至 `65536 B`（`ROTHKO_MALI_DEFAULT_RING`），覆盖四层：`RothkoMaliCsfKmd.c`、`RothkoMaliCsfService.h`、`LabLog.cpp`（按 2 的幂对齐 `ringSize` 并逐页校验 LPAE 翻译）与 `RothkoComputeBackend.hpp`。重编并签名 `v2` `NativeMaliMetalV2.bundle`（`8,347,680 B`，`e54b8ee6a1f24fdc326078ecc4b6275767acf1ec6d13deb07d0285c0096ad05a`，`CDHash20` `cd5f21d2467be44fbff76faf6abba6c79a15e81e`）；与 `v1` 逐字节对比确认仅 3 字节指令差异（`mov w1, #0x1000` → `mov w1, #0x10000`，外加 UUID 与签名哈希）。

| 制品 | 字节 | SHA-256 |
| --- | --- | --- |
| F46et.offline.bin | 50814976 | `c741e6535950e36a90b0d2f4b13f65f27ab461adafb3210248fc2688299ee1ac` |
| K70U-F46et/boot.lab.bin | 67108864 | `2b37ced4ac4ae4abcad1ee0f33cb4829fa31aafe50028c8e17990d38326d8c11` |
| F46eu.offline.bin | 50819072 | `c751f8971d214f3f77290f55a0505a1d4ac36dbd06ffa437fd23f1be01893525` |
| K70U-F46eu/boot.lab.bin | 67108864 | `1fb136923f574a408bffe3dd9e90dd45b7ecf3f4752a4c40ed607d1743702758` |
| F46ev.offline.bin | 50819072 | `c4938b450c292c45f20edba597e079c6634c473534a18e98c7fae9be9b0e8aa0` |
| K70U-F46ev/boot.lab.bin | 67108864 | `0feb164383fd40cc36b0732f3a43818d9e273ddc9c2a7c06cba0886987fae56c` |

- **`F46et`**：Boot 1 通过 USB SSH 写入并 SHA-256 回读确认 `v2` 持久化（`8,347,680 B`）；Boot 2 卡苹果 logo 且全程无 USB 枚举，强断电后 `pstore` 为空（`256 GiB sdc94` 健康：`checkpoints=140`, `xid=7952`, `free_MiB=258112.10`）。
- **`F46eu`**（复用 `csfstage` cmd 46 实时暴露 `(jobCount, maxStream, bigCount, lastStream | rc<<24)`，轮询上限收至 `50000`，临时跳过 `>4096 B` 执行）：实证 `v2` 早启动 `uptime_ms=24..190 s` USB 全程正常（排除 `v2` 卡早启动）；`uptime_ms=197–204 s` 时 `backboardd` 首批 **7** 个任务中有 **6** 个超过 4 KiB，最大 **`13,464 B`（13.15 KiB）**，仅 1 个 `648 B` 任务真实执行成功（`rc=1`, `mmu_irq=0x0`），跳过大流导致停留在黑屏 `frame=6`。
- **`F46ev`**（放开 `>4096 B` 真实执行，保留 `50000` 轮询上限与 `csfstage` 高 16 位 `failCount`）：
  - `uptime_ms=195–258 s`，`reports=0 → 72`，`frame=6 → 42 → 43`；记录到 **44 次 G720 工作线程入口，末次返回 1，旧计数 `failCount=0`**（缺独立完成数及进程归属），其中 **38** 个超过 4 KiB，最大单条命令流 **`43,808 B`（42.78 KiB，超旧上限 10 倍以上）**！
  - `csfstage`：`stage=44 allocation=43808 shared_offset=38 shared_bytes=16821024`（`0x0100AB20` → `rc=1`, `43,808 B`）。
  - `csfpower`：`steps=0x7 gpu_irq=0x40700 mmu_irq=0x0 final_status=0`；全程 `kstate=0 appfault=0 apptrap=0 vmerr=0`、`ufserr=0 vrerr=0 bioerr=0 nospace=0`、`rtt_ms=1.1`。
  - **锁屏与桌面画面**：`F46ev-lockscreen-frame6.png`（`12月30日周三` / `08:50` / 底部手势条）及 `F46ev-homescreen-frame43.png`（设置、健康、FaceTime 通话、日历 `周三 30`、邮件、游戏、照片、App Store、Siri、TV、`搜索` 胶囊与完整 4 图标 Dock：电话、Safari、信息、音乐）均**锐利完整、零斜切、零 45° 拖影**（部分图标槽位仍在解锁过渡加载中，待进一步观察完整 43 图标与长时稳定性）。
  - `265 s` 后 USB 断开，待下次确认设备状态并回收 `pmsg`；`scanout_write_begin`/`end` 互锁仍待后续异步提交前补齐。

### F46ev 接班核对及 F46en 冷启动对照

补记 F46en 的两个检查点。第一次从 B 回到已解锁的 Android A 后，
检查点 6057 的用户库 11489280 字节、系统库 11461864 字节，均含
52 个目标路径。ls-v2 保持原摘要，ls-last 与检查点 5158 的用户库
逐字节相同，两份布局与在线读取也相同。再次选择 B 未重刷，
ring=3、armed=0、timed=0、gear=1。设备时标 151.209 和 157.241 秒
记录到用户库改名。实时查询 52 个全为占位，52 个目录仍存在。
自动回 A 后检查点 6153 的用户库 10158080 字节，仅一条 MobileSMS
路径，系统仍有 52 条。13 项 Setup 设置全匹配。0072 针对这第二种
来源大小启用独立备份，仍需先有合规的小缓存备份。

接班基线 `cfc2dc0`。检查 F46ev 现场日志，末组样本在 264.779 至
265.549 秒。已记录 44 个任务、38 个大流，最大 43808 字节，
最后一个返回 1，失败计数 0，帧号 43。这个时期的 csfstage 计数
不能单独确定所有提交者身份，也没有记录 ring、armed 或 UI 采样时钟。
不能仅凭日志结束时间区分常驻失败、硬件复位和 USB 断开。下一轮保持
相同引导和插件，联合读取启动、显示服务、CSF、存储和异常计数。

### F46ev 原镜像复测与独立 Data 常驻判定

Android A 自动恢复桌面，GPT 主备和 B 摘要均通过。检查点 8489 回读
v2 与上述 SHA-256 一致，两个备份分别为 10158080 和 11489280 字节。
同一 B 镜像再次启动，tries=5 ring=2 armed=0 wdt_ready=1 timed=1，
vst=2 stage=8 dirs=197。在线 LS 52/52、占位 0、挂载只读，
IconState 两页 41 个目标加两个核心项，与 F46en 对照逐字节相同。
DesiredIconState 有 43 个目标。无触控上报，只能确认第 6 帧锁屏。
截至 266.293 秒共 7 次任务、6 次大流、最大 13464 字节，末次返回 1，
MMU IRQ 及存储错误全零，TUR UA 29/02 一次后 ready。UI 采样 177 秒，
此后 USB 断开。原 enterResident 要求 armedTries=5，这一轮不可能通过。
窗口结束会停 USB，不能直接把断开时间当作硬件复位时间。

仅在 dedicated Data、resident、ECM 同时启用时，允许经槽位校验的首次
B 在没有 DBGC 或合法满环已回绕时使用原 UI 常驻判据。保持日志区禁写，
不伪造 armed 及复位尾标，不续期重试槽。仍要求原看门狗参数、完整启动
证据及近期 PID 1 事件。此模式下 PID 1 退出停止续期。主机 test_trace
覆盖不可用日志、满环、损坏头、重试、启动错误和退出。check_resident.py
新增显式 --dedicated-no-log，仍需连续 90 秒和两个 UI 采样时钟推进。

### F46ew 审计与构建范围

审计 475e841 及 cfc2dc0。旧命令 46 把分配参数复用为统计，切换客户时
旧会话关闭失败会漏报，大流数到 65536 会进位到失败数。单个末次返回值
不足以证明 44/44 或所有任务的进程归属。现在按工作线程的各返回路径记账，
兼容字段分别饱和，另用 csflive 读取 32 位总数、成功、失败及大流数。
这些统计始于工作线程，未进入队列的请求不在其中。F46er 记录的
backboardd 已有前台资格，撤回全局管理员例外并限制 Metal 专用属性。

按实际硬件使用的向上取整跨度验证单一可读映射，三角形生成器的数据基址
从旧的一页偏移改为共享环大小。先前内嵌的诊断程序与它自身的地址配套，
本轮不替换。KMD 在 Linux GCC UBSan 通过，Clang 通过 256 次发布竞争。
Windows Zig 面板回放覆盖 RGhA，65536 项表逐一对照无差异。显示端仍有
CPU 转换与复制，未验证异步写互锁或直扫。F46ev 自动回 A 后检查点
8763 保留 52 个目录和系统路径，用户库又只剩 1 条，故仍保留 0072。

### F46ew 常驻成立，翻页发现实时 GPU 执行失败

构建源码 c203aa3，F46ew.offline.bin 50819072 字节，
SHA-256 `de3dde357d7dcae1623292827d92692216d77bbe4d182f2d7bcda4d33b2c7ab8`。
K70U-F46ew/boot.lab.bin 67108864 字节，
SHA-256 `d7d912f7a3ea4424408f7f7f588be67ef05d310a031902d98ead194d2596987f`。
本机签名和父描述校验通过，目标 B 全量回读相符。原 v2 插件未替换。
在线 LS 再次 52/52、0 占位，News restricted=1，camera 和 watch-companion
均为 0。IconState 41+2 两页与 F46en 对照相同，实际预览第 94 帧有灰块和
缺字，不能按缓存或图标条目数断言都已显示。使用本次编译树实际 kern_exec.c
通过 test_ls_refresh.py 的 0071/0072 双大小、备份顺序与元数据回放。

本次 ring=0 armed=5，未实测无日志常驻。check_resident.py 通过，
VST=2 连续 197483 ms，两个 UI 时钟前进 190 秒，111 轮，PID 30、65
未变。appfault=apptrap=0，常驻段 21053 次扫描、32 个 HID 报告。
TUR UA 29/02 一次，ready=1，UFSERR/BIOERR/VRERR/NOSPACE 均为 0。

check_metal_live.py 拒绝这轮样本。232.183 秒 247/247，234.668 秒
第 253 次返回 3，成功 252、失败 1、大流 137，最大 29736 字节，
失败流 16328 字节。会话关停，MMU IRQ 零，帧号仍从 266 增至 527，
第 267 帧之后未捕获新的中部像素摘要。第 267 帧图标和 Dock 残缺。
常驻检查不能代替 GPU 完成与视觉复核。旧 MLIVE 记录限 80 条，
不能从 rc=3 区分握手、提取、停止和冲刷失败。

F46ex 在原有五秒同步等待内恢复 F46eu 之前的有界提取轮询，保留停止
及错误关停，不重放任务。csftime 记录超过 50000 次的任务、其中成功数、
最长执行和首次失败耗时。csffail 保存首个失败的阶段、提取进度及两项 ACK。
阶段 1 为初始状态，2 为 AS0，3/4 为组及流启动，5 为提取超限，
6 为运行状态异常，7 为指针异常，8/9 为流及组停止，10/11 为冲刷及末次检查。
未测得 extended 和 recovered 前不把超时定为原因。

F46ew 手动进硬件 fastboot 后经校验切回 A，桌面、主备 GPT 及原 B
摘要通过。检查点 8997 用户库 11489280、系统库 11461864 字节，
各有 52 个目标路径，布局和 Setup 项保留。未找到 pmsg，无法据此
回推硬件执行失败的内部阶段。

### F46ex 捕获 CS_FATAL，F46ey 验证环尾余量

构建源码 c3ef618，F46ex.offline.bin 50819072 字节，
SHA-256 `5eddfab2c44cf1ae769f74b4ab0fe37455d181e152fded5e3c296d149b13d0d5`。
K70U-F46ex/boot.lab.bin 67108864 字节，
SHA-256 `1c809774f9555f0f11007a86c5865916d8707781b6bbe7c443d301d428db76e1`。
B 回读通过，tries=5 ring=0 armed=5，独立 Data 挂载 197 目录。
初段采集在 173.8 秒中断，重新接入时已经失败，不能据此定位失败时刻。
约 240 秒读到 146 个任务、145 成功、1 失败、59 个大流，最大 32096 字节。
最后 8168 字节的命令流返回 3，phase=6，extract=0，
group_ack=0x20000001，stream_ack=0x40000001，MMU IRQ=0。
耗时 250 微秒，最长 19552 微秒，extended=recovered=0。
按 [Linux Panthor CSF 接口](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/panthor/panthor_fw.h)
位 30 为 CS_FATAL。这次无需等到旧轮询上限就已失败。extract 是上次轮询值，
不能据此断言首条指令失败。帧号仍增至 841，手机现场确认卡死。
硬件 fastboot 回到 A，启动器和 GPT 正常。检查点 9267 两库各有 52 个
目标路径，Setup 位、41+2 布局和两级轮换保留。未取到本轮在线 LS 或 pmsg。
TUR 仍为一次 29/02 后就绪，四项存储错误均为 0。

F46ew 和 F46ex 的失败流距离各自环尾 56 和 24 字节。F46ey 试验在
8、16、32 KiB 环只剩不足 64 字节时扩大一档，插入位置和指令不变。
完整新跨度仍须在同一可读 VMA 内且逐页翻译通过。保留单页客户端和
64 KiB 上限。csfedge 分开计数试验命中与成功。csfexcept 仅取首个
执行失败的异常字、流长及环大小，不输出命令、指针或异常地址。
此处是待验证的边界假设，50,000 轮仍作为耗时对照。

### F46ey 常驻、第二次在线注册核验和 GT7 对照

实机使用 d99678a3dfd8523965ed82f571280632802c8772 的 F46ey.offline.bin，
50819072 字节，SHA-256 `0cfc7f99ad529b17a25292088430a6b434430e927b70bd3a9167a805d8711db4`。
K70U-F46ey/boot.lab.bin 67108864 字节，
SHA-256 `5dd20963faf1701bc212f0d373f146e48622314af02d04eeb62ccb49030ecaff`。
核对 A 的 GPT 主备表、设备、B 的父级验证数据和边界后只更新 boot_b，
整分区回读一致。B 上 tries=5、ring=0、armed=5、VST=2、197 目录。
TUR 一次 29/02 后就绪，UFSERR、BIOERR、VRERR 和 NOSPACE 均为零。

系统和用户 LS 缓存改名分别在 175428、175639 毫秒，首次 MCOMMIT 在
190732 毫秒。先录到 98144 毫秒常驻，再切 USB SSH，固定主机密钥的
mobile 会话确认 /Applications 为一个可浏览的只读 bindfs 挂载。
52 个包均匹配系统路径、installed=1、placeholder=0。保存布局有两页，
41 个目标加两个核心应用。第二次查询在设置界面退出后，结果仍为 52/52。
News 受限，两个能力值仍为零。现有 SSH 只绑定私有 USB，禁用 root。
常用路径没有可执行的 reboot、shutdown 和 launchctl，未通过 SSH 重启。

两次独立 USB 窗口各自检查，不跨 SSH 缺口计算连续时间。后段 482354
毫秒常驻，UI 时钟前进 480 秒，240 个样本，SpringBoard 30、
backboardd 65。约 400264 毫秒 apptrap 从 0 到 1，采到 28×28 点，
appfault=0。需要故障报告确认栈。工作线程累计 2977/2977，169 次超过
4096 字节，最大 32096，最长 27189 微秒。两段均未触发环尾试验，
`check_metal_live.py --require-guard` 按预期拒绝。第 62 帧有灰图标，
第 300 帧仍有文字无图标，第 1178 帧日历斜切。未证明 CS_FATAL 消失。
任务数包括大量静止桌面的小提交，不能当作显示帧率。

参考[真我 GT7 的 BoardMali.cpp](https://github.com/songyingqi12321/mtk-dimensity-ios-xnu/blob/6ddd719/patches/xnu-12377/added/iokit/Kernel/BoardMali.cpp)
和 [Klimt 的纹理导入](https://github.com/songyingqi12321/mtk-dimensity-ios-xnu/blob/6ddd719/patches/hakios-klimt/mt6991-gt7-klimt.patch)。
该 MT6991/G925 实现对部分客户内存逐行重排，导入端重新读取对齐后的行距和偏移。
K70U 的 NativeMaliMetal 7445c69 在 new_texture_from_iosurface_planar
中检查实际起点和行距的 64 字节对齐，未满足时走影子缓冲。下一步要对照
刷新时使用的源行距、目标行距和局部矩形。尚未证实斜切发生在哪一层。

回 A 实测启动器前台，root、ADB、强制访问控制、主备 GPT 和 F46ey
回读通过。APFS v3 检查点 9556，两库 11489280 和 11461864 字节，
目标路径各 52，Setup 两份配置分别 6/6 与 7/7。仍只有两份 Preferences
报告，不能把当次 apptrap 直接归到旧崩溃栈。

### F46ez 只在调试版限时返回

日常版继续单独使用 `--resident`。调试版同时指定 `--lab-timed-return`，
要求独立 Data 和 USB SSH/ECM 配置。沿用 180 秒准入和 0072。
首次选择 B 的 UI 采样时钟达到 360 秒时，从独立内核线程向 BSD
请求正常重启。计时从 UI 采样开始，开机至首采样的时间另计。
保留同步和卸载流程，防止 PID 1 退出通知提前走旧快速重置。
线程创建失败允许下一轮重试。USB 仅增加数值事件 AUTORET。
没有新建远程控制接口，也没有给 SSH 提权。

重启之后仍由引导程序管理槽位试启动。仅限调试版，在现有槽位校验
确认 A 健康、B 尚未成功且剩余次数低于 5 后，尝试沿用既有 PSCI
返回路径，在重新打开 Data 前处理重试。没有主动修改槽位元数据。
需要实测从 B 断开、再次枚举为 Android A 及 APFS 检查点后再判断。
启动计时器、调度和硬件看门狗都失去响应时，无法保证免按键。

### F46ez 无保留日志实机检查，NativeMaliMetalV2 第三版编译

构建版本 95f853dacb0b24966a31e9c6a052e070b9b7303c。F46ez.offline.bin
50819072 字节，SHA-256 `8115167dc9fb6a3e80189863df0bebb27bdc7a287e638471d1c35989e85729bd`。
K70U-F46ez/boot.lab.bin 67108864 字节，
SHA-256 `58774cb7907afd062bf4e7e036e14c3840e518938676abd5a9a5f57e3834f501`。
只更新并完整回读 boot_b。实机使用第二版插件。tries=5、ring=2、armed=0、
timed=1、VST=2、目录 197。TUR UA 29/02 一次后就绪。LSRENAME 在
180156 和 180340 毫秒，首次 MCOMMIT 194953 毫秒。
`check_resident.py --dedicated-no-log` 通过，连续 101238 毫秒，
时钟前进 100 秒，58 轮，触控轮询 10172，触摸报告 0。
锁屏只有 6 帧、7/7 次 GPU 提交，未验证交互。无存储错误。USB SSH
在线确认 52/52，IconState 41 个目标加设置和电话，2 页。
第二段独立监测在 448125 毫秒捕获 AUTORET(360,1)，452135 毫秒
GPU 关停步骤 0x3f，MMU IRQ 和末态为零。随后 WinUSB 读超时，
约 43 秒后串口断开。这里只证明发起了重启，未取得完整卸载日志。

另行编译的 0009 补丁处理 G720 影子纹理读写。此前缓存同步失败后
仍可能复制旧像素和更新种子。现在先校验两端逐行跨度，失败时使同步记录
失效并向调用者返回错误。批处理和逐项提交均终止当前命令缓冲。
主机提取真实方法，注入失败，用 UBSan 测试 28×28、84×84、单行、
137×135 和 1220×2712 的带填充像素、边界、读回、重试，以及两组
非目标配置。独立编译两个修改单元并完成 34 单元 arm64e 整包链接。
iPhoneOS 27.2 SDK 仅作外部输入，仍使用 24B156 链接存根。

| 第三版主程序 | 字节 | SHA-256 |
| --- | --- | --- |
| 未签名 | 8277880 | `6dfcd9c79504f30937267f2653387e0606332c1a84c2f9e832391b5b551b157b` |
| 本地 ad hoc | 8348544 | `88ecc085955e100cfd3a45ec6d01e1a43de0bb999330b3812ead3a7a62f9363e` |

检查 2021 个代码页和 3 个特殊槽，无附加权限。尚需在设备上核对
第三版实际载入、触发次数和画面。不能据此归因日历斜切或设置崩溃。

F46ez 自动回 A 已在本机走通。23:03:22 启动 B，23:13:39 Android A
恢复 ADB，共 617 秒。主机只观察重连，未发切槽或重启命令，无需按键。
桌面、配置完成标志、root、SELinux Enforcing、GPT 主备表及 boot_b
全量回读均通过。专用卷检查点从 9556 前进到 9776，保留 52 个应用，
可用约 257137 MiB。未见新的 SpringBoard、backboardd、lsd 或设置报告。
设备实测覆盖本次限时调试版和当前引导重试策略，未验证系统完全卡死时
自动回退，也没有确认最后的复位来源。常驻版未启用限时选项。

### F46fa 与 F46fb 插件切换准备

F46fa 使用 5c4edb372509a0756f0ac98c7d4b592317af4af3 的七文件模式。
启用限时返回和 Mali live，关闭 Metal 发布。构建验证 AUTORET 存在、
MTLPLUG 和旧插件身份均不在发布路径。F46fa.offline.bin 50814976 字节，
SHA-256 `6109b852ad058880bc831b2ba7228051a0b683c88247f9a6bb920df4c33cd12b`。
只允许在确认插件未挂载、旧程序及两个元数据文件逐字节匹配时切换。

F46fb 的八文件模式使用外置插件第三版。旧 add_metal 接受 bundle_dir
却忽略了它。现在传入目录时验证外部文件、可执行文件、签名槽及身份。
外部插件依然单独传输。对照测试确认第三版与八文件包匹配，第二版及分别
改动 Info.plist、CodeResources、主程序的三个副本全部拒绝。
七文件包仍独立通过。主机验证不代表设备已加载。

### F46fa 实机切换与 F46fb 镜像检查

K70U-F46fa/boot.lab.bin 67108864 字节，
SHA-256 `b68c1e2949ad802b1e268e9a49b877411b2c5c7a371a65f5ec48cfeb4f06475a`。
核对指定设备、主备 GPT、映射、父级数据与写入边界后只更新 boot_b，
完整读回通过。23:23:51 启动。tries=5 ring=0 armed=5，数据卷 197 目录。
通过固定主机密钥的 mobile SSH 确认插件挂载和系统路径均不存在，旧程序
8347680 字节及两份配套文件逐字节匹配。没有 mv 工具，在停用插件的
环境中写入主程序，23:27:26 全量读回 8348544 字节匹配第三版。
恢复 F46ez 之前须在此类过渡环境中恢复配对的第二版程序。

LSRENAME 为 178327、178510 毫秒，首帧 193279 毫秒。SSH 查询 52/52
已安装，无占位，IconState 41 个目标加两个核心应用，仍有两页。
`check_resident.py` 通过 97661 毫秒、56 轮、90 秒时钟进度。
静态锁屏 6 帧，无触控，Metal 提交 0 符合过渡版配置。

F46fb 构建源码 3f7c1f8ec48c09bc22c4dd7e3293db816e700ed3。
构建后的临时检查误用压缩字节搜索插件标识，返回未命中。
解压 15 段 LZ4 后确认第三版在六项模块内，旧版不在其中。
新增 `check_window_image.py --lab-ssh ADDON --metal-bundle DIR`，
按 FAT 路径取最终内核和签名缓存，与八文件包及外部签名目录逐项核对。
旧 F46ez 配第三版触发预期拒绝。F46fa 原有窗口检查仍通过。

F46fb.offline.bin 50819072 字节，
SHA-256 `20a1ee27ee2f79456b3f50f5e7c78b4ff3b006ef21f1dfa422e74161913ba614`，
K70U-F46fb/boot.lab.bin 67108864 字节，
SHA-256 `d77a68db7569eb92bc1f926897444de9b7117c3ba28094a82a53d25493f2fdfb`。
已确认最终 FAT、外部插件、六项签名、23052cf、12 GiB、7744 MiB 窗口、
8 核和本地 AVB。因下述崩溃，此版未刷。

**F46fa 自动回 A 伴随 panic。** AUTORET 447959 毫秒，451596 毫秒
vmerr=0，453371 毫秒为 1，同期四项存储错误均为零。23:33:48 A 完成启动，
历时 597 秒，主机仅观察。ADB、root、Enforcing、启动器、主备 GPT、
boot_b 回读、两库各 52 项和 Setup 标记通过，检查点 10053。
保留 pmsg 为单次启动，95709 字节，VMERR 之后出现
`vnode_rele_ext: vp %p usecount -ve`。常驻过滤丢弃 KVNODE 和 KFRAME。
不能认定本次已经正常卸载，也不能推断未保留 pmsg 的 F46ez 安全关机。
先查 F46af 中同一崩溃的卸载路径与 0007 的独立 SystemOS 挂载。

### F46fc 平衡 SystemOS 原始根目录引用

固定 XNU 的 bsd_init.c 在 set_rootvnode 前只取一个使用引用，将同一
节点赋给 rootvnode 和 kernproc 当前目录。vfs_syscalls.c 中 checkdirs
分别释放两个引用。UniXNU 的 rootvnode-union-refcount.patch 只处理
native_owner_cache_prepare。本机 0007 在 load_init_program 中独立挂载，
从生成源码确认未经该修复。0074 在这处挂载之前补足使用引用，及时归还
临时 I/O 引用。获取失败不挂载，挂载失败归还新增的使用引用。
两处挂载代码互相独立。没有更改只读验证、同步、正常卸载或 panic 条件。

新增 K70ROOT、K70VFS 与 K70BUF，分别表明引用已补且挂载返回成功、
第二轮 vfs_unmountall 返回、缓冲区等待结束时是否仍忙。第二轮返回
本身不能证明每个文件系统都卸载成功。F46fa 的低日志编译也未启用
0039 所需的 ROTHKO_CACHE_TRACE，缺少调用栈。0074 在构建机 F46fb
的真实 XNU 工作树上通过 git apply --check。

### F46fc 0074 与第三版插件上机

实测源码 972ff758854693947ae4fa2a263a323b18ecbc6d，外部插件沿用
5c4edb3 的 0009 构建。SystemOS 成功路径及四种失败测试、计时试验通过。
预链接 0 缺失、0 存根、264 分支。解压后检查最终 FAT 内核和六项签名，
7744 MiB 窗口、12 GiB、八核、23052cf 及主机签名验证通过。

| 文件 | 字节 | SHA-256 |
| --- | --- | --- |
| F46fc.offline.bin | 50823168 | `8df6e04d00c4789b22349f8f293034400f49642462112f37ea35bdb12f658c1b` |
| K70U-F46fc/boot.lab.bin | 67108864 | `df3cab7fcec307a8a694269ff78241d4df6e657bbe25a2e3bcc8c8c89110b779` |

核对指定设备、主备 GPT 与 A 状态后仅更新 boot_b，64 MiB 读回一致。
03:09:42 启动 B。tries=5 ring=0 armed=5，VST=2，197 目录。固定密钥
USB SSH 确认只读 union，03:11:54 从系统扩展视图逐字节核对第三版
8348544 字节程序和两份配套文件。构建机已清理本轮临时镜像、预链接
输出及五份含完整 USB 包的生成物，三机均为 TERMINATED。

F46fc 的 LSRENAME 为 175821 和 176037 毫秒，首次 MCOMMIT 为 190653
毫秒。锁屏第 7 帧时间、底部手势条完整。首个 SSH 之后的 228873 毫秒
G720 窗口内，`check_metal_live.py` 通过，8/8 次成功，7 次超过 4096
字节，最长流 13464 字节，最长 11954 微秒。无环尾保护命中。另用
`check_resident.py` 检查后段连续 99443 毫秒，57 轮，采样时钟前进
90 秒，触控轮询 9989，触摸报告 0，帧增量 0。无 APPTRAP、APPFAULT。
本次确认系统扩展视图只有预期的第三版插件，锁屏出现真实 GPU 工作。
未获桌面手势、图标刷新或连续滚动的证据。GPU 工作数不代表帧率。

第二次切到固定密钥 SSH 后用 `check_app_state.py` 对照 52/52，无占位。
相机与 Watch 能力值 0，News 受限，隐藏属性未取得，布局仍是 41 个目标
加两个核心图标。两次 SSH 之间和第二次之后分别采集，不跨 USB 间隙
拼接连续性证据。

低日志保留记录另证 MTLPLUG 发布成功、MTLMNT stage=5 status=0。
串口 AUTORET(360,1) 为 447790 毫秒，GPU 关闭步骤在 449533 毫秒到
0x3f，MMU IRQ 和末态为零。453068 毫秒 VMERR 已累计 3 次，
458395 毫秒两个 UI 进程采样均为 0。WinUSB 最后读数 474395 毫秒，
随后超时，串口在 AUTORET 后约 51 秒断开。三段 USB 共 221 组存储
采样，UFSERR、VRERR、BIOERR、NOSPACE 均为零。TUR UA 29/02 一次。

**F46fc 无需按键，624 秒回到 Android A。** 03:20:06 系统就绪，
主机只观察。ADB、root、Enforcing、桌面、主备 GPT 和 boot_b 回读通过。
APFS 检查点 10053 → 10296，可用 256860.85 MiB。两套缓存各有 52 个
目标，Setup 项保留。以进程名开头的 Preferences 文件仍为两份。
这一筛选会漏掉带前缀的轻量诊断，不能据此断言 SpringBoard 没有报告。
没有采到设置交互。

本次 pmsg 98264 字节、单起点，未见快速复位 CRC 尾行。记录中依次为
K70ROOT balanced、三次 VMERR、K70VFS final pass returned、K70BUF idle
并在此处结束，无 K70PAN 或 K70DAT。F46fa 的负引用崩溃在本轮未复现。
不能据此证明每个文件系统均成功卸载或最终复位由哪项硬件触发。
VMERR 均在 452485–452487 毫秒，PID 112 一次、PID 1 两次，三个不同
虚拟页，prot=5、type=4、error=10，可用页均高于 180 万。0035 记录的是
KERN_MEMORY_ERROR。缺少进程 112 的映射证据，不能归为存储错误。

主机将窗口核对扩展到六个完整 24 字节记录，包括哈希类型和零标志。
实镜像通过，旧镜像搭配第三版插件失败，缺标记、截断、多余字节、
重复标识、类型和标志错误的测试均拒绝。七组主机回归共 42 项通过。

从检查点 10296 逐项读出并校验 52 个应用的 CFBundleIdentifier、
CFBundleExecutable、程序大小和 SHA-256，全部匹配。对诊断文件按内容
初筛时发现 SpringBoard 的轻量 IconServices 故障，文件名带额外前缀。
此前按文件名前缀统计的历史数字不涵盖此类报告。

### 重新统计占位图像生成失败

新增 `check_varstore.py --icon-faults`，配合 `--diting` 和已有专用卷选择
参数使用。遍历移动用户诊断目录的常规 IPS 文件，单个上限 4 MiB。
根据内容识别 308、轻量 EXC_GUARD、GUARD_TYPE_USER 与
com.apple.iconservices 的占位图像生成失败。另计 309、Preferences、
SIGTRAP、_IconServices_SwiftUI+0x5eec 的报告。仅在启动会话、PID、
进程启动绝对时间均吻合时关联。输出汇总与相对采集时间，省略身份、
路径、报告原文及图标描述。

对 F46fc 返回后的 APFS v3 检查点 10296 运行该函数，246 个候选，
1 个跳过。**这些是卷上保留的多次启动记录**。共 89 份该类图像失败，
SpringBoard 16、Preferences 15、其他进程 58。另有两份设置 +0x5eec。
一个轻量报告对应 SpringBoard PID 30、uptime 240、LIBSYSTEM 5。
本轮观察到的 PID 30 在采样至 350 秒时仍在。不能凭同一 PID 或文件
顺序认定报告属于这次启动，也不能把 308 算作进程退出。

| 同一进程内的图像失败数 | 对应设置断点报告数 | 相对断点报告的采集时间范围 |
| --- | --- | --- |
| 5 | 0 | 无可比时间 |
| 5 | 1 | −61.419 至 −60.567 秒 |
| 5 | 1 | −147.6 至 +645.3 毫秒 |

采集时间可能滞后，未证明事件执行顺序或因果。图像回退失败与
LaunchServices 的应用占位标志可以分别发生。下一步在相同图标尺寸
对照真实源图像格式和上下文创建结果，区分上游图像生成与 GPU 采样。
含非标准文件名前缀、进程复用与错误帧索引测试的八组主机回归共 49 项通过。

### F46fd 限时版固定手势试验

新增 `--lab-swipe`，默认关闭，必须同时启用限时返回、Metal、触摸 HID
和实时 ACM。已在主机逐个移除这些选项验证拒绝。使用系统正常的单点
HID 报告路径，无可配置坐标、按键、文本、点按或远程控制接口。仅限
首次选择调试 B 且通过常驻检查后运行。计时、关机及引导重试策略不变。

| UI 采样秒数 | 610×1356 预览条件 | 单次测试 |
| --- | --- | --- |
| 200 | 大时钟、底部白条、没有 Dock | 底部向上滑 |
| 240 | 至少三个 Dock 区块、无底部白条 | 页面左滑 |
| 280 | 同上 | 页面右滑 |

手势按顺序各试一次。每步为一次按下、34 次移动和一次释放。
物理触控报告优先，接触时释放测试手指并终止后续动作。合成事件不计入
物理触摸统计。SWIPE 的第一项为步骤号，第二项 1 开始、2 结束、3 画面
或进程条件不满足、4 中止、5 发送失败、6 释放失败。HID 成功仍须与
GPU 完成、画面变化和实际页面内容交叉检查。六张既有 RGB565 预览
对应的 PNG 对照，锁屏命中时钟 642 点和底条 49 点，五张桌面都命中
四个 Dock 区块且底条为零。

### F46fd 实机锁屏未响应与自动回退

源码 5cceac313d610314429690368d3812c4008e58c0，固件 23052cf。
F46fd.offline.bin 为 50823168 字节，SHA-256
`d8a408b33a474cfd0e11d09849c2b37dd615f5fa2fb6451835f4e049e5db0ac3`。
预链接 0 缺失 0 存根，214 + 50 分支。核对 7744 MiB 窗口、8 核、六项身份与
v3 插件。K70U-F46fd/boot.lab.bin 为 64 MiB，SHA-256
`cecf4a69b12f7b5604e9690270b2917f738ce9ffb1ff553089b22e764d155c61`。
指定设备上核对 GPT 镜像、A 解锁与映射、AVB 父链、旧 B 散列和边界，
仅写 boot_b，全分区回读匹配。硬件 fastboot 选择 B，未标成功。

ACM 的 WINDOW 在 88451 毫秒，LSRENAME 在 178626、178816 毫秒，
首个 MCOMMIT 在 193944 毫秒，第六帧为锁屏。按设备时钟比较，
288512 至 288817 毫秒的 36 个合成报告获 HID 接受，期间无物理报告。
帧号始终为 6，G720 成功数始终为 7。接着两次画面检查均返回 3。
`python scripts/entry/check_lab_swipe.py ACM WATCH` 拒绝此次样本。
该工具检查每步前后的完整 USB 读数及物理报告，页面内容仍需看预览。
F46ew、F46ey 首次真实按下分别在首帧后 6823、9332 毫秒，
F46fd 合成按下晚至 94568 毫秒。拟前移至同一时间段复测。

以 ACM 的 AUTORET 448527 毫秒为界，保留之前完成的整个 USB 采样组，
末行 448230 毫秒。check_resident 通过 179015 毫秒，241 组，
常驻采样进度 170 秒。check_metal_live 通过 7/7，6 次超过 4 KiB，
最大 13464 字节，最长 11933 微秒，环尾命中零。全日志包含关机，
453431 毫秒起 VMERR=1，随后两个 UI PID 归零，两个检查器均拒绝全日志。
pmsg 记录 K70ROOT 平衡、一次 VMERR、K70VFS 返回和 K70BUF 空闲，
无 K70PAN。TUR 一次 29/02 后就绪，UFSERR、VRERR、BIOERR、NOSPACE 均零。

B 启动后 617 秒自动确认 Android A，启动器、root、ADB、Enforcing、
GPT、映射和 B 回读通过。APFS v3 检查点 10502，两个 LS 缓存均含 52 个
目标路径，IconState 仍含 41 个目标，Preferences 报告仍为两份。
没有本次在线 LS 查询或桌面验证。临时构建产物已清除，三台 VM 均停机。

### F46fe 早期手势对照

仅调整限时版 `--lab-swipe` 的时点和对应检查。用已有 CENSUS 112、127、
142 秒的采样，预计第一次落在启动约 200 秒处。只读本轮两个 LIVE 的时间戳，
要求进程存活且不同，已有数据挂载、窗口启动、触控绑定、图像发布证据，
没有启动错误，重试数符合首次试启。画面与物理手指检查不变。
不提前设置常驻标志，不改变 180 秒准入、360 秒关机或看门狗条件。
本地主机 C++ 检查过期采样、重复进程、手势顺序与取消，Python 四项测试
覆盖两版时间表及故意混用时间表。

### NativeMaliMetalV2 第四版与局部覆盖

沿用真我 GT7 导入路径的行距对照思路。用 7445c697 和补丁 0001 至 0009
实际提取 replace_region_ex 和 shadow 读写函数。模拟一张 56×56、
每行 224 字节的 IOSurface，GPU 行距 256。首次上传后，外部生产者修改
整张源图，再以行距 32 写入 (7,11) 处 5×3 的区域。原实现跳过预读，
回写整张旧影子导致区域外字节不匹配，主机断言 host==expected 失败。

0010 在目标配置对这类局部替换重新读取源，刷新失败即返回。
保留完整覆盖和 GPU 旋转路径。Zig 0.14.1 C++20 主机回归通过，
覆盖种子变与不变、允许跳过开与关、上传成功与失败的八种组合，
并检查非目标配置原有读写行为。该问题可单独复现，仍需确认日历、
其他灰图标或设置崩溃是否实际经过此路径。

外置 iPhoneOS27.2.sdk 合编 30 个原生单元与 4 个 Objective-C++ 单元。
仅作编译输入。主程序 NativeMaliMetalV2-v4，未签名 8277880 字节，
SHA-256 `ab22d26653c2d5dc0bd79daa0afbdd048490b9b8b6600945f59a8dadc8622701`，
本地签名 8348544 字节，SHA-256
`2f92108d008ec6d22b952e44693331e9487e0f2baf026226f4b0deacfa1444e7`。
2021 页与三个特殊槽通过，两个配套元数据文件不变，无额外权限。
云端临时目录与产物已清理。F46fe 仍使用第三版。

### F46fe 实测与 F46fg 画面检查调整

F46fe 源码 87279f8d78425ffc8bde95b8b0a3bc8b14fdd3e7。
F46fe.offline.bin 50823168 字节，SHA-256
`1ed6d55ce35921ba9bd1d3d3c6c67fd58db15730305ef17dbb5b45b3bca64a21`。
0 缺失 0 存根，214+50 分支。最终窗口与第三版六项身份匹配。
K70U-F46fe/boot.lab.bin 67108864 字节，SHA-256
`57e5993830eab1f3b311bd4a988d57fb60d84b3be3a9b7ff66214a6170e8b300`。
核验设备、主备 GPT 和 F2FS 映射、AVB、前一版与扇区，仅写 boot_b，
回读一致。通过硬件 fastboot 试启 B。

WINDOW 88394 毫秒，LSRENAME 182128、182308，首次 MCOMMIT 196911。
在 200427 毫秒第一次检查时，预览仍是第 3 帧，时钟区为 0 个亮点，
底条 49 点。201982、202092 毫秒才到第 4、5 帧，第 5 帧时钟 647 点。
三次 SWIPE 均是 3，没有发送测试触控，check_lab_swipe 拒绝。
切换 SSH 前连续 94729 毫秒、128 组常驻样本，两个 UI 时钟前进 90 秒。
GPU 完成 6/6，5 次大于 4096 字节，最大 13464 字节，最长 12244 微秒，
环尾保护未触发。锁屏无新增帧。

固定主机密钥的 USB SSH 再次在线确认 52/52 安装、零占位，52 个包齐全，
只读 bindfs、两页、41 个目标加 2 个核心应用。相机和手表能力为 0，
News 受限。AUTORET 448469 毫秒，后段 USB 453431 毫秒首次 VMERR，
关机后服务 PID 归零。两段 USB 分开统计。

F46fg 将首个亮屏机会限定在启动采样 117、122、127 秒，满足条件后
仅请求一次。137、152 秒保留 Dock 检查。主机覆盖各个亮屏时点与始终
未亮情况。固定单指、物理触控中止、试启限制和定时关机不变。
在 F46ff 维护版首次增量构建中，旧 LabSwipe.h 触发残留文件检查。
核对暂存头与原输入相同后仅移除此暂存副本再构建。后续 HID 编译统一
暂存头文件，手势仅由显式开关启用。八文件构建改为只接受第四版插件，
第三版验证按预期失败。维护版不挂载插件。

### 真我 GT7 天玑 9400+ 参考范围

对照 [6ddd719 的源码](https://github.com/songyingqi12321/mtk-dimensity-ios-xnu/tree/6ddd719779eae66210d6b30e01802710fe269f31)。
真我为 MT6991/G925，本机为 MT6989/G720。两者都用联发科平台，
硬件常量与二进制接口需要分别验证。仓库的
[许可说明](https://github.com/songyingqi12321/mtk-dimensity-ios-xnu/blob/6ddd719/LICENSE)
区分原始工具、XNU 派生文件及各上游组件。此次对照没有复制上游代码。

| 真我模块 | K70U 可借鉴的部分 | 需要单独验证的部分 |
| --- | --- | --- |
| BoardMali.cpp 与 mt6991-gt7-klimt.patch | 客户内存快照、检测偏移与行距、逐行拷贝、导入端读取新参数 | G720 v12 核心范围、CSF 队列、缓存方向、IOSurface 生命周期 |
| userland/scripts/build_mali_* | 编译单元、导出类与依赖检查 | 编译目标、系统存根、SDK 和签名身份。added/components/metal 下只有五个辅助文件 |
| usb_mtk.c | 复合设备、端点、断连处理 | MTU3 寄存器、PHY 与供电。保留现有 USB SSH 与 ACM |
| ufs.c、ufshc.c 与 loader | UPIU 状态和重试对照 | 本机已用独立第 94 分区。保留 GPT、专用 APFS 卷及已验证的 LUN，不套用 F2FS 文件固定方案 |
| mt6991-gt7-xnu.patch | ramfs_getxattr、ramfs_listxattr 的分配失败处理值得分开检查 | 对应 XNU 版本、锁、返回码与本机是否实际触发。凭据相关服务单独审查 |
| cpufreq_mtk、lvts_mtk、mtk_i2c、mtk_pmif | 初始化顺序和诊断方法 | 控制器、通道、校准值、时钟和电压 |
| gt7_xnu_display.c、klimt_panel.c 及外设 | 用实际几何与行距验证画面 | GT7 为 1280×2800，本机为 1220×2712。保留本机屏幕、触控和内存映射 |

真我的 [BoardMali.cpp](https://github.com/songyingqi12321/mtk-dimensity-ios-xnu/blob/6ddd719/patches/xnu-12377/added/iokit/Kernel/BoardMali.cpp#L1244-L1278)
处理 58×58、60×60 等客户提供的单平面图标。其
[已知问题](https://github.com/songyingqi12321/mtk-dimensity-ios-xnu/blob/6ddd719/docs/KNOWN_ISSUES.md#L34)
仍保留部分设置图标缺失。K70U 的 0010 复现的是局部替换前未刷新旧内容。
还需要在同机复测合成结果，不能用上游移植说明代替实机证据。

将上面两个尺寸加入真实替换与 shadow 方法的主机回归。紧密排列的
232、240 字节行和预填充到 256 字节的 60×60 行，均检查显存与
客户内存边界、写回和缓存失败处理。Zig 0.14.1 的 v12 24B156
和两个对照配置通过。测试没有覆盖真机图标生产者及用户态框架。

### F46fe 回退与 F46ff 切换插件

F46fe 从 B 启动到确认 Android A 共 619 秒。桌面、root、ADB、
Enforcing、主备 GPT、映射及 B 回读通过，XID 10747，两套 LS
各 52 个目标路径。关机前后的 VMERR 应区分统计。F46fc、fd、fe
的首个 VMERR 在各自 AUTORET 后约 4.7 秒，均为 type 4、prot 5、
error 10。是虚拟页故障信息，不能据此推断 LBA 错误。K70ROOT
已平衡，最终 VFS 返回且缓冲空闲，未记录 panic。

F46ff 使用 4a873541ba12e8f922bb07e4fff876e06b5124ce 的七文件模式，
保留 0074 和限时返回，关闭 Metal 发布与测试手势。严格预链接通过，
0 缺失 0 存根，214 + 50 分支。解压检查四个身份及 MTLPLUG 缺席。
F46ff.offline.bin 50814976 字节，SHA-256
`ba4f3988cd6d051d2652393d99d1bba6cf9856adb81deb26e92dc451f8f7bff4`。
K70U-F46ff/boot.lab.bin 67108864 字节，SHA-256
`35244f3377c3925d92554bf26af82191411e8abf2bbd3886bb536727d4d6af62`。
核对设备、主备 GPT、映射、AVB、旧版、写入扇区后只写 boot_b，
64 MiB 回读一致。B 试启 5 次剩余，ring=0、armed=5、VST=2。

固定主机密钥的手机 USB SSH 确认插件路径未挂载且系统视图中没有
同名程序。第三版主程序和两个配套元数据均逐字节匹配。设备端没有
mv、chmod、stat，原位更换停用的主程序，非原子操作。75 秒内完成旧版
验证与新版传输，完整回读 8348544 字节匹配第四版。旧版 B 的插件身份
与当前数据不匹配，恢复第三版时先在关闭 Metal 发布的环境中还原匹配程序。

物理触摸后采得首页，CPU 合成，GPU 提交为零。第 939 帧对照
F46en 首页，按 610×1356 预览各取 14 个桌面图标和 4 个 Dock 图标
中心 62×62 的 RGB，除时钟外其他 17 处平均绝对误差四舍五入到一位小数
均为 0.0。F46ey 第 300 帧同一组位置中 9 处全黑。F46ff 实际布局与
F46fe 锁屏时的 IconState 逐字节相同，DesiredIconState 仅 metadata
不同。更换后常驻检查覆盖 103775 毫秒、72 轮，UI 时钟推进 100 秒，
帧号增加 1039，未见应用异常。

### F46ff 自动回 A 与 F46fg 第四版实测

F46ff 从启动 B 至 Android A 桌面共 617 秒，ADB、root、CE、Enforcing、
原分区边界及主备 GPT 均通过。APFS v3 XID 10989，两库均 52 个目标。
关机阶段另见 3 条 VMERR，根引用平衡、VFS 返回、缓冲空闲，无 panic。

F46fg 使用 2fbc1e8e0eeb459ba7cfeceee7acd06f0fec736d
（构建源 b8a4188ea8d7e52e1910121c84d3ec5a05ad931a，随后只改记录），
固件 23052cf。预链接 214 + 50 分支、缺失和存根均 0。解包核对
8 文件、6 个身份与第四版匹配。F46fg.offline.bin 50823168 字节，
SHA-256 `66a9d74eb802e61967c9f06914f61f865d681f782ee255e7e8a3059b6739a500`。
K70U-F46fg/boot.lab.bin 67108864 字节，SHA-256
`bc9b224707e37b229b9f8e7e51284ad714eaee8cd04d4079b77cb53ddd28881d`。
核实设备、A、GPT 双表、原 B、AVB 和扇区，仅写 boot_b
（sdc70 的整盘 LBA 445696 至 462079，4 KiB），完整回读一致。
试启 B 余 5 次，armed=5、ring=0、VST=2。首次 TUR 一次 29/02 后 ready。

采集进程中断，首段至 105 秒，第二段始于约 218 秒。重连已有物理触控，
不能据此验收自动手势。第二段单独运行 check_resident.py，UI 时钟
推进 100 秒，75 轮。check_metal_live.py --require-guard 通过，
150524 毫秒内帧号增加 1309，第 1377 帧累计提交完成 1375/1375，
大包 102，最大 31384 字节，最长 17942 微秒，fatal 和 fault 都为 0。
第 79 帧至第 92 帧之间 guarded 和 passed 从 0 同步增至 2，
最后一次 8192 字节命令分配 16384 字节环。首次覆盖旧故障边界。
本次覆盖的时间内无提交失败，不能外推为长期稳定。

USB SSH 回读只读挂载的第四版 8348544 字节完全相同。系统目录
52/52，在线 LS 确认 52/52，应用占位 0。IconState 两页 43 项，
其中 41 个目标，与 F46ff 逐字节一致。DesiredIconState 45 项。
图标绘制仍失败。第 189 和 260 帧的 14 个首页图标中心 62×62 中，
第 1、2、3、4、5、7、9、10、13、14 格全黑。两帧之间仅有
7671 个不同的预览像素，全部落在电话图标及其上方
x=42..144、y=1200..1314。第 189 帧绿色向上斜拉，第 260 帧正常。

为避免去重盲区，仅取落在去重范围内的 x=0..151、y=1200..1245。
在第 189 至 1211 帧的 90 条采样中，49 条奇数帧逐字节匹配第 189 帧，
41 条偶数帧匹配第 260 帧。随后的 14 条采样底图有变，独立归类。
帧号奇偶只是相关性，需在显示提交时比较受持有的 IOSurface 与
换算后的像素，区分上游合成、扫描输出缓存及 USB 采集。

AUTORET 于 447824 毫秒请求返回，B 至 Android A 桌面 618 秒。
ADB、root、Enforcing、主备 GPT、映射、B 镜像均通过。APFS v3
检查点 11204，余 256282 MiB，两套 LS 各 52/52。保留日志中
MTLPLUG 与 MTLMNT 各一次，K70ROOT 平衡、VFS 返回、缓冲空闲，
UFSERR、VRERR、BIOERR、NOSPACE、panic 均 0。关机阶段 452549
毫秒处 VMERR 一次，type 4、prot 5、error 10，另行跟踪。
诊断库可解析的相关轻量报告为 18 + 15 + 62，匹配到的
Preferences 同偏移陷阱仍为 2 份，未证实这轮重现。

### 定时手势版的源画面检查

在提交已成功且历史有效时，按第 32 至 4095 帧中除以 16 余 0 或 1 的
相邻帧取样。MSCAN 的第一项为帧号，第二项低 14 位对应首页 14 格，
每格取中心及周围 9 点，有任意 RGB565 非黑即置位。位 14 为电话
图标上方 16 点中至少 12 点满足绿色判别。位 15 为有源 RGB 与
缓存 RGB 不同，位 16 为有源像素与预览 RGB565 不同，位 17 为未取到
同一帧预览，位 18 为 RGhA。位 19 至 30 是仍被 IOKit 持有的映射
在最近三项内的临时编号，0 表示未知。映射被淘汰后不能跨期认同。
不回读显示寄存器或面板，不记录像素和地址，不阻塞预览。

Zig 0.14.1 主机合成样例通过。以 F46ff 第 939 帧和 F46fg 第 189、
260 帧验证坐标，分别检出 14、4、4 格有色，绿色命中 0、16、0 点。
仅在首页可解释图标，其他页面只能比对同帧像素。

### 0011 非对齐缓冲区纹理视图的局部替换与读回

真我 GT7 的 58×58、60×60 图标尺寸又暴露一条不同的路径。
在 7445c697949f8f70f412f2cf872188f00cb7413c 和补丁 0001 至 0010 上，
从真实运行时代码提取 get_bytes_ex 与 replace_region_ex。创建视图
时已同步一次，CPU 随后更新缓冲区。58×58、偏移 3、行距 232、影子
行距 256 时，单独先读会在 out==want 失败。单独先替换 (7,11)
的 5×3 矩形会在 host==expected 失败，矩形外的 CPU 改动被冲掉。

0010 的刷新条件只匹配 shadow_host_ptr_。通过 Metal 缓冲区创建
非对齐纹理时，运行时以 backing_buf_ 提供原始内容。0011 在 v12
24B156 上为该路径读回及局部替换前补齐刷新，失败则拒绝继续。
完整覆盖、已对齐的直接映射和 GPU 旋转路径未改。
Zig 0.14.1 主机测试覆盖偏移 3、行距 232、240、256，检查输出、
两侧填充及失败返回。v12 24B156 和两个对照配置都通过。独立暂存
11 补丁与 34 个编译单元的源检查通过。模拟设备无法证明桌面走这条
路径，F46fg 和 F46fh 仍使用只到 0010 的第四版插件。

### F46fh 锁屏手势实测

构建代码 eca57adf786f89b45f15c10961d792dec07137a9，
9f6dda2a225571f5f6942ba309298fe0017c1a6f 只补记录。
F46fh.offline.bin 50819072 字节，SHA-256
`077d4e4f25c1fe1fa83d68a8c2c16ac700cc69d8faf70e2c845b11b4088bc598`。
K70U-F46fh/boot.lab.bin 67108864 字节，SHA-256
`5d39d7cdd91d471d85aa8ee118109222512faa825b18940fd06c989d114f9ed3`。
0 缺失、0 存根、214+50 分支，解包 23052cf、7744 MiB、8 核、
12 GiB、6 个外置身份及 v4 对应。核实唯一设备、原 B、GPT 双表、
扇区范围、映射、AVB 后仅写 boot_b，整分区回读一致。
B 余 5 次、armed=5、ring=0、VST=2、8/0/197。

按设备时钟，窗口开始 87771 毫秒，首个 MCOMMIT 198166 毫秒。
203257 毫秒出现第 6 帧明亮锁屏，时钟和底部指示条分别命中 642、
49 个采样点。204902 至 205207 毫秒，HID 成功接受首个固定手势。
本次开始时间为首帧后 6736 毫秒，接近 F46ew 物理触控的 6823 毫秒。
无物理触控。224813、239818 毫秒两次桌面检查均未通过，没有翻页。
check_lab_swipe.py 按预期拒绝。提前发送一次上滑仍未让锁屏刷新，
需区分 HID 投递、系统接收及首个手势是否被消费。

首段 check_resident.py 覆盖 104415 毫秒 141 轮，常驻区间轮询
10662 次、帧增量 0。末次 SSH 前后分别看计数，均为 6 帧、7/7 提交，
最大 13464 字节、最长 12421 微秒，未触及命令环边界。没有达到
MSCAN 的起始帧 32，不作缓冲区归因。USB SSH 在线核实 52/52、
0 占位、系统目录 52 个、IconState 43 项，与 F46fg 逐字节一致。
AUTORET 于 447847 毫秒启动，452660 毫秒 USB 样本见 3 次 VMERR。
最后状态样本在 473539 毫秒，关闭期间 WinError 121，未跨断线拼接。
11 份首启日志均为一次 TUR UA 29/02 后就绪，无 UFSERR、VRERR、
BIOERR、NOSPACE。既往 LBA 1 记录不足以反推具体 ASC/ASCQ。

625 秒自动返回 Android A。前台启动器、ADB、root、Enforcing、
GPT、映射及 B 回读均通过。APFS v3 XID 11480，余 256142 MiB，
双库各 52 个目标，Preferences 仍为 2 份。保留日志有 3 条关机
VMERR，均为 type 4、prot 5、error 10，首条在 AUTORET 后
4706 毫秒，K70ROOT 平衡、VFS 返回、缓冲空闲、未见 panic。

### NativeMaliMetalV2 第五版合编

使用 9e0557677c342c8242d37f4306b6e8b8a9c9e26a 的补丁 0001 至
0011 和外置 iPhoneOS27.2.sdk，在指定构建机合编 34 个单元。
NativeMaliMetalV2-v5 未签名主程序 8277880 字节，SHA-256
`cb94c26c2fa40c6f2d30d9f47c9d56f2b8dfd2faa29bac4febc86fe0887e4c54`。
本地无附加权限签名后 8348544 字节，SHA-256
`2ed65b6eff647eaa02e3baaef8b22d986342d2f93df599ce0e93d77fe4858151`，
CDHash20 `d9f41db3e8c7ee95978f35360e9a21c56f1b63c2`。
逐页验证 2021 个代码页及 3 个特殊槽。两份签名配套元数据与第四版
逐字节一致，主程序身份不同。临时目录已删除。手机和现行八文件配置
仍为第四版，不能直接在使用中的挂载点覆盖主程序。

### 第五版插件身份和锁屏输入对照

新八文件配置固定第五版主程序及 CDHash20。第四版输入被拒绝，
不改七文件配置。沿用锁屏时机与原来一次上滑、两次翻页的限制，
测试坐标经本机 FT3683 矩阵边缘校正。首个纵向手势以较短的位移
离开底部，仍为 34 次移动，原始两端和抬起路径不变。物理触控、
取消条件及日常版不变。MSCAN 额外覆盖前 8 帧，锁屏上的图标位
无桌面含义。主机 C++ 覆盖最初 3 次报告 Y=32767、第 5 次移动
离开边缘、最终位置与两次水平手势。Python 4 项时序测试通过。
该轮同时改变插件版本和初始手势，不能仅凭解锁成功判断改动的因果关系。

### 同帧采样的离线核对

用 `python -B scripts/entry/check_lab_scan.py ACM` 检查单次启动。
输出取样数、格式、连续帧对数和同帧预览命中数。若历史或同帧预览
和受持有的源像素有差异，检查失败。仅在已从画面确认首页区间后，
才可增加 `--home FIRST LAST`，按临时映射号、奇偶、14 格有色掩码和
绿色判别汇总。无同帧预览的事件不计入该分组。序号回退、保留位、
不合法时序或完全没有可对照片段时拒绝作结。主机六项时序及采样测试
通过。此检查没有读取面板，也不能仅凭掩码判断用户界面是否正确。

### F46ff 七文件窗口完成第五版离线替换

复用 4a873541ba12e8f922bb07e4fff876e06b5124ce 的 K70U-F46ff/boot.lab.bin，
SHA-256 `35244f3377c3925d92554bf26af82191411e8abf2bbd3886bb536727d4d6af62`。
核对 Android A、唯一设备、GPT 主备与目标边界、AVB 和 XID 11480 后，
只写 boot_b，回读相符。此次七文件窗口使用 CPU 合成，未启用插件挂载
和 GPU 提交。VST2 剩 5 次，armed=5、ring=0。按固定主机密钥连接
mobile，先核对扩展视图没有插件，并逐字节确认旧版主程序、Info 和签名资源。
设备缺少 mv、chmod、stat。仅在插件未加载时原位更新主程序，全量回读
8348544 字节与第五版签名结果相符，耗时约 45 秒。操作没有原子替换保证，
不可照搬到正在使用的文件。后续优先给不同版本分开存放，避免反复切换 CPU。

再次接入后有 29 次物理报告。首页 1001 帧与原 F46ff 首页的 18 个固定
中心块中，除动态时钟外 17 个逐字节一致。主机后段采集在约 319 秒中断，
不据此声称取得连续 USB 或 AUTORET 轨迹。615 秒后自动回到 Android A，
前台启动器、ADB、root、Enforcing、CE、GPT、映射及 B 回读通过。
APFS v3 检查点 140，XID 11702，可用 256006 MiB，双库各 52 项，
布局 41 个目标，Preferences 报告仍为 2 份。保留日志中 K70ROOT
平衡，VFS 返回，缓冲空闲，未见 panic、UFSERR、VRERR、BIOERR
或 NOSPACE。WINDOW 后记录 VMERR 3 次。

### F46fi 第五版 GPU 首轮

设备源码 3cd3cecc768ecbb44c401f773052f00ac1b6807b，Silicium-Rothko
23052cf。F46fi.offline.bin 50819072 字节，SHA-256
`e391803ed2482e93cc4aa5968d3761fe34c77f5acaa40f5dbcfcc5dc0ed64c70`。
K70U-F46fi/boot.lab.bin 67108864 字节，SHA-256
`df499b38d5c1b5b087eb1a965b965accafeb519eddef7efffce02095691c65a8`。
7744 MiB 窗口、8 核、12 GiB ADT。严格预链接 214+50，未命中和
桩均为 0。核对最终卷、八文件入口、六个身份、外置第五版、AVB、
Android A、唯一设备、GPT 主备、XID 11702 和目标边界。只写入
boot_b，4 KiB LBA 445696 至 462079，整分区回读一致。

WINDOW 88099 毫秒，VST2 stage=8，目录 197，error=0，tries=5，
ring=2、armed=0、wdt_ready=1、timed=1。按专用卷无保留日志模式
检查，UI 采样前进 100 秒，连续 93 秒触摸轮询均值 8.859 毫秒。
G720 作业 8/8，7 个大作业，无 guarded 作业，最长 11807 微秒，
fatal、fault、失败均为 0。锁屏实际出现 7 帧。上滑于 210136 至
210443 毫秒完成，帧号和作业数没有继续增加。225140 和 240145
毫秒翻页分别因场景不符跳过，三手势验收失败。物理报告为 0。

MSCAN 1 至 7 全为 RGhA，映射号 1 和 2 交替。1、2、4、5、7 帧
的源和历史在 142 个固定点中至少一处 RGB888 有差异，1、2、7 帧
的源和同帧预览 RGB565 也有差异。3、6 帧均通过。源取样发生在
拷贝和提交之后，预览来自历史，两项检查共用较晚读取的源，无法
区分并发写入、缓存可见性和转换差异。下一步分别比对拷贝前后、
历史和预览。本次没有首页画面，不能判定 0011 是否修复缺图。

SSH 核对只读插件视图、两份元数据及主程序 8348544 字节全量回读
均与第五版相符。移动端命令环境未发现 mv、chmod、stat、mkdir、
install、cp、ditto。应用视图只读且可浏览，52 个目标均有目录，
LS 52/52，无占位符。IconState 两页共 43 项，其中 41 个目标。
其余仍是 7 个海报提供者、Bridge、Camera、News 和 TVRemote。
前两个硬件能力为 0，News restricted=1。DesiredIconState 有 43
个目标。布局结果不能替代图标像素检查。

AUTORET 在 448171 毫秒启动，最后状态样本 476159 毫秒，随后
WinError 121，断线前 APPFAULT、APPTRAP、UFSERR、VRERR、
BIOERR、NOSPACE 均为 0，关机阶段 VMERR 3 次。13 轮首段样本
均为一次 TUR UA 29/02 后 ready，不能反推历史 LBA 1 错误的 ASC。

627 秒后自动回到 Android A，前台启动器、ADB、root、Enforcing、
GPT、Android 映射和 B 回读正常。APFS v3 检查点 140，XID 11900，
可用 255870 MiB。两份 LS 库各 52 个目标，布局仍为 41 个。
Preferences 仍有 2 份报告，SpringBoard 和 backboardd 均为 0。
本轮无 pmsg，不据此判断 VFS 返回或 VMERR 的地址与原因。

### 0075 分开存放当前与待测 Metal 插件

八文件启动在同一专用 Data 卷准备两个目录 `mobile/nmm`、
`mobile/nmm-next`，各自带 NativeMaliMetalV2.bundle 和签名目录。
0075 在 SSH 服务挂载之后、用户进程使用前逐层检查目录、卷和属主。
MTLVIEW 记录目录号、错误和所选目录号。备用目录失败不会阻止有效的
当前目录使用，当前目录无效时不挂载，不自动改用其他版本。七文件
和六文件不创建也不选择插件。当前第五版仍固定为 nmm。

后续准备新版时，先从正在运行的 GPU 版本核实挂载源、活动文件身份、
备用树的目录类型和可写性。仅写未挂载且与活动文件无链接关系的备用树，
包括 Info.plist、_CodeSignature/CodeResources 和主程序。逐个核对
签名和完整读回，确认无误再在 package.py 中同时更新 METAL_VIEW、
主程序 SHA-256 和 CDHash。构建时将唯一的源目录写进内核，打包和
离线回读均检查路径与身份。没有运行时选择文件或挂载中的热覆盖。
回滚时保留旧树并使用与之匹配的已验证 boot_b。首次使用需要先启动
带 0075 的同版本 GPU 镜像。F46fi 本身没有备用目录。

主机重放 kern_exec.c 共 37 个相关补丁。对补丁应用后的八文件分支
用模拟的 vnode 和挂载函数编译运行 76 个场景，覆盖两个目录、无效
选择、六或七文件、父目录异常及每级目录查找失败、错卷、类型、
属主和创建失败。镜像四项、USB SSH 四项测试通过。原 F46fi 验证
了 nmm 兼容性。尚未在实机核对备用目录和跨版本启动。

### 定时 GPU 窗口拆分源与预览差异

沿用 MSCAN 原有字段。仅当启用定时滑动和差分显示测试时，在
rothkoPresent 前校验映射地址、长度和行距，按预计帧号读取相同
142 点。成功提交、映射还在持有且帧号相符时，比较拷贝前源、
BGRA 历史和提交后源的 RGB888，再独立比较历史和 USB 的 RGB565。

MSCMP 的低四位按顺序表示至少有一点是仅早读不同、仅历史不同、
仅晚读不同、三者全异。位 4 表示历史和预览不同，位 5、6 表示
早读或预览不可用。不导出颜色或地址。早读取样本身可能影响缓存，
单靠差异不能证明 GPU 调度、缓存或面板错误。
`check_lab_scan.py ACM --require-split` 拒绝缺失、错配和矛盾记录。
C++ 覆盖四种差异、缺样、越界和行距，Python 八个采样及手势测试
通过。F46fi 旧日志仍报 5/3，严格模式下拆分证据为 0/7。

### 为什么 Metal 构建仍然带 --cpu-compositor

`scripts/build-iphone-linux.py` 的 stage_mobile 在这个开关下引入
24B156 的 IOAcceleratorES 布局和 RothkoCPUDisplay。当前的
--lab-mali-csf 也依赖这个服务。--lab-mali-metal 通过同一服务向
backboardd 及探针发布 NativeMaliMetalV2，并连接真实的 G720 提交路径。
显示末端的 RGhA 到 BGRA、差分拷贝和 USB 缩略图仍由 CPU 处理。
判读时分别核对插件挂载与身份、GPU 作业计数和故障、最终帧像素。
这与临时启动七文件版替换旧插件是两个独立问题。已更新 --help，
沿用已有构建命令和所有启动条件。

### ACM 主机过滤修正

在 F46fj 首帧之前发现旧版监听只接收 MSCAN，漏掉新增的 MSCMP。
补充同样的三个十位数字字段限制。PowerShell 正反例和五项 Python
采样测试通过，包含从监听脚本中取实际表达式检查的回归用例。
F46fj 从约 66 秒重新打开该机唯一的调试串口，分段记录，不拼接。
后段覆盖 WINDOW 87946 毫秒，后续采样以这一段为准。

### F46fj 第五版直接启动与备用目录

设备源码 40dde26db67d88e2e96f0239de279d0d75e7e058，固件 23052cf。
F46fj.offline.bin 50819072 字节，SHA-256
`76905c8d12ff3e71f01c0c389f9918f661522be4a89f3365749be170c68714d1`。
K70U-F46fj/boot.lab.bin 67108864 字节，SHA-256
`1a82c721c7be4f9da3d99822f57850d417fc375b399ab7ada2b4193ccc7a6825`。
八核、7744 MiB 窗口、12 GiB ADT，264 分支无缺失无桩。核对最终卷、
六个身份、第五版、AVB、设备、GPT 主备、Android A 和 XID 11900，
仅更新 boot_b，4 KiB LBA 445696 至 462079，整分区回读一致。
两次 B 启动都用第五版 GPU，中间未启动七文件镜像。

VST2 stage=8，目录 197，tries=5、ring=0、armed=5，限时返回已启用。
MTLVIEW 中目录 0、1 均返回 0，选择 0，MTLMNT 5/0/0，MTLPLUG 成功。
USB 连续 105168 毫秒内 UI 采样推进 100 秒，期间无应用异常。
6 个 G720 作业均完成，5 个大作业，最长 11805 微秒，无 guarded、
fatal 或 fault。实际画面为锁屏。204983 至 205286 毫秒投递上滑，
没有后续帧。224988 和 239993 毫秒均因场景跳过。实测物理输入 0。
LS 52/52，IconState 与 F46fi 相同。未获得首页像素。

重接后段 ACM 覆盖 WINDOW 和 1 至 5 帧。源与历史、源与预览均在
1、2、5 帧不同。MSCMP 0/5，无法归因。Mtu3Log::event 在发送端忙时
直接返回，liveEvent 不等待，连续发送第二包没有交付保证。该现象与
此路径相符。AUTORET 448025 毫秒，453005 毫秒样本见 1 个 VMERR，
最后状态 465682 毫秒。保留日志为单次启动，K70ROOT 平衡，
VFS 返回、K70BUF 空闲，无 panic。USB 与保留日志中 UFSERR、VRERR、
BIOERR、NOSPACE 均为 0。14 轮观察均为一次 TUR UA 29/02 后就绪。

自动返回后在 Android A 再核对前台启动器、ADB、root、Enforcing、
CE、GPT、映射和 B 哈希。APFS v3 检查点 140，XID 12179，可用
255731 MiB。两份 LS 库各 52 个目标，布局 41 项，Preferences 报告
2 份。原 SSH 验证进程的标准输出未保存，改用 A 侧只读 APFS 证据。
两棵插件目录逐级均为 501/501、0755。活动三文件链接数各为 1，
主程序 8348544 字节、Info 620 字节、签名资源 1798 字节与签名第五版
逐字节相同。备用树只有空目录。尚待验证实际传输和切换新版插件。

### 把同一帧的差异合入一个 ACM 包

MSCAN 的第一个字段以位 19 标识合包，位 12 至 18 携带原 MSCMP 的
七位差异，低 12 位为原始帧号。第二字段保留格式、映射和旧比较结果。
未增加等待、重试或通用 USB 命令。离线工具保留旧版解析，拒绝混用、
重复或矛盾数据。主机 C++ 穷举所有到期帧号和 128 种字段组合。
另用真实采样读取函数、copyLayers 和 Ecm::sample 对照两种格式各 8 帧
稳定源，两份输出和预览匹配。该项不能证明实机源在拷贝期间保持不变。

### 限时锁屏短上滑对照

F46ff 转存窗口有两次物理按下，约 224604 和 227543 毫秒，第二次之前
已有帧进展，不能推断必须两次才有效。F46fh 至 F46fj 各一次自动报告
都没有触发后续画面。为区分首次投递效果，限时测试在 WINDOW 后
132 秒仅允许一次较短的纵向手势，编号 4。条件为首个上滑已完成，
两次预览帧号和最新已提交帧号都相同，场景仍有大钟和白色底条且没有
Dock，UI 角色及原有状态检查通过。物理触摸仍会停止测试。
原有翻页时刻和常驻版不变。离线检查对首次上滑无进展、第二次开始前
帧号、后续各步的帧与作业增量分别验证。每步的样本必须在下次手势前。
主机 C++ 验证取消、保持请求只执行一次和正常翻页，Python 11 项通过。

### F46fk 合包测量与 v6 备用树

F46fj 的保留日志按顺序复查，第 1、2、5 帧的 MQUEUE 与 MDIRTY 之间
均有 MENTRY、MPOST、MRUN、MRETURN，第 3、4 帧没有。前者也是像素
不一致的三帧。作业与帧没有共同 ID，不能据此认定是同一块正在写的表面。
XID 12179 另查 52 个程序内容匹配。IconServices 历史报告统计 267 份候选，
跳过 1 份，97 份占位路径记录中 SpringBoard 20、Preferences 15、其他 62。
同一位置的 trap 仍有两份。这是累计记录，不能算作当次崩溃。

F46fk 源码 e8566acca3079fb1b6d2c7f40cd948a384f61688，固件 23052cf。
F46fk.offline.bin 50819072 字节，SHA-256
`ec9b9cb81a574dc3e641c4b3005789cd25c3c3d044933f7b0f3f3228c1ca04e5`。
K70U-F46fk/boot.lab.bin 67108864 字节，SHA-256
`f65b871ca73e2bfbb289cc9d03a8d779acab2c5715ee8bdc21d2c30e2d75310b`。
264 分支无缺失无桩。核对 7744 MiB 窗口、12 GiB ADT、八核、六个身份、
第五版插件、AVB、设备、Android A、GPT、XID 12179 后，仅写 boot_b
的 4 KiB LBA 445696 至 462079，全分区回读一致。

第五版在 B 上实测 8 个 G720 作业全部完成，7 个大作业，最长 12842 微秒，
无 guarded 或 CSF 故障。单包 MSCAN 捕获 1 至 6 帧，7 未捕获。
映射 1、2 交替，格式 RGhA。第 1、2、4、5 帧有 late_only，
第 1、2、4 帧的预览与晚读也有差异。六帧的 early_only、history_only、
all_different、preview_history 均为 0。检查器正确报错。早读与历史一致、
晚读发生变化，优先检查显示取帧与生产者同步。预览为降采样，不能验证面板。

205211 和 220211 毫秒开始两次上滑，之后仍为锁屏第 7 帧。两次横滑均跳过。
ACM 记录 WINDOW 88169 毫秒，两次横滑没有完成，手势验收未通过。SSH 传输占用同一 USB 接口，
中断了连续采样，未满足 90 秒连续观察。LS 52/52 无占位，IconState
仍为目标 41 项加电话和设置。未采到首页。活动 nmm 为只读联合挂载，
SSH 验证其三个文件等于 v5。备用 nmm-next 未挂载，逐级核对真实路径、
可写、无符号链接和文件缺席，使用禁止覆盖的重定向创建。主程序传输和
回读比预留时间长，写完主程序后停在时间检查。第二次先复核主程序，
只补两个缺席的元数据文件。最后两棵树逐字节匹配，各自为 v5、v6。

### 0012 和第六版插件

检查 NativeMaliMetal 源码 7445c697949f8f70f412f2cf872188f00cb7413c。
显示尺寸判断已有 1220 × 2712，nm_format_is_display_scanout 排除了
RGBA16Float，普通提交路径可在提交 GPU 前发 scheduled 通知。未接入
RCH9 的硬件接口。0012 仅对 24B156、PAN_ARCH 12、backboardd 全屏
RGBA16Float IOSurface 写入延后 scheduled 通知，由 finish_with_status
在完成或错误回调之前触发。覆盖计算、渲染、影子写回、颜色与 resolve
目标，两种方向均可。有事件等待时保留原路径，避免等待依赖回调。
waitUntilScheduled 可能变长。此改动不约束不相关生产者或使用其他信号的读者。

test_display_schedule.py 提取实际条件和通知代码，C++20 三种配置通过。
使用外部 SDK 编译 34 个单元，arm64e 链接成功，远端临时目录已删。
签名文件 8348544 字节，SHA-256
`10a73374f928339f9703a9d656a612295481f48c76e5524e8cf7d69278d8e1fa`，
CDHash `167000ee984c40acc986376ee567bb3bfc5555bb`。
核验 2021 个代码页、3 个特殊槽和无额外权限。打包只选 nmm-next 与 v6，
实测接受 v6、拒绝 v5，test_window_image.py 四项通过。F46fk 仍执行 v5。
后续 B 镜像需核实新挂载、作业完成和单包差异。

### F46fk 自动返回和持久化

VST2 stage=8，197 个目录，tries=5、ring=0、armed=5。WINDOW 88169，
AUTORET 448248 毫秒，最后一次采样 466496 毫秒。保留日志中第 1 帧的
MQUEUE 到 MDIRTY 间有 MENTRY，第 2、4、5 帧另有 MPOST、MRUN、
MRETURN。第 3、6、7 帧均无上述重叠。退出时 VMERR 一次，
452929213 微秒，PID 113，error=10。K70ROOT 平衡、K70VFS 返回、
K70BUF 空闲，无 panic。15 份 USB 启动记录均为 TUR 一次 UA 29/02
后就绪，UFSERR、VRERR、BIOERR、NOSPACE 全零，不能反推历史
LBA 1 故障的 ASC/ASCQ。

A 自动启动，启动器在前台，ADB、root、Enforcing、CE、GPT 主备、
Android 映射和 B 回读正常。APFS v3 检查点 140，XID 12393，可用
255593.55 MiB。两套插件的主程序、Info.plist、CodeResources
皆为普通文件、501、0644、链接数 1，分别与两套签名文件完全一致。

### 独立 RGhA 转换着色器的主机验证

新增 rgha.ll 和 RothkoRgha.hpp，四个独立缓冲区，1220 × 2712，
8 × 4 工作组，153 × 678 组。使用半精度原始位模式索引一次构建的
256 KiB 颜色及透明度表。输入行距 9760、9792、9984，输出行距
4880 或 4992。test_rgha.py 在 LLVM 14 组装后把相同函数体编译为
主机目标，和真实 convertRghaRow 逐字节对照。三个整帧共 9925920
像素，四个通道各覆盖 65536 种编码。行尾、额外工作组、源不变、
地址溢出、对齐、短缓冲和虚拟地址重叠检查通过。未对面板地址分配
GPU 访问权限。后续需验证 Panfrost 编译、CSF 独立缓冲和完成同步。
该着色器未打入 F46fl，后者的末端转换仍由 CPU 执行。

### F46fl 第六版实机验证与两块画面的差异

源码 950bbd1661407403ccf6250562b772d0a5fb3d81，固件 23052cf。
F46fl.offline.bin 50819072 字节，SHA-256
`ba7d7335249298813425301d4e14ac9942a87e8e99f5babc2edc5a21c5142245`。
K70U-F46fl/boot.lab.bin 67108864 字节，SHA-256
`5837add9640f1a044a9bd61bb675a9d7d2e2251beac1ae837a96aac1801e7570`。
264 分支无缺失无桩，7744 MiB 窗口、八核、12 GiB ADT。核对六个身份、
nmm-next、v6、AVB、目标设备、GPT 主备和 XID 12393，写 boot_b
的 4 KiB LBA 445696 至 462079，整分区回读一致。无 CPU 过渡启动。
两次构建的私有输入和含临时载荷的输出均已清除，三台实例均查得停机。

B 侧 VST=2、stage=8、error=0、197 个目录，tries=5、ring=2、
armed=0、timed=1。WINDOW 87657 毫秒。实测 217 条物理 HID 报告，
194397 毫秒取消自动动作，固定手势验收未通过。USB 连续 104531 毫秒，
UI 采样推进 100 秒。94.261 秒观察段内无新物理报告，帧号增加 483。
372884 毫秒帧号 652，653 个 GPU 作业成功。经 USB SSH 读回
nmm-next 只读联合挂载中三个文件，与签名第六版逐字节匹配。
LS 52/52，未标占位，News 仍受限，两个能力值仍为零。
布局 41 加电话和设置。未见新的设置断点或请求尺寸。

**同帧和相邻帧分开判读。** 以下命令只用于已用预览确认的主屏区间。

~~~sh
python -B scripts/entry/check_lab_scan.py "$ACM" --map-pairs --home 176 417
python -B scripts/entry/check_lab_scan.py "$ACM" --map-pairs --home 432 721
python -B scripts/entry/check_lab_scan.py "$ACM" --map-pairs --home 736 1025
~~~

共 129 份 RGhA 采样，早读、历史、晚读和预览比较均为零差异，
没有缺字段。F46fk 为六份中四份晚读变化。两轮输入不同，未测得
0012 命中次数，尚不能认定所有场景已同步。新增 --map-pairs 仅统计
区间内连续的偶数帧和下一奇数帧，要求完整分时采样、预览可用、
同种像素格式和不同的已知识别号。八项主机回归通过。

| 主屏帧范围 | 偶数帧映射 2 | 奇数帧映射 1 | 完整对数 |
| --- | --- | --- | --- |
| 176–417 | 0x00a0 | 0x00a0 | 13 |
| 432–721 | 0x00a0 | 0x00e3 | 16 |
| 736–1025 | 0x00a2 | 0x00aa | 19 |

每位仅代表主屏位置九点中有非黑像素。第 49 帧有灰色方块，掩码
0x3fff。第 177 帧的 14 处文字中心 62 × 12 区域与第 49 帧全部相同，
12 处图标中心 62 × 62 区域全黑，余下为 FaceTime 和时钟。Dock 仍有
四个图标。第 529 帧出现跨越多格的黄色三角形，附近偶数帧没有。
第 1025 帧时钟附近仍有斜线。掩码增加不能证明图标恢复。直接显示器
读回仍不可用。下一步在 GPU 写入端区分颜色附件内容保留、局部更新
与几何绘制，针对图标输入分别核实纹理和图像工厂返回值。

447729 毫秒 AUTORET。466419 毫秒最后状态为 1036 帧，1036 个
G720 作业全部完成，115 个大作业，最长 21597 微秒，guarded 1/1，
无 fatal、fault、extended、recovered。退出阶段 453004 毫秒首次见
VMERR=3，未见 appfault 或 apptrap。USB 随重启断开。UFSERR、
VRERR、BIOERR、NOSPACE 全零。至此连续收集的 16 份 TUR 记录均为
一次 UA 29/02 后就绪。ring=2 不要求保留当次 pmsg。

### F46fl 自动回 A 后只读复核

ADB 自动恢复，Android A 前台为启动器，root、SELinux Enforcing 和 CE
正常。原有 GPT 主备、Android 映射及 boot_b 全分区内容均通过比对。
v3 检查点 140，XID 12617，剩余 255451.67 MiB。此轮没有保留 pmsg。
两份 LS 缓存均有 52 个目标路径，布局仍为 41 个目标。对全部 52 个
应用重新检查元数据和可执行文件长度、摘要，结果一致。

卷上历史诊断共 271 份候选，跳过 1 份。占位图生成失败累计 98 份，
SpringBoard 21、Preferences 15、其他 62。相对 XID 12179 多一份
SpringBoard 记录。设置断点仍为两份，关联到的三组进程及相对时间未变。
计数跨度包含两次启动，不能直接归于某一轮。九组主机测试共 53 项通过。

## F46fm · G720 全帧 RGhA 离屏计算准备

用 LLVM 14 生成的 `rgha.bc` 输入 NativeMaliMetal v12 的 AIR 入口，经过 NIR、Panfrost、CSF v13 生成 G720 指令。编译目标为 12 核，代码 384 字节，32 个工作寄存器，TLS 和 WLS 均为 0。四个缓冲区中只有 BGRA 输出可写。每组 8×4，派发 153×678 组。主机程序 `test_rgha_csf.cpp` 对 9760→4880、9984→4880、9792→4992 三组行距均得到 176 字节命令流，含描述符共 920 字节。拒绝与命令区、代码区重叠或查找表过短的绑定。

以两个参数运行 `test_rgha_csf rgha.bc RothkoRgha.inc`，第二个参数指定仓库外的新文件。把它和重新生成的 `RothkoTriangle.inc` 交给 `build_compute_probe.py --rgha ... --triangle ...`。旧三角形生成物按 4096 字节命令环定位，已按当前 65536 字节重新生成。arm64e iOS 27.2 探针未签名 191360 字节，依赖检查通过。无附加权限的本地签名版本 198528 字节，SHA-256 `a1348751fff4651b18a984f365c961ad03ed82d4681f0dc5a7c21712a56ec508`。仅替换 SSH 包第七个文件，重新验签，其余七项解包逐字节相同。

`rothko-mali-smoke --metal-rgha` 通过 IOAcceleratorES 单独分配代码和 41 MiB 数据区，地址与长度不符时拒绝提交。等待围栏后按面板参考函数逐像素比较，检查源行及目标行尾和前后保护区。这里的输入是合成测试图。桌面保持 v6，面板仍由原显示驱动转换，设备结果待测。

## F46fm 实机失败及 F46fn 地址修正

F46fm 来自 `cd135e680034c3a6e4de16b5065d689d781cab9b`，离线镜像 `05e93bc5150f0b09dbd7b397f1ba356f526140951bd46777cbc813a13efab693`，`K70U-F46fm/boot.lab.bin` 为 `9426ce405c867f107ce70806f51868a688fe42c95b893692309cc8b4dea9a967`。核对 Android A、双份 GPT 及专用卷检查点后，仅写入并回读整个 64 MiB boot_b。

147458 毫秒，0 帧、0 作业时启动测试。IOAcceleratorES 打开、分配和上传完成，176 字节命令进入内核，返回 74。内核记录 1 次提交、0 成功、1 失败，phase 6、extract 0、MMU IRQ 1、执行 576 微秒。未取得任何转换结果。此后监测至 267634 毫秒，预览仅 7 帧，没有第二次 GPU 作业。268227 毫秒 WINDOW 结束，未进入常驻，不将 USB 断开计作 AUTORET 成功。UFSERR、VRERR、BIOERR、NOSPACE 均为 0，TUR 一次 UA 29/02 后就绪。

我在把主机验证切换到设备导出时遗漏了四个原有测试地址。检查实际生成的 SRT 发现四个缓冲描述符都在 41 MiB 数据区以外。旧的边界检查只保证四个范围互斥，无法证明它们归属于实际分配。F46fn 的四个偏移改成 65536、27262976、41943040、42205184。主机编码前检查 BO 范围，编码后逐一核对 SRT 地址及长度。设备编译另用静态断言校验指令、表根、四条记录及范围。重新生成前后的描述符只有偏移 648、680、712、744 处的四个地址不同，已在 arm64e 文件中核对。

F46fn 签名探针 SHA-256 为 `283f40d112f2ef010474d7bd16c7b17c85810aec4666c5e18c4321d1311e6100`，不增加权限。移除 F46fm 探针摘要，验证旧包被拒绝。用 `check_rgha.py` 检查 SSH 输出及同次 ECM 样本，要求零像素差异、行尾和行间保护完整、输入不变、前后帧号不变且恰有一个 176 字节作业成功。三组主机测试通过。

### F46fm 提前回 A

Android A 在 B 启动 413 秒后自行恢复，启动器、root、SELinux Enforcing、双份 GPT、映射和 boot_b 内容核对通过。96088 字节单次 F44，CRC 正确，零尾部。MLIVECMP 的 fault_flags=6 对应 fatal 和 quarantine，MALICLOSE error=12。避免了继续使用仍被隔离的页。确认 WINDOW 结束后走日志复位路径，没有等到常驻版的 360 秒 AUTORET。APFS 检查点 140、XID 12863，用户及系统 LS 均命中全部 52 路径，布局仍为 41 项。

## F46fn · 真机 N12 单帧 RGhA 计算通过

构建提交 `8f85a10b5b7db1a9bfc75c444a09fbe61d28f930`。离线镜像 SHA-256 `cb1b91301d77505828f6cb08f4c92127659c7610728a8e3a11bb12d2e63fcdd5`，签名镜像 `K70U-F46fn/boot.lab.bin` 为 `a598d78a2f5b8ca987f113d89f5c6307f2def788cb18c32e55a5ff2571ef6afd`。FD 23052cf，7744 MiB 窗口，8 核，六个签名身份及外部 v6 插件通过主机检查。核对指定设备、GPT 主备、专用卷和目标范围后，仅写 boot_b 并核对 64 MiB 回读。

147408 毫秒，设备报告 0 帧、0 作业。让出 USB 后通过已有密钥 SSH 执行一次 `rothko-mali-smoke --metal-rgha`。返回值 0。重新接回 ECM，帧仍为 0，作业累计 1、成功 1、失败 0，最后一条 176 字节，MMU IRQ 0。`kits/rothko/metal/check_rgha.py` 联合验证探针记录和同一次启动的内核计数通过。

| 实测项目 | 结果 |
| --- | --- |
| 1220×2712，输入行距 9792，输出行距 4992 | 3308640 个像素全部匹配 |
| 行尾 303744 字节和前后保护区 | 0 字节改变 |
| 输入行 | 0 行变化 |
| 首个作业内核记录 | 21963 微秒 |
| 用户态提交与等待，含首次会话开销 | 34324 微秒 |
| 验证用读回同步，包含源、目标及保护区 | 52777 微秒 |

内核记录和用户态等待有重叠，不能相加。首次冷提交不能推算持续帧率。私有 BO 的输入为覆盖全部半精度位型的合成图，CPU 负责构造与验算。系统 IOSurface 的最终面板路径仍使用 CPU 颜色转换及差分拷贝。后续接入必须从实际纹理的主平面偏移、行距和 BO 长度生成绑定，按同一帧的完成信号交接，避免每帧同步整块验证缓冲区。

### F46fn 交回系统显示及 IOSurface 接口

探针退出后又有五次提交成功，自动检查共 6/6，其中 4 条超过 4096 字节，无 MMU、fatal 或 fault。四次 RGhA 提交均有 MSCAN，早期输入、历史、后期输入和预览在采样点一致。205112 毫秒上滑开始，205523 毫秒记录取消码 4，横滑两项均被跳过。物理 HID 报告数为 0，取消码同时涵盖请求变化和输入打断，不能单凭它确定原因。预览保持锁屏第 4 帧，未验证 Home。常驻、作业计数和采样检查通过，`check_lab_swipe.py` 未通过。

USB SSH 实测 LS 确认 52/52、零占位，News 的 restricted 标志为 1。只读应用目录 52/52，IconState 包含其中 41 项，另两项为设置和电话。插件叠加目录只读，8348544 字节主程序和两份签名元数据与 v6 一致。448153 毫秒 AUTORET，453314 毫秒首次见退出阶段 VMERR=3。最后的 USB 状态仍为 6 次成功，无 UFSERR、VRERR、BIOERR、NOSPACE。不能把退出时的 VMERR 归因于着色器。

后续源码 `RothkoRghaSurface.hpp` 使用真实的 `NmMaliTexture` 和 `NmGpuAllocation` 接口向 CSF 编码器传入动态绑定。只接受已完成的单层线性 RGBA16Float IOSurface，检查主平面偏移、真实行距、尺寸、分配长度、句柄和地址重叠。输出和常量必须是独立的私有 BO。调用者仍须持有纹理和缓冲、同步参数上传并等待完成。用 `build_metal_bundle.stage` 准备 v6 源码头文件，C++20、PAN_ARCH=12、NM_TARGET_IOS_24B156=1 编译运行 `test_rgha_surface.cpp`，两种行距和拒绝用例通过。该接口尚未接入运行中的 backboardd，也未替换面板路径。

### F46fn 退出与 Android A 只读核验

B 启动后 616 秒 Android A 自行回到启动器。ADB、root、SELinux Enforcing、CE 正常，原有双份 GPT、映射的 Android 文件系统和 boot_b 全分区摘要均符合预期。APFS v3 检查点 140、XID 13108，可用 255201.21 MiB。两份 LS 库各命中 52 个路径。52 份应用标识、可执行文件长度及 SHA-256 均通过，完整标志存在，无临时复制标志。主屏布局仍为 41 个目标，另有设置和电话，七个海报提供者不单独占图标。

单次 pmsg 共 97706 字节，不带快速复位 CRC 尾。六次 MLIVECMP，独立探针关闭记录为 1 提交、1 完成、错误 0。四次 MCOMMIT 均为 pulse 3。7500 次触控轮询内有 6373 次读取和 0 次物理上报。上滑取消的具体输入条件仍未分离。三个 VMERR 集中在 452859 至 452861 毫秒，均为 prot 5、type 4、error 10，其中两次来自 PID 1。发生在 AUTORET 后约 4.7 秒，缺少指向具体映射的证据。未见 panic、APPTRAP、KSTATE。F46fm 和 F46fn 均只见一次 TURUA 29/02 后就绪，无首次 LBA 1 读取失败，未补推旧日志中缺失的 ASC/ASCQ。

XID 13108 上有 272 个候选诊断，跳过 1 个。占位图生成失败 98 个，其中 SpringBoard 21、Preferences 15、其他 62。Preferences 的 `_IconServices_SwiftUI+0x5eec` 仍为两份。相较 XID 12617，计数和进程分组内相对时序均无变化。本次未打开设置，不作为崩溃修复证据。

### F46fo 候选版与 v7 实帧试验

基于 `aa5af57`。NativeMaliMetal 源版本 `7445c69`，补丁 0013，构建时显式传 `--rgha-air`。LLVM 14 重新生成的 AIR 与 F46fn 实测字节码一致。34 个源文件合编 arm64e，v7 长度 8432672，签名覆盖 2042 页和三项附加数据，CDHash `647dd597ce8d7e945ce1cd0bb64025f5e2cc8149`。不增加权限。F46fo 使用原有的受限密钥 SSH 和 6 项身份列表，替换其中插件的固定摘要和只读视图。预链接 264 项无缺失无占位，校验 7744 MiB 窗口、8 核、FD 23052cf 和外置插件后本地签名。64 MiB 的 `K70U-F46fo/boot.lab.bin` SHA-256 为 `e0045f5f99553ea89bbaba274499c572bfed0abb7ee9761a240e9dc2bd68a9ed`。

仅在 backboardd 同步完成路径、延迟 scheduled 回调的竖屏 RGhA 命令中试验，最多八次。保留 IOSurface 纹理，排除其他活动命令的相同资源，按实际行距生成 176 字节计算任务。内核只在有对应完成栅栏、长度正确且客户端自有的私有缓冲上取快照。下次显示交换逐像素核对本次源图，包括 alpha，完全相同才把 G720 的 BGRA 结果交给原显示驱动。任何不符继续原路径。CPU 仍承担验证、快照、帧缓冲复制及触发面板，首轮不代表性能提升。RGFRAME 的 1 表示已接收，20 表示内容相符且面板提交返回非零，21 表示提交失败，22 表示未采用。完整双路脉冲还需核对同帧 MCOMMIT 的 pulse=3。

主机三种行距全屏通过，包含 65536 种半精度编码、错位、末像素、alpha 和行尾填充检查。调度测试增加启用 v7 的分支，四种组合通过。另用 F46fn 实机核验 XID 13108 两个目录的六个文件、所有者和链接数。启动 v6 后经 USB SSH 核实只读挂载到 nmm-next，仅将备用 nmm 中的 v5 主程序换为 v7。70 秒内回读 v7、元数据和运行中的 v6 均匹配。此时尚未用 v7 引导。

### F46fn 再现桌面交替缺图，v7 尚未启用

预装 v7 所用的这一轮仍运行原 F46fn 和 v6。第 402944 毫秒观察到 SWIPE 2/4，紧接着有触控上报及桌面预览。检查 48 至 161 帧区间，8 对连续采样全部是偶帧映射 3 的 `0x0086` 与奇帧映射 4 的 `0x3fe4`。编号仅在当前被持有的映射内有效。第 154 帧地图和残缺时钟可见，有斜线，Dock 缺失。161 帧能看到 Dock、文字和更多图标，仍有黑块。两种图都不完整，掩码包含非图标像素。

全程收到 28 份 MSCAN，均为 RGhA。早期读取、显示历史、晚期读取与预览在采样位置无差异，无缺项。异常在显示拷贝前已可观察，尚不能确定是上层生成、颜色附件保留、着色器、几何或同步问题。末次 USB 读数为 207 帧、208 次完成、提交失败 0、NOSPACE 0。448271 毫秒出现 AUTORET，关机期间 VMERR 计数升至 1。记录命令为 `check_lab_scan.py <ACM> --require-split --home 48 161 --map-pairs`。新增 RGFRAME 过滤回归，八项检查通过。

F46fn 自动回 A 约 618 秒，启动器、root、CE、SELinux、两份 GPT 正常。APFS XID 13331，余 255066.63 MiB。两个插件目录各三个文件均与本地签名版本全量一致。单次 pmsg 中 TURUA 一次 29/02，UFSERR、BIOERR、NOSPACE、K70PAN 均为零，VMERR 一次，最后为 K70VFS 和 K70BUF。确认指定设备、GPT 目标、AVB 上级、旧 B 摘要和扇区界限后，仅对 sdc70 的 445696 至 462079 区间写入 F46fo。64 MiB 回读摘要一致，临时副本已删。

### F46fo 实机，首六次 RGhA 实帧转换进入双路显示

代码基于 `d77bdd9eaed7dec0aba1d5d4bc262d3e3960a5ba`，手机经 USB SSH 核对只读 nmm 及签名主程序 8432672 字节、两份元数据均匹配 v7。没有运行独立 RGhA 探针。首次实测行距为 9792 字节。8 次试验中接收 7 个快照，一次阶段 12 未接收。第 1 至 6 帧在显示交换中逐像素核对成功、走 BGRA 路径，逐个匹配同一次启动 pmsg 中有非黑像素且 pulse 为 3 的 MCOMMIT。第 7 帧未采用候选，阶段 22 不能单独区分失配条件。第 7 个快照和对应交换之间约隔 3.4 秒，下一候选在此期间未获接收。

`python -B scripts/entry/check_lab_rgha.py <ACM> --pmsg <PMSG>` 按设备时钟验证每次接收、显示和脉冲的顺序，拒绝漏项、混入其他启动或重复帧。ACM 单独使用不能证明双路脉冲。六次接收到结果用时为 99、88、43、129、144、126 ms，包括等待交换。首段 pmsg 可见渲染流与 176 字节转换流交替。MDIRTY 记录的显示复制中位数在前六帧为 3.052 ms，后 42 帧为 37.345 ms，两组画面内容、变化量与转换开销均不同，不可直接当作端到端加速比。此次仍保留 CPU 逐像素检查和面板写入，且未覆盖持续 Home 渲染。

`check_metal_live.py --require-guard` 在 372 秒前确认 720 次提交完成、失败 0，两次接近环边界均完成，最长硬件执行 20018 微秒。常驻 93.793 秒内增加 290 帧，平均约 3.09 次显示提交每秒。末次观测 466358 毫秒，829 帧，838 次完成、失败 0。50 个 MCOMMIT 均 pulse=3。手势顺序检查未通过，SWIPE 1/4 后有输入上报且进入 Home，不能归为自动解锁成功。

第 19 帧包含灰色占位图和正常文字。第 76 至 123 帧多处图标依次转黑。第 320 帧仍保留文字、Dock、FaceTime、照片和部分时钟。`check_lab_scan.py <ACM> --require-split --home 128 320 --map-pairs` 全轮 100 个可比样本均为 RGhA，采样位置未见早期、历史、晚期或预览差异。该桌面区间 9 对相邻采样映射 4 和 3 都为 `0x04a0`。此处缺图已经出现在两块源图中，不能仅靠修复交替显示解决。

在线 LS 52/52，零占位，IconState 41/52，News 受限，相机和手表能力为零。AUTORET 448014 毫秒，617 秒后 Android A 自行回到桌面。ADB、root、CE、Enforcing、主备 GPT、Android 映射与 B 摘要正常。XID 13613，余 254933.38 MiB，两份 LS 库均有 52 路径，52 个可执行文件摘要匹配。TURUA 29/02 一次，UFSERR、VRERR、BIOERR、NOSPACE、K70PAN 和 APPTRAP 为零。退出阶段 VMERR=3，K70VFS 与 K70BUF 完成。iconsize 未取到样本。诊断候选 276、跳过 1 个，图像生成失败 98，设置断点 2，与 XID 13108 的故障计数相同。

### F46fo 缺图对照与 G720 移植资料

在 Android A 上用 `python -B scripts/entry/check_varstore.py --data-mib 262144 --original-gpt <原表> --diting <APFS读取器> --space --icon-cache` 只读检查 XID 13613。输出仅有聚合计数。179 个 isdata 文件中，有 157 个通过 983 条键匹配 46 个已知应用。依据本版本观察，匹配规则为空格分隔的完整包名与前方 266 字节处的二进制文件标识，排除标识冲突。规则未覆盖未知版本或其他键类型，不能判断系统在特定时刻选择了哪个变体。

86 个候选按 48 字节头、204×204×8 紧排解释，头前四个小端字为 9、332928、0、3。按 RGBA16F 假设，86 个候选都超过半数像素 alpha 正好为 1 且 RGB 有限、非全零，覆盖 43 个应用。这个计数与 IconState 项数含义不同。没有将缓存内容或标识导出。

对本轮第 320 帧做单独抽样。取 610×1356 预览中图标中心 48×48 点，与 204×204 候选中心按 3 像素步长取样。把线性 RGB 截到 [0,1] 后按 sRGB 编码，仅比较 RGB。以下为 2304 个采样点中非黑的数量。未做多帧配准，不能由匹配程度判定哪份缓存被选用。

| 位置 | 候选缓存 | USB 预览 | 每通道平均绝对差，0 至 255 |
| --- | ---: | ---: | ---: |
| FaceTime | 2304 | 2304 | 4.9 |
| 照片 | 2304 | 2304 | 8.1 |
| 设置 | 2304 | 0 | 214.8 |
| 地图 | 2304 | 0 | 197.1 |
| 邮件 | 2304 | 0 | 219.7 |
| App Store | 2304 | 0 | 178.7 |

[真我 GT7 的 BoardMali.cpp](https://github.com/songyingqi12321/mtk-dimensity-ios-xnu/blob/6ddd719779eae66210d6b30e01802710fe269f31/patches/xnu-12377/added/iokit/Kernel/BoardMali.cpp#L1244-L1277) 对小图标处理客户内存快照、偏移和行距。[该仓库的已知问题](https://github.com/songyingqi12321/mtk-dimensity-ios-xnu/blob/6ddd719779eae66210d6b30e01802710fe269f31/README.md) 也包含设置图标缺失。本机应以 [Mesa 标注的 G720 v12](https://docs.mesa3d.org/drivers/panfrost.html) 为准。[Metal 线性纹理约束](https://developer.apple.com/documentation/metal/mtlbuffer/maketexture%28descriptor%3Aoffset%3Abytesperrow%3A%29) 要求区分有效行长与真实行距，实际对齐值由设备和格式决定。204×8 的有效行长是 1632，按当前导入实现的 64 字节对齐为 1664。补充合成数据回归覆盖两种行距的缓冲区读回、局部替换及错误分支，分别在目标配置和两个对照配置上通过。

下一步在实际图层中按尺寸和格式汇总纹理创建、采样绑定、影子上传及失败数，区分未导入、输入空白与绘制后丢失。对交替缺图单独记录 [Metal 颜色附件加载及保存动作](https://developer.apple.com/documentation/metal/setting-load-and-store-actions/)、裁剪矩形和受影响区域，核对两块缓冲的局部重绘。文件尺寸无法给出运行时 IOSurface 的实际行距。

### F46fp 候选版，定位 Home 图标缺口

从 `cca093e` 继续，NativeMaliMetal 固定在 `7445c69`。0014 在显式开启 `--rgha-air` 的调试构建中汇总图层统计。v8 的 34 个翻译单元已合编，主程序签名后 8433088 字节，核过 2042 页和 3 个特殊槽，未增加 entitlement。保留 nmm 的 v7，候选使用 nmm-next 的 v8。签名和打包固定值见 `kits/rothko/ssh/package.py`。计数不会选择显示后端，也不改变 F46fo 的 8 次转换上限。

USB 158 至 169 各返回 4 项。只在调试组合启用，使用活动 Metal 客户端上报的定长 192 字节，每个连接最多 4096 次。按进程汇总，在含显示目标的命令缓冲完成路径发布，前 1024 个逐个上报，其后每 16 个上报一次。不同组之间可能跨帧，客户端数据只作诊断。用 `python -B scripts/entry/check_icon_passes.py LOG` 检查顺序、范围、回退与更新，记录各组最新累计值。

- `icimport`、`icresult`、`icpitch`、`iccenter` 统计 IOSurface 请求、204 方形的普通或影子导入、行距和颜色。small 为 28 至 128 方形，near 为 129 至 256 方形中除 204 以外的项。颜色采样限已持只读锁、非分平面、204×204 的 RGhA，要求 Metal 格式 RGBA16Float，并核对地址、行距和分配长度。只记录五个点是否存在非零 RGB 和非零 alpha，不写像素内容。
- `icbuf` 统计缓冲区纹理视图。`icupload`、`iccopy` 统计 204 方形影子输入的同步、跳过、失败、行距变化和成功同步后半精度副本的相同采样。失败包括同步前被拒绝的跨度。
- `icbind`、`icformat` 对绘制时显式绑定的片元纹理计数，排除 storage，检查线性布局 64 字节对齐。这里只能证明编码时提供了绑定，不能判断片元是否实际读了纹理，也不含经 bindless 表间接引用的资源。
- `icpass`、`icdraw` 限 1220×2712 的首个 IOSurface 颜色附件，记录加载、清除、无需保留、丢弃和局部裁剪。`icother` 统计无复制入口、其他目标上带 204 方形纹理的绘制和上报进度。任何单一尺寸都无法识别具体应用。

主机通过 `test_icon_stats.cpp` 的 1632/1664、短跨度、负零、非对齐、上报次数边界，`test_shadow_sync.py` 三配置与 `test_display_schedule.py` 四配置均通过。入口测试共 128 项通过。此时只验证了构建与合成数据，待实机对照黑块。

### F46fp 预装，F46fo 第二次独立对照

源提交 `babff8b99c4ff626bb0ee22cced42d39ebeb718b`。云端预链接 264 个分支，0 missing、0 stubbed，测试版定时回 A 条件通过。本地检查 FD `23052cf`、7744 MiB 窗口、8 个 CPU、6 个签名身份及外置包。F46fp.offline.bin 50823168 字节，SHA-256 `b1782765bf178cdfd4e49ce31058c9bb32cc39459ee112a6b2398e88f035d430`。K70U-F46fp/boot.lab.bin 67108864 字节，SHA-256 `f848947b802ae9a715043b0344a294e0e40b58e4fae3b5673790b3507791f380`。临时输入、5 个中间产物、3 个远端输出已核销，三台实例均已关停。

本次预装仍运行 F46fo，先核对 v7 只读挂载和 v6 备用原件。通过 USB SSH 仅替换备用的主程序，逐字节核对 v8 的三个文件和未变的 v7 主程序。第 205645 毫秒开始的上滑在 293 毫秒后取消，后两步未准入。锁屏停留期间显示 3 帧且完成 8 个任务。约第 422 秒有 23 次触控上报，随后进入 Home，450550 毫秒已到 138 帧，147 次提交全部完成。AUTORET 为 448678 毫秒。453540 毫秒起可见 VMERR=3，全程检查报错。最后 USB 超时发生于回 A 期间。

第 79 帧能看到设置、邮件、健康与 App Store，备忘录只剩名称，Dock 整行缺失，有跨图层长斜线。第 86 帧可见备忘录、游戏和 Dock，照片右下被斜切，两帧的地图位置均为黑色。第 58 至 131 帧内 4 对相邻采样中，偶帧映射 3 掩码 `0x3feb`，奇帧映射 4 掩码 `0x3de9`。21 个同步点的源、历史和预览均未见所采像素不同。相同 v7 在另一次启动表现为两块映射均为 `0x04a0`，单凭缓存缺图不能解释差异。需要在实际图层中核对顶点、索引及保留区域。

本轮 RGFRAME 共 8 次，7 个快照被接收，另一个遇到忙。第 4 帧候选与交换相隔约 220 秒后丢弃。第 1、2、3、5、6、7 帧显示比较成功，只有前三帧在同次 pmsg 找到非黑 pulse 3。第 5 至 7 帧缺少 MCOMMIT 记录，带 `--pmsg` 的完整检查没有通过，不对这三帧推断面板脉冲。TURUA 仅一次 29/02，UFSERR、BIOERR、VRERR、NOSPACE、APPTRAP、K70PAN 均为零。K70VFS 和 K70BUF 完成。

618 秒后自动回 Android A，启动器、SELinux、root、CE、主备 GPT 和映射正常。APFS v3 XID 13841，可用 254824.48 MiB，两个 LS 库各 52 个路径，IconState 41/52。离线确认 v7 和 v8 两个目录共 6 文件，普通文件、单链接、属主和内容均吻合。重新核实唯一设备、上一版摘要、AVB 上级、分区别名、主备 GPT 与写入边界，仅写 boot_b 对应的 sdc70 逻辑块 445696 至 462079，整分区回读与 F46fp 签名镜像一致，临时文件已删。

### F46fq 源码，允许替换未被取走的 RGhA 候选

F46fo 的两个启动中，下一次 GPU 转换遇忙后紧接着旧候选被丢弃。第二次从 201530 毫秒等到 421878 毫秒。检查旧实现发现单槽只能从空变为写入，待取状态会拒绝新转换，直到显示交换取走旧内容。第 22 阶段也可能由格式、供电或映射变化引起，不能据此认定具体哪项不符。

保留原有提交完成条件、固定 BO 校验、八次上限和全屏逐像素比较。现在新转换可独占复用尚未被读取的快照，原子取得成功才复制。读取期间直到显示结果记录及释放完成，其他调用均拒绝。新增 RGFRAME 阶段 14 表示替换，分析器从新行距和新时间开始匹配，拒绝孤立替换、超额提交和旧脉冲。主机 UBSan 通过申请失败、重复覆盖、读写互斥、复用、10000 次并发写入与原有面板测试。入口单测 129 项通过。F46fp 未包含此项，待实机验证。

### F46fp 实机，v8 的 204 方形纹理进入片元绑定

配对提交 `babff8b99c4ff626bb0ee22cced42d39ebeb718b`，实机经 USB SSH 核实 nmm-next 只读挂载和 8433088 字节 v8。自动上滑和短重试均发完，锁屏仍停在第 3 帧。测试期间有 38 次物理触控上报。约第 265 秒进入桌面，完整手势序列检查失败。在线 LS 确认 52 个，零占位。Home 实际布局 41 个，期望布局 43 个，两个页面。相机及手表能力为零，News 受限。第 47 帧可见健康、Wallet、FaceTime、邮件、游戏、照片、App Store、Siri、TV 和 Dock，首行左侧三个图标仍黑。第 48 至 144 帧间 6 对相邻采样均为映射 3、4 的 `0x3ff8`。第 358 帧 Wallet、FaceTime 和日历部分区域又变黑，三处缺口下沿均到 USB 预览 y=335。第 47 和 358 帧的预览 y=410 至 1119 区间字节完全相同。

| v8 累计统计 | 372917 毫秒 | 466834 毫秒 |
| --- | ---: | ---: |
| 已到达完成路径的显示命令缓冲 | 554 | 934 |
| 显式片元采样绑定 | 3472 | 5082 |
| 204×204 半精度绑定 | 702 | 1094 |
| 显示绘制 / 局部裁剪 | 4404 / 1415 | 7103 / 2265 |
| 含 204 方形的显示绘制 / 其中局部裁剪 | 702 / 60 | 1094 / 75 |
| 载入旧图 / 清除 / 无需保留 / 丢弃 | 573 / 4 / 0 / 0 | 953 / 4 / 0 / 0 |

6 次 IOSurface 导入、16 次缓冲区视图创建均无 204 方形，未见这一尺寸的影子复制。被统计的 1094 次 204 绑定全为半精度，未发现线性 64 字节对齐异常或非零偏移。此次没有命中源像素探针，0 个非黑样本不能解读为源图黑色。下一步核对普通纹理与 heap 路径、`replaceRegion`、blit、帧缓冲预载和顶点输入。绑定次数并非独立纹理数。前段 74 个、全程 118 个 MSCAN 采样点中未发现早期源、历史和预览不一致。

在 94186 毫秒的观测窗口，485 次显示提交，平均 5.15 次/秒。前段 562 次硬件工作完成，最大执行时间 18580 微秒，没有触发小环边界样本。末次记录第 933 帧、942 次完成、0 次失败。第 199621 毫秒接收的候选到 265509 毫秒才被丢弃，其间下一帧曾遇忙。第 1、2、3、5、6、7 帧的逐像素比较均成功，同次 pmsg 有对应非黑 MCOMMIT 且 pulse=3，行距 9792。八次以后仍按原显示流程，未验证连续 GPU 输出。

AUTORET 第 447753 毫秒，453123 毫秒已见 VMERR 两次。大约 618 秒后 Android A 自动进桌面。确认 root、Enforcing、CE、GPT、Android 映射、B 摘要及两份插件均正确。APFS XID 14072，剩余 254677.79 MiB，52 个可执行文件全部核过。一次 TURUA 29/02 后就绪，UFSERR、BIOERR、VRERR、NOSPACE、APPTRAP、K70PAN 均为 0。诊断候选 277，跳过 1，图标生成失败仍为 98，设置断点仍为 2。无尺寸样本，未核实设置成功打开。

### F46fq 候选版与旧帧等待时间

代码 `e540c3f55cd929ddcfee4abec67af0423c9e51cb`，与 F46fp 共用 v8 的 nmm-next 只读挂载及签名。离线镜像 F46fq.offline.bin 50823168 字节，SHA-256 `f3bffcacd71b711578782d664d72586f4c5249be7318eb266c3206bacfd4c41c`。K70U-F46fq/boot.lab.bin 64 MiB，SHA-256 `a2a6e0bfdcd4c247fc6d709668998dcadf691739533b0f19bc5863ede009e752`。预链接 264 个分支，缺失和桩均为零。FD `23052cf`、7744 MiB 窗口、8 CPU、6 个身份和外置插件检查通过。核对 XID 14072、唯一设备、Android A、GPT 主备、AVB 上级、旧 B 摘要和目标边界，仅写 sdc70 的 445696 至 462079，整分区回读一致，临时文件已删。构建机临时固件与相关产物已清除，三个实例均为 TERMINATED。

`check_lab_rgha.py` 现在分别给出已被替换的旧候选年龄 `replaced_ms`、比较未采用的候选年龄 `discarded_ms` 和成功帧等待时间 `elapsed_ms`。这些时差包含等待交换及面板路径耗时，不能当成 GPU 执行耗时。重放 F46fo 预装和 F46fp 时，两次第 4 帧丢弃年龄分别为 220348 和 65888 毫秒。入口测试 130 项通过。

### F46fq 实机，锁屏时钟消失，替换路径缺少证据

`e540c3f55cd929ddcfee4abec67af0423c9e51cb` 对应的 K70U-F46fq/boot.lab.bin 已用签名 v8 启动。用第 2、4、5 帧的 USB 预览重放 `LabSwipe.h` 原判据。时钟亮点从 647 降到 0，底边亮点均为 49，Dock 均为 0。第 5 帧只剩白条，三次定时检查均拒绝手势。没有物理触控上报，未进入 Home。第 5 帧在 ACM 可见阶段 20，缺少前一条提供记录，同时缺 MSCAN。第 6 个显示命令缓冲到达完成路径后没有后续交换。12 次硬件工作完成，0 次失败，最多 19593 微秒。仅有 4 个配对 MSCAN 采样，无差异。未获得可通过 `check_lab_rgha.py` 的连续序列，且本轮无 pstore pmsg，无法据此证明阶段 14 或完整面板脉冲。

USB SSH 确认 nmm-next 的 v8，LS 52 个、零占位，IconState 41 个。AUTORET 447410 毫秒。末次 USB 采样 474726 毫秒，VMERR 一次，UFSERR、BIOERR、VRERR、NOSPACE、APPTRAP 均为 0，TURUA 一次 29/02。625 秒后 Android A 已自动回桌面，ADB、root、Enforcing、CE、GPT、映射、B 摘要正常。APFS XID 14328，可用 254550.11 MiB，52 个可执行文件与 v7/v8 共 6 个文件全部核验。诊断候选 279，跳过 1，图标生成失败 98，设置断点 2。

### F46fr 源码，保留转换与面板事件

F46fq 的第 4 帧仍有灰色时钟，已低于此前的亮度阈值。第 5 帧的 1083 个非黑像素均在 x=196 至 413、y=1343 至 1347 的白条内。在定时调试配置保留原先的机型、时限、前台角色、物理触控取消及手势检查，另识别一种首屏过渡。仅前五帧连续预览，先前有一次通过原亮时钟和白条判据，最近三帧内只允许时钟变暗且其他位置全黑，最终只剩居中白条时，允许现有的向上手势和一次短重试。屏幕序号须和最近一次提交一致。这条路径不放行横向操作，普通启动配置不启用。

`liveEvent` 遇到 USB 忙会立即返回。增加 24 个只写一次的 64 位记录，包含最多 8 次候选、对应结果和前 8 次面板提交。事件先记录到内存，再尝试 ACM。除原有早期样本外，常驻期如仍处于前 8 帧也记录非黑数和脉冲。USB 170 至 181 只读返回，按顺序采集 `rglog0` 至 `rglog11`。用 `check_conversion_log.py` 核对完整组、记录不可变性、时序、候选关联和脉冲。其结论独立于 ACM 与 pmsg，不拼补旧日志。主机通过 UBsan 手势和上限测试以及 132 项入口测试。

### G720 Metal 堆内子分配的缓存同步，主机回归

对照 [Mesa Panfrost 型号表](https://docs.mesa3d.org/drivers/panfrost.html) 的 G720 v12 与 G725 v13 区分，结合 [Metal 的共享资源语义](https://developer.apple.com/documentation/metal/mtlresourceoptions/storagemodeshared) 检查设备侧资源可见性。v8 所用上游 `NmMaliHeap::new_buffer_at_offset` 保留原 BO handle，并将子分配的 GPU VA 与 CPU 地址前移。旧后端原样转发相对当前视图的偏移，内核却按整块 BO 解释。由此可维护到另一个子资源的缓存行。现在由传输层从已登记的 BO 计算视图基址，并先检查整个视图和请求的范围。对已用整块 slab 和显式偏移的调用，基址差为零。

`test_compute_backend.cpp` 的 8192 字节 BO 上设置后 4096 字节为视图。旧实现未通过 offset=4160 的断言。修复后，向 GPU 同步 [64,192) 发到 4160，回读末尾 64 字节发到 8128。越过视图上界、视图在 BO 前、超出尾部一字节以及 VA 回绕均被拒，原整块传输继续工作。使用已固定的 v12 输入在主机跑通 backend、client 与 transport 三个回环测试，包括拆分大 BO 的原有覆盖。F46fr 仍使用已签名 v8。此修复尚未上机，不能归因为缺图标的唯一原因。

### F46fr 实机，锁屏第四帧后停止提交

`f91dc53db96801b05545403d1358df4dc53e4f95` 的 K70U-F46fr/boot.lab.bin 在确认目标身份、GPT 和 sdc70 的范围后写入，64 MiB 回读相符。USB SSH 核对 nmm-next 的 v8，LS 52 个，IconState 41 个。ACM、USB 内存记录和单次启动的 pmsg 交叉验证。第 1 至 4 次转换的来源行距 9792，均到达阶段 20，面板非黑像素依次为 54037、54227、53838、4334，四次脉冲均为 3。第 5 个候选在 198516779 微秒到达阶段 1，其后无提交、替换或丢弃事件。严格的整轮转换检查因未配对而失败。不能由前四次的结果推定后续显示成功，也未验证阶段 14。四次 MSCAN 与预览相符，10 次硬件工作完成，失败 0，最大 21679 微秒。显示命令完成计数为 5，面板计数为 4。

第 1 次上滑在约 205 秒发出，后两次检查跳过，手势整轮检查未通过。无物理触控报告，未进入 Home。447820 毫秒触发自动返回。末次 USB 采样约 465 秒，退出期 VMERR 一次，TURUA 一次 29/02，UFSERR、VRERR、BIOERR、APPTRAP、NOSPACE 均 0。617 秒后 A 自动回桌面，root、ADB、Enforcing、GPT、映射和 B 摘要正常。APFS XID 14561 可用 254414.70 MiB，52 个可执行文件和 v7 与 v8 的 6 个文件都已核对。图标诊断候选 281，跳过 1，生成失败累计 99，设置断点累计仍为 2。

### F46fs 的 v9 插件，直接映射缓冲区

在堆偏移修复上叠加 0015。普通 MTLBuffer 通过 `contents` 交给应用后，后续提交即使不再调用该方法也要考虑写回。按每个提交段从保留的缓冲区和直接纹理别名去重，分别在提交前和完成后对逻辑区间做缓存维护。同一个 slab 内的不同分配独立处理。NoCopy 暂存与导入映射不重复处理。任一同步失败则命令缓冲报错。未通过保留列表追踪的间接引用及 GPU 执行后才首次索取指针的场景仍需单独验证。

主机 UBSan 回归覆盖去重、保留指针、直接视图、排除项与双向失败。15 个补丁按序应用，132 项入口测试通过。构建机以外部 SDK 合编 30 个原生单元和 4 个 Objective-C++ 单元后已删除临时目录。v9 签名核验通过 2042 个代码页及 3 项特殊槽，无额外 entitlement。尚未加载上机。

### F46fs 插件切换准备

沿用 F46fr 启动一次，在 B 的 USB SSH 会话先核对 nmm-next 只读挂载及现用 v8 正文和签名文件，再核对 nmm 目录未挂载、无符号链接、旧正文等于 v7，两个签名元数据文件与目标一致。仅将备用插件正文更新为已签名的 v9。69 秒内完成三个文件回读和 v8 未变核对。此后将构建配置固定到 nmm 和 v9 身份。应用启动和设备实测另记。

参考 [GT7 BoardMali.cpp](https://github.com/songyingqi12321/mtk-dimensity-ios-xnu/blob/6ddd719779eae66210d6b30e01802710fe269f31/patches/xnu-12377/added/iokit/Kernel/BoardMali.cpp#L537-L605)。该实现用写入种子判断 IOSurface 是否需要在提交前清理缓存。K70U 的普通共享缓冲区可以由应用保留地址后直接修改，没有同样的种子。v9 对这部分采用按提交同步，性能开销需实测。

### F46fr 再启部署 v9，实触复现两份不同的破损画面

原镜像和已挂载的 v8 未变。初始 4 帧后停留。上次 pmsg 在第 4 次 MCOMMIT 后还有两次 MSWAP，check=1，format=0，未进入队列。两组 updated/disabled 为 1/1 和 0x80000007/0x80000007，背景分别为 0 和 0xff000000，符合 NativeLegacyRequest.h 的 blank_state。没有所有图层指针和矩形记录，不能推断为有效全屏表面，也不能把它们直接放行。较早能进入 Home 的启动同样出现两次拒绝后继续，不能将其单独判定为死锁。

本轮实触报告从约 349984 毫秒起可见。第一份未取走的候选保留了 154216 毫秒，在阶段 14 被替换，阶段 20 对应提交序号 1 至 7。第 7 帧脉冲为 3 但非黑数为 0，第 8 帧恢复到 61545。严格验收未通过，阶段 14 的运行证据已取得。屏幕推进至 170，USB 共计 244 次物理上报，179 次硬件工作全部完成。计时返回从 447705 毫秒开始，452632 毫秒首次采到 VMERR=3，包含退出阶段的整段硬件检查未通过。USB 末次 UFSERR、BIOERR、VRERR、NOSPACE 均 0。

USB 预览第 24 帧有大面积斜线，第 31 帧设置和备忘录可见但 Dock 破损。第 38 和 43 帧在预览 y=[75,1348) 的 RGB565 摘要分别命中第 24 和 31 帧。采集器对这两次复用了图片，未比较其余行。取 31 至 122 的桌面区间，五组相邻采样都对应偶数帧映射 4、奇数帧映射 3，14 个位置的亮点掩码异或恒为 0x2012。总计 24 个 MSCAN 样本与预览一致。显示前的源内容已经不同，未证明哪个顶点、绘制或旧内容加载造成此差异。591 次 204 方形绑定全部为 RGBA16F，95 次涉及局部绘制。

自动返回 A 桌面后，APFS XID 14787，可用 254282.61 MiB，52 个可执行文件及 v8、v9 两套共六个文件均核对通过。F46fs 按 `314ddeec3850a7d8237362d37eacc43d372e0aa1` 打包。初次主机检查发现整文件 SHA256 仍指向 v8。已将它与 v9 的目录及 CodeDirectory 摘要一起固定。未更改产物或跳过检查。窗口、固件、六个身份与签名插件均通过完整复验。

### F46fs 实机，v9 实测同一位置反复截断

`314ddeec3850a7d8237362d37eacc43d372e0aa1` 的 K70U-F46fs/boot.lab.bin 用 `0d98b8c` 的主机规则完成窗口与插件校验。核实设备、GPT、AVB 和 sdc70 物理边界后仅更新 boot_b，64 MiB 回读一致。USB SSH 核对只读 nmm 及 v9 的 8433952 字节正文和两份元数据。LS 确认 52 个应用，全部已安装，零占位，News 有限制。实际 IconState 仍有 41 个目标。现场有 318 次触控报告，自动手势整轮检查未通过。

- 内存记录的 8 次 RGhA 转换中，提交 1 至 7 逐像素比较通过，全部非黑且脉冲为 3。另一候选等待 2862 毫秒后丢弃。该记录只覆盖开头八次尝试。F46fr 部署轮的第 7 帧曾全黑，两轮触控时机不同。
- 372 秒时，硬件任务 828 次全部完成，最大 24920 微秒。最终 1041 次完成、零硬件失败，面板计数 1040。130 个 MSCAN 样本在源、历史和 USB 预览间一致。最后 2835 次 204 方形采样绑定中 2648 次 RGBA16F，BGRA 为 0，其他 187 次格式未分类。1090 次旧色加载、6 次清除，无丢弃。未证明绑定中的实际像素非空。
- 第 50、53 帧有灰色占位图，Dock 四项完整。第 70 至 765 帧，14 个位置的亮点采样有 41 组相邻偶奇帧。16 组仅日历不同，其余 25 组亮点掩码相同。亮点相同仍可能有缺块。第 70、91、160、765 帧都缺少多个图标，文字仍在。
- 另按 captures.tsv 的帧引用还原半尺寸 RGB 预览，用日历与时钟中心 (384,317)、(541,317) 的 68×68 区域量非黑像素的外接矩形，区间右端不含。第 70 至 317 帧，日历在 20 个奇数样本全空，16 个偶数样本都只剩 y=[304,351)。第 323 至 765 帧，36 个奇数样本都有 y=[283,336)，32 个偶数样本都有 y=[283,351)。样本包含复用相同图片的帧。时钟还出现 x=512、528 及 y=288、304 的截断。切口对齐预览 16 像素，即源表面的 32 像素。不能据此断定具体硬件分块尺寸。下一步分别检查前一帧加载、裁剪与分块写回，不能仅以非黑判定通过。
- 396251 毫秒首次上报 APPTRAP=1，396260 毫秒 USB 151 测得 28×28 点。自动返回从 447504 毫秒开始，452932 毫秒首次采到 VMERR=3。末次 473480 毫秒，TURUA 一次 29/02，UFSERR、BIOERR、VRERR、NOSPACE、APPFAULT 均为 0。

本次用 `check_conversion_log.py` 检查 USB 内存记录成功。ACM 缺少第 7、8 次候选提供事件，单独的 `check_lab_rgha.py --pmsg` 严格关联未通过。pmsg 保留最早 8 帧的相同非黑数及脉冲，不能补齐 ACM。625 秒自动回到 Android A 桌面。ADB、root、Enforcing、B 镜像摘要、GPT 和 Android 映射正常，APFS XID 15059 可用 254143.86 MiB，52 个可执行文件及 nmm v9 和 nmm-next v8 均完整。

### 设置图标断点，按构建和寄存器状态核对

`preferences_fault.py` 对已符合 Preferences SIGTRAP 和 `_IconServices_SwiftUI+0x5eec` 的报告，另行统计同一 24B156 映像、故障线程、PC、LR、ESR 和 X0/X19/X20/X21 均符合 F46ed 附近记录的上下文创建失败特征的份数。只输出数量。主机验证缺字段、不同映像和逐个寄存器不符均不计入，133 项入口测试通过。

XID 15059 候选 292、跳过 1，图标生成失败累计 105（SpringBoard 23、Preferences 20、其他 62），设置断点 3，三份都满足以上完整特征。相比 XID 14561 多一组设置进程内的 5 次生成失败和 1 次断点，5 个时间差为 -31210.6 至 -30440.4 毫秒。中间一次 F46fr 部署启动 APPTRAP 为 0。F46fs 常驻阶段的 USB APPTRAP 与 28×28 点采样一致，但 pmsg 没有保留对应的 APPTRAP 堆栈，无法做逐帧关联。未建立占位图生成失败与断点的因果关系。实际颜色空间、像素格式与返回空的原因仍未解决。

### 复核 F46fs 桌面切口

`check_icon_bounds.py` 仅接受已目视确认静止桌面的采样范围。按实际提交序号分奇偶，即便该行复用了另一序号的 PNG。限定采集器用于去重的半尺寸预览区间 y=[75,1348)，只统计给定 68×68 方框内非黑像素的左右和上下边界。拒绝未知帧引用、所选区间内未保存的样本及损坏的 PNG。外接矩形未截短不能证明内部像素正确。仅在本机对私有目录运行。

```powershell
python -B scripts/entry/check_icon_bounds.py $captureDir --home 70 317 --center 384 317
python -B scripts/entry/check_icon_bounds.py $captureDir --home 323 765 --center 384 317
python -B scripts/entry/check_icon_bounds.py $captureDir --home 70 317 --center 541 317
```

前两项复现上面日历的全部 104 个样本，各引用 15 和 30 个已保存文件。第三项的 20 个奇数帧样本全部缺时钟左边部分，18 个只剩 [512,575)×[288,351)，另两个截至 y=336。主机 135 个入口测试通过。

### v10 局部刷新对照，先测渲染区域

F46fs 日历断边对应源表面的上边 608 和下边 672。0016 只选本机限时版 1220×2712、RGBA16F、载入旧色并保留结果的 IOSurface 目标。查询预载着色器和生成帧缓冲描述符时都保留原有全屏区域，仍执行每条绘制命令的裁剪、原有分块预载和写回。未新增 CPU 重画。此举不能让没有绘制命令的区域主动刷新。

USB 182（icbounds）记录描述符准备次数、原先会缩小范围的次数及其中含 204 方形采样绑定的两项子计数。183（icclip）统计这批准备中绑定 204 纹理的绘制数、其中有局部裁剪的次数、裁剪框横向与 [700,836) 重叠且上边为 608 或下边为 672 的次数。每次绘制至多计一次。尺寸不能指认应用，准备次数不等于 GPU 成功次数。前 12 组和转换记录命令号不变，旧插件的 48 字报告在新内核中补零。仅凭扩展字段全零不能判定未触发优化，需先核实插件版本。

主机完成 16 补丁、34 个编译单元检查，Zig 验证 204 绑定去重、边界相接、无裁剪及坐标加法，后端测试和 136 个入口测试通过。尚待实机比对同一桌面位置两种帧序号的缺块。

### v10 插件合编与日志门槛

从 e1a5bd5a86a044a9209115755ef8060381c5a75d 和外置 SDK 编译 34 个单元。签名后 Mach-O 正文 8434048 字节，逐页检查通过 2042 个代码页及 3 个特殊槽，未添加权限。两份元数据与 v8、v9 一致。临时云端插件目录已移除。此阶段未更换启动镜像中的插件选择。

`check_icon_passes.py --areas` 要求连续读齐 12 组旧计数和两组新计数，至少两次完成计数变化且准备次数非零。拒绝缺页、计数倒退及旧版补零。四字回复未做原子快照，不用页间瞬时差判断因果。默认读取旧版，回放 F46fs 原日志仍有 240 组和 128 次变化。入口测试 137 项通过。

### F46fs 备用目录更新，选择 v10

在 Android A 验明设备及现有 B 镜像后正常选 B，仍为 F46fs。USB SSH 确认只读 nmm 的 v9 正文及两份元数据，检查 nmm-next 无挂载、目录真实、目标普通文件和备用 v8 前像一致。仅写备用可执行文件，58 秒回读三项与 v10 完全一致，68 秒再次确认 v9 未变。更新新镜像所选目录、正文 SHA-256 和签名 CDHash。主机校验接受 v10 并拒绝 v8、v9，四项窗口测试通过。本轮 F46fs 始终运行 v9，不能用来评价 v10 的渲染效果。

### F46fs 第二次启动的变化，仍是 v9

部署 v10 期间，运行中的仍为 `314ddeec3850a7d8237362d37eacc43d372e0aa1` 的 K70U-F46fs/boot.lab.bin 和 v9。首帧约 191 秒，SWIPE 1/1 后 345 毫秒记录 1/4，手势未完成。当时未观察到物理触摸成功上报，不能将 1/4 直接解释为手动取消。第 3 帧停留期间硬件任务 8 次成功，USB 仍有响应。368555 毫秒首次采到物理触控报告，374386 毫秒有新的转换候选替换等了 178454 毫秒的候选。第 4 帧随之提交。USB 内存记录核对前 8 次尝试，7 次匹配，1 次替换。这段等待不等于 GPU 工作执行时间。

本轮第 25 帧 Home 的 14 个测量位置有 11 个可见，Dock 只有底色。第 25 和 32 帧的日历外接矩形均为 [350,418)×[283,351)，时钟均为空。此前同一版本的第 765 帧相反，Dock 四个图标仍在，桌面只见四个且日历下沿被截。两轮触控及进入桌面的时机不同，版本间不能用单张图的亮点数判定改进。

447976 毫秒 AUTORET，最后观察到 50 帧、59 次硬件任务成功、失败 0，TUR 一次 UA 29/02，UFSERR、VRERR、BIOERR、NOSPACE、APPTRAP 均为 0，退出阶段 VMERR=3。主机观察中断后恢复时已在 Android A 桌面，无法精确给出切回耗时。root、Enforcing、双份 GPT、Android 映射和 B 摘要通过，APFS XID 15272、可用 254014.27 MiB，52 个可执行文件、41 个 IconState 目标。独立回读 nmm v9 和 nmm-next v10 六个文件均一致。

### F46ft 锁屏变暗，调整下一次限时手势的识别

F46ft 的第 2、4 帧采集于 194893 和 198863 毫秒。按 LabSwipe 的 RGB565 网格，第 2 帧时钟区 647 个亮点，第 4 帧亮点为 0，仍有 641 个灰色点，均落在原亮点中。底条 49 个采样均亮，后一帧在时钟日期和底条区域以外全黑。214655 毫秒记录 SWIPE 1/3，335 秒仍停在第 4 帧。旧判定仅放行亮时钟或已彻底消失的时钟，未覆盖停在变暗过渡帧的情况。此时 v10 的 7 次加载中原本会收紧渲染范围的次数为零。

下一镜像仅调整限时自动手势。前五帧连续、三帧内已确认亮时钟、全亮底条和其余区域全黑时，比对 80×23 个点。仅把原亮点的子集且保留至少九成、至少 360 个暗灰采样的时钟视为同一场景。拒绝大片填色、彩色、错位、过稀、断帧、缺条和提交序号不符。只供向上和短重试，物理触控取消逻辑不变。旧版在新测试的灰钟断言失败，修改后 Zig C++ UBSan 测试通过。另将实机采到的第 2 和 4 帧模拟为连续场景验证匹配，主机没有第 3 帧，实际连续性仍需在真机检查。

### F46ft 锁屏实测与新版本分界

实测 `afa22c33c6f3c1129d5055d7d806accfd9bbb81d` 的 K70U-F46ft/boot.lab.bin。仅写了核实 AVB、GPT 和物理边界的 sdc70，64 MiB 回读相符。USB SSH 核对 nmm-next 只读、8434048 字节正文及两份元数据，确认运行 v10。在线 LS 确认 52 项，IconState 41 项。372 秒前采到 327 个完整计数组，有 3 次更新，准备 7 次，扩展 0 次，涉及 204 绑定 0 次。硬件 10 次完成，4 帧，手势及完整转换日志检查未通过。常驻 93974 毫秒期间 HID 上报、帧增量均为 0。F46fu 保留同一 v10，单独调整时钟识别来获得有效的桌面样本。

### F46fu 手势中断，分离不同来源

上次 F46ft 在 447696 毫秒 AUTORET，末次 466473 毫秒，退出阶段 VMERR=2。617 秒自动回 Android A，XID 15492，可用 253877.97 MiB。52 个可执行文件、两套 Metal 目录、A 桌面、root、Enforcing、GPT 和 B 镜像核对通过。无 UFSERR、BIOERR、VRERR 或 NOSPACE，TUR 一次 29/02。设置的上下文创建失败特征仍累计 3 份，本轮没有进入设置。

F46fu 保留 v10。自动上滑 204550 毫秒开始，204777 毫秒收到 SWIPE 1/4，停在第 5 帧。FTSCAN 通过 ACM 只传轮询次数与上报次数，不能由后者为 0 推出没有 SPI 读取。旧的结果 4 同时涵盖物理接触、无效读包和请求改变。

下一镜像的限时版将这些分开。SWGAP 仅记手势采样序号和读包状态，255 表示未完整读回。第一个异常暂停合成接触，下一次读到有效无接触报告后才继续，期间不追赶、不发移动。再遇异常或连续两个空轮询则释放并记录 8，请求改变记录 7。真实触控仍立即释放并记录 4，释放失败保留 6。UBSan 测试覆盖暂停恢复、物理抢占、重复异常、空轮询、请求撤销及原来的成功和失败路径。

### F46fv 捕获 4080 字节提交停顿

F46fu 在 447586 毫秒 AUTORET，465847 毫秒末次记录，约 618 秒回到 Android A。退出阶段 VMERR=1，TUR 一次 UA 29/02，存储错误与 NOSPACE 均为 0。XID 15766，可用 253743.37 MiB，B 回读、52 项与两版插件核对通过。

F46fv 使用 9b48389864976ca5aa63f1149a4eec71ff0b7048，产物 K70U-F46fv/boot.lab.bin。205026 毫秒 SWIPE 1/4 与物理触控同时出现。206 到 223 秒 USB 样本中断，恢复时作业 76、成功 75、失败 1，phase 6，fatal 0x40、fault 0、extract 0，4080/4096 字节、281 微秒。后续帧数超过 2200，成功数未增长，Home 预览仍有灰块和缺图。v10 记录准备 86、扩展 1，204 绑定的准备 55、扩展 0。没有证据表明缩小加载区是这些绘制缺图的主因。SSH 在线核对 v10、LS 52 和 IconState 41。自动回 A 桌面后 B 回读、GPT、root、Enforcing、52 个 APFS 文件和两版插件通过。XID 16012，可用 253608.36 MiB。TUR 一次 29/02，无 UFSERR、BIOERR、VRERR 或 NOSPACE，约 452.6 秒 VMERR=3。设置同类失败累计 3 份。

将 8/16 KiB 的末行保护延伸到 4 KiB，4032 字节及以下保持原跨度。4040 到 4096 要求同一可读 VMA 内有 8192 字节，容量不足拒绝提交，保持真实插入位置。Zig 主机 C 测试通过，包括同一 4080 字节命令在两页起点通过、在最后一页拒绝。仍须在真机上观测同类作业完成。

### F46fw 转向 16 KiB CPU 页

在独立的构建目录解析 24B156，ARM64_16K_PAGES=1，NATIVE_CS_HASH_CACHE=0。对照核心 988d8af 的 16K 补丁，停用仅适用于 4 KiB 的 ROTHKO_USER_VA43。start.o、startup.o、ubc_subr.o 三份命令记录均有 16K 宏且未启用旧 VA43，ubc_subr.o 的派生缓存为 0。用 LLVM 58c46ba 和 cctools-port 3e694ee 单独编译 libLTO 与 ld64，arm64e LTO 目标文件测试通过。开发、RELEASE LTO 对照、布局审计、预链接与报告均要求 16 KiB，禁止沿用原有 4 KiB 对照。首轮完整链接和实机结果另记。

ArmCpu 逐核采集 TGran16 与 TG1/TG0。默认 IOSurface 按 CPU 页分配，Mali 物理掩码与内核分配容量按 CPU 页对齐，清零整页后向用户保留原有逻辑长度。GPU 查段、LPAE 与 CSF 仍用 4 KiB。C 测试覆盖两个非连续 CPU 页的七个 GPU 子页以及未映射的 4 KiB 尾部。命令环计数审计允许 4080/8192 保护，按成功总量核对，单独验证已观察到的超过 4096 字节的命令。细节见 [CPU 页大小](cpu-pages.md)。

### F46fw 预链接与 G720 参考实现核对

开发内核 25372320 字节。首次验证脚本在错误的目录找签名模式文件，改为直接核对三份编译命令，包括分开传递的 -D 与参数。对同一链接产物重新检查，内核符号、UFS 过滤器、Metal、限时返回与逐核标记均通过。24B156 的预链接规则还有一个旧适配。[diting 固定版本](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/patches/components-ios27/xnuprelink-conservative-reference.patch)给地址 0xfffffe0008143ee0 指定了仅在 4 KiB 编译的 _unixnu_kernel_stack_shift。实查原始目标为 0xfffffe0007e00d40。按 arm_init.c，当前内存配置的原生 PAGE_SHIFT_CONST 在早期初始化为 14。仅在临时匹配器中恢复这一处原生符号，核对原始 fixup、单一位置、符号唯一性及偏移。旧报告、未知地址或带额外偏移均拒绝。新回归测试通过。

**资料核对。** 下列结论区分参考机记录与本机可复现的结果。

- [TB375FC 对显示、缓存与缩小渲染区的记录](https://github.com/billyham07/hakios-tb375fc/blob/d8e9ec93a9be0beb843c45ab127c5e2e0ccdeda4/docs/gpu.md#L38-L53)写明按 scissor 缩小主屏渲染区未实施。v10 的 55 次 204 绑定候选也没有触发扩区。不能由此认定缺图根因。该机的[作业后刷缓存](https://github.com/billyham07/hakios-tb375fc/blob/d8e9ec93a9be0beb843c45ab127c5e2e0ccdeda4/devices/tb375fc/drivers/gpu/tb375fc_mali.cpp#L2083-L2106)更值得单测。K70U 已在停止作业组后请求 0x3304 并等待，用户态对特定可见性查询及带显式信号的路径也会清缓存。下一步仅改变普通渲染批次在结束前的等待和 L2、LSC 写回，保留完成后检查。
- [Klimt 提交](https://github.com/emptinens/hakios-klimt/blob/982e63d73ef3f167983679a01226e5314e1955fb/drivers/board/mali.c#L3370-L3400)及 [dijun 的虚拟客户端](https://github.com/ayyy7128/UniXNU-dijun/blob/f84a91bfaf457ca168066613d3bf373af2b4dfdf/drivers/XringMaliCsf/JinghuMaliCsf.cpp#L10-L24)可参考。K70U 当前仅复用同一客户端的供电与 AS0 会话，仍在 ecmWorker 逐次启停 CS/CSG。先测单队列常驻环、跨尾部、同步、超时隔离与关闭清理，再考虑多进程。区分 [CSG 恢复](https://github.com/emptinens/hakios-klimt/blob/982e63d73ef3f167983679a01226e5314e1955fb/drivers/board/mali.c#L1555-L1578)与新作业提交，勿复用异板中断号或调频命令。
- [Klimt 的 TILER_OOM 判据](https://github.com/emptinens/hakios-klimt/blob/982e63d73ef3f167983679a01226e5314e1955fb/drivers/board/mali.c#L3702-L3749)是 CS_REQ、CS_ACK 的 bit 26 不同。F46fv 失败时 CS_ACK 为 0x40000001，bit 30 为 1。未同步采集 bit 26 的请求变化，无法定性为耗尽。扩堆前应实测请求差异、堆上限及释放路径。
- [真我 GT7 的写入种子](https://github.com/songyingqi12321/mtk-dimensity-ios-xnu/blob/6ddd719779eae66210d6b30e01802710fe269f31/patches/xnu-12377/added/iokit/Kernel/BoardMali.cpp#L537-L605)适用于有写入协议的 IOSurface。保留地址可直接修改的共享缓冲区仍需同步。移除 RGhA 逐像素比对前要验证绑定的是同一帧、轮换无错、完成后才交给显示且不会提前复用。首帧总时间不等于着色器编译耗时，异板帧率不能直接套用。
- [PJH110 USB](https://github.com/daoli886/UniXNU-pjh110/blob/45293110c53d3518eae0d8234d35f2060599677b/soc/mt6896/drivers/MtkUsb/Pjh110UsbSerial.cpp#L1262-L1273)有 SEND_BREAK 请求，[处理函数](https://github.com/daoli886/UniXNU-pjh110/blob/45293110c53d3518eae0d8234d35f2060599677b/soc/mt6896/drivers/MtkUsb/Pjh110UsbSerial.cpp#L1658-L1671)直达 PSCI SYSTEM_RESET。该文件未找到 1200 波特率触发条件。K70U 保留独立线程走 BSD 关机、同步与卸载，日常版保持常驻。

### F46fw 真机页表验收

运行 `python scripts/entry/check_native_pages.py PMSG`。单次启动中，要求 VMSTART 和 VMABI 一致、TG0=2，八核各有一条 CPUPAGE、TGran16 支持 16 KiB 且 TG1=1、TG0=2，末次 CPUS 显示 7 个从核和 0xff 定时器位图。此项单独验收页表，不能代替桌面或 GPU 检查。用 F46fv 的真机日志验证会拒绝 4 KiB，合成样本另覆盖漏核、重复、错误 TG1、无能力、无定时器与混入两次启动。入口脚本 140 个测试全部通过。

### 0017 仅供 G720 渲染末尾刷缓存的对照实验

在 0016 基础上，`build_metal_bundle.py --render-postflush` 可选开启 v12 的流内写回。单独片元流等候绘制和同步槽后、释放资源前调用已有的 emit_host_visible_cache_flush。已为可见性查询刷新的路径跳过。组合批次清完等待掩码后，仅有渲染且末项未显式发信号时追加。两处各预留四个指令字，不改变 KMD 的 0x3304、等待和失败隔离。默认关闭。

用指定 SDK 和固定 Mesa 合编 30 个原生单元、4 个 Objective-C++ 单元。v11 未签名 MH_BUNDLE 正文 8363384 字节。对照两份 arm64e 符号表与 BL 指令，指向 emit_host_visible_cache_flush 的直接调用点，独立片元路径 0→1，组合批次 3→4，独立计算路径 0→0。此为链接验证，尚未上机。云端临时目录已删除。F46fw 继续使用原来签名的 v10，不应用本实验。

### F46fw 16 KiB 严格预链接通过

宿主源码基于 ef2a98ea09ae609024780f33c2278201941258f2 的开发内核、c3322f6c5650b96129951a7f5b8f558a28da9072 的原生页偏移适配与本段七项配对。对照内核的构建记录显示 ARM64_16K_PAGES=1、NATIVE_CS_HASH_CACHE=0。上游构建器仅在不运行的 RELEASE 对照副本排除 67 个缺少实现的强制导出，重链得到 17272392 字节。开发内核导出未改。

首次配对有 8 处未解析，分属 AppleARMPlatform、APFS、IOHIDFamily 和 IOStorageFamily，共 7 个不同函数。核对五个不同历史开发内核的同一份 24B156 匹配记录，每个原始函数名及零偏移都一致。六个由 reference-verified 得出，一个由 calls 得出，后者调用了 kern_stack_snapshot_internal。新步骤逐项核对原始函数完整摘要、边界、原始 fixup、两份新内核的唯一具名入口，并拒绝重复绑定或冲突。不依靠函数顺序。沿用输入摘要与参考校验通过的本次配对文件，补齐 7 项。最终 MH_FILESET 为 95993856 字节，page_size=16384，缺失与存根皆空。264 条原生到原厂分支中，原有 214 条与基准一致，另 50 条仅来自 IOHIDFamily。

F46fw.offline.bin 为 50827264 字节，解包核对六项模块表和 v10 插件标识。沿用 23052cf、7744 MiB 窗口和 256 GiB Data，不改分区。此时只有构建结果。

### F46fw 真机通过八核 16 KiB，显示服务未发布

基于 f2873de18881c5ea43fe2f6ff72e8680c78c18ea，核对目标、GPT 主备、Android 映射、A 槽、B 原镜像和新 AVB 后，仅写 boot_b（sdc70，4 KiB LBA 445696..462079），64 MiB 全量回读相同。未改分区。启动后 check_native_pages.py 在同一份 pmsg 中确认 8 个 TGran16=1、TG0=2、TG1=1、用户 47 位、内核 39 位，7 个从核和 0xff 定时器。WINDOW 在 25.254 秒。81/81 个缓存分片有读取。

**最早失败。** 两次 FBMAP 均通过对齐检查，但 FBPAGE 在第 3305 个 4 KiB 偏移处失败。没有 PANEL，MOBILE 的 1、2 阶段状态均为 1，未发布 IOMobileFramebuffer。三次 SpringBoard 执行均发生 SIGTRAP，11 项栈完全相同。用本地 24B156 缓存核对，按 16 KiB 步进扫描候选 slide，只有一处同时匹配 BRK #0 与至少 4 处直接调用，实有 7 处。FrontBoardServices+0x27be4 紧跟 count 检查，空集合跳到 +0x27f54，调用 +0x979ac，断言为 [displays count] > 0，最终在 +0x97a5c 停下。SSH 启动成功，后续与大批子进程一起收到信号 9，128 条同类退出，未见独立签名失败证据。GPU 作业与提交帧均为零。本轮不能评价 v10 环尾修复。

设备自行回 A，没有观测到 AUTORET，不计作 360 秒计时验证。Android 桌面、root、SELinux Enforcing、GPT、B 整区摘要及 256 GiB Data 均复查通过。XID 16012→16050，剩余约 253667 MiB，52 个暂存应用可执行文件和 v9/v10 两组插件三件逐字节一致。没有本轮 LS 桌面计数。TURUA 29/02 一次，UFSERR、BIOERR、VRERR、NOSPACE、K70PAN 均为零。历史 Preferences 同一断点仍有三份，本轮未启动设置。云端临时固件、生成的私有输入和本轮内核已清理，三台实例状态均已查到 TERMINATED。

### F46fx 让早期 I/O 虚拟地址预留覆盖整段映射

0076 修正 arm/io_map.c 在 STARTUP_SUB_KMEM 之前的游标。原函数用 round_page(size + start_offset) 映射，却只按 round_page(size) 预留。主层物理起点在 16 KiB 页内偏 0x3000，行跨度 4992，共 2712 行，长度 0xce9400。控制台传入 0xcec000，实际映射长 0xcf0000，旧游标从像素首地址算只留到 0xce9000。最后 1024 字节进入可能被下一映射重用的页。这个边界与 F46fw 两次 FBPAGE 的第 3305 个偏移相同。仅将游标改为加已经计算好的 alloc_size。两层逐 4 KiB 的地址校验、WCOMB、初始化后的 kmem 分支及 Mali 页表均不变。

用本次构建树实际 io_map 的早期分支做宿主 UBSan 测试，以记录映射末端的函数替代 pmap 写入。在 4 KiB 和 16 KiB 下遍历每个 4 KiB 页内偏移、长度 1 至两页加 1、两种内存属性，278538 组均通过。旧游标在其中 98304 组不足。再跟一次连续映射，16 KiB 下主层和紧密层的有效末端分别留下 15360、11904 字节。实机验收仍需 PANEL、MOBILE、首帧与持续作业。

### 16 KiB 和显示分开检查

8b492de 的固定输入回放为 179 个补丁，页大小 16384。F46fx 完成严格预链接和六个模块标识核验。缺失与存根均为零，264 条分支检查通过。产物 50827264 字节。此次继续用 v10。

check_native_pages.py 增加 --scanout。先核对八核，再要求两层显存读回一致、IOSurface 建立、显示属性发布、服务启动，最后有非黑且完整脉冲的 MCOMMIT。首次启动图的脉冲 5 不算帧完成。F46fv 的显示部分单独通过，页表不通过。F46fw 页表通过，显示在 3305 位置被拒绝。入口脚本 141 个测试通过，包含缺少任一步、顺序错误、回读不符、部分脉冲、黑帧与后续页错误。

### F46fx 在 16 KiB 上恢复锁屏和 G720 提交

构建依据 8b492de78ff1499bf6655008ca2acd8f53a11b2f。0076 在构建机传输时保留了三行空白上下文，入库时缩减了空白上下文，应用后的代码相同。DEVELOPMENT 的 io_map.o 已重新生成。核对指定实验机、A 槽 root、GPT 主备、Android 映射、原 B、v3 检查点、AVB、扇区和长度。只写 sdc70 的 445696..462079（4 KiB），64 MiB 完整回读一致。用硬件 fastboot 确认 A 健康、B 待试，切到 B。F46fx 仍用 v10。

WINDOW 在 25.168 秒。LSRENAME 两条在 101.139 和 101.303 秒。首帧在 111.166 秒，非黑 47973。上一轮 4 KiB 的 F46fv 首帧在 197.849 秒，不能从单次比较分离页大小、缓存及启动负载影响。USB 预览确认锁屏时钟和白条。完整抓取的 305 组图标计数有两次更新，准备 7 次，扩展 0 次，未见 204 绑定。10 笔 G720 作业全部完成，4 笔较大，最大 13464 字节，最长 22616 微秒，没有触发环尾保护。3 次 MSCAN 早晚读回和预览检查无差异。不能外推到 Home 或此前的 4080 字节失败。

两个 HID 上滑在 142.205..142.510、157.216..157.381 秒完成，未引起显示变化。随后两次水平滑动的场景检查拒绝注入。常驻 92414 毫秒期间扫描 10375 次，未收到物理 HID 报告。试验日志的前四个 RGhA 候选均匹配、非黑且脉冲 3，116.255 秒的第 5 个候选未配对。check_conversion_log 与 check_lab_swipe 未通过，未将已有前缀当作全程验证。F46fp 也有相同的两次完整上滑记录，后续首个物理报告与首次新帧在同一次 USB 采样。自动上报成功不能证明 SpringBoard 已处理手势。

固定主机密钥的 USB SSH 登录可用。挂载 /Applications 的只读 bindfs 有 52 个目标，LS 确认 52/52，无占位。IconState 有 41 个目标，DesiredIconState 有 43 个，均为两页。仍然缺少 7 个海报入口、Camera、Bridge、News、TVRemote。两个能力值都是 0，News 仍 restricted。扩展只读挂载 nmm-next，逐字节核对 v10 的 8434048 字节正文和两份元数据。外置 v11 已在本地签名，离线按候选摘要核对每个代码页及特殊槽，未添加权限。与 v9、v10 元数据一致。未写入手机，未改变仓库的 v10 选择。

单次 pmsg 在 de84933 的 --scanout 检查通过。八核两套页表均为 16 KiB，两个 FBMAP 后无 FBPAGE，主层和紧密层均读回 51849，MOBILE 9、16、12 成功。前三帧和第 4 帧均为脉冲 3。TURUA 一次 29/02，UFSERR、BIOERR、VRERR、NOSPACE、APPTRAP、APPFAULT、VMERR 均为 0。385.073 秒的最后一组 USB 样本无错误，385.243 秒记录 AUTORET。约 527 秒确认自动回 A，桌面、root、Enforcing、GPT、B 整区校验相符。XID 16050→16653，剩余约 253454 MiB，52 个可执行文件及两套插件六个文件均复验相同。历史设置上下文失败仍为 3 份，未触发新一轮设置测试。临时私有输入和本轮云端产物已清除，三台实例均为 TERMINATED。

**关机没有通过。** pmsg 尾部有一条 K70PAN，格式唯一对应固定 XNU 的 osfmk/kern/timeout.c 中 kern_timeout_try_panic。K70ROOT 在启动时已平衡，但没有 K70VFS 或 K70BUF 完成标记。旧日志不包含超时类型、参数和触发时刻。最后一份 USB 和 AUTORET 均已正常到达，不能断言 vfs_unmountall 本身触发了超时，亦不能因最终回到 A 就判为干净关机。

### 0077 区分回槽、VFS 完成和内核超时

在 DEVELOPMENT 且启用 24B156 诊断的 XNU 中，记录普通关机进入交换区停机、第一轮进程退出、sync、根卸载通知、第一轮卸载、驱动退出通知、末轮进程退出的顺序。最终卸载返回及缓冲检查仍由 0074 记录。只有在 kern_timeout_try_panic 已经决定 panic 时才写 K70TIME，类型 1/2/3/4 分别对应禁止抢占、中断、MMIO 和锁。仅记录类型以及总计、净计和阈值的微秒数，不记录 prefix、payload、物理地址或寄存器。不改变超时设定、panic、卸载或重启路径。

check_native_pages.py --scanout --shutdown 分别检查页表、可见脉冲、按序关机、缓冲空闲、无 panic 和复位记录 CRC。F46fx 只通过前两项。拒绝缺阶段、重复、乱序、尾部多余数据、忙缓冲和超时。入口脚本 142 项通过。

### F46fy 提早检查首个锁屏画面

F46fx 的首帧距 WINDOW 85.998 秒，原首次上滑从第 117 秒开始。F46fy 限时镜像在第 87、92、97 秒也检查一次首帧条件，保留原 117、122、127 秒的后备检查。仍需当前 SpringBoard、backboardd、有效的锁屏画面与触控绑定。一旦接受，后面的首次手势机会全部取消。原有短上滑仍只限完全相同的锁屏帧，失败或物理触控仍终止。不会增加最大手势数。不改变日常常驻模式。保留 v10，单独验证首个手势离首帧更近时能否产生下一次合成。

0077 版本 b713b52 的 180 个固定补丁回放通过。Zig C++17 的时序、物理抢占、屏幕检查及撤销测试通过。主机检查可分辨新旧时间，拒绝 82、102、107 秒的额外时刻。入口 142 项测试通过。

### F46fy 首笔同步提交超时、用户库回退和退出阶段

实测 f9b27905bac1edd48df5b0090da5da395fa7d103 的 K70U-F46fy/boot.lab.bin。核对指定设备、A 槽 root、GPT 主备、Android 映射、原 B、APFS、AVB 与目标范围后只写 sdc70 的 445696..462079（4 KiB LBA），64 MiB 完整回读相符。16 KiB 八核和 --scanout 通过，两个显示层读回均为 51849。第 4 帧首次有非黑像素，前后多次在黑帧和锁屏间切换。40 次帧变化期间只有一次 GPU 完成，未取得桌面，三个定时上滑步骤均未通过现场条件。

首个同步提交在 40804563 微秒发布，66911547 微秒才被取走，排队 26106984 微秒。MLIVE 91 的方法 16 返回错误 9，超过 GROUP_SUBMIT 同步等待上限 5 秒。MRUN 66921055..66930324，执行 9269 微秒。MLIVECMP error=0 fault_flags=0，无 MRETURN。硬件在调用方超时后才完成。第一个请求在 USB 线程的 45 秒空闲等待期内到来，无法唤起 GPUEB。

只读挂载和 52 个目录均在，在线 LS 却为 0/52，52 个全是占位，IconState 仍有 41 项。F46fx 结束时用户库为 11501568 字节，0072 的完整库只接受 11489280 字节。F46fy 报 APPLS phase=5 error=22，随后只有三次用户库 LSRENAME。回读用户库 10158080 字节，只剩 1 条目标路径，系统库 11461864 字节仍有 52 条。前次完整用户库的长度恰好等于将旧完整长度向上取整到 16 KiB。下一步检查独立轮换槽并保留小库和旧完整库。需分别验证在线注册和下一次启动，不能用布局或路径数替代。

385.345 秒 AUTORET，约 528 秒自动回 A，桌面、root、Enforcing、GPT、整区摘要正常。--shutdown 失败。K70DOWN 到 processes，尚未见 sync，K70TIME 类型 1，gross 11091、net 11049、limit 9230 微秒，随后 K70PAN。尚无法确定禁止抢占的代码位置。TURUA 29/02 一次，UFSERR、BIOERR、VRERR、NOSPACE、APPFAULT、APPTRAP、VMERR 均为零。XID 16653→17378，剩余 253391 MiB。52 个正文和 v9/v10 两套插件文件匹配。图标生成失败累计 107，设置相同特征断点仍为 3，无新样本。

### F46fz 首次请求唤起 GPUEB

保留 v10、16 KiB 页表、5 秒同步等待和空闲 45 秒后探测。仅在单消费者看到已发布的提交时提前启动一次握手，关闭请求不触发。电源检查、握手成功才取出作业的条件和超时不变。K70GPU 记录 submit 或 timer。C++17 模拟早到请求、单次发信和应答通过，入口脚本 143 项通过。实机需对照 MPOST、MRUN、MRETURN 与连续提交数。

### 0078 独立保留 16 KiB 的 LaunchServices 完整用户库

F46fx 回读的 11501568 字节等于 roundup(11489280, 16384)。在 gen=3 且 PAGE_SIZE 为 16384 时，只为这个精确长度增加一个同卷轮换目标 .rothko-24B156-ls-full16-last。原始备份、10158080 字节的小库和 11489280 字节的完整库仍用各自路径。原有专用 Data、实验模式、完整应用标记、唯一 v2 叶节点、元数据、已完成首次轮换等检查保留。不触及系统库和桌面布局。拒绝用任意页倍数判断库有效。

实测前的验证包括将 0078 应用到 0077 的实际 kern_exec.c，GCC 加 UBSan 编译抽出的真实函数。模拟 4/16 KiB、独立旧库、先决条件、所有者、模式、硬链接、错误长度、重复目录、copyout 与重命名失败均通过。APFS 离线检查新增独立的完整库长度、路径与 inode 别名核对。入口脚本 145 项通过。F46fz 不包含 0078，后续须从完整用户库再次启动，看到 phase=2 并在线确认 52 个非占位。

### F46fz 实机在 16 KiB 进入桌面，v10 对照

K70U-F46fz/boot.lab.bin 对应 c2dab7e9490feb3c0077b0591176bfa9dca50c59，不含 0078。已核对目标机、A 槽 root、主备 GPT、映射、XID、原 B、AVB、扇区与容量，单写 sdc70（4 KiB LBA 445696..462079），64 MiB 完整回读通过。第 69 秒 GPUEB 已启用，尚无提交。101.219 秒系统库和 101.386 秒用户库各一次 LSRENAME，111.344 秒首帧，112.533 秒 SWIPE 1 开始。只捕获其开始行，未捕获结束行。随后 USB 预览明确显示主屏，物理报告数始终为 0。第 2、3 步各有两行记录。check_lab_swipe 不通过。

第 131 帧主屏有 14 个名称和灰色占位底图。第 312 和 652 帧，设置、备忘录、地图和 Dock 四个图标能辨认，时钟有指针，大部分名称上方变黑。在线 LS 52/52，placeholder=0，IconState 41 个目标、DesiredIconState 43 个。不能将缺少图像等同于 LS 占位。前八个 RGhA 候选全部匹配并完成脉冲。258 个 MSCAN 分离样本全一致，125 对相邻。204 方形纹理共绑定 901 次，相关显示绘制 859 次，局部裁剪 550 次，扩区 2 次。

插件传输前最后一组计数确认 754/754 笔成功，9 笔边界保护全部通过。USB 采样在 212.3 至 336.5 秒间暂停。恢复首组跨过一次完成，stage=1752 而 live=1753，初段日志单独审计不能通过末组一致性校验。按时间顺序加上 SSH 核对后的后一段，check_metal_live.audit(require_guard=True) 通过，385.020 秒累计 2130/2130 成功，107 笔大作业，最长 21987 微秒，最大 26120 字节。check_resident 拒绝中断的采样。AUTORET 在 385.583 秒。

固定主机密钥的 USB SSH 核对 v10 正文与元数据及 nmm-next 只读覆盖，核对未挂载 nmm 的真实目录、可写、无符号链接和 v9 原文，才写入独立编译签名的 v11。103 秒完成 v11 三文件与 v10 原文的再次逐字节读取。F46fz 始终运行 v10，未切换在线挂载。临时云端私有输入和本轮产物已清除，构建机已停，三台状态均为 TERMINATED。

### F46ga 选择渲染结束后刷新缓存的 v11

以 1b7685b 的 181 个固定补丁回放通过为基础，选择 nmm 的 v11。打包端对 v11 完整签名核对通过并拒绝 v9、v10。0017 在独立片元路径及含渲染通道的批次末尾补缓存清理和等待，已有查询回读清理或末项显式信号的相应路径不重复清理。不改变权限。观察桌面图像和增量绘制，独立复核 0078 是否在完整的 16 KiB 用户库上完成轮换。

F46fz 自动回 A 后确认 root、桌面、Enforcing、GPT、B 整区回读和 APFS v3。XID 17378→18226，剩余 253194 MiB。两份活动库路径均为 52，用户库 11501568 字节，系统库 11461864 字节。52 个可执行文件及 v10、v11 共六个文件逐字节核对通过。历史设置断点 3，图标生成失败累计 108。

F46fz pmsg 的 APPLS phase=2，K70GPU 为 timer，首笔排队 642 微秒，硬件 10713 微秒，MRETURN 在完成后 28 微秒出现。未覆盖提前唤起分支。八核 16 KiB 与 --scanout 通过。TURUA 29/02 一次，UFSERR、BIOERR、VRERR、NOSPACE、APPFAULT、APPTRAP、VMERR 均为零。--shutdown 未通过，processes 之后、sync 之前出现 K70TIME type=1，gross 10332、net 10286、limit 9230 微秒，随后 K70PAN。

F46ga 的 XNU 合编、预链接、打包和本地窗口镜像核验通过，FD、7744 MiB、八核、v11 和六个身份一致。该镜像未刷入。临时私有输入和云端产物已删除。下一次上机直接使用同步修复版。

### F46gb 同步提交按 fence 返回，BUSY 后允许再次销毁

根据机主提供的 K70U-G720-fence-retry.patch 复现并整合。1b7685b 和 50850a2 的三个原文件相同，补丁原样通过 git apply --check。构建机以实际 C11 KMD、LPAE 以及从 Service 提取的 WAIT_SYNC 代码，分别运行旧实现、原补丁和整合版。关闭 core dump。旧版在同队列或另一队列抢先提交时均睡眠两次并返回 -9，重试销毁返回 -5，槽位和任务组仍各占用一个。原补丁和整合版均只睡一次就按原任务成功返回，销毁重试返回 0，两项占用均为 0。

整合版将等待判断提取到 RothkoMaliCsfFence.h。每轮在持有客户端锁时，以本次 group_id、subqueue_idx 和回复的 fence 为准。每次睡眠前释放组引用，不带裸组指针跨越解锁。继续使用同一 5000 毫秒绝对截止时间和原中断模式。即使超时或被中断，重新持锁后仍检查一次完成值。致命组状态返回故障。只有成功才调用 observeWait。关闭客户时仍等待当前在途作业排空。MFENCE 单独限八条，记录同步返回时另一笔仍在忙的情况，字段是已完成的 fence、原子队列编号和是否同组。常驻阶段仍过滤高频日志，未采到不能排除并发。

销毁只在 evict 返回 BUSY 时保留可重试状态。固件 TERMINATE 失败仍隔离组与槽位。close 对 DMA 资源的保护不变。当前 externalMethod 在 live_busy_ 为真时先拒绝写操作，直接调用 KMD 的复现不能证明桌面遇到了此路径。F46fy 的首笔在提交队列滞留 26 秒，与完成后重抢锁的窗口分开。

主机的 Phase-1、UBSan、9 个调度场景及 256 次双线程测试均通过。线程测试通过条件变量固定次序，让 B 在 A 能拿回互斥锁之前提交，覆盖同队列、其他队列和超时唤醒，也验证引用计数、无关唤醒、未完成、错误编号和真实致命位。驱动目录运行 python3 test_sync_reacquire.py，另以 C11 编译 RothkoMaliCsfKmd.c、RothkoMaliCsfLpae.c，再以 C++17、-pthread 链接两个对象和 test_submit_fence.cpp。入口脚本 145 项通过。

### F46gb 真机回读与 v11 桌面

K70U-F46gb/boot.lab.bin 对应 71774396b8640e41c758a9369235e9aaf29167c6。XNU 合编、预链接、窗口打包和解包检查通过。核对四个驱动文件、MFENCE、0078、v11 和八核 7744 MiB 配置，264 个分支已解析。核对目标、A 槽 root、主备 GPT、AVB、原 B、XID 和实际映射后只写 sdc70（4 KiB LBA 445696..462079），64 MiB 完整回读相符。云端临时私有输入与本次产物已删除，三台 VM 已核对为 TERMINATED。

八核 16 KiB，--scanout 通过。K70GPU 为 timer，首笔排队 1027 微秒，硬件 10685 微秒，完成后 35 微秒见 MRETURN。未见 MFENCE。现有日志无法确认是否真正发生了抢锁，主机回归与真机启动需分开判断。APPLS phase=2，系统和用户 LSRENAME 各一次，分别在 101.797 和 101.980 秒。111.943 秒首帧。第一步滑动在 112.453 至 112.754 秒，主屏出现。第二步返回 8，取消第三步。采集至第 270 秒时物理报告数 45。check_lab_swipe 失败。

USB SSH 核对 v11 正文 8434048 字节及元数据，在线 LS 注册 52、占位 0，IconState 41，DesiredIconState 43。第 92 和 1283 帧仍只有 FaceTime、时钟指针和 Dock 等可辨，14 个名称可见。第 465 帧与 F46fz 第 466 帧在预览第 75 至 1347 行中有 1261 行逐字节相同。0017 没解决图标缺图。前八个 RGhA 候选均匹配并完成脉冲。早段 65 个 MSCAN 样本含 28 对相邻帧，未发现不一致。

约 270 至 345 秒采集断开，恢复后取得 385.451 秒前的计数。仅按顺序合并计数，两段 check_metal_live.audit(require_guard=True) 共 1450/1450 成功，2/2 笔边界保护通过，141 笔大作业，最长 24287 微秒，最大 26144 字节。check_resident 未通过，缺连续采集和 AUTORET 行。204×204 采样绑定 863 次，RGBA16F 314 次、BGRA 0 次，其余 549 次须查实际描述符。带此类纹理的显示绘制 863 次，局部裁剪 452 次，扩区 1 次。

自动回到 Android A，确认桌面、root、Enforcing、GPT 与 B 读回。APFS v3 XID 18226→18489，剩余 253076 MiB。0078 首次轮换到 full16-last，含 52 个路径。活动用户库 11501568 字节、系统库 11461864 字节，各命中 52，52 个可执行文件和 v10、v11 六个文件回读一致。缓存 160 项，140 个关联，按紧密 RGBA16F 假设 86/86 个 204 候选有多数不透明彩色像素，涉及 43 个应用，不能据此确认绘制使用的纹理。图标生成失败累计 110，历史设置同签名断点仍为 3，本次未能关联新的崩溃栈。

TURUA 29/02 一次，UFSERR、BIOERR、VRERR、NOSPACE、APPFAULT、APPTRAP、VMERR 均为零。--shutdown 仍失败，processes 后、sync 前再次出现 K70TIME type=1，gross 10114、net 9701、limit 9230 微秒，随后 K70PAN。自动回槽成功不代表正常关机。

### F46gc 分辨采样纹理的实际格式

0018 仅统计片元非存储 204×204 绑定，优先使用视图格式，收集格式集合和 RGBA8、R8、RG8、10 位打包计数，以及视图覆盖、通道重排、分块、默认行距、预制描述符、缺少 GPU 地址的次数。五个 24 位掩码覆盖 0 到 119，范围外单独计数。无像素、指针或应用标识。保留 v11 的渲染后缓存清理，未改变绘制、调度或权限。

内核接受 48、56、72 个字的报告，短版尾部置零。实验 USB 184 至 187 对应 icmask、icview、iclayout、ictypes。按 158 至 169、182 至 187 顺序采样。check_icon_passes.py --formats 要求面积页、格式证据和至少两次完成计数更新，拒绝丢位、越界、缺页与乱序。跨页采样不原子，不强制各项和等于绑定总数。格式编号按固定 NativeMaliMetal 源码枚举解释。

本机 C++17 描述符与发布测试、入口 147 项通过。固定源码应用 18 份补丁，通过外部 SDK 合编 34 个单元并签名 v12。签名正文 8434048 字节，CodeDirectory 和两项元数据离线复核通过，远端临时编译目录已删除。本次尚未切换打包选择，v11 仍为活动版本。

### F46gc 记录抢占超时的调用点

0079 只在 DEVELOPMENT、ROTHKO_24B156 和 ROTHKO_WAKE_TRACE 下启用。XNU 已在抢占计时起点设置 TF_BACKTRACE，保留其三个返回点。仅在 kern_timeout_try_panic 已决定 panic 且类型为抢占时，额外取得结束端最多八帧。K70SITE 只记录从 vm_kernel_stext 算起的 ARM64 调用指令偏移（返回点减 4），剔除非对齐、映像区间外和超出 28 位的值。零表示缺失，不能当作命中的符号。使用同一次 DEVELOPMENT 合编的未剥离符号和 __TEXT 基址定位，不混用 RELEASE 参考映像。无原始地址、前缀、寄存器或参数。保留原阈值、判定和 panic。

在 ac9718f 的 timeout.c 与 kern_shutdown.c 上依次应用 0077 和 0079 通过。boot_trace 限定 s 三个、e 八个偏移，拒绝宽度异常和高位非零的字段，--shutdown 单独遇到 K70SITE 也会失败。入口测试 147 项通过。

### F46gb 再次启动并分开部署 v12

核对指定设备、A 状态、主备 GPT、B 范围和摘要、APFS XID 18489 后，直接复用已写入的 71774396b8640e41c758a9369235e9aaf29167c6 的 K70U-F46gb/boot.lab.bin，未再次刷写。系统和用户 LSRENAME 在 100.606、100.861 秒。首帧 110.508 秒。三步 SWIPE 各有开始和完成，第三步缺相邻采样，check_lab_swipe 拒绝。前八笔 RGhA 候选全部匹配并完成脉冲。早段 65 笔 MSCAN 含 33 对相邻帧，均匹配。第 179.656 秒采样时 GPU 完成 490/490 笔。LS 在线确认 52，0 个占位，IconState 41。

为传输插件暂停预览。固定主机密钥的 USB SSH 回读活动 v11 和元数据，确认 nmm 只读挂载、备用 nmm-next 未挂载、路径可写且无符号链接、v10 旧正文和元数据相符。写入 v12 的正文后再次回读三个文件及活动 v11。103 秒完成，活动 v11 未变。F46gc 选择 nmm-next 的 v12，打包签名和散列校验接受 v12、拒绝 v10 和 v11。

F46gc 第一次构建在 test_trace 的补丁顺序检查停下。已在 series 增加 0079，遗漏 scripts/resolve-iphone.py 的固定列表。补全该列表，逐项核对 79 个设备补丁顺序和文件存在性通过。保留原有校验。

F46gb 第二次的两段 GPU 计数按时间顺序审计到 384.460 秒，共 2116/2116 成功，118 笔大作业，最长 20416 微秒，最大 26144 字节，无保护边界样本。两段之间的插件传输中断采样，不能用于常驻验收。204×204 绑定共 658，RGBA16F 157，BGRA 0。AUTORET 在 385.502 秒，随后自动回 Android A，确认桌面、root、Enforcing、B 摘要、GPT、APFS v3。XID 18489→18769，剩余 252925 MiB。52 个可执行文件和 v11、v12 的六个文件逐字节核对通过，用户库、系统库和 full16-last 均有 52 个路径。图标生成失败累计 112，历史设置断点仍为 3。未得到新的设置断点栈。

第二次 --scanout 通过，首笔排队 604 微秒、硬件 10734 微秒、完成至观察 30 微秒。MFENCE 仍为零。TURUA 29/02 一次，无 UFSERR、BIOERR、VRERR、NOSPACE、APPFAULT、APPTRAP、VMERR。--shutdown 仍失败，processes 后 type=1，gross 12068、net 11720、limit 9230 微秒，接 K70PAN。

### F46gc 合编与 B 槽回读

K70U-F46gc/boot.lab.bin 对应 6cb3d47e2bb5bfa78419f9d402d2c07915b6f302。构建重试通过 test_trace，补丁回放到 0079。九个等待场景、256 次双线程测试、Phase-1 销毁重试及 UBSan 全通过。核对四项输入与版本相符，独立核对 16 KiB 页、264 个分支、无缺失或占位、MFENCE、K70SITE、0078、定时回槽、v12 唯一身份和六项信任记录。留存同次 DEVELOPMENT 的本地相对符号索引。下载 354 个差异块，合成 50827264 字节并核对云端摘要，完成本地签名。

核对目标机、Android A、root、GPT 主备、实际映射、容量、XID、B 验证链和旧镜像后，单写 sdc70（4 KiB LBA 445696..462079），64 MiB 完整回读相符，移除本机传输临时文件。云端临时固件、生成物及预链接产物已清理，指定构建机已停，三台状态均为 TERMINATED。

### F46gc 真机识别全部 204 绑定，设置白屏后返回桌面

K70U-F46gc/boot.lab.bin 对应 6cb3d47e2bb5bfa78419f9d402d2c07915b6f302。系统库在 100.415 秒、用户库在 100.691 秒各一次 LSRENAME。110.613 秒首帧。第一步 SWIPE 在 112.452 秒开始，112.755 秒因物理输入返回 4，取消后续手势，check_lab_swipe 不通过。USB 预览可见主屏。前八个 RGhA 候选均匹配并完成脉冲。早段 57 个 MSCAN 样本含 28 对相邻，未检出差异。USB SSH 确认 52 个目标注册，无 LS 占位。IconState 命中 41，DesiredIconState 命中 43。只读覆盖为 nmm-next，活动 v12 正文和元数据均与本机构建相符。

check_icon_passes.py --formats 早段 300 组、45 次完成计数更新。合并传输前后两段的计数共 323 组，68 次更新。末组 384.922 秒，五个掩码为 18、0、0、0、0。固定枚举编号 1 为 RGBA8_UNORM、4 为 RGBA16_FLOAT。622 次 204×204 片元采样绑定中分别有 286、336 次，均为预生成描述符。无分块、视图覆盖、重排、缺失 GPU 地址、错位、默认行距或非零偏移。显示绘制命中 622，局部裁剪 208。没有逐纹理身份，不能把 v11 的差值直接算成某一格式，或断定预生成描述符有错。

对照 USB 预览的 14 个名称，中心列 x 取 69、226、384、541，中心行 y 从 128 起每行加 189。名称区在中心下方 47 像素，比较 70×18 区块，图标取中心 52×52。第 24、38、54、68 帧的 12 个图标中心均为纯灰（预览 RGB 156、158、156）。第 86 帧这 12 个区域变为全黑，FaceTime、时钟和四个 Dock 图标仍有内容，14 个名称区与第 68 帧相同。第 68 至 86 帧的预览时刻为 120.365 至 121.902 秒，前后统计差值为 17 次 RGBA8 和 8 次 RGBA16F，局部 204 绘制增加 16 次，扩区增加 0 次。已缩小到图像替换时段，待核对采样输入和片元输出。

机主确认白屏发生在打开设置后。第 340 帧预览几乎全白，第 341 帧复用第 340 帧的像素。162.660 秒至 220.689 秒只观察到一帧更新。266.739 至 272.934 秒间触摸计数由 347 增至 439，界面仍近乎全白。329.404 秒 APPTRAP=0，330.170 秒 APPTRAP=1，330.178 秒读到图标宽高各 28 点。331.804 秒第 378 帧已重新匹配主屏名称。App Store 上方也出现非黑内容。帧号、服务采样和 GPU 完成数前进不能证明应用可操作。

传输前 check_resident 连续 128648 毫秒，159 轮，SpringBoard 和 backboardd 采样时钟均前进 120 秒，VST=2。触控子区间 118661 毫秒，13215 次轮询，无空转区间，92 个 HID 报告，帧增量 60。APPTRAP 从 0 增到 1。两段仅合并 GPU 计数，check_metal_live.audit(require_guard=True) 通过，共 803/803 成功，6/6 笔边界保护通过，190 笔大作业，最长 23720 微秒，最大 52520 字节。385.495 秒 AUTORET。

F46gc 确认 Android A 桌面、root、Enforcing、主备 GPT、B 摘要、52 项可执行文件及 v11、v12 六个文件正确。回槽中主机采集曾中断，恢复后确认 A，未测得完整回槽耗时。APFS v3 XID 18769→19109，剩余 252805 MiB，活动用户库 11501568 字节、系统库 11461864 字节及 full16-last 均命中 52。诊断候选 322，跳过 1。图标生成失败累计 119，SpringBoard 32、设置 25、其他 62。相比本次启动前多 2 次 SpringBoard 和 5 次设置的图像生成失败。同签名设置断点从 3 增到 4，均在 _IconServices_SwiftUI+0x5eec。新增一组同进程的 5 次失败在断点前 184810.3 至 184025.5 毫秒。USB 采到了 APPTRAP，常驻阶段的 pmsg 未保留其栈，不能逐帧关联。生成失败、长时间白屏和断点的因果关系仍待证实。

八核 16 KiB、--scanout 通过，首笔排队 896 微秒，硬件 10791 微秒，观察延迟 37 微秒。未见 MFENCE。TURUA 一次 29/02，UFSERR、BIOERR、VRERR、NOSPACE、APPFAULT、VMERR 均为 0。--shutdown 失败，processes 后 type=1，gross 11066、net 10885、limit 9230 微秒，K70PAN。0079 首次记录到 K70SITE。

按 F46gc 的 DEVELOPMENT 符号表与预链接内核 __TEXT_EXEC 相对 __TEXT 的布局差校正 0x3188000。在解压后的窗口内，两处指向 backtrace 的 ARM64 BL 共同确定了唯一的代码位置，11 个调用点均核实为预期目标。起点 pmap_remove_options_internal+0x74 调用 _disable_preemption，终点同函数 +0x1e8 调用 _enable_preemption，紧接在 +0x1e4 的 lck_rw_unlock_exclusive 之后。上层为 pmap_remove_options、vm_map_delete_handle_entry、vm_map_delete_and_iunlock_internal、vm_map_terminate、task_terminate_internal。锁等待和锁内工作各耗时多少仍未知。

### F46gd 约束 16 KiB 用户 pmap 的单批释放范围

第一次 0080 在原始 ac9718f 通过，但在完整构建时未能应用。先前推断的 2048 叶项是页表容量。实际基线有 UniXNU 的 arm64-pmap-remove-batch.patch，已经对 ARM64 使用 128 叶项。F46gc 的 pmap_remove_options+0x74 左移 7 位也印证了 128 项。第一次实验未生成可刷镜像。

修订的 0080 只对 Rothko 24B156、ARM_PGSHIFT=14、非参考镜像的用户 pmap 生效。将上限由 128 叶项（2 MiB）降到 32（512 KiB），保持原有 L2 边界和 end 约束，以内层实际返回的地址续跑。内核与嵌套映射、单页操作、页表释放、TLB 同步、待抢占检查、调度阈值和 panic 均未改动。单批页数有界不能排除锁等待时间过长。

scripts/resolve-iphone.py 和 series 的 80 项设备补丁一一相符。原始源码运行 python -B drivers/RothkoRamMedia/Test/test_pmap_remove.py XNU zig cc --core CORE，先应用公共补丁再应用 0080，或直接在实际构建树上运行并省略 --core。测试提取真实循环，覆盖当前 16 KiB、4 KiB、参考构建和其他设备配置，遍历一个页表内所有起始叶项，检查 0、1、2、127、128、129、2047、2048、2049、4105 页请求及每次仅处理 17 页的提前返回。仅验证每批端点和前进，不模拟实际锁、页表或耗时。

F46gd（`7635523`，`K70U-F46gd/boot.lab.bin`）真机运行至 385.805 秒触发 `AUTORET`（ACM 时间 412.883 秒，`MCUSTEP 45=1` 于 413.776 秒，ACM 于 463.217 秒断开）并自动回到 Android A。`gd-pmsg.bin`（105305 字节，单次启动）通过 `check_native_pages.py --scanout`：八核 16 KiB、`TG0=2 TG1=1`、user 47 位 / kernel 39 位、`timers=0xff`、N12 回读匹配、首笔非黑完整脉冲 `#1`。

0080 消除了关机时的 `K70TIME type=1` 抢占超时：`K70PAN`、`K70TIME`、`K70SITE`、`K70DAT` 均为 0，全部 10 项关机标记依次完成：`K70ROOT: balanced` → `K70DOWN: swap` → `processes` → `sync` → `notify` → `volumes` → `dexts` → `final` → `K70VFS: final pass returned` → `K70BUF: idle`。在 `dexts` 与 `final` 之间记录到 1 条 `VMERR`（`us32=389461327 pid=113 available_pages=457719 vpage=0x1907bc prot=5 type=4 error=10`）。`check_native_pages.py --shutdown` 仍以 `missing sealed reset log` 退出 2，原因在于驻留专用 Data 调试配置（`ROTHKO_DEDICATED_DATA && ROTHKO_RESIDENT && ROTHKO_LAB_ECM`）按 `BootTrace.cpp` 在 `CLEAN` 时停止喂狗等待复位，不写入 `F44:R[45]:crc` 封尾记录。`TURUA` 一次 `29/02`，`UFSERR`、`VRERR`、`BIOERR`、`NOSPACE`、`APPFAULT` 均为 0，USB `APPTRAP=2`、`VMERR=1`。

`gd.log`（990206 字节，187 张唯一帧）显示 `csflive` 2229/2229 成功、`failed=0`、`large=157`、`max_us=20137`、`extended=0`、`recovered=0`、`fatal=0x0`、`fault=0x0`、`mmu_irq=0x0`；`check_metal_live.py` 因上述关机期 `vmerr=1` 报 `kernel or VM errors`。`v12` 描述符统计与 `F46gc` 一致：`icmask fmt0=18`、`rgba8=506`、`half=423`、`size204=929`、`baked=929`、`missingVa=0`、`tiled=0`、`override=0`、`swizzle=0`。视觉上，`frame-57`（`size204=333 half=55 rgba8=278 partial204=214`）的 13 个灰色占位图标（含时钟底色）在 `frame-74`（`size204=347 half=61 rgba8=286 partial204=220`）同时变黑，而 FaceTime 与 Dock 4 个图标保持完整；此后 `half` 与 `partial204` 停止增长，仅 `rgba8` 持续递增，时钟在 `frame-87/103/117` 局部重绘中出现矩形/L 形灰黑交替切面，至 `frame-1152/2221` 仅剩橙色秒针且搜索胶囊背景亦变黑。

Android A 回槽复核通过：前台桌面、root、SELinux `Enforcing`、电量 100%、主备 GPT 与 `projection13.offline` 镜像布局一致、`boot_b` 匹配 `K70U-F46gd/boot.lab.bin`。APFS v3 检查点 `count=140`、`xid=19358`（较 `F46gc` 19109 前进）、剩余约 `252666.06 MiB`；`v11`/`v12` 共 6 个文件逐字节校验一致；`ls_bytes=11501568`、`ls_system_bytes=11461864`、`ls_full16_last=True`、`app_path_hits` / `system_path_hits` / `saved_path_hits_full16_last` 均为 `52/52`，`icons_entries=41/52`、`desired_entries=43/52`。诊断报告累计 `eligible=328`、`skipped=1`、`SpringBoard=34`（+2）、`Preferences=25`（+0）、`other=62`、`trap=6`（+2，全部 6 次均为 `_IconServices_SwiftUI+0x5eec` 同签名断点）。

### F46ge（`NativeMaliMetalV2-v13` / `0019`）定位 204×204 图标来源与绑定像素

`0019-probe-204-origin-and-pixels.patch` 在不改变绘制、调度或权限的前提下，将 `RothkoIconStats.hpp` 扩展至 88 项（USB op 188–191：`icorig`、`icrt204`、`icbindpx`、`icbindfmt`），统计 204×204 纹理来源（`newtex`/`heaptex`/`replace`/`blitdst`）、渲染目标与 `replaceRegion` 像素非零情况（`rt204`/`repnz`/`repcolor`/`repzero`）以及绑定采样时的 CPU 侧像素状态（`zero`/`gray`/`color` 及按 `rgba8`/`half` 拆分）。`build_metal_bundle.py --check-sources`（19 份补丁、34 单元）、`test_icon_stats.cpp`（`g++ -Wall -Werror`）与 `test_icon_passes.py`（7/7）全部通过。签名后 `NativeMaliMetalV2-v13` 正文 8450656 字节、SHA-256 `4afdf39ce7f199c54443b8108878ca0cbe63a22596a76c55e0f927efdcac2346`、`CDHash 5d1fd3e4a1329c7ec9f7e894b431eba341a6e382`，两项元数据哈希与 `v11`/`v12` 一致；经 `F46gd` USB SSH 写入备用 `/private/var/mobile/nmm` 并离线回读核验后，由 `K70U-F46ge/boot.lab.bin`（AVB 校验，SHA-256 `578f91ef102121542a4080edebe3f907006bb6686179c8d05bccc2fb351f8e69`）从 `nmm` 启动。

真机运行至 385.685 秒触发 `AUTORET`（ACM 419.164 秒，`MCUSTEP 45=1` 于 420.176 秒），随后自动回到 Android A。`ge-pmsg.bin`（109599 字节，单次启动）通过 `check_native_pages.py --scanout`：八核 16 KiB、`TG0=2 TG1=1`、user 47 位 / kernel 39 位、`timers=0xff`、N12 回读匹配、首笔非黑完整脉冲 `#1`。零 `K70PAN`、`K70TIME`、`K70SITE`、`K70DAT`、`APPTRAP`、`APPFAULT`、`UFSERR`、`VRERR`、`BIOERR`、`NOSPACE`；全部 10 项关机标记依次完成至 `K70VFS: final pass returned` 与 `K70BUF: idle`。在 `dexts` 与 `final` 之间仍有 1 条晚期 `VMERR`（`us32=389333329 pid=115 available_pages=457863 vpage=0x199754 prot=5 type=4 error=10`）。`TURUA` 一次 `29/02`。

`ge.log`（1039673 字节，183 张唯一帧）显示 `csflive` 2184/2184 成功、`failed=0`、`large=166`、`max_us=21264`、`extended=0`、`recovered=0`、`fatal=0x0`、`fault=0x0`、`mmu_irq=0x0`、`vmerr=1`。`check_icon_passes.py --origins` 完整结果（`groups=255 updates=156 frame=2176 format_ids=1,4`）：

- `icimport size204=0`、`icbuf size204=0`、`iclayout tiled=0 nativePitch=0 baked=1142 missingVa=0`
- `icorig newtex=7 heaptex=0 replace=7 blitdst=0`
- `icrt204 rt204=0 repnz=7 repcolor=4 repzero=0`
- `icbindpx sampled=1142 zero=0 gray=873 color=269`
- `icbindfmt rgba8zero=0 rgba8nz=554 halfzero=0 halfnz=588`

该结果排除了 204×204 纹理在 CPU 侧输入或绑定前为零的可能：全部 1142 次绑定均含非零像素（`rgba8nz=554`、`halfnz=588`、`zero=0`），且 7 个 `newtex` 均经 `replaceRegion` 填充（4 个彩色、3 个非彩色、0 个零值），无 `heaptex` / `blitdst` / `rt204`。视觉上，`frame-46` 时 13 个灰色占位图标、搜索胶囊与 Dock 玻璃底栏均正常；`frame-61` 时 13 个图标与 Dock 玻璃底栏同步变黑（`zero` 仍为 0）；`frame-105` 仅时钟局部矩形恢复灰色渐变；`frame-137` 备忘录、地图、健康、钱包、日历、时钟在局部重绘内恢复垂直渐变灰色并出现共享右边界切口；`frame-2176` 仅 FaceTime、Dock 四图标与时钟秒针正常。说明故障位于 GPU 侧缓存同步、采样或后续显示/合成 pass。

Android A 回槽复核通过：前台桌面、root、SELinux `Enforcing`、电量 100%、主备 GPT 与 `projection13.offline` 一致、`boot_b` 匹配 `K70U-F46ge/boot.lab.bin`。APFS v3 `count=140`、`xid=19873`（较 `F46gd` 19358 前进）、剩余约 `252383.23 MiB`；`v12`（`nmm-next`）与 `v13`（`nmm`）共 6 个文件逐字节校验一致；`ls_bytes=11501568`、`ls_system_bytes=11461864`、`ls_full16_last=True`、`app_path_hits` / `system_path_hits` / `saved_path_hits_full16_last` 均为 `52/52`，`icons_entries=41/52`、`desired_entries=43/52`。诊断报告累计 `eligible=333`、`skipped=1`、`SpringBoard=36`（+2）、`Preferences=25`（+0）、`other=62`、`trap=6`（+0，均在 `_IconServices_SwiftUI+0x5eec`）、`ungrouped=0`。三台 GCP 构建机均确认为 `TERMINATED`。

### F46gf 解除 KMD 64-BO/VMA 上限，桌面 14/14、控制中心与 App 资源库完整恢复

基于 `F46ge`（`f84ab16`）`icorig newtex=7, repcolor=4, zero=0` 的定位结果，核查发现 `drivers/RothkoMaliCsf/RothkoMaliCsfKmd.h` 仍停留在 Phase-1 上限 `ROTHKO_MALI_MAX_BOS=64U`、`ROTHKO_MALI_MAX_VMAS=64U`（`RothkoMaliCsfService.h` `kMaxTables=256U`），而常驻模式丢弃 `MLIVE 91` 错误。本轮仅将上限调整为 `1024U` / `1024U` / `512U` 并补充 128 并发 BO/VMA 回归测试（`test_rothko_mali_csf.c`），**零插件改动**，直接复用 `sdc94` 上已验证的 `NativeMaliMetalV2-v13`（`nmm`）。

`F46gf` 在 `k70u-f46a-1229` 增量构建并通过全部主机 UBSan 测试（含 128 并发 BO/VMA 映射、地址翻译、解绑与释放）、严格预链接（0 缺失 / 0 存根 / 264 分支）与打包校验（`F46gf.offline.bin` SHA-256 `076df23de4e9eed2546069d78385a6cc7223870a357c304eb6ce89c904f968b6`，`unpacked v13 v12 v11 probe counts [1, 0, 0, 2]`）；临时/私密文件清理后三台 GCP 虚拟机均确认为 `TERMINATED`。本地签名并通过 AVB（`K70U-F46gf/boot.lab.bin` SHA-256 `a13e3a8de9f3b1e996494ea8f722baed157ac20bf48ac43a1f1d3715a6871aba`），仅写 `boot_b`（`sdc70`）并完成 64 MiB 全量回读。

真机于 `19:35:00` 从槽位 B 启动（约 `67.5s` 时发生一次主机侧 USB 瞬时断开，未 panic，立即重连 `watch46ge.py gf-post 420` 完整采集至 `412.5s`）。`gf-pmsg.bin`（110578 字节，单次启动）通过 `check_native_pages.py --scanout`：八核 16 KiB、`TG0=2 TG1=1`、user 47 位 / kernel 39 位、`timers=0xff`、N12 回读匹配、首笔非黑完整脉冲 `#1`。零 `K70PAN`、`K70TIME`、`K70SITE`、`K70DAT`、`APPTRAP`、`APPFAULT`、`UFSERR`、`VRERR`、`BIOERR`、`NOSPACE`；全部 10 项关机标记依次完成至 `K70VFS: final pass returned` 与 `K70BUF: idle`，在 `dexts` 与 `final` 之间记录 3 条晚期 `VMERR`（`pid=116` 与两条 `pid=1`，`prot=5 type=4 error=10`）。`TURUA` 一次 `29/02`。

`gf-post.log`（168 张唯一帧）显示 `csflive` 1970/1970 成功、`failed=0`、`large=221`、`max_us=44895`、`guarded=4/4`、`fatal=0x0`、`fault=0x0`、`mmu_irq=0x0`、`vmerr=3`。`check_icon_passes.py --origins` 与 `F46ge` 对比：

| 指标 | `F46ge`（64 BO/VMA） | `F46gf`（1024 BO/VMA） |
| --- | ---: | ---: |
| `icbuf buffer` | 11 | **90** |
| `icorig newtex / replace` | 7 / 7 | **40 / 40** |
| `icrt204 repnz / repcolor / repzero` | 7 / 4 / 0 | **40 / 27 / 0** |
| `icbind sampled / near / size204` | 19237 / 0 / 1142 | **65915 / 12343 / 6081** |
| `icbindpx zero / gray / color` | 0 / 873 / 269 | **0 / 3087 / 2994** |
| `icbindfmt rgba8nz / halfnz` | 554 / 588 | **741 / 5340** |
| 桌面网格彩色图标（终态） | 1/14（13 黑） | **14/14（0 黑）** |

视觉验收证实单变量修改彻底消除了黑图标与液态玻璃缺块：桌面 `frame-13`（3 彩 11 灰、0 黑）逐步加载至 `frame-237`、`frame-1050`、`frame-2037` 全程保持 **14/14 全彩图标、Dock 4/4、玻璃底栏、搜索胶囊与 `23:31` 状态栏**完整无缺口；中间交互帧（`frame-538` 控制中心媒体卡片、`frame-576` 连接面板液态玻璃、`frame-630` App 资源库 40+ 彩色图标与玻璃文件夹）亦全部完整渲染。

Android A 回槽复核通过：前台桌面、root、SELinux `Enforcing`、电量 100%、主备 GPT 与 `projection13.offline` 一致、`boot_b` 匹配 `K70U-F46gf/boot.lab.bin`。APFS v3 `count=140`、`xid=20121`（较 `F46ge` 19873 前进）、剩余约 `252260.02 MiB`；`v12`（`nmm-next`）与 `v13`（`nmm`）共 6 个文件逐字节校验一致；`ls_bytes=11501568`、`ls_system_bytes=11461864`、`ls_full16_last=True`、`app_path_hits` / `system_path_hits` / `saved_path_hits_full16_last` 均为 `52/52`，`icons_entries=41/52`、`desired_entries=43/52`。诊断报告累计 `eligible=337`、`skipped=1`、`SpringBoard=38`（+2）、`Preferences=25`（+0）、`other=62`、`trap=6`（+0，均在 `_IconServices_SwiftUI+0x5eec`）、`ungrouped=0`。三台 GCP 构建机均确认为 `TERMINATED`。

### F46gg 诊断（已由 F46gh 替代）与 F46gh 实时调试链 / 液态玻璃 Trace 验证

`F46gg`（`NativeMaliMetalV2-v14` 挂载于 `nmm-next`，`K70U-F46gg/boot.lab.bin` SHA-256 `d825ff048cf5d6b30f8e4ea48a40c3a2ce68d6ed3423cd17d85bd7aaa77311f4`）新增 92 字 `icglass` 遥测（op `192`），证实在控制中心玻璃场景下 `offscreenRp=637`、`computeDisp=0`、`pipeFail=0`、`afbcTex=0` 且 `frame-384.png` 首次出现真实模糊时钟透出；但全局关闭 `rp_hazard`/`rp_tib_opt`/`rp_pipeline` 导致单条 CSF 命令流膨胀触顶 64 KiB（`frame=749` `jobs=391/392` `fatal=0x40` `failed_bytes=65536`）。因此删除旧 `0020-rothko-v12-glass-barriers.patch`，改为保留 `F46gf` 零故障默认配置的 `0020-rothko-v12-live-debug.patch`。

`F46gh`（基于 `564a26d`，`NativeMaliMetalV2-v15` 经 USB SSH 预置到 `nmm`，`8,451,216 B`，SHA-256 `4b48848ee2af8a13fe13ea4e2d3fce4dc7065a7e40bb78200aa18245e40448a3`，CDHash `1b2ab20ec1a44325f33fe2b01fd5498a8bb6788e`；`K70U-F46gh/boot.lab.bin` SHA-256 `68e291d0cd0b14542e0957b69579d75015a96f86b5553916d6bcac458b6abf5b`，仅刷写 `boot_b` 并通过 64 MiB 全量回读）打通四项高效真机调试能力：

- `BootTrace.cpp` / `LabLog.cpp` / `Mtu3Ecm.h`：USB op `193`（`shutdown`）立即触发内核 10 阶段干净关机回 Android A。
- `RothkoTouch.cpp` / `usb_debug.py`：USB op `194..198` 注入宿主手势（`g_unlock`、`g_cc_open`、`g_cc_next`、`g_swipe_left`、`g_swipe_right`）。
- `RothkoLiveDebug.hpp`：每 `500 ms` 轮询 `/private/var/mobile/Library/Caches/com.apple.backboardd/nmv2.conf`，支持动态调整 `afbc_priv`、`rp_tib_opt`、`rp_hazard`、`rp_pipeline`、`comp_hazard`、`scanout_split`、`no_partial_bbox`、`force_full_scissor`、`trace_frames`、`restart_bb=1`，输出限长 `nmv2-trace.log` 与 `nmv2-err.log`。
- `icglass` 92 字遥测及 `check_icon_passes.py --glass` 校验（8/8 单元测试通过）。

三轮实机自动会话（单轮启动→手势→trace→关机仅 `1m38s`～`2m25s`，SSH 往返约 `330 ms`；另一次早期 `gh3` 重试在 `K70ROOT` 前发生偶发启动复位并安全回到 Android A）：

1. **`gh-post`**（`2m25s`）：`csflive 171/171 failed=0`、`fatal=0x0`、`fault=0x0`、`offscreenRp=969`、`afbcTex=49`、`pipeFail=0`、`computeDisp=0`，`shutdown` op `193` 返回 `status=1`。十项关机标记按序到达 `K70BUF: idle`，零 `K70PAN`/`K70TIME`/`K70SITE`/`K70DAT`/`APPTRAP`/`APPFAULT`/`UFSERR`/`VRERR`/`BIOERR`/`NOSPACE`。稳态控制中心截图 `frame-167/170/174/179` 证实 **Liquid Glass 折射高光与彩色图标背景模糊已在 G720 上完整渲染**；过渡帧 `frame-151/152/154/155` 存在矩形阶梯缺块。Android A 复核通过，`sdc94` `xid=21135`、`v15`/`v14` 6/6 字节校验通过、`52/52` LS、`41/52` `icons_entries`、`43/52` `desired_entries`、`Preferences` 陷阱累计仍为 6（`+0`）。
2. **`gh2-post`**（`1m38s`）：`check_icon_passes.py --glass` 通过（`groups=35 updates=5 offscreenRp=780 afbcTex=33 pipeFail=0 computeDisp=0`），定位并修复 SSH 命令前缀问题（精简 iOS shell 无 `ls`/`mkdir`/`printf`，`/private/var/mobile/Library/Caches/com.apple.backboardd/nmv2.conf` 已存在且属主为 `501`）。十项关机标记完整，`sdc94` `xid=21353`。
3. **`gh3-post`**（`2m20s`）：`check_icon_passes.py --glass` 通过（`groups=49 updates=6 offscreenRp=2689 afbcTex=66 pipeFail=0 computeDisp=0`），`nmv2-err.log` 为 `0 B`，成功拉回三份实时 trace：`gh3-trace-cc-open.log`（`15,002 B`，8 个闲置时钟 CB）、`gh3-trace-nopb.log`（`78,264 B`，`no_partial_bbox=1`，90 个 RP 含 9 个 `afbc=1`，18 次 `glass_background_cr_lph`、17 次 `variable_blur_downsample_frag_lph`、13 次 `glass_background_sdf_cr_lph`）、`gh3-trace-fullsc.log`（`59,669 B`，`no_partial_bbox=1` + `force_full_scissor=1`，59 个 RP 含 10 个 `afbc=1`，27 次 `glass_background_sdf_cr_lph`、8 次 `glass_background_cr_lph`）。十项关机标记按序到达 `K70BUF: idle`，零错误标记，Android A 复核通过（电量 100%、SELinux `Enforcing`、`boot_b` 一致、`sdc94` `xid=21633`、`free MiB=251476.64`、`v15`/`v14` 6/6 字节校验通过、`nmv2.conf` 已清空）。

**`gh3` 根因定位结论**：`frame-206` → `frame-213` → `frame-221` 在同时开启 `no_partial_bbox=1` 与 `force_full_scissor=1` 后，黑色缺块与残留模糊方框仍存在，排除单纯 `partial_bbox`/`scissor`；trace 显示控制中心玻璃/模糊中间离屏 RT（`384x384`、`256x576`、`640x1216`、`512x320`、`256x320`、`640x576`、`320x384`、`320x320`、`512x192`）全部启用 `afbc=1`（`tl1`）并与 `load=load` 混用，下一步在 `F46gi` 优先实测 `afbc_priv=0` 与放开 `NativeSandboxGrantProcess`（解锁 `PosterBoard` 壁纸）。三台 GCP 构建机均确认为 `TERMINATED`。

### F46gh 复核与 gh4 补录（2027-01-02）

基于 `51eec8d` 复查 `K70U-F46gh/boot.lab.bin`。前文的“零错误”只覆盖所列标记。四份独立 pmsg 均通过 `check_native_pages.py --scanout`（8 核 16 KiB、N12 回读一致、首个非黑整帧 pulse #1），从 `K70ROOT: balanced` 到 `K70BUF: idle` 十项按序出现。四份均缺少 `F44:R[45]:<crc>` 结尾，故 `--shutdown` 均报 `missing sealed reset log`。其中的 `[S]RESET` 事件不能证明 CRC 已封口。按 gh、gh2、gh3、gh4 顺序，`K70DOWN: dexts` 之后出现 3、3、1、3 条 VMERR。四轮均未见 K70PAN、K70TIME、K70SITE、K70DAT、APPTRAP、APPFAULT、UFSERR、VRERR、BIOERR 或 NOSPACE。USB 193 返回 1 仅表示关机线程启动。

gh4 的 `check_icon_passes.py --glass` 通过（50 组、6 次更新），末次采样 frame=200、CSF 189/189、fatal=fault=0、offscreenRp=915、pipeFail=0、computeDisp=0、afbcTex=7。帧 174、175、176 可见左上角旧桌面消失后又出现。第一段仅 `afbc_priv=0` 的 trace 只覆盖 6 个单 RP 的 CB，无 glass 或 blur。后两段叠加关闭 rp_tib_opt、再关闭 rp_pipeline，分别包含 70 和 100 个 RP，所有 RP 均 afbc=0，分别有 38、72 个 glass_background 调用。无法仅凭这些窗口将单个开关与问题帧一一对应。`icimport surface=2` 是累计计数，未识别每帧的目标。壁纸黑屏与进程授权的关联仍缺少证据，保留原有进程名单。

回 A 后只读复核 Android 桌面、SELinux Enforcing、主备 GPT、B 区整区摘要与 F46gh 匹配，APFS v3 xid=21913，剩余 251349.01 MiB。两套插件 v15/v14 共 6 个文件与签名输入逐字节一致，nmv2.conf 为 501 所有、单链接、空文件。补齐 F46ge 至 F46gh 的证据基线完整 Git 提交号。

### F46gh / gh5 只关闭新建私有 RT 的 AFBC（2027-01-02）

基于 `71af978`，继续使用原 F46gh B 镜像和 v15。Android A 先核对设备、分区和 B 摘要，经标准硬件 fastboot 切至 B，未刷写。检测到四个 Dock 图标后，SSH 写入并回读 `afbc_priv=0`、`trace_frames=32`，只发送一次 `g_cc_open`。取回 379123 字节追踪后清空配置并回读，再发送 op 193。22:00:48 启动 B，22:03:13 关机请求返回 1，22:06:06 自动回到 Android A 且启动完成。全程约 5 分 18 秒。

- `check_icon_passes.py --glass` 得 64 组、17 次更新。末次采样 frame=128、CSF 129/129、failed=fatal=fault=0、offscreenRp=396、pipeFail=0、computeDisp=0、afbcTex=7。控制中心仍有方块和缺失的背景，Dock 保持旧桌面。USB 预览里，取左上图标区域 x=32..99、y=93..161，帧 121 与 127 逐字节相同，124、126、128 为另一组相同像素。此前 gh4 的 174/176 与 158 相同，175/177 与 153 相同。区域复现不能证明缓冲区身份。
- `python -B scripts/entry/check_glass_trace.py --linear-samples <trace>` 按未融合的命令缓冲区分别检查，要求同一 CB 出现 variable_blur 与全屏 RGBA16Float IOSurface 上的 glass_background。gh5 的 27 个 CB 共 494 个 RP，玻璃 165 次（全屏 156）、模糊 66 次。第 7 个 CB 仍有 1 个 640×192 AFBC 目标和 1 个 tl1 采样绑定。其后 20 个 CB 均未观察到 AFBC 或非线性采样，最长连续 18 个同时满足玻璃与模糊条件。工具能拒绝 gh4 的 noafbc 窗口。v15 每个 RP 只记录前 24 个 draw，每个 draw 只记录前 4 个片段纹理，gh5 记录了 2414 个 draw，另有 603 个未记录。不能据此排除所有格式问题或一一对应屏幕帧。
- 固定上游 `7445c697` 的 `nm_format_is_display_scanout` 不含 `NM_MALI_CSF_FMT_RGBA16_FLOAT=4`。本机全屏 fmt=4 目标虽通过 N12 尺寸判断，但不满足该 scanout 标志。未将切换 `scanout_split` 作为验证。下一步在同一条追踪中记录匿名化的目标与采样纹理标识，并核对实际读写关系。
- 回 A 后 Android 桌面、root、Enforcing、主备 GPT、B 摘要与 v15/v14 六个文件一致，nmv2.conf 为空，APFS v3 xid=22127，剩余 251217.35 MiB。8 核 16 KiB、N12 首次非黑 pulse #1 通过，十项关机标记按序出现，仍有 3 条 VMERR 和 1 条 TURUA，UFSERR 与 NOSPACE 均为 0。两条 CLEAN 均为 shadow=1 current_init=0，无封口 CRC，`--shutdown` 仍不通过。

### F46gi / v16 追踪目标与采样绑定（编译验证）

基于 `8fa2038` 与 NativeMaliMetal `7445c697`，加入 0021。仅在调试追踪窗口内记录 RP 的 `surf/base/scan/shadow` 和片段纹理的 `:bN`。两套进程内编号分别标识 IOSurface ID 与 GPU 基址，0 为未知，不写原始值。相同基址可能对应不同生命周期、平面或偏移，不等于同一个逻辑纹理。用 `check_glass_trace.py --surfaces` 对照每个 CB 的全屏目标和全屏采样基址，不能直接当作显示帧号。

`NativeMaliMetalV2-v16` 完成 G720 v12 的 30 个原生单元与 4 个 Objective-C++ 单元构建和签名，签名后 8485264 字节，SHA-256 `86c6b23d3b29d2c2dd709ee78bda074e3389a73f1865c7a05e6b6f095d2592da`，CDHash `7b835ff146f40463c7ca0533fbbfb8a6529036bf`。`verify_metal_bundle` 通过。Host 的标签碰撞、容量、并发和 UBSan 测试、92 字计数测试以及 5 个 Python 追踪测试通过。固定备用视图 `nmm-next`，保留 `nmm` 中的 v15。此处只记录编译和宿主验证。

### F46gh / gh6 备用插件验证与调试关机竞态（F46gj 主机回归）

`bba0459`，F46gh 仍运行 v15，USB SSH 核对只读 overlay、备用路径无符号链接、原 v14 可执行文件及两份元数据后，仅更新 nmm-next 的可执行文件。v16 三个文件全量读回，活动 v15 无变化。最后一次完整 CSF 采样 803/803，failed=fatal=fault=0。约 205024 ms 发出 op 193，返回 1。pmsg 单次 16 KiB 启动，N12 通过，`WINDOW seconds=180 state=1` 在 205672328 µs 出现。两次读数相距约 648 ms。此次存在合法的 RESET CRC，但关机标记只有 balanced、swap、processes，缺 sync 至 idle，`--shutdown` 失败。自动回 A，桌面、Enforcing、GPT 和原 F46gh 摘要匹配，v3 xid=22347，剩余 251026.55 MiB，v15/v16 共 6 个文件逐字节匹配，配置为空。未见 UFSERR 或 NOSPACE。F46gi 完成 16 KiB 预链接和打包，离线包 SHA-256 `b10f43c01fac99d98a75267f1e5a04a04c309c116bf92340c2b8ac349c9bb1ad`，未刷写。

原 `BootTrace.cpp` 对 CLEAN 的保护限于已进入 resident 的情况。op 193 可以更早启动 BSD 关机，若窗口到期时 resident 资格检查失败，原有 WINDOW 路径仍可调用 `finishSample()` 封口并触发快速复位。用 `drivers/RothkoRamMedia/Test/test_trace.py` 驱动原 C++ 实现，模拟先发 USB 关机、再结束窗口，观察到 `!requests && !frozen()` 断言失败。此时序与 gh6 一致，但设备上的每一步执行顺序无法由两行日志确定。

F46gj 仅在 `ROTHKO_LAB_TIMED_RETURN` 下以原子操作协调窗口快速复位与正常关机，已有正常关机时跳过窗口结束的快速复位。保留原有 panic、硬件看门狗与引导重试处理。修复后两种先后顺序、重复请求、线程创建失败重试和既有 trace 回归通过。

### F46gj / v16 实机双缓冲追踪与关机边界回归（2027-01-02）

`8e38a72`，16 KiB 严格预链接 0 missing、0 stubbed、264 分支核对通过。F46gj 离线包 SHA-256 `a361d25bc3909f5e863bb025d2699e585cf0932980246bad09502c3ddfe1e96d`，`K70U-F46gj/boot.lab.bin` SHA-256 `a17becab9ba72d71e45326e812b5eded4721bfcee39872234b14cacece49988a`。经验证签名、B 父链与实际扇区范围后，仅更新 boot_b，64 MiB 全区回读一致。试启动进入桌面并通过 USB SSH 取回 306171 字节追踪，配置恢复为空。两台无关 VM 只读查询，指定构建机的临时固件和本次预链接产物已清理，三台均确认 TERMINATED。

1. `check_icon_passes.py --glass` 101 组、17 次更新。末次采样 frame=119、jobs=118/118、failed=fatal=fault=0、offscreenRp=422、computeDisp=pipeFail=0、afbcTex=6。控制中心仍有放大图标与矩形残留。预览 x=32..99、y=93..161 的像素在 112/114/116/118 与 113/115/117 内分别相同。
2. `check_glass_trace.py --surfaces --linear-samples` 解析 32 个未融合 CB、382 个 RP、1871 个 draw 样本，另有 534 个 draw 未记录。119 个全屏 RGBA16Float IOSurface RP 全部 load=load、store=1、disc=0。每个 CB 只出现一个全屏目标，两组 surf/base/scan/shadow 为 1/1/0/0 与 2/9/0/0，交替各 16 次。全部 88 个可见全屏纹理绑定都匹配同 CB 内最近一个先前全屏 RP 的基址，other_base、same_target_base、no_prior_display_base、unknown_base 均为 0。实际未走 scanout_split 所需的 scanout 标志。玻璃 190、全屏玻璃 121、模糊 56，11 个 CB 同时有模糊和全屏玻璃。关闭新建私有 RT 的 AFBC 后仍见 1 个 AFBC 目标，最长连续 10 个覆盖 CB 的样本均为线性。该追踪没有验证真实像素内容、采样坐标或帧号对应关系，不能证明某个缓冲区损坏。
3. 在 204222 ms 发起关机，op 193 返回 1。原始 pmsg 中 WINDOW 结束（205544552 µs）位于 processes 与 sync 之间。其后出现 sync、notify、volumes、dexts、final、VFS final pass returned、K70BUF idle，先前在此处被快速复位打断的路径走完。仍有 3 条 VMERR（dexts 后、final 前），缺 F44 封口 CRC，故 `check_native_pages.py --scanout` 通过，`--shutdown` 仍失败。无 K70PAN、K70TIME、K70DAT、K70SITE、APPTRAP、APPFAULT、UFSERR、VRERR、BIOERR 或 NOSPACE，出现一次 TURUA 29/02。
4. 自动回 Android A 桌面，root、Enforcing 与主备 GPT 一致。8 核 16 KiB，N12 首次非黑 pulse #1。APFS v3 xid=22624，剩余 250901.57 MiB，v15/v16 6 个文件逐字节匹配。预置目录、活动库、系统库与 full16-last 路径均 52/52，活动库 11501568 字节、系统库 11461864 字节，活动与保存副本非字节相同，IconState 41、DesiredIconState 43。

### F46gj / gj2 控制中心与桌面切换

沿用 8e38a72 的 F46gj 和 v16，未重刷。USB SSH 写入并核对 afbc_priv=0、rp_hazard=0、trace_frames=32。开控制中心前后有物理触摸报告，画面从控制中心切到媒体页再回到主屏。第 114 帧底部仍留有控制中心内容，第 156 帧主屏 14 个图标和 Dock 四项可见。最后完整统计 jobs=141/141，failed=fatal=fault=0，offscreenRp=2187、computeDisp=pipeFail=0、afbcTex=29。SSH 和回 A 后的 APFS 均读到 0 字节 nmv2-trace.log，不能确认目标进程采到设置，不能据此判断 rp_hazard 的效果。配置已清空。

175497 ms 时 op 193 返回 1。8 核 16 KiB、N12 首个非黑脉冲 #1。balanced 至 K70BUF idle 完整，仍有三条 VMERR，缺 RESET CRC，严格 shutdown 校验未通过。TURUA 一次，UFSERR、NOSPACE、APPTRAP 均为零。自动返回 Android A 桌面，root 和 Enforcing 正常，主备 GPT 和 boot_b 一致。v3 xid=22856，剩余 250779.14 MiB，v15 与 v16 六个文件匹配，活动及系统库路径均 52/52，IconState 41、DesiredIconState 43。历史 Preferences 上下文签名仍为 6 次。

### F46gk 候选 / v17 运行中转换和有效开关（主机）

复核 NativeMaliMetal 7445c697 + 0021 后的 24B156 条件分支，设备构造函数把 rp_pipeline 设为 false，rp_hazard 的成员初值也是 false，rp_tib_opt 为 true，scanout_split 为 false。读取普通 boot policy 的 setter 在另一个编译分支。gj2 写入 rp_hazard=0 可能与初态一致，不能视为已切换屏障策略。旧版任意加载插件的进程还可能在策略初始化时清空跟踪，即使该进程没有提交任何 CB。尚无进程级证据将 gj2 空文件归因于此。

- v17 只让 backboardd 读取配置、重置跟踪和消费重启请求。0022 在队列首次覆盖前保存设备初值，清空配置时还原。每个采到的 CB 打印实际 hazard、pipe、tib、split。跟踪所有权限于当前 CB，新配置不截断正在写入的 CB。重启请求只在同一常规文件上把对应的 1 改成 0 且成功关闭文件后退出。拒绝链接、超长配置与数值溢出。
- 保留八次启动转换。可通过 rgha_frames 单独请求主屏阶段的 RGhA 到 BGRA 转换，每进程最多追加 32 次，重复写配置不会重置上限。内核连接也最多接受 40 次报告。仍要求同步完成、无其他未完成引用、176 字节计算流退休、指定私有缓冲和整帧像素匹配，失败保留原显示路径。保留启动期 24 行日志，新 USB 只读 op 199（rgcounts）统计尝试、匹配且送显、被替换、失败。独立计数可能跨越新事件，比较时取稳定样本。该模式仍有 CPU 校验和复制成本。
- Linux 上 test_live_debug.py 的进程隔离、活跃跟踪、配置清空、硬链接拒绝、重启消费、八线程共享预算测试，以及标签与图标统计测试均通过。Windows 上 test_glass_trace、test_conversion_log、test_lab_rgha、test_icon_passes 合计 23 项通过。34 个编译单元合编，v17 签名后 8487136 字节，SHA-256 `e70cffc176ba59921f15d16083c49b64ecdb6ccd4ca0e23a521dca92a540169f`，CDHash `5675610e067a58e7a2a99f1179201dd39776805d`。verify_metal_bundle 通过，目标为 nmm，保留 nmm-next 的 v16。

### F46gk 构建核对与 F46gj 备用视图更新（2027-01-02）

0df652b 的 16 KiB F46gk 严格预链接 0 missing、0 stubbed，核对 214 个既有分支及 50 个 HID 分支。包中 v17/v16/v15/probe 的 CDHash 计数为 1/0/0/2，选择 nmm。离线包 50831360 字节，SHA-256 `d3c829180bb9db86b89d90c6b142f8fcb5985bf3e8e20e00837a2fa5358bf4dd`。本地签名、校验 AVB 后 K70U-F46gk/boot.lab.bin SHA-256 `3ed2e2babb697dd8d0427a74a0a5f4799f0d11e2240103cec046dcab8073e4a4`。构建机临时固件和本次预链接产物已清理，确认三台 VM 均 TERMINATED。此处未作 F46gk 真机结论。

- 以下三次仍运行 8e38a72 的 F46gj / v16。gj3 在读取活动插件时主机内存分配失败，未写入，op 193 于 223593 ms 返回 1。回 A 后 xid=23096，两个旧插件匹配，日志达 K70BUF idle，缺封口 CRC，仍有 3 条 VMERR。改为在 D 盘临时文件接收插件，按 128 KiB 比对并检查提交内存余量。
- gj4 在 78248 ms 后 USB 读超时，末次 boot 为 tries=5、ring=3、armed=0，帧号和 GPU 作业均为零，未执行插件更新。自动回 A 后没有可识别的 XNU 启动记录，原因未定。xid=23156，旧插件 6 个文件匹配，配置为空。
- gj5 在首帧前增加 progress 和 data 采样，减少重复 USB 请求。ring=2、armed=0、timed=1，gear=4。第 35 帧 Dock 四项匹配，核对活动 nmm-next 的只读映射、v16 正文及元数据，核对备用 nmm 路径和原 v15 后，只更新备用可执行文件。USB SSH 回读 v17 三个文件匹配，活动 v16 未变。末次在第 488 帧，作业 496/496，failed=fatal=fault=0，UFSERR、VRERR、BIOERR、NOSPACE 均为零。208078 ms 发出 op 193，返回 1。
- check_live_conversions.py 只计算启动八次以后的差值，前后均需至少两条相同且收支相符的计数，拒绝计数倒退和多份提交预算。与其余四组脚本一起通过 26 个测试。

### F46gk / v17 主屏后 G720 转换和控制中心裁剪区（2027-01-02）

- gj5 自动回 A，主备 GPT 和旧 B 一致，v3 xid=23425，v17 与 v16 六个文件在 APFS 上逐字节匹配。重新核对指定设备、Android A 桌面和解锁、B 的 AVB 父链、旧版摘要和实际范围。只更新 boot_b（sdc70，4 KiB LBA 445696..462079），64 MiB 读回 SHA-256 `3ed2e2babb697dd8d0427a74a0a5f4799f0d11e2240103cec046dcab8073e4a4`，与签名文件一致。K70U-F46gk/boot.lab.bin 对应 0df652b7c044a926e442e989ceae842c11df5e43。
- 首次试启动 tries=5、ring=3、armed=0、wdt_ready=1、timed=0、gear=1。77736 ms 最后一次 CSF 读数为零次作业，尚无首帧，之后 USB 读超时。自动回 A，xid=23480。与 gj4 的中断时间接近，两次回 A 后的 pmsg 都只有 16480 字节，无 XNU 启动记录。ring=3 只表明起点与长度不等，只有合法满环回绕才可走此状态下的无日志试启动。本次明确 timed=0，LabLog.cpp 将看门狗续期次数上限降为三次，不能据此推断实际复位来源或改动保护条件。
- 再次核对同一 F46gk，未重刷。gk2 读到 ring=2、armed=0、timed=1、gear=4。第 30 帧已能匹配四个 Dock 图标。SSH 核对 nmm 的只读挂载，125866 ms 桌面稳定。配置仅为 afbc_priv=0、rgha_frames=32、trace_frames=24，128297 ms 请求打开控制中心，物理触摸报告全程 0。启动 8 次全部匹配并完成 8 个完整脉冲，源行距 9792。请求额外转换后、发手势前已从 8/8 增至 10/9，135169 ms 达到 18/18，保持至末次。check_live_conversions.py 给出新增 10 次尝试、10 次整帧比对通过且 rothkoPresent 返回非零，替换和失败各 0。32 是请求上限，不代表每一帧都走转换。后十次没有逐次脉冲状态，不能按十个完整脉冲记账。整帧 CPU 校验和面板复制仍保留。
- SSH 与回 A 后 APFS 上的跟踪逐字节相同，287611 字节、16 个未融合 CB、351 个 RP、1728 条 draw 样本，426 次未采到。16 个 CB 的实际 hazard、pipe、tib、split 均为 0/0/1/0。105 个全屏 RGBA16Float IOSurface RP，89 个可见全屏采样基址均与同 CB 内最近一个先前全屏目标一致。玻璃 163、全屏玻璃 140、模糊 53，13 个 CB 同时覆盖全屏玻璃和模糊，最长连续 12 个只观测到线性样本。基址标签无法证明内容、层级、采样坐标或同一帧身份。
- 第 162 帧仍有主屏内容、矩形残留和异常放大的图标。第 163 帧左上和底部仍能看到主屏。新增 check_preview_scissors.py 先校验 USB PNG 结构、CRC 和跟踪完整性，再比较两个预览的 RGB 变化。第 150 或 154 帧与第 162 帧相比，251667 个像素有变化，横向 [7,604)，纵向 [224,752) 共 528 行。采样中只有 CB 12 的全屏目标裁剪矩形 (0,448,1216,1056) 覆盖横向差异且上下界均相符，出现 31 次。第 158 或 160 帧与第 162 帧比较均无相同规则的命中。此处只报告几何关系。下一步需将 CB 退休、具体 swap 和对应的源 IOSurface 关联，比较裁剪区域内外的内容变化。仅凭基址和裁剪边界无法判定图形故障的原因。
- 末次 frame=163、jobs=175/175、large=62、failed=fatal=fault=0，最长 25460 µs，offscreenRp=296、pipeFail=computeDisp=0。TURUA 一次 29/02，ready=1，UFSERR、VRERR、BIOERR、NOSPACE、APPTRAP、APPFAULT、VMERR 至关机前采样均为零。配置已清空。166826 ms 的 op 193 返回 1。自动回 Android A 桌面，root、Enforcing、GPT 主备、B 全区和六个插件文件一致。gk2 无保留 pmsg，不能核对关机末段或 RESET CRC。APFS v3 xid=23708，剩余 250390.38 MiB，活动库和系统库各命中 52 个目标，IconState 41、DesiredIconState 43。 历史 Preferences 同签名仍有 6 次。本轮没有发起设置启动，不能作为设置修复验收。脚本回归 29 项通过。

### F46gl 候选 / v18 G720 渲染批次上限（主机）

复查 gk2，128343 至 130069 ms 间，显示从 148 增至 154，但第 150 至 154 帧的 CSF 计数停在 162，icother.completed 停在 150。其后 offscreenRp 从 56 跳至 235。插件在生成指令之前记录 RP，在同步走完后才发布 icother。v17 中超出后端 65536 字节环的指令会在用户态被拒绝，达不到内核 CSF 计数点。错误回调还依赖 gDiagLink.port 非零。以往的 failed=0 和空错误文件不足以判定每个 CB 提交成功。F46gg 曾在长度恰为 65536 时出现故障，硬件边界保持不变。

0023 为 24B156 v12 RGhA 的同步显示提交增加分段。按实际生成的指令长度检测，保留末尾 64 字节空隙。在没有异步前段和 RCH9 别名、启用末端清理的前提下，仅对超过 65472 字节且含多个完整渲染通道的批次重做指令生成。恢复生成前的 arena 游标，保留已准备的绘制输入，按原顺序递归二分并分别生成独立指令流。全部通过检查后才开始提交，每段在同一队列完成同步等待。中途失败立即停止，禁止重放已提交的前段。单通道仍超限、混合计算、空间不足均保留错误路径。重新生成时底层 FB 准备次数可能增加，不能直接当作实际硬件通道数。

v18 跟踪增加每个 CB 的 END 记录，含生成前后最大指令长度、计划段数、提交成功数及终止位置。check_glass_trace.py --batches 要求每个采样 CB 的同步路径走完。backboardd 命令错误按固定类别记录，脱离可选诊断端口。Linux 上使用实际 v12 类型与模拟生成器测试 64 KiB 边界、递归拆分、顺序、越界、后段生成失败和中途提交失败，UBSan 通过。六组 Python 共 30 项通过。v18 合编 34 个单元，签名后 8488288 字节，SHA-256 `edb7eff0244ebf4df6f4b0ba849550b3d94c1e9d4c4bf074ee785385d1bc944b`，CDHash `8b6d065db9776dce50cd3577109175a0091e7db8`。verify_metal_bundle 通过，目标 nmm-next，保留 nmm 的 v17。此处尚未核实大批次是否解释真机残影。

### F46gl / v18 构建与预装（2027-01-02）

- 对应 fc9a93f3391b724ed8b976471ef75fac6bc0080a，16 KiB，严格预链接 0 missing、0 stubbed，214 + 50 个分支核对通过。解包检查 v18/v17/v16/probe 计数为 1/0/0/2，选择 nmm-next。离线包 50831360 字节，SHA-256 `8aaad79ec1c43ae14fb29c9d106fd784154a1f91798e791969eee66d5eedef67`。本地 AVB 校验通过，K70U-F46gl/boot.lab.bin SHA-256 `7dac43805b1e82b99b562ff910485af6d84e0700c3a187cdfee3f0f117b00ce1`。已从构建机清理本轮临时固件、预链接文件，确认三台 VM 均 TERMINATED。
- gk3 仍为 F46gk / v17。启动后至 138299 ms 停在第 5 帧，未匹配 Dock，CSF 12/12。通过 USB SSH 校验了活动 v17，检查备用签名目录时 SSH 命令失败，尚未执行写入。163064 ms 的 op 193 返回 1，自动回 Android A。桌面、root、SELinux、主备 GPT 和 B 镜像正常。APFS v3 xid=23926，v17、v16 六个文件与上轮一致，配置为空。日志到 K70BUF idle，3 条 VMERR，缺 RESET 封口。APFS 还保留上轮的 16 个 CB，不能当作本次采样。后续安装以 Dock 匹配为前提，只读 SSH 退出 255 时最多重试一次，写入不重试。
- gk4 第 33 帧匹配四个 Dock 图标，核对活动只读映射、备用路径和 v16 正文后，仅写 nmm-next 的主程序。USB SSH 回读 v18 三个文件，活动 v17 未变。第 464 帧 CSF 472/472、large=98、最长 21990 µs，无 failed、fatal、fault、UFSERR、BIOERR、VRERR、NOSPACE。199438 ms 的 op 193 返回 1。日志至 K70BUF idle，缺封口，4 条 VMERR。自动回 A，桌面、root、Enforcing、GPT 与旧 B 均通过。APFS v3 xid=24204，剩余 250106.76 MiB，核对 v17、v18 六个文件一致，配置为空，应用库及系统库各 52，IconState 41，DesiredIconState 43。
- 2027-01-03 复核指定设备、已解锁的 Android A、GPT 主备、B 的 AVB 父链及旧镜像摘要，确认 boot_b 为 sdc70、4 KiB LBA 445696..462079。仅更新该分区，64 MiB 读回 SHA-256 与 F46gl 签名结果相同。已移除手机临时文件。

### F46gl / v18 在控制中心实测 G720 分段提交（2027-01-03）

镜像 K70U-F46gl/boot.lab.bin 对应 fc9a93f3391b724ed8b976471ef75fac6bc0080a。本轮 ring=0、armed=5、timed=1、gear=4，四个 Dock 图标从第 29 帧开始匹配。核实 nmm-next 只读映射和空配置。无物理触控报告，按 gk2 的策略设置 afbc_priv=0、rgha_frames=32、trace_frames=24，使用相同控制中心手势。SSH 取回 262369 字节，清空配置并回读。主屏前 8 次转换全部逐像素匹配，均有非黑全屏脉冲。主屏后另有 17 次转换，16 次显示，1 次被替换，0 次失败。面板仍保留 CPU 逐像素校验、拷贝和回退。

| 追踪 CB | RP | 绘制数 | 初始指令字节 | 再生成后最大段 | 成功提交 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 4 | 64 | 253 | 96440 | 55584 | 2/2 |
| 6 | 46 | 252 | 99968 | 52648 | 2/2 |
| 7 | 14 | 230 | 83336 | 50600 | 2/2 |

- check_glass_trace.py --batches --linear-samples --surfaces 校验 17 个 CB 均到 done，20 段均成功，含未分段在内最长 61384 字节。以上 3 个原始批次均超过 65536 字节的后端限制。原策略标志 hazard=0、pipe=0、tib=1、split=0，其中 split 是原生 scanout_split 开关，与 v18 按字节分段无关。307 个 RP，91 个全屏 RGhA 通道，77 个采样基址命中前序全屏目标。追踪中仍有 1 个 AFBC 目标和 1 个非线性绑定。两次控制中心的批次和采样时刻不同，未观测到 v17 具体哪次提交被拒绝，不能外推为所有旧卡死的根因。
- 新增 check_dock_samples.py，传入同次启动稳定 Home 预览及若干待比较的 USB 预览。只统计 610×1356 预览 y≥1160 且 Home RGB 通道极差≥40 的参考点，在相同坐标比较 RGB 完全相等数。gk2 的参考帧 122 与 gl 的参考帧 78 各有 8772 点。gk2 第 150、154、157、158、159、160、162、163 帧依次保留 407、407、8772、407、8772、407、407、8772 点。gl 手势初始第 105、108 帧仍保留 8772 点，随后采集的 110、114、116、117、119、120、121、122 帧均为零。gl 末帧可见完整模糊背景和控件，未复现旧版的放大齿轮、黑色矩形和清晰 Dock 交替残留。121 与 122 仅在预览 [534,559) × [87,99) 内改变 264 个像素。该指标不验证色准、上屏同步或全部帧。
- 末次帧 122，作业 151/151，large=61，最长 47480 µs，extended=recovered=failed=fatal=fault=0，offscreenRp=267、pipeFail=0。TURUA 29/02 一次后 ready=1，UFSERR、VRERR、BIOERR、NOSPACE、APPTRAP、APPFAULT、VMERR 至关机前采样均为零。167371 ms 的 op 193 返回 1。

gl 回 Android A 后，桌面、root、SELinux Enforcing、主备 GPT 与 B 摘要匹配。APFS v3 xid=24442，剩余 250008.80 MiB，配置为空，两个插件六个文件正确。APFS 追踪和 USB SSH 的 262369 字节完全一致。活跃库和系统库各 52，IconState 41、DesiredIconState 43。历史 Preferences 同签名仍为 6 份，此轮未打开设置。主机入口 165 项测试通过。

**关机未通过严格校验。** 8 核 16 KiB，N12 首个非黑脉冲 #1。关机期间有一条 VMERR。十项关机标记齐全，但 K70BUF idle 后仍有 CENSUS、SMPCORE、MREFRESH 等，再出现一条 K70PAN，格式为 Ticket spinlock timeout。未见 KLOCK、KFRAME、K70TIME、K70SITE 或 RESET 封口，不能确认锁、持有者或发生线程。此处 panic 晚于合成采样，不能按成功返回 A 推定正常关机，也没有证据将其归因于分段提交。

### F46gl 第二轮 / 默认压缩和显示策略（2027-01-03）

- gl2 复核同一镜像后切 B，没有重刷。ring=2、armed=0、timed=1、gear=4。第 35 帧四个 Dock 图标匹配，核对 nmm-next 只读挂载。只设置 trace_frames=24 采样，使用默认 AFBC 和显示转换策略，没有申请额外转换。无物理触控报告。启动 8 次转换均匹配，均有非黑全屏脉冲。末次转换计数仍为 8/8。控制中心的渲染作业使用硬件，未在此次主屏后执行额外的硬件显示格式转换。
- 第 7、9、10、11、12 个 CB 的原始指令分别为 96440、99968、92744、84432、84432 字节，均各自分成两段。19/19 个 CB 到 done，24/24 段提交，最大段 61872 字节。333 个 RP 中有 92 个 AFBC 目标，记录到 607 个非线性绑定。98 个全屏 RGhA 通道，82 个采样基址命中前序全屏目标。玻璃和模糊同现于 13 个 CB。两轮合计 8 个超长批次都观察到拆分并完成，但没有对照关闭分段的 v18，仍需区分实测与单因归因。
- 以 Home 第 130 帧为参考，157、160 帧均保留 8772 个原位彩色点。162、166、167、168、170、171、172、173 均保留零个。两个版本的比较限于 USB 预览。gl2 的 172 到 173 帧也仅在 [534,559) × [87,99) 内变化 264 个像素。gl 的 122 帧与 gl2 的 173 帧共 827160 个像素中仅 7 个不同。两轮均未重现旧的矩形残留。
- 末次 173 帧，CSF 187/187，large=78，最长 28523 µs，extended=recovered=failed=fatal=fault=0，offscreenRp=295、pipeFail=0。一次 TURUA 29/02 后 ready=1。关机前采样 UFSERR、VRERR、BIOERR、NOSPACE、APPTRAP、APPFAULT、VMERR 全零。配置已清空，167109 ms 的 op 193 返回 1。自动回 A，桌面、root、Enforcing、GPT 主备及 B 全区匹配，无可用 pmsg，无法核实关机末段。APFS v3 xid=24666，剩余 249864.25 MiB。v17、v18 各三个文件一致，274603 字节追踪与 SSH 取回版本相同。两份应用库各 52 个目标，IconState 41、DesiredIconState 43。历史设置同签名 6 份。

### 0081 / 低日志内核的 Ticket spinlock 超时现场（2027-01-03）

F46gl 的 K70PAN 只有格式串。0039 的 rothkoFatalContext 依赖 ROTHKO_CACHE_TRACE，Mali live 构建要求 lab-low-log，构建脚本在低日志下不定义该宏。F46gl 的实际 lock_ticket.c 编译记录具有 ROTHKO_24B156、ROTHKO_WAKE_TRACE，没有 ROTHKO_CACHE_TRACE。追踪代码中出现 KLOCK 字符串本身不能说明超时钩子已编入。

0081 位于 0039 的低日志分支。在已决定 panic 的路径中，首次超时先通过 rothkoPmsgStage 输出 K70LOCK 的本 CPU、owner CPU 提示和当前 ticket 低 8 位。CPU 超出 0..7 时用 255 表示未知。随后尝试 K70WAIT，最多 8 个对齐的内核正文调用点偏移，越界或缺失置零。没有记录锁地址、线程指针或原始 PC。保持原超时及 panic 处理。check_native_pages.py 的严格关机检查也拒绝只有部分新标记的日志。

- patch series 与 resolver 都为 81 项，0039 与 0081 的 lock_ticket.c 补丁在主机上下文测试通过。入口测试 166 项通过。drivers/RothkoRamMedia/Test/test_ticket_timeout.py 使用实际补丁函数、模拟回溯和 Zig cc 0.14.1 UBSan，覆盖无效 owner、短栈、边界、缺少正文区间和只记录一次。
- 在指定构建机隔离目录应用到 F46gl 实际 XNU 源码的 lock_ticket.c。首次尝试额外引入 BSD libkern 头导致类型冲突，已去掉。复用 DEVELOPMENT_ARM64_BCM2837 的 clang-24 编译记录，基线与修改后均成功、各 277 条警告，按内容比较无新增。新目标 143648 字节，含 K70LOCK、K70WAIT 和 rothkoPmsgStage 引用。原目标未变，隔离文件均已删除。
- 仅验证到 ARM64 目标文件。当前手机的 F46gl 没有 0081。下一次完整内核构建需确认这两个标记进入最终映像。如再次在 K70BUF idle 后超时，按同版内核符号核对等待者调用点及持锁 CPU 提示。没有现场证据前不延长超时，不跳过关机步骤。

收尾时指定构建机已停止，三台 VM 均确认 TERMINATED。手机保持 Android A，B 仍为只更新过一次的 F46gl。

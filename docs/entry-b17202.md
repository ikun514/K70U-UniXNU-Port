# Redmi K70 至尊版首次确认 XNU 入口

2026-12-27，指定的 12 GiB Redmi K70 至尊版（2407FRK8EC，rothko，MT6989）从 B 槽运行带诊断返回分支的原生 arm64e XNU。上一次启动的 Linux 版本行出现 **`K70U-XNU b17202:X:425b7001`**。该值与入口计算的页地址、硬件异常级别和返回路径一致。这项实测仅覆盖 XNU 入口至启动参数读取。

## 构建和镜像

| 项目 | 本次实际使用的内容 |
| --- | --- |
| 候选系统 | iPhone iOS 27.2.1（24B156），iPhone18,2，phone |
| 内核 | [c94ea72](https://github.com/ikun514/K70U-UniXNU-Port/commit/c94ea7278c0257aaa2552c605efd46d8dc2d37ad) 的 XNU 12377.121.6，4 KiB 配置，clean-native.macho，23,760,648 字节，未做系统预链接 |
| 入口版本 | [3240c0c](https://github.com/ikun514/K70U-UniXNU-Port/commit/3240c0cef6dddabbc8e3c3945ea5af91a5f46c69) 的 [return.S](../scripts/legacy/return.S)，Zig 0.13，aarch64-freestanding-none，LAB_BANNER 模式，[pack.py](../scripts/legacy/pack.py) 使用标记 b17202 和合成测试 ADT |
| boot_b | K70U-b17202/boot.lab.bin，67,108,864 字节。Android v4，legacy LZ4，压缩内核 32,007,866 字节（0x01e866ba） |
| init_boot_b 和 vbmeta_b | 沿用 [98f06ae](https://github.com/ikun514/K70U-UniXNU-Port/commit/98f06ae63cbfc656e83492886ad30a632a57cdf6) 的 K70U-b17201/init_boot.img 和 vbmeta.img，8,388,608 和 10,304 字节。前者只负责最小 Linux 日志和重启 |
| 固件环境 | 原机解锁的硬件 Fastboot，保留 B 槽原 vendor_boot、dtbo、pvmfw 和设备固件。此次不经过 UEFI 或 DarwinBoot。未写入任何 LK 分区 |
| 设备状态 | 测试前 A 已标记成功。硬件 Fastboot 写入 boot_b 成功，重进引导加载程序后确认活动槽 B，A 可启动，B 剩余 6 次 |

这些工程镜像只用于这台实验机，不分发镜像、密钥或原始日志。实验版缺少完整 iOS 运行环境，不能用作日常系统。

## 证据如何对应到入口

1. 刷入前的旧控制台没有 b17202。恢复 A 后，从设备读回 boot_b 的 32,014,336 字节 Android 主体，头部为 b17202，长度与厂商启动记录的 kernel_sz 一致。解压后 Linux 版本行的静态占位是 `K70U-XNU b17202:0:pending!`，镜像没有成功字符串。
2. 对照 Mach-O 的 LC_UNIXTHREAD、十个非空装载段及实机读回的指令，入口 0x4294E490 分支到 0x4295005C。这里的 12 条原始指令设置低异常向量并读取 boot_args。其中 0x42950084 的 ADRP 把 0x425B7000 写入 x25，下一条加载 x26。0x4295008C 的原始指令被诊断分支替换，跳往 0x42400200。
3. 诊断页恢复 VBAR_EL1 和 DAIF，检查 x20 至 x24 及 x26。通过后计算 `x25 | (CurrentEL >> 2)`，把结果与阶段 X 写入本次实验内核的内存版本行，随后返回 0x41BFA460。Linux 稍后打印该版本行。这里以启动后保留的日志作为入口执行证据，没有硬件逐指令追踪。
4. 42,418 字节的 console-ramoops-0 含唯一匹配版本行，另有独立的 EL1 报告。恢复后 A 的 /proc/version 中没有该标记。b17201 的 PID 1 仍报告旧内存盘标记 pending!，它未参与 b17202 的判定。

以下摘录只保留诊断字段，省略设备与构建环境信息。

```text
[0.000000] Linux version 6.1.162-android14-11-gddab21e1a7ae […] K70U-XNU b17202:X:425b7001
[0.040396] CPU: All CPU(s) started at EL1
[0.267705] rootfs image is not initramfs (Decoding failed); looks like an initrd
[0.291274] Run /init as init process
[0.291593] K70U-ENTRY b17201 pending!
[1.293281] reboot: Restarting system with command 'bootloader'
```

[只读检查器](../scripts/legacy/banner_evidence.py)使用 Python 3 和 lz4。设备日志应在下一次重启前采集。原始测试用内存管道传入实机 boot_b 主体和 pstore，不保存原始日志。也可在保留同一轮控制台的条件下用以下命令对照构建文件。

```sh
adb exec-out su -c 'cat /sys/fs/pstore/console-ramoops-0' | python scripts/legacy/banner_evidence.py /local/K70U-b17202/boot.lab.bin /local/clean-native.macho
```

检查结果为 `b17202 X 425b7001, native entry 0x4294e490, x25=0x425b7000, EL1`。将内存样本改回 pending! 或改为与 EL1 冲突的低位 2 均被拒绝。此检查限定为这次构建的指令与日志关联，不能代替启动认证。

## 停点、异常与恢复

- 加载器先报告工程根公钥不受设备信任。该解锁实验机继续加载，未修改设备的信任设置。
- 经验证的 XNU 区间内没有观察到故障。**测试主动止于 0x4295008C**，在 XNU 打开 MMU 前返回 Linux。因此没有 XNU 页表切换、平台驱动、系统根卷或 iOS 界面的实测结论。
- 返回 Linux 后出现内存盘解码警告，随后 /init 仍正常执行。请求重启至 bootloader 未按预期枚举 Fastboot。厂商日志中有六组对应的压缩内核长度，不能据此分别认定六次入口成功。
- A/B 重试耗尽后设备自动选回 A。实测 _a、sys.boot_completed=1、uid=0、SELinux Enforcing。A 标记成功，B 优先级与重试次数均为 0。B 上保留工程样本，未改写 A 的系统或启动分区。不要把 B 当作日常系统切回。
- 后续应把入口之后的异常向量、页表和 MMU 切换拆成新检查点，并先处理可控返回与内存盘解码。

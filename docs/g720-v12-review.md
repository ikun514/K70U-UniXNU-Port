# K70U 的 G720 移植方案复核

复核基线为 K70U `92daa0c`、[NativeMaliMetal 7445c69](https://github.com/liang1228/NativeMaliMetal/tree/7445c697949f8f70f412f2cf872188f00cb7413c)、本地 Mesa `85fda3b36405bcaea8bffc64aa4f2651dc90770d`，并纳入 [F46cs 真机结果](rothko-lab.md#f46cs-只读应用目录)。下表中的 H 编号对应这次收到的外部评审。未将其原文、私有路径或真机数据加入仓库。

## 结论

建议复用 NativeMaliMetal 的编译和运行时分层、测试及接口设计。K70U 保留本机电源、内存和显示实现。先让一个独立计算任务通过真实用户态接口提交、完成、校验和回收，再接入系统合成。目前已验证的任务由内核实验线程发起。它没有证明应用可以使用 Metal。

| 项目 | 核对结果 | 处理 |
| --- | --- | --- |
| H1 应用迁移 | 迁移偏好已重建，LastBuildInfo、MigrationInfo 都对应当前版。F46cr 回读时触发文件为 0:501、0644，父目录 501:501、0755。仅凭文件属主不能断定无法删除，参见 [Apple unlink(2)](https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man2/unlink.2.html)。F46cs 中 installd 已查找计算器的 Info.plist，资源库仍只有两个应用。 | 下一步区分安装服务枚举、注册结果和桌面展示。缺少某类绝对路径事件不能证明插件从未运行。保留原布局及同意状态。 |
| H2 图标探针 | 现有探针只做过主机构建与签名格式检查。8 位 BGRA 源不能覆盖所有图标格式，29.5×3 也有半像素取整差异。没有该探针在 iOS 被杀的记录。 | 使用受支持的独立测试程序运行。按实际格式、位深、颜色空间和输出尺寸记录。先测直接创建与包装调用的差异，浮点和扩展色域仍是假设。 |
| H3 压缩画面 | [Apple TN3121](https://developer.apple.com/documentation/technotes/tn3121-selecting-a-pixel-format-for-an-avcapturevideodataoutput) 将 `&BGA` 定义为无损压缩。K70U 的线性读取路径没有解压器。F46ci 到 F46cr 的 480 条 MSWAP 样本都是普通 BGRA。 | `5fc0c66` 在本机入口拒绝该格式，前移地址范围检查。白线原因仍未确定。 |
| H4 两路日志 | 原 GPU1 与 PMSG 分别抢锁，存在丢样或顺序不一致的可能。F46cr 和 F46cs 分别有 191、192 条事件吻合。 | `6d01307` 按 PMSG 提交顺序追加 GPU1，关电后在锁外计算 CRC。USB 状态 3 表示尚未就绪，5 表示记录不完整。 |
| H5 崩溃栈 | 四次完整陷阱共需 76 条记录，超过原来的 64 条。F46cp 的三个退出没有相应的 Preferences 栈探针，不能说那次已经用掉 57 条。 | `848888c` 将共享上限设为 128，回放验证四份完整栈，持续故障仍可能耗尽配额。 |
| H6 分区表 | 原检查器要求保持这台实验机已有的全零尾区。它能检查离线候选表的变化范围，无法证明回退能力。盘尾与标准 GPT 的尾部占用不同。 | 保留特例检查。任何新的冗余方案需要独立验证有效末块、表项区、CRC、启动兼容性和恢复，不自动改写真机。 |
| H7 F2FS | 检查器只覆盖三组超级块。已核实临时文件回读，未验证加密卷、已用尾段迁移和掉电恢复。空闲量大于需求一块仅是函数的最低门槛。 | 继续[离线验证](linux-build.md#f46cr-后的等容量-f2fs-往返测试)，不能据此放行实际缩容。 |
| H8 容量 | `ram_var` 的 RAM 配置与持久化 Data 的独立范围不同。256 GiB 若走每页一个 64 位指针的内存表，表本身就要 512 MiB。 | `0c4f604` 让 RAM 参数与 CLI 使用同一列表，增加 APFS 超级块 Fletcher 校验和及 UUID 字段检查。保留 256 GiB 离线稀疏镜像测试。 |

F46cs 的内核版本为 `43a3c9d`。表中后续修复均经过主机验证，还需在新镜像中复验。F46cs 的首帧混合输出没有改变背景，这一独立问题已在 `2c4fd78` 增加暗色回归测试。保留原验收门槛。

## 从 v13 到 v12

- [Mesa Panfrost 支持表](https://docs.mesa3d.org/drivers/panfrost.html)列出 G720 对应 v12。所查 Mesa 的 `src/panfrost/model/pan_model.c` 第 94 行是 G720，参数为 `MODEL_TB_SIZES(65536, 32768)`。第 96 行写的是 G725，不能用该行单独证明 G925 的配置。该版本的 `pan_get_model` 接收两个参数。
- 当前上游 [iOS 构建脚本](https://github.com/liang1228/NativeMaliMetal/blob/7445c697949f8f70f412f2cf872188f00cb7413c/objc/tools/build_bundle_ios27.py#L147) 和链接库均选 v13。应固定兼容 Mesa 版本，逐项复核生成的 v12 打包器、描述符字段、着色器和缓存键。v12 的 Early ZS Always 为 3，v13 的 Prepass Always 为 5。相同结构大小不能保证相同位含义。
- [设备队列](https://github.com/liang1228/NativeMaliMetal/blob/7445c697949f8f70f412f2cf872188f00cb7413c/objc/NativeMaliMetalV2/NMMDeviceQueue.mm#L743-L759) 有特定系统版本的内存写入逻辑和 3200×2136 条件。K70U 排除该逻辑，直接使用实际显示几何和受支持的配置接口。内存池上限须依据实测峰值和回收压力调整，不能相加后当作已分配内存。
- [编码器实现](https://github.com/liang1228/NativeMaliMetal/blob/7445c697949f8f70f412f2cf872188f00cb7413c/runtime/src/nm_mali_encoders.cpp#L328-L331) 的计算、渲染和拷贝更新接口为空，等待接口最多请求预刷新。需要单独验证跨任务执行依赖、缓存可见性与资源回收，不能把队列读取位置当成着色器完成标志。
- MT6989 沿用本仓库 `CsfLayout.h`、`CsfAs0.h`、`CsfShutdown.h` 及 GPUEB 实测顺序。AS0 的 MEMATTR 为 `0x4c88`，非缓存索引为 1。其他槽位、跨地址空间映射和 v12 同步指令需分别验证。CPU MAIR 和 GPU MEMATTR 的编码不能仅凭数值类比。
- 用户态接口先验证独立进程和受限任务。提交期间持有资源引用，超时保留回收屏障，覆盖进程退出、取消、重复回收与缓存同步。外部报告关于其他驱动的并发和权限判断未做独立复现，不作为已证实故障。暂不引入全局授权、固定共享缓存写入或放宽系统内存映射策略。

## 下一次真机判据

1. 核对 APPVIEW、APPLIVE 与安装服务决定，确认系统注册及目标应用真实激活。保留原先的设置和电话作为对照。
2. G720 的 GWORK 分别记录提交到观察到同步计数、随后刷新到校验完成的耗时。二者包含 CPU 轮询和调度，不能直接当作着色器执行时间。要求三次结果、保护区、送显和关电通过，并核对独立日志。
3. 在独立用户态计算与合成任务通过后，再衡量稳定桌面帧间隔、输入到送显延迟、内存压力和温度，覆盖启动、切换与恢复。三个小块的成功不能代替上述测试。

# K70U UniXNU · iPhone iOS 27.2.1

面向 **Redmi K70 至尊版**（`rothko`，天玑 9300+ / MT6989）的 UniXNU 移植。目标为 iOS 27.2.1（24B156），参考机型 `iPhone18,2`（V54AP），采用 arm64e、4 KiB 页和 `phone` 界面配置。

## 当前进度

**[F46ed 常驻后桌面和设置](docs/rothko-lab.md#f46ed-常驻后桌面和设置)**　开机约 24 分钟后，真机预览第 419 帧显示设置与电话图标。五份同一启动会话的设置崩溃报告均指向 `_IconServices_SwiftUI + 0x5eec`。常驻期间 USB 仍报 apptrap=0。旧版的计数不能用来排除应用崩溃。

**[F46ee 触控构建](docs/linux-build.md#f46ee-触控构建)**　修正触控轮询间隔和连续传输错误后的重试，常驻后继续更新 USB 触控计数。签名及主机检查通过，尚未刷入。

**[F46ed 首次真机常驻验证](docs/rothko-lab.md#f46ed-首次真机常驻验证)**　原 2 GiB 持久 Data 上，越过 180 秒启动检查后继续运行。连续观察 152.483 秒，SpringBoard 和 backboardd 的 PID 不变，采样推进 150 秒。常驻后 USB SSH 再次通过 G720 离屏客户端检查。尚未验证常驻后的实际触摸响应、长期稳定性或完整应用集。

**[F46ec 真机触控与 G720 缓存对照](docs/rothko-lab.md#f46ec-真机触控与-g720-缓存对照)**　8 组按下到下一次送显提交完成的间隔为 11.1–266.5 ms，其中 3 组在进入显示复制前就已超过 200 ms。G720 离屏全屏混合的平均执行时间从 34.749 降到 30.551 ms，8 次提交均完成。仍需定位界面长停顿。

**[F46eb 全量暂存真机验证](docs/rothko-lab.md#f46eb-全量暂存真机验证)**　4 GiB 临时 Data 下，52 包共 6016 个文件全部写入，原 2 GiB 持久 Data 原样保留。第 5 帧开始有非黑画面。约第 171 秒 SpringBoard 和 Setup 退出后重启。尚未验证全量注册、图标和常驻。

**[F46dz 持续复用显示映射](docs/rothko-lab.md#f46dz-持续复用显示映射)**　启动第 2–48 帧的 CPU 复制中位数从 F46dw 的 19.285 ms 降至 2.923 ms。49 个送显采样均非黑，独立 G720 离屏测试完成 8/8 次提交。仍使用 2 GiB Data 和 180 秒窗口，未验证触摸延迟或常驻。后续 [0066 常驻检查](docs/linux-build.md#常驻运行检查)已通过主机模拟。

**[F46dy 映射复用实测](docs/rothko-lab.md#f46dy-iosurface-映射复用)**　同次启动内对照。启用映射保留的 24 帧中，22 帧复用成功。复用帧的复制中位数 2.910 ms，未保留映射的 23 帧为 21.407 ms。尚无触摸反馈延迟数据。

**[F46ea 常驻与全量应用构建](docs/linux-build.md#f46ea-常驻与全量应用构建)**　4 GiB Data、52 个暂存包、持续复用显示映射，180 秒启动检查通过后继续运行，每 10 秒刷新两个桌面进程的状态。编译、严格预链接和本地签名校验已通过。**尚未上机**。与旧 2 GiB Data 布局重叠，不能直接升级。

**[F46dw 存储与交互实测](docs/rothko-lab.md#f46dw-存储与交互实测)**　2 GiB Data 仅余 583.92 MiB，全量暂存应用约 1186 MiB。暂停缓存实验。设置两次在图标重绘时崩溃。G720 通过四次全屏及两次局部离屏混合，桌面仍有卡顿。

**[F46dv 图标重绘与 G720 回读](docs/rothko-lab.md#f46dv-图标重绘与-g720-回读)**　独立图标测试 60/70。10 个 DeviceGray 用例在 IconFoundation 创建上下文时均返回空，直接 CoreGraphics 对照均成功。尚未确认设置崩溃时的图像格式。新版 G720 离屏后端通过 3 次提交，按导入页地址回读全屏结果，像素与填充零差异。

**[F46du 系统画面与设置](docs/rothko-lab.md#f46du-真实-iosurface-双层复制对照)**　48 帧完成双层送显。新旧 CPU 复制路径的中位数只差 22 微秒，没有稳定提速。设置两次启动均在图标重绘期间触发 SIGTRAP，已逐帧核对系统报告。G720 独立离屏回归完成 3 次提交。

**[F46dt 真机结果](docs/rothko-lab.md#f46dt-低日志模式下的-iosurface-调用)**　[NativeMaliMetal v12 计算后端](kits/rothko/metal/README.md#offscreen-nativemalimetal-compute)的 arm64e C++ 客户端完成 3 次 G720 提交。1220×2712 的 mmap 离屏混合通过全部像素和行尾填充校验，执行段 22.620 毫秒，用户态提交等待 33.527 毫秒。

**桌面仍由 CPU 合成。** 通过 USB SSH 启动的 mobile 测试进程成功打开 Mali 服务，但打开 IOSurfaceRoot 时返回 `kIOReturnNotPermitted`（`0xe00002e2`）。该结果仅适用于本次测试进程。应用通过 Metal 送显仍待验证。

### 早期实验记录

**[F46cx 整宽合成](docs/rothko-lab.md#f46cx-首次验证-1220-像素宽的-g720-合成)与 [F46cy 多核测试](docs/rothko-lab.md#f46cy-整宽多核合成与第-27-帧日志缺口)**　G720 在锁屏上连续合成三次 1220×12 区域。F46cx 通过双路校验。F46cy 观察到 12 核同时就绪，三次提交至同步中位数为 250 微秒，第 27 帧日志有缺口，未通过整轮验收。任务由内核发起，桌面主体仍由 CPU 合成。

**[F46cw 独立客户端](docs/rothko-lab.md#f46cw-客户端启动受阻用户缓存改名成功)**　独立程序在激活前返回 EPERM。尚未验证应用通过 Metal 发起 GPU 任务。设置的图标重绘闪退和五个目标应用的用户注册仍未解决。

[G720 v12 移植方案复核](docs/g720-v12-review.md)　记录上游与本机的差异、审计修复和下一轮验收条件。

**[F46cu G720 批量读取](docs/rothko-lab.md#f46cu-批量读取与应用缓存访问)**　真机三次局部混合的刷新及校验耗时为 57、35、50 微秒，194 条事件与 USB 一致。桌面仍由 CPU 合成。独立用户态客户端已经构建，队列已通过主机测试，随后 F46cv 已在真机观察到空闲服务。

**[F46ct 应用注册与 G720 计时](docs/rothko-lab.md#f46ct-应用注册与-g720-计时)**　保留旧缓存后，新 LaunchServices 缓存第一次同时出现计算器、通讯录、文件、日历和时钟的路径，再次启动后五项只留在系统缓存中，用户缓存失去这五项路径。应用启动仍待验证。第二次启动 G720 连续三帧 32×12 局部混合通过，桌面仍由 CPU 合成。

**[F46cs 只读应用目录](docs/rothko-lab.md#f46cs-只读应用目录)**　系统安装服务已能找到计算器及其 Info.plist。应用资源库仍只显示电话与设置。G720 三帧读回通过，首帧混合结果与背景相同，未通过完整验收。

**[F46cr G720 实时画面混合](docs/rothko-lab.md#f46cr-g720-实时画面混合)**　真机连续三帧通过同一 32×12 区域的前后帧混合，输出和两份送显副本逐像素一致。桌面仍由 CPU 合成。设置闪退已[定位到图标重绘](docs/rothko-lab.md#f46cq-设置闪退定位)，尚未修复。五个应用仍在暂存区。

**[F46cl G720 读写混合](docs/rothko-lab.md#f46cl-g720-读取与混合)**　G720 读取预填的棋盘格并与渐变色混合，768 个像素与 LLVM 参考图一致。桌面仍由 CPU 合成。实机已验证锁屏、小组件与设置进程启动，白底短线仍待排查。安装服务已启动，五个应用仍在暂存区。

[**F46ch-r2 桌面实测**](docs/rothko-lab.md#f46ch-无密码状态sls3首进-ios-2721-桌面与-settings)　已在 K70U 上用手势进入 iOS 27.2.1 桌面，打开小组件、Spotlight、键盘和设置。当前桌面只有 Settings 和 Phone，部分图标缺失。两轮调档均因温控保护提前结束。

**[F46cj 同步与应用暂存](docs/rothko-lab.md#f46cj-运行中同步与五个原版应用)**　G720 首次运行中同步通过，随后执行 AIR 图块。363 条 GPU 和显示事件与 USB 一致。真机上滑进入桌面，记录到 117 份触摸报告。计算器、通讯录、文件、日历、时钟已写入 Data 并校验主程序，仍在等待系统安装。桌面由 CPU 合成，另有一帧白底短线待查。

[双系统与 256 GiB 进展](docs/linux-build.md#f46cr-后的等容量-f2fs-往返测试)　Android A 与定时实验 B 共存。等容量临时文件已完成缩容、扩回和内容比对。真机 4 KiB 扇区与加密卷恢复仍待验证，未改分区，当前 iOS Data 为 2 GiB。

[构建与验收](docs/linux-build.md#f46ci-同一-cs0-的两次提交) · [实验记录](docs/rothko-lab.md) · [设备配置](board.toml) · [适配记录](porting.toml)

## 早期实验

**[F46bg 控制台映射实测](docs/rothko-lab.md#f46bg-主层映射与双层属性实测)** 两层起始页均读到 0x44。相同直写阶段的提交间隔中位数从 F46bf 的 240.811 降至 133.616 毫秒。四次回读一致。120 秒窗口 CRC 通过，CPU7 最后两次 timer 相同，严格 SMP 检查未通过。

**[F46bf 显示复制实测](docs/rothko-lab.md#f46bf-双缓冲直写与分段计时)** 在同次启动中交替测试，普通帧提交间隔中位数从 769.916 降至 246.574 毫秒。默认从同一份 IOSurface 向两层直写，跳过逐帧主缓冲读回。四次抽检两层一致，八核 120 秒窗口 CRC 通过。尚未测量优化后的手势延迟。

**[F46bb 首次 G720 实机计算](docs/rothko-lab.md#f46bb-首次-g720-实机计算)** 在 [CSF 3.6 握手](docs/rothko-lab.md#f46ba-首次完成-g720-固件握手) 后，单次 Valhall 着色器写回 0x4b37305543534631，独立同步计数为 1，命令流取完 168 字节。当前仍由 CPU 合成，Metal 尚未接入。[F46bd](docs/rothko-lab.md#f46bd-计算与界面完成同一窗口) 保留 GPUEB 激活引用到复位，计算与界面在同一次 120 秒窗口实验中通过。当时退出激活会失去 USB 应答。后续 [F46cf](docs/linux-build.md#f46cf-独立的-gpu-提交与关电记录) 已在限定配置下验收引用归还。

**[F46at 直接读取 G720 身份](docs/rothko-lab.md#f46at-运行时激活后读取-g720-身份)** 已在 XNU 内通过 GPUEB 申请电源和运行时激活，读取 GPU_ID 0xc8700008，随后归还两项引用。120 秒窗口 CRC 与八核 29 组采样通过。此轮仅读取硬件身份。可用[双路 USB 采样](docs/linux-build.md#无-pmsg-时的窗口复盘)在没有保留日志时检查进程、首条 UFS 错误和逐核计数。

**[F46al USB IPv4 与持久 Data](docs/rothko-lab.md#f46al-usb-ipv4-与持久-data-首次建卷)** 用 WinUSB 接入 XNU 的 kue0，4 次 ARP 和 12 次 ICMP 回显通过，最大 IP 包 1500 字节。首次挂载 2 GiB APFS Data，300 秒窗口 CRC 正确。[重开验收](docs/rothko-lab.md#f46al-持久-data-重开与-usb-tcp)确认 VST=2、挂载成功并继续读写，首个非黑提交提前到第 144 秒。[交互控制台](docs/linux-build.md#xnu-usb-ipv4-和持久-data)支持状态和截图，SSH 仍缺设备端服务。

**[F46ak USB 双向调试与截屏](docs/rothko-lab.md#f46ak-usb-双向调试与截屏)** 已在实机上通过 WinUSB 使用 CDC-ECM 的 ping、status 和 screen。启动第 22.7 秒收到首次应答。4 张 610 × 1356 截图均完整，每张传输约 0.36 至 0.38 秒。可在回到 Android 前核对显示提交和启动状态。只在可信主机使用，当前无登录鉴权或 SSH。[构建与客户端命令](docs/linux-build.md#acm-日志和-ecm-双向调试)

**[F46aj 实触复测](docs/rothko-lab.md#f46aj-实触复测与提交间隔)** 在 1 GiB 易失 Data 和 G4 x2 下收到至少 309 条触控报告，采样 34 次按下和 34 次抬起。机主确认能响应，卡顿明显。38 帧中 26 帧全屏非黑，5 次回读一致。普通提交间隔中位数约 824 毫秒。CPU1 最后两次 SGI 计数持平，本次严格 SMP 检查未通过。

**[F46aj 八核与 G4 双通道](docs/rothko-lab.md#f46aj-八核-g4-双通道与-1024-mib-data)** 在实机跑满 300 秒，策略读取 689.56 MiB/s，81 个分卷头间隔 54.46 秒。启动第 238.25 秒出现非黑帧。Setup 存活至窗口结束，33 条非黑提交、5 次双缓冲回读一致。八核和 CRC 校验通过。

[F46ah](docs/rothko-lab.md#f46ah-八核-300-秒完整窗口全屏非黑帧与-512-mib-触顶) 记录到 486 条以上触控报告，机主确认画面随操作响应。512 MiB Data 出现至少 65536 次空间不足。[F46ai](docs/rothko-lab.md#f46ai-八核-1024-mib-稀疏-data-验收) 和 F46aj 扩至 1 GiB 后两轮均未观察到空间错误。Data 重启后清空，扩容后的真人交互结果见上方复测。

**[F46ae 八核和 G3 首次跑满 300 秒](docs/rothko-lab.md#f46ae-八核长窗与-activitykit-等待)**，CRC 正确，实时 ACM 收齐 280 条消息。CPU6 的交接记录有一项异常，严格检查未通过。SpringBoard 等待 ActivityKit 同步调用，尚未出现 Setup 和首帧。八核 80 秒的完整交接结果见 [F46x](docs/rothko-lab.md#f46x-八核短窗与跨簇中断验收)。

[F46v](docs/rothko-lab.md#f46v-usb0-高速串口首次实收) 打通 MT6989 USB0 的 CDC-ACM 单向进度。[F46w](docs/rothko-lab.md#f46w-g3-单通道与实时分卷进度) 在双核下把 UFS 提到 G3 Rate A 单通道，第 1 至 81 个分卷间隔从 98.11 秒降到 62.24 秒。Windows 在回 A 前收齐 81 个分卷序号，最终复位仍以 pmsg CRC 为准。[构建与监听](docs/linux-build.md#mt6989-实时进度与多核短测)。

**[F46t](docs/rothko-lab.md#f46t-双核恢复连续非黑帧) 修正 12 GiB 实验机的 DRAM 描述后，双核首次在第 195.844 秒提交非黑帧。** 48 条提交记录均为非黑，6 次双缓冲回读一致。Setup 同一 PID 运行至 240 秒，未见对齐异常。

[F46s](docs/rothko-lab.md#f46s-双核-240-秒与高窗口越界) 双核 240 秒 CRC 正确，Setup 于第 192 秒进入事件循环。唯一提交全黑。两次对齐异常都落在受管 WCOMB 页，实测高窗口超出 ADT 描述的 DRAM 上界。

**[F46r](docs/rothko-lab.md#f46r-双核启动与中断实测) 首次在 K70U 真机确认双核运行。** CPU1 到达 step 7，21 次采样中两核定时器和 SGI 计数持续增长。80 秒窗口正常结束，CRC 正确。双核首帧与 Setup 后续结果见 F46t。

[F46q](docs/rothko-lab.md#f46q-单核完整窗口与读盘回归) 跑满 420 秒，记录 42 次续期并通过日志 CRC。未复现 F46p 的 UFS 超时和缺页错误。backboardd 在 vImage 出现两次对齐异常，仅提交一帧黑屏。

**[F46p](docs/rothko-lab.md#f46p-单核实触与晚期缺页错误) 在同一轮实测中记录到 31 组单指按下和抬起、至少 186 次成功 HID 报告和至少 81 帧画面提交。** 界面卡顿，控件响应尚待确认。出现 5 次用户态缺页错误，未取得 420 秒结束标记和 CRC。

[F46n](docs/rothko-lab.md#f46n-真机单指报告与首帧后的-sigbus) 首次从 FT3683 的 A5 5F 差分矩阵识别出 5 组真实单指操作，成功上报 42 次。[F46o](docs/rothko-lab.md#f46o-检查首帧后的对齐异常与触摸) 记录到 39 次画面提交，未复现 backboardd 对齐异常，该次未捕获触点。[复测](docs/rothko-lab.md#f46o-复测与首帧条件)时机主已实触，但 300 秒内没有首帧，触控轮询未启动。

**[F46h](docs/rothko-lab.md#f46h-真机确认-ios-界面) 已在 K70U 真机显示 iOS 界面。** 机主拍到状态栏、底部提示、手势条和右下角圆形按钮。六次双缓冲读回均一致。[F46i](docs/rothko-lab.md#f46i-触控芯片识别和-setup-退出) 在 XNU 下读到 FT3683 身份。Setup 启动后被看门狗终止。触控交互和激活仍待验证。

**[F44t](docs/rothko-lab.md#f44t-真机结果) 和 [F44u](docs/rothko-lab.md#f44u-真机结果) 已在真机确认 XNU 苹果启动图持续可见。** DSI0 的 BUSY 位在提交前后均为 1。两层各读回 51,849 个非黑像素。

[F44y](docs/rothko-lab.md#f44y-真机结果) 确认 `backboardd` 成功打开 KeyStore 和原生显示客户端。[F45a](docs/rothko-lab.md#f45a-真机结果) 定位到 QuartzCore 轮询 `IOAcceleratorES`。[F45b](docs/rothko-lab.md#f45b-真机结果) 已通过此处，打开 `IOSurfaceRoot`。[F45d](docs/rothko-lab.md#f45d-真机结果) 确认 IOSurface 初始化响应符合 24B156 要求，QuartzCore 运行循环持续活动。

[F45h](docs/rothko-lab.md#f45h-真机结果) 确认 `SwapWait(0, 0x80000003)` 返回成功，随后六次采样均为 `state[4]=1`。QuartzCore 仍在 `begin_update` 前记录状态 `0xf7`，更新标志 `0x80010` 缺少掩码 `0x0a` 检查的两位。[F45i](docs/rothko-lab.md#f45i-真机结果) 在七次更新中仅见两个归属 `backboardd` 的上下文，未观察到合成器换帧。

[F45i2](docs/rothko-lab.md#f45i2-真机结果) 确认后出现的双上下文更新中，第二个上下文跳过标志汇总。SpringBoard 在筛选控制中心模块时等待 LaunchServices 同步回复。同期观察到的 8 次 `lsd` 启动均以 `SIGKILL` 结束，[F45j](docs/rothko-lab.md#f45j-真机结果) 的 12 次退出均记录到 `lsd` 自身 PID，未见直接调用 `kill(2)`、代码签名击杀或 jetsam 退出。[F45k2](docs/rothko-lab.md#f45k2-真机结果) 的九份投递栈均指向 KQ workloop 硬限制。

[F45l](docs/rothko-lab.md#f45l-真机结果) 修正 24B156 的 spawn 资源字段偏移，分开解码节流值 1 和 KQ 软硬限制 0/0。`lsd` 只启动一次，存活至末次普查。80 秒时 SpringBoard 仍在等待 LaunchServices，未观察到首次换帧。

[真机日志](docs/rothko-lab.md) · [构建说明](docs/linux-build.md) · [设备配置](board.toml) · [适配记录](porting.toml) · [同芯片项目](docs/mt6989.md)

[F46a](docs/rothko-lab.md#f46a-真机结果) 在 12 GiB 的 K70U 上实测 XNU 可用 **2496 MiB**。[F46d](docs/rothko-lab.md#f46d-真机结果) 使用 16 MiB 只读缓存和 128 MiB 临时 Data。原版 jetsam 下，`lsd` 持续到 210 秒，SpringBoard 在第 192 至 197 秒之间越过 LaunchServices 同步等待，随后进入 CoverSheet 初始化。[F46e2](docs/rothko-lab.md#f46e2-首次换帧请求) 已进入 SpringBoard 主事件循环，捕获到 backboardd 的 **3 次 BGRA 换帧请求**。[F46g](docs/rothko-lab.md#f46g-首次连续提交真实帧) 记录到 **至少 48 次真实换帧和 DSI0 提交**。前三帧双缓冲读回一致。

## F43b 至 F46h 真机结果

- 实验机从独立 `unixnu` 分区读取 OS 和 SystemOS，复用偏移 16,128 MiB 处的签名策略包。F43b 的 HS-G1 加载策略包实测 **104.89 MiB/s**。
- `--trust-media` 启用上游 `XNU_OWNER_ROOT_TRUST=1`。Apple 认证返回 `EAUTH(80)`，只读设备绑定与所有者校验通过后记录 `ACCEPT`。SystemOS 只读联合挂载成功，日志依次出现 `SYS_MOUNT_OK: /dev/disk5s1` 和 `DYLD_FLAGS_8`。F44 对应设备为 `/dev/disk1s1`，设备名由运行时解析。
- F43b 的 `FAULT #1..32` 和 `#128` 的 `result` 均为 0。前 128 对 `CALL/RETURN` 已记录，`SYS02K` 表示 SystemOS 已完成 2,048 次成功读请求。[采样范围与后续验证](docs/rothko-lab.md#f43b)
- F44 的 199 次缺页全部成功，主缓存和 17 个编号分卷均有正字节读取。未记录 `REGION`、`BREAK`、`FAIL`、`REASON` 或 `K70PAN`。
- F44b 达到 `SYS08K`，记录 82 次签名登记成功和 `REGION files=83 mappings=105 result=0`。首次失败为用户态缺页，随后出现 `REASON 11/2/11`。
- F44e 使用独立的 32 MiB APFS 内存盘，重启后内容丢弃。实测 `RAMVAR stage=8 error=0 dirs=31`，用户和内核地址宽度为 43 和 38 位。
- F44f 在撤下启动页表时建立最终地址宽度。实测 `VMSTART` 和 `VMABI` 均为 43/38/0。未再观察到此前的内核 IPC 异常或 libobjc 故障。

## 真机里程碑

| 轮次 | 观测结果 |
| --- | --- |
| [F26](docs/archive/rothko-lab-f01-f26.md#f26-真机结果) | 只读 AppOS 内存盘发布，识别 AppCryptex 卷 UUID |
| [F28](docs/handover-f27-f34.md) | UFS 建链成功，读取并校验 GPT |
| [F30](docs/handover-f27-f34.md) | OS 根挂载返回 0，记录 `MOUNT_OK` |
| [F34](docs/rothko-lab.md#f34-实机交接核对与-pid-1-执行位置) | 旧实验路径在认证失败后继续执行，捕获四次 EL0 缺页 |
| [F37](docs/rothko-lab.md#f37-真机结果) | HS-G1 加载签名策略，达到 `VROK!!` |
| [F42](docs/rothko-lab.md#f42-真机验收通过) | 只读设备绑定通过，审计模式停在 `AUTH` |
| [F43b](docs/rothko-lab.md#f43b) | `ACCEPT`、SystemOS 联合挂载、`launchd` 启动和 `SYS02K` |
| [F44](docs/rothko-lab.md#f44-真机结果) | 17/81 个分卷有读取证据，`#129 fcntl` 未见返回 |
| [F44b](docs/rothko-lab.md#f44b-真机结果) | 81/81 分卷读取、共享区域映射成功，PID 1 在 #646 后因信号 11 退出 |
| [F44c](docs/rothko-lab.md#f44c-真机结果) | 缓存映射复现，定位到 `libobjc` 的无效地址访问，md0 挂载返回 2 |
| [F44d](docs/rothko-lab.md#f44d-真机结果) | 三项挂载前查询均成功，挂载仍失败。`SWITCH` 后出现 `K70PAN` |
| [F44e](docs/rothko-lab.md#f44e-真机结果) | 可写临时 Data 初始化成功，内核异常定位到 `ipc_kobject_disable_locked` |
| [F44f](docs/rothko-lab.md#f44f-真机结果) | 临时 Data、81/81、`SYS32K` 和 `launchd` 事件循环，13 次派生成功 |
| [F44h](docs/rothko-lab.md#f44h-真机结果) | 22 次派生成功，CPU 0 有计时器活动，最终出现 memorystatus 恐慌 |
| [F44i](docs/rothko-lab.md#f44i-真机结果) | 请求 384 MiB 连续内存，未复现内核恐慌，`__pthread_kill` 后收到信号 6 |
| [F44k](docs/rothko-lab.md#f44k-真机结果) | 补齐 [F44j](docs/rothko-lab.md#f44j-真机结果) 定位的只读状态接口后，4 次事件交付，程序激活标识匹配 SpringBoard |
| [F44m](docs/rothko-lab.md#f44m-真机结果) | PID 29 同时匹配 SpringBoard 程序路径标识和进程名，采样到其第 128 次系统调用 |
| [F44n](docs/rothko-lab.md#f44n-真机结果) | `backboardd` 进入事件处理，和 `SpringBoard` 同时存活，`IOSurfaceRoot` 已匹配 |
| [F44t](docs/rothko-lab.md#f44t-真机结果) | 复用固件的同步组和 START 顺序，机主确认苹果启动图持续可见 |

[早期入口与 F01–F26 归档](docs/archive/rothko-lab-f01-f26.md) · [F27–F34 交接](docs/handover-f27-f34.md) · [历史事故审计](docs/offline-audit-2026-11-07.md)

## 构建与设备边界

主线驱动位于 [drivers/RothkoRamMedia/Ufs](drivers/RothkoRamMedia/Ufs/)。[Linux 构建器](scripts/build-iphone-linux.py)通过 `--trust-media PUBLIC_ANCHOR --audit-crypto source` 选择 F44 路径。严格预链接后使用 [fileset_volume.py](scripts/entry/fileset_volume.py) 的 `--f44` 选项。镜像头为 `f44`。旧实验工具见 [scripts/legacy](scripts/legacy/)。

> [!CAUTION]
> 本仓库提供实验源码，尚无完整可安装系统。现有布局只适用于已核实的实验机。只允许写 `boot_b`，槽位记录由引导程序维护。禁止直接写 `misc`，禁止改动 `lk`、`boot_a`、`init_boot_a`、`super` 或 `flashinfo`。原生内核、离线载荷和旧探针均不可直接刷入。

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

## 反馈与许可

[提交问题](https://github.com/ikun514/K70U-UniXNU-Port/issues)时请附源码提交号、环境、复现命令和脱敏后的首个错误。请勿上传设备标识、原始日志、固件、密钥或分区镜像。

本项目派生自 [woaphone/UniXNU-rothko](https://github.com/woaphone/UniXNU-rothko)，沿用 [BSD-2-Clause-Patent 许可证](LICENSE)。

## 联发科移植参考

当前主线固定为 UniXNU 和 iOS 27.2.1（24B156）。以下项目可在线或在独立的只读参考目录查阅，不加入构建依赖。已实测 FT3683 触控、SMP、MTU3 传输、USB 网络与 SSH、持久 Data、背光和 Immortalis-G720 固定计算任务。各项限制见实验记录。

- [songyingqi12321/mtk-dimensity-ios-xnu](https://github.com/songyingqi12321/mtk-dimensity-ios-xnu) 的 [MT6991 板级源码](https://github.com/songyingqi12321/mtk-dimensity-ios-xnu/tree/6ddd719779eae66210d6b30e01802710fe269f31/patches/xnu-12377/added/bsd/dev/board) 可对照 `mtk_pmif.c` 的事务顺序、`mtk_i2c.c` 的 FIFO 限制、`buttons_mtk.c` 的 GPIO 和 PMIC 按键采样。GT7 的 `s3910_mtk.c` 用 GPIO 模拟 SPI。K70U 的 N12 36 使用硬件 SPI6 和 FocalTech，寄存器、引脚、供电和中断均以 MT6989 实机设备树及对应驱动为准。已对照 `usb_mtk.c` 的 CDC-ACM 与 CDC-ECM。后续可查 `cpufreq_mtk.c`、`lvts_mtk.c`、`audio_mtk.c`。GPU 可对照 `mali.c` 和 [BoardMali.cpp](https://github.com/songyingqi12321/mtk-dimensity-ios-xnu/blob/6ddd719779eae66210d6b30e01802710fe269f31/patches/xnu-12377/added/iokit/Kernel/BoardMali.cpp) 的 CSF 服务边界。
- [Dracen-W/MaliMetal](https://github.com/Dracen-W/MaliMetal) 的 [用户态栈](https://github.com/Dracen-W/MaliMetal/tree/2c5840d3bcd362c18a70868f2f7f84d5cef356bf) 可参考 Metal 前端、metal2vulkan 和 PanVK 的接口。该版本面向 Mali-G52 Bifrost v7，G720 的 CSF 提交、同步、缓存一致性和 24B156 兼容性仍需独立验证。

本次仅记录对照结论。复用代码前按文件核对来源、提交、许可证及再分发义务，并保留署名。GT7 的[许可说明](https://github.com/songyingqi12321/mtk-dimensity-ios-xnu/blob/6ddd719779eae66210d6b30e01802710fe269f31/LICENSE) 区分工具、XNU 衍生代码和上游组件。MaliMetal 标记为 [GPL-2.0-only](https://github.com/Dracen-W/MaliMetal/blob/2c5840d3bcd362c18a70868f2f7f84d5cef356bf/LICENSE)，依赖另查各自许可。

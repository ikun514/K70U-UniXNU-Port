# ArmCpu

The K70U iPhone build selects this MT6989 CPU driver and `ArmCpuStartupPolicy.h` in the isolated component catalog. It links with the shared ArmDTPlatform. The host test checks eight CPU affinities, reset matching and distinct SGI targets. F46r verified CPU0 and CPU1 timer and SGI delivery on hardware. F46x verified all eight cores during an 80-second trial. Frequency and thermal control remain untested.

K70U 的 iPhone 构建在独立组件清单中选用本目录的驱动与启动策略头文件，并与主线 ArmDTPlatform 一起链接。驱动已去掉旧版屏幕调试调用。[离线测试](../../docs/linux-build.md)核对八个核心的标识、复位匹配与软件中断目标。[F46r 真机](../../docs/rothko-lab.md#f46r-双核启动与中断实测)已验证 CPU0 和 CPU1 的定时器及 SGI 中断。[F46x](../../docs/rothko-lab.md#f46x-八核短窗与跨簇中断验收) 已验证八核 80 秒短窗，未接调频温控。

Build and interface details: [documentation](https://unixnu.com/reference/components). Component sources and dependencies: [catalog](https://unixnu.com/reference/components).

For the 24B156 dual-core experiment, `rothko-regboot=1` initializes the IOCPU before registration. This kernel invokes processor_boot during registration. The flag avoids resetting CPU state and starting a redundant helper afterwards.

24B156 双核实验由内核在注册时完成首次启动。启用 `rothko-regboot=1` 时驱动提前设置编号和初始状态，注册返回后保留真实阶段。[启动记录与判读](../../docs/linux-build.md#f46e-副核首次启动)。

For the 24B156 DEVELOPMENT trace build, run `python3 scripts/check-secondary-objects.py TREE` from the device repository. This checks the compiled PoC loops, barriers, SGI writes and virtual counter read. Separate instructions with newlines in Darwin arm64 inline assembly. A semicolon starts a comment.

在设备仓库执行 `python3 scripts/check-secondary-objects.py TREE`，TREE 指向本次 24B156 DEVELOPMENT 跟踪构建的 tree 目录。脚本检查缓存维护、屏障、中断发送及虚拟计数器读取。Darwin arm64 内联汇编请用换行分隔指令，分号会开始注释。

The 24B156 lab uses Aff1 slots 0 through 7. Each reset vector writes its own 128-byte handoff. SMPCORE reports step, failure, timer and SGI counters per requested CPU. SMPHAND records secondary phase changes and PSCI status.

24B156 ????? Aff1 ????? 128 ??????SMPCORE ????????????????? SGI ???SMPHAND ??????????? PSCI ????

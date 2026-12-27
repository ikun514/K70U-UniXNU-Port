# ArmCpu

The K70U iPhone build selects this MT6989 CPU driver and `ArmCpuStartupPolicy.h` in the isolated component catalog. It links with the shared ArmDTPlatform. The host test checks eight CPU affinities, reset matching and distinct SGI targets. CPU bring-up, interrupt delivery and the timer still need verification on hardware.

K70U 的 iPhone 构建在独立组件清单中选用本目录的驱动与启动策略头文件，并与主线 ArmDTPlatform 一起链接。驱动已去掉旧版屏幕调试调用。[离线测试](../../docs/linux-build.md)核对八个核心的标识、复位匹配与软件中断目标。真机多核启动、中断投递与定时器仍待验证。

Build and interface details: [documentation](https://unixnu.com/reference/components). Component sources and dependencies: [catalog](https://unixnu.com/reference/components).

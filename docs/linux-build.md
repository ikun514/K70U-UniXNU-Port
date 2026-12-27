# 在 Linux 上编译 K70U 的 iPhone 版 XNU

本阶段编译 iOS 27.2.1（24B156）候选内核。目标是取得可检查的 arm64e Mach-O 文件。构建参数为 `--skip-prelink`，不会下载 IPSW、引入原厂内核扩展、生成刷机包或访问手机。

## 环境与依赖

使用独立的 Ubuntu 24.04 x86_64 构建环境、Python 3.12 和 Git。先按[源码检查](iphone-check.md)准备 `../deps/core`、`../deps/soc` 和 `../deps/diting`。这些依赖请使用完整文件的固定版本检出。内核入口自行下载公开 XNU 源码，可以省略该文档中的裸仓库下载。

下列第一条命令会安装主机软件包、编译工具并在 `/usr/bin` 下安装工具。请在专用构建环境运行。第二条命令编译具备四参数 `__ptrauth` 支持的 Clang，使用固定版本的 [diting 工具链项目](https://github.com/dddqmmx/UniXNU-diting/blob/54b7cd546edd1124323e92cfff363812d05beaa9/scripts/build-diting-ios27-toolchain.py)。示例采用 8 个并行任务，可按内存和 CPU 调整。

```sh
sudo python3 ../deps/core/scripts/linux/setup-toolchain.py -j 8
python3 ../deps/diting/scripts/build-diting-ios27-toolchain.py --unixnu ../deps/core --out ../armtool --jobs 8
export UNIXNU_TOOLCHAIN="$(realpath ../armtool/toolchain)"
python3 scripts/build-iphone-linux.py ../deps ../build-k70u -j 8
```

只想检查配置时，准备好三个 Git 仓库后可直接执行以下命令，无需安装专用工具链。每次运行使用一个新目录。

```sh
python3 scripts/build-iphone-linux.py ../deps ../check-k70u --prepare-only
```

## 核对范围

- 构建脚本将目标设备配置、DTS、设备专用 ArmCpu 和选定的系统配置放入独立设备目录，防止历史脚本覆盖新版内核流程。主线 ArmCpu 引用了当前系统未提供的七个休眠和显示符号。隔离目录选用 K70U 的 ArmCpuStartupPolicy.h 并移除旧版屏幕调试调用。ArmDTPlatform 沿用主线子模块。
- 默认 Linux 脚本含旧版 arm64 交叉编译设置。构建时在独立的 UniXNU 副本上应用 diting 项目的两项目标修正，选用 arm64e、iOS 27.2 部署目标和 24B156 的 SDK 标识。
- `status.json` 保存解析结果。`checks/compiler-check.json` 记录编译器自测。以初始化后 `submodules.txt` 中的 Git 版本核对实际编译的驱动。
- [页表配置](cpu-pages.md)保留 4 KiB。未验证 K70U 真机是否能在此版内核上完成 MMU 切换。
- 主线引导编译阶段会先获取编译记录和头文件，可能暂缺归档。核对最终阶段时使用输出目录下的 `logs/kernel.log`、`kernel/kernel.json` 和 `kernel/kernel.macho`。即使文件校验通过，仍需独立验证预链接和实机启动。

# iPhone 配置与 XNU 补丁验证

设备提交为 [8eacda8](https://github.com/ikun514/K70U-UniXNU-Port/commit/8eacda86ebe26dd71f618b04f737f75842777617)。Windows 上使用 Python 3.12 和 Git 2.56.1 完成主机验证。编译内核仍需单独准备 Linux 或 macOS 工具链。

| 检查 | 结果 |
| --- | --- |
| UniXNU defconfig 和 status | 已生成配置，目标为 rothko、iOS 27.2.1、24B156 |
| 固件和界面 | iPhone18,2、V54AP、phone、arm64e |
| CPU 页大小 | 解析值为 4096 字节，尚未证明适用于真机 |
| Apple XNU | xnu-12377.121.6，提交 `ac9718fb1af618d5ce8678d0dc6e8a58f252216f` |
| 补丁 | 通用架构和系统补丁共 103 个，全部应用成功，未引入旧版 18 个设备补丁 |
| 最终 Git 文件树 | `fe0381d92730a992e1a364b6aabb1bb6a07a1293` |

## 复现

从本仓库根目录运行，以下命令使用 Git 2.56.1 的 `--revision`。下载公开源码到独立的同级目录，保留 Git 元数据。无需下载 IPSW。

```sh
git clone -c core.autocrlf=false --depth 1 --revision=988d8affbe863b62a4101cef5164b8acfd1e555e https://github.com/UniXNU/UniXNU.git ../deps/core
git clone -c core.autocrlf=false --depth 1 --revision=1e38ac7b45376680024d5da1217a9d6d7d463215 https://github.com/woaphone/UniXNU-mt6989-common.git ../deps/soc
git clone --depth 1 --revision=54b7cd546edd1124323e92cfff363812d05beaa9 https://github.com/dddqmmx/UniXNU-diting.git ../deps/diting
git clone --bare --depth 1 --branch xnu-12377.121.6 https://github.com/apple-oss-distributions/xnu.git ../deps/iphone-xnu.git
python scripts/resolve-iphone.py ../deps
```

脚本只读取设备仓库已提交的 HEAD。它将外部项目的三个系统配置文件放进临时副本，运行 UniXNU 解析器，然后在临时 Git 索引中应用补丁并核对文件树。请使用干净的依赖仓库。直接传入 `--os 27` 会让当前 UniXNU 优先匹配平板配置，脚本采用板级完整名称 `ios-27.2.1-24B156`。

## 未完成项

本页仅记录源码检查。后续[Linux 编译](linux-build.md)已验证 4 KiB 配置下的内核链接。仍需验证启动时的内存布局、系统预链接和真机兼容性。UFS、显示与触控尚未启用。旧项目的激活页面记录无法证明这个版本可启动。

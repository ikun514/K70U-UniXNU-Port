# K70U UniXNU · iPhone iOS 27.2.1

为 **Redmi K70 至尊版**（`rothko`，天玑 9300+ / MT6989）适配 iPhone 版 iOS。当前候选为 **iOS 27.2.1（24B156）**，参考固件为 `iPhone18,2`（V54AP），目标界面类型为 `phone`。

> [!WARNING]
> **已完成配置解析与补丁验证，尚无可刷镜像。** iOS 27.2.1 的完整编译、打包和真机启动均未验证。上游早期测试曾报告设备只能进入 BROM，原因尚未查明。详见[历史事故审计](docs/offline-audit-2026-11-07.md)。

## 当前进度

| 范围 | 状态 |
| --- | --- |
| 固件与设备标识 | 已对照外部配置核对版本、机型、arm64e 和手机界面参数 |
| 内核 | XNU 12377.121.6 的 103 个补丁已在电脑上重放，MT6989 启动与驱动适配待完成 |
| UEFI 与存储 | 需核实内存交接、只读访问和恢复方案，当前未启用 UFS |
| 显示、触控与外设 | 本版本暂无真机验证结果 |

[设备配置](board.toml) · [适配记录](porting.toml) · [同芯片项目与路线](docs/mt6989.md) · [提交问题](https://github.com/ikun514/K70U-UniXNU-Port/issues)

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

[复现 UniXNU 配置解析与 103 个源码补丁检查](docs/iphone-check.md)。旧的打包入口已停用，避免生成此前的平板镜像。原有 18 个补丁及激活页记录仅供历史对照。

## 贡献

提交问题时请附上源码提交号、环境、复现命令和脱敏后的首个错误。请勿上传设备标识、原始日志、固件、密钥或分区镜像。

本项目派生自 [woaphone/UniXNU-rothko](https://github.com/woaphone/UniXNU-rothko)，保留原始历史及 [BSD-2-Clause-Patent 许可证](LICENSE)。感谢 UniXNU、MT6989 和各设备项目的贡献者。

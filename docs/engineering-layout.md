# 工程导航与接手流程

本页只描述工程的代码分层和证据维护方式，不替代设备配置、构建说明或操作授权。它不规定新的启动、刷写或系统认证方案。

## 接手顺序（不要从头读整个实验日志）

1. [AGENTS.md](../AGENTS.md)：当前项目约束，尤其是唯一实验机和 LK 禁写边界。
2. [README.md](../README.md)：最新真机里程碑与尚未完成的阶段。
3. [porting.toml](../porting.toml)：14 个技术领域的声明状态、证据、限制与下一步。它仍是机器可读主记录；不要再复制一份状态表到其他文档。
4. [docs/rothko-lab.md](rothko-lab.md)：当期实验的原始记录与提交号；旧实验见 [F01–F26 归档](archive/rothko-lab-f01-f26.md) 和 [F27–F34 交接](handover-f27-f34.md)。
5. [构建说明](linux-build.md)：当前构建入口、环境和实际产物。旧 iPadOS 17 验证记录 [verification.md](verification.md) 仅作历史参考。

无需读取整个 TOML 即可获得当前各领域的摘要（只读，不连接手机、不运行记录里的命令）：

```sh
python scripts/project-status.py
python scripts/project-status.py --area cpu --area display
python scripts/project-status.py --json
```

摘要中的证据计数表示仓库记录的条数，并非本次重新执行测试的结果，也不是完成百分比。单个领域有 device-verified 证据不表示其全部外设或功能已经可用。

## 目录职责

| 位置 | 职责 |
| --- | --- |
| board.toml、feeds.toml、iphone-reference.toml、unixnu.lock | 目标设备、来源与固定版本 |
| configs/、dts/、kits/ | 平台配置及硬件描述 |
| drivers/ | 设备驱动与各子模块局部测试 |
| patches/xnu/ | 有序的设备源代码补丁；旧补丁序列单独保留 |
| scripts/ | 构建、检查及操作入口 |
| scripts/entry/ | 当前实验入口与诊断辅助代码 |
| scripts/legacy/、experiments/ | 历史实验及复现材料，不作为当前默认入口 |
| scripts/rothko_project/ | 独立的纯主机项目元数据和离线验证逻辑 |
| docs/ | 当前说明、实验记录、历史归档 |
| 外部 Silicium-Rothko 仓库 | UEFI 固件源代码；不要混入本仓库 |

## 交接与变更原则

每轮实验仅追加一条可检索的记录，至少包含实验编号、源码提交、产物身份、目标设备、实际结果、未验证范围、失败点与下一验证。详细证据写实验日志；状态和下一步更新对应的 porting.toml area；README 只留面向人的最新摘要。保留失败实验，不要把模拟、主机、真机三类证据混为一谈。

正在进行真机 bring-up 时，较大结构重构在独立分支上进行。主线仍维护实验，重构分支不生成或刷写实验镜像；合并前先对照最新主线并单独验证受影响入口。目录移动必须同步检查构建引用、测试入口、文档链接和历史记录；不以删除仍被引用的文件为“精简”。

## 离线验证

原配置检查入口不变：

```sh
python scripts/verify-rothko.py
python -m unittest discover -s scripts/tests -v
```

`verify-rothko.py` 是稳定 CLI；配置检查与历史补丁回放分别在 `scripts/rothko_project/config.py` 和 `legacy.py`。 `record.py` 负责读取现有记录并计算摘要，`project-status.py` 只负责输出。以上不涉及当前固件、驱动运行时或设备操作。

## 后续可维护性治理

- 主线脚本按输入、构建、打包、诊断和主机检查逐步收敛；先明确依赖与测试入口，再移动文件。
- 大文件优先评估可独立测试的纯逻辑，保持外部接口以及已验证行为不变；设备操作及运行时相关变更必须与真实实验隔离，不能仅凭源代码审阅就声明硬件验证通过。
- 历史 `.before-*` 源码副本、重复的辅助脚本不直接删除，先查引用、比对 Git 历史，再决定归档或移除。

# AGENTS.md — UniXNU-rothko

## K70U 实验机与实测优先级

**严禁刷写 LK。** 此禁令覆盖所有槽位、备份和别名（包括 `lk`、`lk_a`、
`lk_b`），也禁止擦除或通过整包、脚本、更新、恢复流程间接改写 LK。
执行前核对实际写入目标。无法排除 LK 写入时，停用该操作，继续走不涉及
LK 的路径。

以效率为先，优先做出能在 Redmi K70 至尊版（`rothko`）上实际启动或刷入的
最小可测镜像。具备实测条件后优先上机，能验证单个启动阶段就先验证，
无需等待全部外设适配。记录构建版本、镜像哈希、到达的启动阶段和首个
失败点，用结果决定下一步。仅完成链接的 `kernel.macho` 不可直接刷入。

机主已授权对**本项目指定的这台 K70U 实验机**执行移植测试所需的操作，
包括清除数据、恢复出厂设置、确认设备端测试所需的授权协议和权限提示、
刷写非 LK 分区、重启及采集诊断日志，无需逐次向机主请求确认。先核实
目标设备。这项授权不适用于其他手机，也不因复制本仓库而转移。

Read the official UniXNU guides before changing this repository:

- `Port a device`
- `Device repository`
- `Porting records`
- `Driver adaptation checklist`
- `UFS`, `bring-up` and `log capture`

The machine-readable source of truth is `board.toml` plus `porting.toml`. Keep the
record aligned with actual source, host and device evidence. Use `implemented`
for source work, `host-verified` for reproducible host results and
`device-verified` only when a captured device result identifies the image and
revision. Keep unresolved limits and the next measurement in the same area.

Keep UEFI changes in the separate `ChallengeThePeak/Silicium-Rothko`
repository. Device-specific XNU changes belong in `patches/xnu` and must be
listed in `patches/xnu/series` in application order. Do not copy IPSW, firmware,
userdata images, kernelcache binaries, pstore logs or generated images into this
repository; record their hashes and locations in the verification record or the
parent bring-up reports.

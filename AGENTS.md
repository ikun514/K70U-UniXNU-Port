# AGENTS.md — UniXNU-rothko

## K70U 实验机与实测优先级

**严禁刷写 LK。** 此禁令覆盖所有槽位、备份和别名（包括 `lk`、`lk_a`、
`lk_b`），也禁止擦除或通过整包、脚本、更新、恢复流程间接改写 LK。
执行前核对实际写入目标。无法排除 LK 写入时，停用该操作，继续走不涉及
LK 的路径。

以效率为先，优先做出能在 Redmi K70 至尊版（`rothko`）上实际启动或刷入的
最小可测镜像。具备实测条件后优先上机，能验证单个启动阶段就先验证，
无需等待全部外设适配。记录 Git 版本、产物名称、到达的启动阶段和首个
失败点，用结果决定下一步。仅完成链接的 `kernel.macho` 不可直接刷入。

机主已授权对**本项目指定的这台 K70U 实验机**执行移植测试所需的操作，
包括清除数据、恢复出厂设置、确认设备端测试所需的授权协议和权限提示、
刷写非 LK 分区、重启及采集诊断日志，无需逐次向机主请求确认。先核实
目标设备。这项授权不适用于其他手机，也不因复制本仓库而转移。

## 开发效率与源码管理

- 效率第一。禁止无意义备份、重复性测试和哈希校验。只做能回答新问题的
  验证，已有结论直接复用。条件未变时不重跑相同测试。
- 勤用 Git。每完成一项独立改动就提交并推送，提交说明写清目的和结果。
  需要恢复时从 [Git 历史](https://github.com/ikun514/K70U-UniXNU-Port/commits/main/) 取回。
- 确认推送成功后，清除本地已上传的项目源码副本，不另存源码备份。
  仅清理本项目的工作副本。不得误删未提交或未推送的成果、未跟踪文件、
  用户原有资料、私有仓库或要交付的产物。主代理和子代理均遵守本规则。

从 Google Cloud 下载大型 ROM 时，优先使用 [WLAN 并发下载工具](docs/linux-build.md)
直连目标云机，默认八路 SSH。只允许对该实例公网 IP 临时添加主机路由，
保留其他路由、VPN 和全局代理。普通权限下指定每个 SSH 套接字使用 WLAN。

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
repository. Identify the tested artifact by its build revision and filename
in the verification record or the parent bring-up reports.

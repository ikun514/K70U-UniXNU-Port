# 早期启动实验

这里保留 [F01–F26 及更早的实验记录](../../docs/archive/rothko-lab-f01-f26.md)所用的离线工具和配套源码。旧镜像和探针禁止刷入。

- `pack.py`、`return.S`、`thread_starts.py`、`emulate.py`、`table_probe.py` 和 `banner_evidence.py` 用于早期入口与返回路径。
- `boot_logo.*`、`display_*`、`init.c`、`lab_ramdisk.py` 和 `lab_set.py` 用于显示与内存盘实验。`menu_volume.py` 生成菜单测试卷。
- `check_f02.py`、`check_f03.py` 和 `check_f21.py` 使用 Unicorn 回放旧探针。可从仓库根目录运行 `python3 scripts/legacy/check_f02.py --help` 查看参数。

[主线工具](../entry/)继续提供共享的启动头检查、签名和严格预链接模块。`fileset_volume.py` 仍支持历史打包选项，其依赖的 `f02_trace`、`f03_trace`、`f21_trace` 和配套汇编文件保留在原目录。

# 06 空结果、截断索引与版本兼容性

数据巡检遇到零行时，先区分查无匹配、查询参数错误和数据读取失败。这里用同一份道路索引做三次试验，再验证两个输入错误和一份 v4 样本。

## 一次跑完六个案例

先按[准备环境](README.md#准备环境)构建基础示例，再按[CLI 教程](../02_只读CLI属性索引.md#构建并定位工具)构建工具。运行脚本需要 Python 3.9+，无需 GDAL。

```bash
python3 examples/reader_lab/labs/cases.py \
  ./build-cli/bin/explorgdb_cli ./build-lab/export_names
```

[脚本](../../../examples/reader_lab/labs/cases.py) 为每个子进程分别捕获标准输出、错误输出和退出码。六个检查都满足预期时脚本自身返回 0。下表的数字指各子进程的状态。

| 案例 | 预期 | 如何判断和处理 |
|---|---|---|
| match | 0，4 条 | 直接查询 idx_status 中的 OPEN，先建立阳性对照 |
| empty | 0，0 条 | 同一索引查 MISSING，表示条件没有命中 |
| truncated | 2，ATX query failed | 仅复制原文件前 22 字节到临时文件，缺少有效索引布局。停止使用该结果 |
| wrong field | 1，Expected a String field | 给文本导出器传入数值列 elevation。先查字段类型，再选择转换方式 |
| bad extent | 1，spatial filter envelope is invalid | 最小坐标大于最大坐标。检查顺序与坐标系 |
| dense v4 | 0，四行 | 在合成 v4 库上核对 FID 1–4 和名称 row-0 至 row-3 |

## 单独排查一次索引失败

```bash
idx=test_data/gdb/acceptance_metadata.gdb/a0000000d.idx_status.atx
./build-cli/bin/explorgdb_cli query-atx "$idx" '=' OPEN
./build-cli/bin/explorgdb_cli query-atx "$idx" '=' MISSING
```

这两次都有完整索引和表上下文。第三次实验由脚本在系统临时目录创建独立的截断副本，显式传入 `string`，避免因缺少表结构而提前失败。脚本退出后自动清理副本。这里验证独立 ATX 读取器会报告错误，不能据此推断所有带表上下文的请求都会失败。

真实数据出现类似问题时，保存原始报错与库版本，停止并发编辑，使用稳定的完整备份复查。不要直接覆盖或删除原库里的索引。如果能从另一条读取路径取得记录，先核对 FID 和字段值，再判断结果能否使用。索引维护由支持编辑的工具完成，详见[读写边界](../../gdal/04_gdal-write-reader-boundary.md)。

## 明确版本验证范围

```bash
v4=test_data/gdb/synthetic_v4_dense_gdal_reference.gdb
./build-lab/inspect_gdb "$v4" v4probe
./build-lab/export_names "$v4" v4probe name
```

应看到 `name String` 和 `wide_value Integer64`。导出器只核对文本列，没有验证 64 位整数值。这个[样本](../../../test_data/gdb/synthetic_v4_dense_gdal_reference.source-notes.md)由 GDAL 生成后转换了表和偏移表头部，覆盖密集、连续的四条记录。它不能证明稀疏页、高位 ObjectID、删除槽或全部 ArcGIS 版本兼容。

**练习**　给问题报告写一条最小复现记录。至少包括样本来源、构建版本、驱动、完整命令、预期 FID、实际退出码和错误输出。若包含私有业务属性，应先换成可分享的合成样本。

[上一节](05-parity.md) · [返回六个实验](README.md) · [继续学习文件格式](../../gdb/learning/README.md)

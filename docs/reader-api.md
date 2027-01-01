# Unified Reader API 速查与排障

从[可编译示例](../examples/unified_reader/main.cpp)开始。想直接查看字段值、练习空间过滤或导出 CSV，可跟做[实战查询与导出](tutorial/04_实战查询与导出.md)。接口定义见 [unified.h](../src/fast_gdb/unified/unified.h)，选项与默认预算见 [open_options.h](../src/fast_gdb/unified/open_options.h)。

## 打开、执行和诊断

| 调用 | 返回信息与使用时机 |
|---|---|
| `Dataset::open(uri, options)` | 打开一个只读快照。对同一稳定数据源可复用 Dataset |
| `open_layer(name)` / `open_layer_by_path(path)` | 名称有歧义时传完整路径，如 `/TransportFD/roads`。路径先按 ASCII 大小写折叠找候选，优先精确匹配 |
| `Layer::capabilities()` | 查询流式读取、字段投影、空间过滤和原生扩展等能力。支持属性过滤不保证支持任意 SQL |
| `Layer::explain(query)` | 检查参数并预测后端，不执行查询。已知能力缺口使用与打开游标相同的判断 |
| `Layer::open_cursor(query)` | 打开并预取。用游标的 `backend_report()` 查看实际后端和回退原因，`consistency_report()` 查看一致性 |
| `FeatureCursor::next()` | 先检查 Result 是否成功。成功且内层为空表示结束。关闭前读 `query_report()` 获取实际执行路径、交付行数、估计字节数和查询准备缓存命中状态 |
| `Layer::read_by_fid(fid)` | 已知正 FID 时直接读取。删除记录可能导致编号不连续 |
| `Layer::read_all(query, limits)` | 有界收集。超出预算返回 `ResultLimitExceeded`，调用方可改为逐条读取 |

### 普通整数等值查询何时使用 ATX？

在同一 Reader 快照内，第一次执行 `category = 42` 通常走 `where:forward-int32`。当查询准备缓存命中时，前向游标可以在首次取数时校验该字段的直接 ATX 索引。校验需要读取源表，这一轮可能更慢。校验成功后，同一字段的其他等值条件也能复用目录，候选行仍按原谓词复核。实际路径为 `where:forward-atx-int32`。Unified 在打开时预取，原生前向游标要在调用 `next()` 后查看实际路径。

该优化限于 Int32 字段和范围内的整数等值条件。分页、断点续读、带取消或截止时间的查询继续走原有路径。候选行号数组按 16 MiB 预算限制行槽数。索引缺失、绑定不明确、校验失败或目录判断扫描更合适时，仍使用前向扫描。测性能时应分别记录首次读取、目录构建和复用耗时。

### AutoOrder 重复联合查询

在同一个 Dataset 中重复执行带空间窗口的 Int32 等值或单边范围过滤时，Unified 会为每次查询打开独立游标。对于适用融合扫描的密集表，首次查询通常走 `spatial-where:cold-fused`。条件准备缓存命中后，AutoOrder 可尝试校验 ATX。融合扫描需要读取整张表，因此此时优化器比较属性候选的加权读取成本和全表行数。校验目录可以复用，实际候选和空间命中结果每次重新计算，因而可以移动窗口。

对 `<`、`<=`、`>`、`>=`，优化器最多抽取 256 个活动行。样本命中超过八分之一时直接保留扫描。通过抽样后仍要校验索引，并检查实际候选数、候选上限和读取成本。样本只影响路径选择，不参与生成结果。该策略不适用于 `!=`。

`spatial-where:atx-first` 表示先读取属性候选，再复核空间范围和原过滤条件。启用 `SpatialWhereOptionsV1::explain` 后，可在 `spatial_where_details()` 对比 `atx_candidates`、`tested` 和 `matched`。目录构建可能使第二次查询更慢。候选过多、索引校验失败时继续扫描。这个优化不改变 Legacy、分页或带取消回调的执行策略。

### 为什么计划和实际路径的字符串不同？

计划中的 `fast/where` 表示属性查询，运行时的 `where:sequential` 进一步说明执行方式。原生准备阶段才发现的能力缺口仍可触发回退。以样本 `root_points` 上的 `point_name LIKE '%Park%'` 为例，已知的能力缺口可提前判断。

| 配置 | explain 和 open_cursor 的预期结果 |
|---|---|
| GDAL 开启，Auto | 选择 OpenFileGDB，实际打开还需驱动和结构校验通过 |
| GDAL 开启，FastOnly | Unsupported |
| GDAL 关闭，Auto 或 FastOnly | BackendUnavailable |

### 刷新失败后能继续使用旧图层吗？

活动游标阻止刷新时返回 `SourceBusy`，先关闭游标再重试。即使读到末尾也要关闭。刷新一旦进入重建阶段，旧句柄就会过期。重开失败时错误消息会提示旧句柄已过期，此时等待数据源稳定后可在旧 Dataset 上重试 `refresh()`。必须使用返回的新 Dataset 重新打开图层。参见[读取和编辑边界](gdal/04_gdal-write-reader-boundary.md)。

## 内存和性能调优

- 重复打开同一图层时复用 Dataset。每个 Dataset 的图层 LRU 同时限制为 64 条和估算 16 MiB。单条超出预算时仍能打开，跳过缓存。计量包括主要字段数组、字段名、空间参考和原始元数据等，未完整计入嵌套元数据、分配器开销或外部句柄保留的内存。
- 扫描大表时按需设置 `projected_fields`，无需几何时关闭 `include_geometry`。按 FID 排序可能先收集候选，使用 `max_ordered_fid_bytes` 限制。
- `read_all` 默认限制 100 万行、512 MiB 总量和 64 MiB 单行载荷。计量包含几何原始载荷、MultiPatch 数组和返回容器容量。该预算不限制进程峰值内存。
- 用相同编译选项分别构建两个[示例程序](../examples/unified_reader/)，确保各自加载对应版本的运行库。在仓库根目录运行下列命令，两个路径按实际位置替换。

```bash
python3 tools/compare_reader.py ./before/read_features ./after/read_features \
  test_data/gdb/acceptance_metadata.gdb root_points "point_id >= 2" --runs 10
```

工具预热一次，交替执行并比较标准输出摘要，报告包含进程启动和输出的耗时中位数。示例输出仅包含 FID、WKB 长度和行数。比较完整属性和几何需另做内容校验。小样本适合检查安装，性能评估请使用具有代表性的数据和过滤条件。

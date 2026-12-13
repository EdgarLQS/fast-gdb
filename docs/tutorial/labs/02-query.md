# 02 用 C++ 拆开一次联合查询

目标是找出 `point_id >= 2` 且在指定地图范围内的地点。先分别得到两个集合，再核对联合查询是否等于交集。这比只查一次总行数更容易发现条件遗漏。

## 先预测，再运行

按[准备环境](README.md#准备环境)编译基础示例，运行 [query.cpp](../../../examples/reader_lab/labs/query.cpp) 的 `trace` 模式。

```bash
./build-lab/query_lab trace test_data/gdb/acceptance_metadata.gdb
```

| 查询 | 预期 FID | 当前样本实测执行路径 |
|---|---|---|
| 全表 | 1、2、3、4 | `scan:sequential` |
| 仅属性 | 2、3、4 | `where:sequential` |
| 属性与范围 | 2、3 | `spatial-where:spatial-candidates` |
| 清除属性，只留范围 | 1、2、3 | `bbox:model:spx-candidates` |

程序把每次返回的 FID 放入集合，重复、遗漏、额外记录或游标计数不一致都会返回非零状态。执行路径是诊断信息，实际选择可随构建和数据变化。

## 沿代码看一次查询

1. **打开快照。** `Dataset::open` 指定 `FastOnly`，让实验只走原生 Reader。`lab::open` 按名称打开图层，检查每个 Result。
2. **设置条件。** `points()` 在同一个 Query 上逐步添加和清除条件。空间参数的顺序为 xmin、ymin、xmax、ymax，使用本图层的坐标系。

```cpp
Query query;
query.projected_fields = {"point_name"};
query.include_geometry = false;
query.attribute_filter = "point_id >= 2";
query.spatial_filter = Envelope{116, 39, 117, 40};
```

3. **查看计划。** `layer.explain(query)` 给出预期后端和查询类别。计划里的 `fast/spatial_where` 不保证使用某个索引。
4. **打开游标。** `open_cursor` 预取第一行。只有 `next()` 交付给调用方后才计数。`lab::checked` 遇到错误抛出异常，只有成功且内层 optional 为空才结束循环。
5. **核对报告。** 读完后在游标销毁前检查 `query_report().feature_count` 和 `execution_path`。底层先找候选，最终还需要复核条件。可继续跟读[查询源码](../../../src/fast_gdb/reader/query/query_engine.cpp)。

关闭几何输出依然允许空间筛选。投影只请求名称，过滤器仍能用 point_id。FID 1 不满足属性条件，FID 4 没有几何，两条记录各被一个条件排除。

## 改一次窗口

```bash
./build-lab/export_names test_data/gdb/acceptance_metadata.gdb root_points \
  point_name "point_id >= 2" 116.45 39.89 116.49 39.94
```

应只剩 `3,0,"CBD Center"`。若结果为空，先用 `inspect_gdb` 查看空间参考，再去掉一个条件，分别检查字段名和坐标范围。第 5 节会使用这个小窗口做独立对照。

[上一节](01-bytes.md) · [下一节 · 复杂几何](03-geometry.md)

# P31–P33 Reader 分页与游标

沿用 [P30 探针](P30-cursor-audit.md) 的 Linux Release、单核、页长 100 和五轮中位数口径。不同轮次的文件缓存与机器负载可能不同。FID 容量不含解析器内存。

## P31 顺序与 WHERE 深分页

顺序扫描按有效 FID 递增，只在谓词命中时增加计数。超过 offset 后才保存 FID，达到 limit 或超出预算一条即停止，统一出口不再二次分页。无上限仍需保存剩余结果。深分页仍有前缀扫描成本。

POI 顺序与 WHERE 共 45 页和 OpenFileGDB 一致。两种中页的 FID 容量都从 8 MiB 降至 1 KiB。首条延迟分别从 46.037、40.802 ms 变为 36.704、39.195 ms。测试覆盖排序、过滤、预算、取消和极大偏移。

## P32 显式前向游标

原生 Layer 和 QueryEngine 新增 open_forward_cursor。顺序模式通过有效行位置定位 offset，只读 limit 指定的窗口，支持投影、几何开关、计时和取消。结果预算按实际窗口在打开时检查。matched_fids 保持为空，move_to 返回 false，需要重读时关闭并重开。取消或遍历结束释放租约。现有 open_cursor、query 和 Unified 默认行为不变。

POI 七种模式共 35 页对照一致。显式空投影、无上限时同轮原游标首条 206.225 ms，前向游标 0.021 ms，FID 容量从 16 MiB 降至 0。前向空投影中页首条 0.025 ms。计时不含引擎打开，稀疏表仍依赖解析器的有效槽位映射。

## P33 空间与复合查询的前向分页

原生 open_forward_cursor 支持设置非零 limit 的 SpatialBbox 和 SpatialWhere。默认 Legacy、单线程、未请求采样或反馈等专项选项、估计覆盖率至少 29% 时，按有效 FID 升序扫描，复用已有几何判断和 WHERE 表达式。只对完整命中应用 offset 和 limit，超出预算一条即报错。读取、几何判断失败或取消时不交付部分页。未访问的后缀不做完整性检查。

带 ordered-page 的路径在打开时保存当前页 FID，指标只统计实际访问的前缀，包含跳过的命中项，不能当作全表总数。结果不写入自适应反馈。小窗口、其他策略及并行配置保留原执行计划，仍可能收集全部候选。需要完整计数或定位请使用原 query 或 open_cursor。

```cpp
QueryRequest request;
request.kind = QueryKind::SpatialWhere;
request.xmin = -180;
request.ymin = -90;
request.xmax = 180;
request.ymax = 90;
request.where_clause = "road_id >= 2";
request.limit = 100;
auto cursor = layer.open_forward_cursor(request);
QueryFeature row;
while (cursor.next(row)) {
    // Consume row here.
}
if (!cursor.error().empty()) throw std::runtime_error(cursor.error());
```

### 同轮实测

[复测工具](../../../tools/acceptance/README.md#native-cursor-latency-p30)。原游标和前向游标都指定页长 100，指标为自调用打开游标至首条或 EOF 的中位数，单位 ms。测量时有其他构建任务共享机器，结果用于辨别执行路径，不作为发布承诺。

| 场景 | open_cursor | open_forward_cursor | FID 容量变化 |
|---|---:|---:|---|
| 大窗 BBox 首页 | 274.254 | 0.081 | 12.07 MiB → 1 KiB |
| 大窗 BBox 中页 | 305.115 | 90.848 | 12.07 MiB → 1 KiB |
| 大窗复合首页 | 332.307 | 0.093 | 11.49 MiB → 1 KiB |
| 大窗复合中页 | 314.367 | 50.799 | 11.49 MiB → 1 KiB |
| 小窗复合首页 | 168.026 | 172.141 | 346.55 KiB 不变 |
| ATX 样本单命中 | 93.732 | 27.557 | 8 B 不变 |
| ATX 样本零命中 | 91.357 | 92.803 | 0 不变 |

大窗复合首页从 1,077,954 个命中降为处理 100 个命中。单命中走有序扫描，因不足一页仍需扫完，不能将收益归于 ATX 查找或提前终止。小窗和零命中仍走空间候选路径，本轮略慢。

7 组真实查询、45 种组合、225 次有序 FID 页面与 OpenFileGDB 一致。另取 P28 规划线、规划面、10 万面和 24 万面，按图层范围宽高各 75% 和 100% 从左下角取窗，分别带和不带原属性条件，页长 31，单轮 104 页一致。GDAL 对部分多边形的环组织和部件数发出警告，这些对照不验证几何内容。另在临时副本删除 roads 的 FID 2，页长 1，两轮共 48 次对照一致。数据、查询条件和原始日志未提交。

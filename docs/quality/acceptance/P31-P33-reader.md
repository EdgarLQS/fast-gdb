# P31–P33 Reader 分页与游标

沿用 [P30 探针](P30-cursor-audit.md) 的 Linux Release、单核、页长 100 和五轮中位数口径。不同轮次的文件缓存与机器负载可能不同。FID 容量不含解析器内存。

## P31 顺序与 WHERE 深分页

顺序扫描按有效 FID 递增，只在谓词命中时增加计数。超过 offset 后才保存 FID，达到 limit 或超出预算一条即停止，统一出口不再二次分页。无上限仍需保存剩余结果。深分页仍有前缀扫描成本。

POI 顺序与 WHERE 共 45 页和 OpenFileGDB 一致。两种中页的 FID 容量都从 8 MiB 降至 1 KiB。首条延迟分别从 46.037、40.802 ms 变为 36.704、39.195 ms。测试覆盖排序、过滤、预算、取消和极大偏移。

## P32 显式前向游标

原生 Layer 和 QueryEngine 新增 open_forward_cursor。顺序模式通过有效行位置定位 offset，只读 limit 指定的窗口，支持投影、几何开关、计时和取消。结果预算按实际窗口在打开时检查。matched_fids 保持为空，move_to 返回 false，需要重读时关闭并重开。取消或遍历结束释放租约。现有 open_cursor、query 和 Unified 默认行为不变。

POI 七种模式共 35 页对照一致。显式空投影、无上限时同轮原游标首条 206.225 ms，前向游标 0.021 ms，FID 容量从 16 MiB 降至 0。前向空投影中页首条 0.025 ms。计时不含引擎打开，稀疏表仍依赖解析器的有效槽位映射。

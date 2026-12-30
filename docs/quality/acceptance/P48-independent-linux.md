# P48 独立验收记录（2026-12-30，第一阶段）

## P48.2 复测（2026-12-30）

下文的五条无 WKB 记录是修复前基线。修复后本组世界地图线面样本通过语义对照。生产业务库及严格字节一致性不在通过范围内。

线性面读取仅放行两个已通过自交检查的环之间的孤立共顶点。每个环最多参与一对接触，仍检查其余边。共享线段、边内接触、多点接触和接触链均保守拒绝。严格拓扑构造器默认行为及曲线处理不变。若洞首点位于外环边界，以第二个顶点判断归属。

重新转换相同 QGIS 数据（GDAL 仍提示复杂多边形组织开销），用 GCC C++17 -O2 构建原生探针。stream 模式逐条读取并分别比对 FID、字段与几何。4556 条省级面和 240 条国家面全部输出 WKB，包括原先 3 条外环对外环、1 条内环对外环和 1 条内环对内环接触。4796 条面原始 WKB 与 GDAL 字节不同，按下文规则规范化后坐标和洞归属全部一致。46 条多线 WKB 字节一致。4842 条 FID 和字段全部一致。51 组查询及 249 个分页用例通过。

新增回归覆盖共顶点、洞首点归属、双洞、严格模式、共边、交叉、多点接触、接触链与边内相切。两组新测试体使用独立断言程序在本地通过，完整 GoogleTest 套件未在本机运行。

## 修复前基线

结论：查询结果对照通过，暂不签署生产验收。五条 GDAL 有效面在原生 Reader 严格模式下无 WKB。真实业务库、严格冷盘、8/24 小时长稳和跨平台复测尚未完成。本轮无引擎改动。

- 对照 main `3f9346414dac697ea73e4435a3981a44404a7c02`。候选 P47 `124e8e0b8f182bb07162a2dfc88b6c671afacd63` 加 CI 文档变更 `4c781cd61fe8bc05aacb750b74ee06bad4005677`。
- Linux，9 个可用逻辑 CPU，9.7 GiB 内存。直接编译两版原生 Reader 和同一 parity.cpp，GCC 14.2，C++17，-O3 -DNDEBUG -pthread，未链接 GDAL。参考端 Python + GDAL 3.10.3 OpenFileGDB。非正式安装包，非独占主机。
- [开发构建](https://github.com/EdgarLQS/fast-gdb/actions/runs/52639855186) 与 [Adaptive](https://github.com/EdgarLQS/fast-gdb/actions/runs/52639855377) 均通过。开发流程未运行 macOS。

## 复杂几何复核

使用 QGIS world_map.gpkg（SHA-256 386bc75f4ac46c329cdc44caff01e2e27385d3d89ca3ded26495090def11f669）转为 OpenFileGDB，使用 -unsetFid 重新分配 FID。参考对象是转换后的库。GDAL 提示部分多边形超过 100 个部件。

| 图层 | 条数 | 与 GDAL 结果 | 无 WKB 的一基 FID |
|---|---:|---|---|
| states_provinces | 4556 | 4553 条经规范化相同 | 241、508、4455 |
| countries | 240 | 238 条经规范化相同 | 10、162 |
| disputed_borders | 46 | 46 条 WKB 字节相同 | 无 |

对三层逐行读取，main 普通游标与候选前向游标输出的 FID、WKB 或空 WKB 诊断逐行一致。面数据未通过严格字节对照，首条即存在差异。诊断时将闭环旋至最小坐标、统一方向、排序内环和多部件，保留外环与内环的归属，未引入坐标容差。规范化相同不等于 WKB 字节相同，也不能证明全部属性一致。

上述五条记录 GDAL IsValid 为真，两版均报告 TouchingRings。见 [默认严格规则](../../../src/fast_gdb/reader/geometry/polygon_topology.h) 和[环对检查](../../../src/fast_gdb/reader/geometry/polygon_topology.cpp)。下游若要求完整面输出，需单独验证回退策略，不能将其当作空几何。复测时用流式探针逐条抽样会在首个字节差异处中止，定位后续记录需另行逐行记录状态。

三个图层分别使用无窗口及以下五个窗口，分别不带条件和带 OBJECTID > 10。共 36 条查询，联合查询另测 4 workers AutoOrder。51 组完整结果每组 3 轮及中页与参考 FID 一致。cursor_probe.py 每种模式 1 轮共 249 个页面通过。where_blocks.py 另有 198 个稀疏表分页用例通过。

```text
[-180,-90,180,90] [73,18,135,54] [120,30,122,32] [-6,35,30,65] [0,0,0.1,0.1]
```

## 百万点合成库

EPSG:3857，按 i=0..999999 顺序写入 (i%1000, i//1000)，Int32 字段 uid=i、grp=i%100，两个 ATX 和一个 SPX，约 60 MiB。全量与 grp=7 分别对照 100 万及 1 万个有序 FID，每千条取一条共 1010 次属性与几何抽样一致。

完整 query 热耗时中位数（ms），对照和默认均为单扫描路径，开启 FID 排序。每组 6 个进程各 5 次热运行。带星号行复测使用 CPU 1–4，8 个进程各 7 次热运行。部分时段另有验收进程，数据仅供趋势判断。

| 查询 | main | 候选默认 |
|---|---:|---:|
| 顺序 | 39.400 | 33.056 |
| grp = 7 | 35.858 | 35.701 |
| 小窗 [110.5,110.5,210.5,210.5] * | 7.525 | 7.333 |
| 大窗 [-1,-1,900.5,900.5] 且 grp < 60 | 133.441 | 130.041 |
| 全窗 [-1,-1,1001,1001] 且 uid = 555555 * | 63.328 | 64.000 |
| 全窗且 uid = 1000001 * | 64.969 | 64.687 |
| OBJECTID > 550000 | 51.707 | 47.360 |

小窗、零命中首轮分别慢 5.5%、18.2%，复测未重现。不能据此断言无退化。复测四 workers AutoOrder 单命中、零命中中位数分别为 1.710、2.800 ms，未隔离并行与缓存贡献。

候选独立进程游标每页 100 条，5 轮中位数，从已打开引擎申请游标至取满或耗尽。OBJECTID 范围偏移 225000 时普通/前向为 23.883/0.098 ms，大窗联合首页 334.138/0.117 ms。单命中默认前向/强制 ATX 为 56.402/168.095 ms，零命中为 62.163/190.327 ms。两次强制策略均命中 spatial-where:atx-page。该数据不支持无条件强制 ATX。

## 大窗联合压力测试

每次返回 487441 条，每客户端独立进程和引擎，执行 10 次完整查询及中页校验。吞吐量包含启动、结果校验和中页，热延迟剔除首次和中页，低并发分位数样本很少。共 630 次完整查询，前几组与单进程持续测试有重叠。

| 客户端 | QPS | 热 P50 / P95 / P99（ms） |
|---:|---:|---|
| 1 | 5.24 | 138 / 141 / 141 |
| 2 | 9.84 | 137 / 141 / 141 |
| 4 | 17.78 | 146 / 194 / 194 |
| 8 | 32.11 | 156 / 210 / 247 |
| 16 | 33.31 | 257 / 424 / 537 |
| 32 | 25.45 | 700 / 1424 / 1649 |

60 秒单客户端完成 429 次，RSS 中段/末段中位数 56992/55964 KiB，采样峰值 92360 KiB，包含映射页。三轮冷缓存尝试均有 15215/15215 页驻留、零块输入，不计入冷读证据。未据短测推断长期内存稳定性。

### 一小时持续读取（通过）

单客户端绑定逻辑 CPU 6，单引擎、默认策略、无并发写入。运行 3600.31 秒，完成 28815 次大窗联合查询，每次 487441 个 FID 与 OpenFileGDB 参考序列逐项一致，末次中页校验通过。含校验吞吐量 8.00 QPS，首轮 678.71 ms，热查询中位数 119.09 ms、P95 168.32 ms、P99 209.28 ms。

RSS 共采样 35594 次，采样峰值 99764 KiB，中段和末段中位数均为 62092 KiB。未观察到中后段中位数上升。此结果仅覆盖该工作负载，不等于泄漏检测通过，也不能代替 8 小时、24 小时或多客户端持续测试。

## 复测入口

按[工具说明](../../../tools/acceptance/README.md)准备两个版本原生可执行文件与上述 JSON 清单，数据库和日志保存在仓库外。load.json 只含大窗联合查询。real.json 使用 real.gdb、上述三层及窗口条件。

```bash
ogr2ogr -f OpenFileGDB real.gdb /usr/share/qgis/resources/data/world_map.gpkg states_provinces countries -unsetFid
ogr2ogr -update real.gdb /usr/share/qgis/resources/data/world_map.gpkg disputed_borders -unsetFid
python3 parity.py newbench real.gdb --only-queries --queries real.json --rounds 3
python3 cursor_probe.py probe . real.json --runs 1
python3 where_blocks.py probe
python3 compare.py mainbench newbench . queries.json --pairs 3 --warm 5
python3 load.py newbench . load.json --clients 1 2 4 8 16 32 --rounds 10
python3 cold.py newbench . load.json --trials 3 --require-cold
taskset -c 6 python3 load.py newbench . load.json --clients 1 --seconds 3600 --rounds 500000 --timeout 3900
```

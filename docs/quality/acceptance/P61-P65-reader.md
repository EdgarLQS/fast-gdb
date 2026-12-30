# P61–P65 Reader 候选验收

本轮基于 [P60](P57-P60-reader-followup.md)，沿用相同的私有工作清单和 OpenFileGDB 对照环境。代码修复截至 da795ac，候选包配置截至 c306dfa。原始数据、私有查询清单、测试日志均不入库。

## 回归用例

|提交|风险|本地验证|
|---|---|---|
|P61 5f51ef9|半网格输出与原网格窗口不一致|以现有半网格曲线面构造 79 × 20 个窗口，每个边长 0.05。修复前 128 个多命中、123 个漏命中，修复后与输出模型差异为 0|
|P62 e708191|控制点重合导致零向量角度无意义|重合起点、终点及两端的直线在一段预算内均成功，非直线仍受预算限制|
|P63 da795ac|极值点追加导致分段超额|半圆上限 1 段拒绝，2 段通过。连续两段共用额外点预算，椭圆无法满足精度时拒绝|
|P64 c306dfa|旧客户端误加载新运行库|同步精确版本、发布元数据及 ABI 3。Linux 单共享库 CI 检查安装 SONAME，发布工作流检查解压后的运行库名称|

上述窗口用例检验同一配置下内建线性化模型的一致性。未覆盖所有自定义精度组合。曲线面精确过滤现在要构造拓扑，可能增加查询 CPU 开销。普通线性面的快速路径保留。无有效模型的原始环仍允许独立的奇偶规则过滤。

## 实测

- 12 个库，86 个图层，2,251,823 行。全量和 21 组空间查询共 107 组，每组两轮加分页，FID 顺序与参考一致。
- 45 个非空空间图层逐层几何状态计数与 P60 相同。先前 3 条精度敏感的拒绝仍存在。计数相同不证明每条 WKB 逐字节相同。
- POI 全扫 1,582,370 行，筛选 1,146,008 行，FID 摘要与 P60 相同，属性和 WKB 分别抽查 159、115 条。另对照 QGIS 三层 4,842 条记录的属性和规范化几何。
- 索引副本单命中 6 对进程，各执行 5 次。普通分页首次中位数 183.02 ms，强制 ATX 272.74 ms，后者同引擎同谓词复用中位数 0.016 ms。保留默认选路。
- 规划面冷读三轮开始时均为 0/7,385 页驻留，块输入均为 27,696，首次查询 639.41、619.37、854.69 ms。此处不据非隔离计时推断相对性能。

## 复测与边界

按 [P56 工作负载](P49-P56-real-reader.md) 准备清单和二进制。以下命令在仓库根目录运行，使用外部测试数据目录。

```bash
python3 tools/acceptance/parity.py ./parity incoming --queries spatial.json --rounds 2
python3 tools/acceptance/geometry_audit.py ./probe incoming
python3 tools/acceptance/stream_parity.py ./probe incoming poi.json --sample-every 10000
python3 tools/acceptance/cold.py ./parity incoming soak.json --trials 3 --require-cold
python3 tools/release/check_version.py
python3 tools/release/check_docs.py --strict
```

本地使用原生 Reader 探针和独立断言，正式构建与安装消费以候选提交 Actions 为准。未执行 macOS、长期稳定性或正式发布。升级时按 [v1.1.0 说明](../../governance/releases/v1.1.0.md) 重编客户端。

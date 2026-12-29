> 状态：Current
> 适用版本：v0.2.0+

# 计划与路线

## 当前执行

| 想查看什么 | 维护入口 |
|---|---|
| Reader 首屏延迟与分页内存 | [P30 游标审查与后续建议](../quality/acceptance/P30-cursor-audit.md) · [P31–P33 实施与验收](../quality/acceptance/P31-P33-reader.md) · [P34–P37 WHERE 执行与内存](../quality/acceptance/P34-P37-reader.md) · [P37.1–P37.5 游标自审整改](../quality/acceptance/P37-hardening.md) · [P38–P47 查询与规模验收](../quality/acceptance/P38-P47-reader.md) |
| S0–S5 的任务定义、验收条件和执行记录 | [完整只读能力与 GDAL 对照升级计划](22_完整只读能力与GDAL对照升级计划.md) |
| 下一步、缺少的样本与外部环境 | [剩余实施与外部验收入口](24_剩余实施与外部验收入口.md) |
| 功能、发布与平台证据 | [功能矩阵](../gdal/01_GDAL功能对比矩阵.md) · [构建与平台矩阵](../quality/04_构建与平台矩阵.md) |
| 项目方向、架构目标和优先级 | [项目状态与规划](01_项目状态与规划.md) |
| 各专题、学习计划和历史记录 | [规划文档状态索引](00_规划文档状态索引.md) |

## 阶段与教程

- [2026-11-12 阶段总结](26_阶段性总结与下次继续入口.md)记录当时的实现进度、基准结果和证据。
- [FileGDB 格式结构教程](../gdb/tutorial/README.md)已交付正文、内嵌示例和自测。交付与自测口径见[教程计划](27_FileGDB格式教程与示例计划.md)。
- [FileGDB Reader 源码导读实施计划](28_FileGDBReader源码导读实施计划.md)记录从单条记录追踪到索引查询的实施顺序与验收。
- [历史任务清单](20_未完成任务清单.md)和[归档规划](../archive/planning/README.md)用于追溯早期决策与验收背景。

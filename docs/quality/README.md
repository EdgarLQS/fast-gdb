> 状态：Current
> 适用版本：v0.2.0+
> 维护入口：docs/quality/

# 测试、验收与发布质量

本目录是测试、真实数据、平台、性能、安装包和发布门禁的唯一质量入口。`Skipped` 不等于通过，外部 CI 和真实 AWS 证据必须单独标记。

## 查询优化器验收记录

[P24 真实数据](acceptance/P24-query-2026-12-28.md) · [P24 历史风险](acceptance/P24-release-review-2026-12-28.md) · [P27 长稳与冷读](acceptance/P27-linux-2026-12-29.md) · [P28 基线](acceptance/P28-linux-2026-12-29.md) · [P30 游标审查](acceptance/P30-cursor-audit.md) · [P31–P33 分页与游标](acceptance/P31-P33-reader.md) · [P34–P37 WHERE 执行](acceptance/P34-P37-reader.md) · [P37.1–P37.5 游标自审整改](acceptance/P37-hardening.md) · [P38–P47 查询与规模验收](acceptance/P38-P47-reader.md) · [P48 独立验收](acceptance/P48-independent-linux.md) · [复测工具](../../tools/acceptance/README.md)

以上为各阶段结果。P24 的接口布局问题后续通过恢复 Unified 旧值类型布局、隔离底层 ABI 2 处理。正式构建证据见 [v1.0.1 复盘](../governance/releases/retrospective-v1.0.1.md)。

## 质量文档

| 文档 | 内容 |
|---|---|
| [测试总览与验收规则](01_测试总览与验收规则.md) | 结果分类和发布规则 |
| [功能测试矩阵](02_功能测试矩阵.md) | 功能与 parity 覆盖 |
| [构建与平台矩阵](04_构建与平台矩阵.md) | 平台和 GDAL 版本 |
| [测试索引](07_测试索引.md) | 测试 target 导航 |
| [性能基准与回归门禁](06_性能基准与回归门禁.md) | 性能指标和回归规则 |
| [GDAL 边界与读写测试](03_GDAL边界与读写测试.md) | GDAL 写入边界 |
| [只读并发与 GDAL 冲突验收](11_只读并发与GDAL冲突验收.md) | 并发和 Adaptive 验收 |
| [真实数据验收资料清单](05_fast-gdb真实数据验收资料清单.md) | 真实数据准备 |
| [测试数据与真实数据验收](05_测试数据与真实数据验收.md) | fixture 与 manifest |
| [元数据完整解析验收数据清单](12_元数据完整解析验收数据清单.md) | 域、关系和系统表 |
| [空间属性联合查询代码审核指南](10_空间属性联合查询代码审核指南.md) | 查询路径审核 |
| [融合扫描与超越门禁](20_SpatialWhere融合扫描与超越门禁.md) | 性能专项门禁 |
| [读查询性能与工程实践问答](21_读查询性能与工程实践问答.md) | 性能和工程实践说明 |
| [Windows 本地性能报告](22_windows_performance_report.md) | 开发机测试记录，正式验收另行执行 |

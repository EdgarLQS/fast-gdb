# fast-gdb 文档

[中文首页](../README.md) · [English README](../README.en.md) · [贡献指南](../CONTRIBUTING.md) · [安全策略](../SECURITY.md) · [许可证](../LICENSE)

## 使用 fast-gdb

| 目标 | 入口 |
|---|---|
| 构建、安装、链接和加载 GDAL 插件 | [构建与安装](tutorial/03_构建与安装.md) |
| 用 C++ 或 CLI 读取和查询 FileGDB | [使用指南](tutorial/README.md) |
| 确认可用功能、GDAL 回退、S3 和编辑边界 | [fast-gdb 与 GDAL 功能矩阵](gdal/01_GDAL功能对比矩阵.md) · [GDAL 集成](gdal/README.md) |
| 查看测试、性能、平台与发布证据 | [测试与质量](quality/README.md) |

## 学习 FileGDB

| 目标 | 入口 |
|---|---|
| 从系统目录读到记录、几何和索引 | [FileGDB 格式结构教程](gdb/tutorial/README.md) · 含内嵌 C++、GDAL 建库示例与自测 |
| 查询字节布局、字段编码和索引页 | [二进制格式图解](gdb/08_GDB二进制格式图解教程.md) |
| 操作实验、口试和间隔复习 | [18 模块学习实验室](gdb/learning/README.md) |
| 追踪 Reader 的解析、查询和 WKB 输出 | [Reader 内部实现](gdb/README.md) |

## 开发与维护

- [计划与路线](plan/README.md)包含 S0–S5 总计划、当前待办、外部依赖和已完成阶段的回顾。
- [Reader 架构重构设计（2026-12）](superpowers/specs/2026-12-05-fast-gdb-refactor-design.md)：单一 Facade 公共入口、内部后端接口、单 SHARED 发布形态与 P0–P4 增量迁移门禁。
- [架构决策与发布说明](governance/README.md)记录产品合同、ADR 和版本变化。
- [历史归档](archive/README.md)保留早期方案、已被替代的计划和 Writer 材料。

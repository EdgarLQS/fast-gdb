# fast-gdb 文档

[中文首页](../README.md) · [English README](../README.en.md) · [贡献指南](../CONTRIBUTING.md) · [安全策略](../SECURITY.md) · [许可证](../LICENSE)

## 使用 fast-gdb

| 目标 | 入口 |
|---|---|
| 用仓库样本运行第一次查询 | [首页命令与预期结果](../README.md#运行第一次查询) · [可编译的 C++ 示例](../examples/unified_reader/main.cpp) |
| 查看图层、筛选地图范围、导出 CSV | [实战查询与导出](tutorial/04_实战查询与导出.md) · [可编译的检查和导出工具](../examples/reader_lab/) |
| 从道路名称查回索引和行槽 | [只读 CLI 实验](tutorial/02_只读CLI属性索引.md) |
| 构建、安装、链接和加载 GDAL 插件 | [构建与安装](tutorial/03_构建与安装.md) |
| 按学习目标选择下一步 | [使用指南](tutorial/README.md) |
| 确认可用功能、GDAL 回退、S3 和编辑边界 | [fast-gdb 与 GDAL 功能矩阵](gdal/01_GDAL功能对比矩阵.md) · [GDAL 集成](gdal/README.md) |
| 查看测试、性能、平台与发布证据 | [测试与质量](quality/README.md) |

[Unified Reader API 速查、性能调优与常见问题](reader-api.md)

## 学习 FileGDB

| 目标 | 入口 |
|---|---|
| 从解析一个点到验证百万点查询 | [六个动手实验](tutorial/labs/README.md) · [错误与兼容性案例](tutorial/labs/06-failures.md) |
| 从系统目录读到记录、几何和索引 | [FileGDB 格式结构教程](gdb/tutorial/README.md) · 含内嵌 C++、GDAL 建库示例与自测 |
| 查询字节布局、字段编码和索引页 | [二进制格式图解](gdb/08_GDB二进制格式图解教程.md) |
| 操作实验、口试和间隔复习 | [18 模块学习实验室](gdb/learning/README.md) |
| 追踪 Reader 的解析、查询和 WKB 输出 | [逐行源码导读](gdb/source-guide/README.md) · [Reader 内部实现](gdb/README.md) |

## 开发与维护

- [当前 Reader 架构](architecture.md)包含模块图、后端选择、图层缓存、刷新与游标生命周期。修改代码时可按行为查找源文件和测试。
- [计划与路线](plan/README.md)包含 S0–S5 总计划、当前待办、外部依赖和已完成阶段的回顾。
- [2026-12 重构草案与执行记录](superpowers/specs/2026-12-05-fast-gdb-refactor-design.md)用于了解历史方案和迁移过程。
- [架构决策与发布说明](governance/README.md)记录产品合同、ADR 和版本变化。
- [历史归档](archive/README.md)保留早期方案、已被替代的计划和 Writer 材料。

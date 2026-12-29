# fast-gdb 文档

[中文首页](../README.md) · [English README](../README.en.md) · [贡献指南](../CONTRIBUTING.md) · [安全策略](../SECURITY.md) · [许可证](../LICENSE)

[发布指南](governance/releases/release-guide.md) · [版本记录](governance/releases/README.md) · [故障排查](governance/releases/troubleshooting.md) · [真实数据验收](quality/README.md)

## 查询优化器

[原生与统一接口](../tools/atx_calibration/ORDER.md) · [空间窗口采样](../tools/atx_calibration/WINDOWS.md) · [FID 求交](../tools/atx_calibration/FID.md) · [大图层性能基线](../tools/scale/README.md) · [发布验证](../tools/atx_calibration/README.md#p17-发布前验证)

## 使用 fast-gdb

| 目标 | 入口 |
|---|---|
| 用仓库样本运行第一次查询 | [首页命令与预期结果](../README.md#运行第一次查询) · [可编译的 C++ 示例](../examples/unified_reader/main.cpp) |
| 查看图层、筛选地图范围、导出 CSV | [实战查询与导出](tutorial/04_实战查询与导出.md) · [可编译的检查和导出工具](../examples/reader_lab/) |
| 从道路名称查回索引和行槽 | [只读 CLI 实验](tutorial/02_只读CLI属性索引.md) |
| 构建、安装、链接和加载 GDAL 插件 | [构建与安装](tutorial/03_构建与安装.md) |
| 处理查询错误、调整内存与刷新缓存 | [Reader API 速查](reader-api.md) · [教程与排障](tutorial/README.md) |
| 确认 GDAL 回退、S3 和编辑边界 | [功能矩阵](gdal/01_GDAL功能对比矩阵.md) · [GDAL 集成](gdal/README.md) |

## 学习 FileGDB

| 目标 | 入口 |
|---|---|
| 从解析一个点到验证百万点查询 | [六个动手实验](tutorial/labs/README.md) · [错误与兼容性案例](tutorial/labs/06-failures.md) |
| 从系统目录读到记录、几何和索引 | [FileGDB 格式结构教程](gdb/tutorial/README.md) · 含内嵌 C++、GDAL 建库示例与自测 |
| 查询字节布局、字段编码和索引页 | [二进制格式图解](gdb/08_GDB二进制格式图解教程.md) |
| 操作实验、口试和间隔复习 | [18 模块学习实验室](gdb/learning/README.md) |
| 追踪 Reader 的解析、查询和 WKB 输出 | [逐行源码导读](gdb/source-guide/README.md) · [Reader 内部实现](gdb/README.md) |

## 开发与维护

- [Reader 架构](architecture.md) · [测试与质量](quality/README.md) · [构建与平台](quality/04_构建与平台矩阵.md)
- [计划与路线](plan/README.md) · [架构决策与发布说明](governance/README.md)
- [2026-12 重构记录](superpowers/specs/2026-12-05-fast-gdb-refactor-design.md) · [历史归档](archive/README.md)

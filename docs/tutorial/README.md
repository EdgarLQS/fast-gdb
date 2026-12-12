> 状态：Current
> 适用版本：v0.3.0+
> 维护入口：docs/tutorial/

# 使用教程

面向应用开发者和新贡献者，说明如何构建、安装和使用 fast-gdb。内部格式解析请看 [`../gdb/`](../gdb/README.md)，GDAL/S3 适配请看 [`../gdal/`](../gdal/README.md)。许可证、依赖和贡献流程请看根目录的 [开源入口](../../README.md)。

| 文档 | 内容 |
|---|---|
| [第一次查询](../../README.md#运行第一次查询) | 从源码安装并运行 [C++ 示例](../../examples/unified_reader/main.cpp) |
| [构建与安装](03_构建与安装.md) | Release 构建、CMake 链接、GDAL 插件与安装 |
| [组件库设计与使用](01_组件库设计与使用.md) | `fast_gdb::unified`、Reader target 和基本调用 |
| [只读 CLI 属性索引](02_只读CLI属性索引.md) | ATX 自动/显式类型、精确 INT64 查询和错误状态 |

根目录 [`README.md`](../../README.md) 提供最短示例；发布包、插件和兼容性验收见 [`../quality/`](../quality/README.md)。

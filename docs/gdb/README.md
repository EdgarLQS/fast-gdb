> 状态：Current
> 适用版本：v0.2.0+
> 维护入口：docs/gdb/

# FileGDB 与 Reader 解析

按学习目标选择入口。建议从格式结构教程开始，阅读 Reader 源码时再查图解或内部流程。

| 文档 | 内容 |
|---|---|
| [FileGDB 格式结构教程](tutorial/README.md) | 系统目录、磁盘记录、几何、索引和高级对象，含内嵌 C++ 样例、GDAL 建库与独立验收 |
| [FileGDB Reader 源码导读](source-guide/README.md) | 沿 C++ 调用链读一条真实记录，从函数和测试回查磁盘格式 |
| [FileGDB 全面学习实验室](learning/README.md) | 实践入口，M01–M18 的证据实验、标准答案、AI 口试和间隔复习 |
| [GDB 二进制格式图解教程](08_GDB二进制格式图解教程.md) | 字节布局、字段编码、索引页与查询流程的查表参考 |
| [Reader 查询流程与 WKB 输出](09_Reader查询流程与WKB输出.md) | 查询计划、结果物化和 WKB 输出 |
| [Reader 读取流程专题](06_Reader读取流程专题.md) | Catalog、表、索引、几何和 Cursor 生命周期 |
| [矢量 GDB 完整解析实施计划](02_矢量GDB完整解析实施计划.md) | 格式解析能力计划 |
| [几何 WKB 曲线支持与迁移](07_几何WKB曲线支持与迁移.md) | WKB-first、曲线和 Z/M |
| [索引构建方案](04_索引构建方案.md) | `.spx`、`.atx` 读取与外部建索引边界 |
| [SpatialWhere 属性规划优化](03_SpatialWhere属性规划优化.md) | 属性与空间联合查询 |
| [技术探索与教训](05_技术探索与教训.md) | 解析、缓存和性能探索记录 |
| [WKB-first 计划](01_Reader_WKB-first与按需WKT计划.md) | 几何输出策略 |

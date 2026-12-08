# fast-gdb — FileGDB C++ Reader

中文 · [English](README.en.md)

fast-gdb 是用于读取 ESRI FileGDB 的 C++17 只读库。它支持本地矢量要素读取、按 FID 查询、顺序扫描、空间与属性过滤，以及 WKB 几何输出。C++ 应用可使用 Unified 接口访问数据。启用 GDAL 后可使用复杂几何回退、GDAL 后端路由和 `FastFileGDB` 只读插件。

当前开发版本为 **v0.3.0**。各项能力和验收范围见[功能矩阵](docs/gdal/01_GDAL功能对比矩阵.md)。

编辑 FileGDB 时，先关闭所有 Reader，再用 GDAL/OpenFileGDB 编辑并关闭 Dataset，最后重新打开 Reader。

## 最小构建

在仓库根目录运行。需要 CMake 3.15+ 和支持 C++17 的编译器。

```bash
cmake -S . -B build-linear -DCMAKE_BUILD_TYPE=Release \
  -DFAST_GDB_WITH_GDAL=OFF -DBUILD_TESTING=OFF
cmake --build build-linear --config Release --parallel
```

## 文档

| 想了解什么 | 入口 |
|---|---|
| 构建、安装与链接 | [构建与安装指南](docs/tutorial/03_构建与安装.md) |
| 用 C++ 读取和查询 | [组件使用指南](docs/tutorial/01_组件库设计与使用.md) |
| 理解 FileGDB 的存储结构 | [FileGDB 格式结构教程](docs/gdb/tutorial/README.md) |
| 确认功能及兼容范围 | [fast-gdb 与 GDAL 功能矩阵](docs/gdal/01_GDAL功能对比矩阵.md) |
| 查看开发计划及待办 | [计划与路线](docs/plan/README.md) |
| 查找其他主题 | [全部文档](docs/README.md) · [在线文档](https://github.com/EdgarLQS/fast-gdb/tree/main/docs) |

详细技术文档以中文为主。

[Apache-2.0 许可证](LICENSE) · [第三方说明](THIRD_PARTY_NOTICES.md) · [贡献指南](CONTRIBUTING.md) · [安全策略](SECURITY.md)

# FileGDB 六个实战实验

从一个点的磁盘位置开始，跟踪一次查询，再用不同几何、百万点和异常输入检验自己的理解。每节都给出结果核对方法。所有命令在仓库根目录使用 Bash 执行，示例代码在 [examples/reader_lab/labs](../../../examples/reader_lab/labs/)。

| 顺序 | 要完成的任务 | 验收标准 |
|---|---|---|
| P0 · [01 从字节还原点](01-bytes.md) | 不调用 GIS 库，解码四行 | 算出首点坐标并正确跳过两个 NULL 字段 |
| P0 · [02 C++ 查询全过程](02-query.md) | 分开运行属性、空间和联合条件 | 四组 FID 集合都通过校验 |
| P1 · [03 线、面、多部件与曲线](03-geometry.md) | 生成三种几何，遍历 WKB | 区分孔和独立面，记录曲线近似参数 |
| P1 · [04 百万点性能实验](04-million.md) | 构造规则网格并交错运行五种查询 | 每轮精确核对结果，再比较中位数和执行路径 |
| P1 · [05 与 GDAL 对照](05-parity.md) | 同一个窗口，两套 C++ 读取代码 | FID、文本与坐标在约定误差内一致 |
| P2 · [06 异常与兼容性](06-failures.md) | 制作截断索引副本，探测 v4 样本 | 区分读取错误和零匹配，六个案例通过 |

## 准备环境

第 1 节只需 Python 3.9+。其他章节使用 C++17 和 CMake 3.20+，以下采用单配置生成器。先按[快速开始](../../../README.md#运行第一次查询)安装纯 C++ 库，再构建练习程序。示例使用当前 main 分支，先前下载的发布包可能没有这些练习文件。

```bash
cmake -S examples/reader_lab -B build-lab -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$PWD/build-local/install"
cmake --build build-lab --parallel
ctest --test-dir build-lab --output-on-failure
```

基础配置应通过 4 项测试。第 6 节另需[构建 CLI](../02_只读CLI属性索引.md#构建并定位工具)。Windows 使用[安装指南](../03_构建与安装.md#在-windows-上运行实战示例)中的 Release 目录和 PATH。

## 可选的 GDAL 环境

第 3、5 节需要 GDAL 3.9+ 的开发包（提供 GDALConfig.cmake）。第 3、4 节生成样本需要 Python 3.9+ 和带 OpenFileGDB 驱动的 `ogr2ogr`。第 4 节计时程序本身不需要 GDAL。

```bash
ogr2ogr --version
cmake -S examples/reader_lab -B build-ogr-lab -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$PWD/build-local/install" -DREADER_LAB_OGR=ON
cmake --build build-ogr-lab --parallel
ctest --test-dir build-ogr-lab --output-on-failure
```

这里仍用纯 C++ 的 fast-gdb。只有 `ogr_lab` 额外链接 GDAL，测试列表增加 `lab_compare`。如果 GDAL 安装在自定义目录，把上方前缀改成 `"$PWD/build-local/install;$GDAL_PREFIX"`，先将 `GDAL_PREFIX` 设为 GDAL 安装根目录。运行时也要能找到相应的动态库。

生成器只在新目录创建样本。重复练习可直接复用已生成的文件，或换一个新目录并同步修改后续路径。不要用业务库作为练习输出目录。

[返回使用教程](../README.md) · [先从查询与导出入门](../04_实战查询与导出.md)

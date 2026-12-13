# 05 用同一条查询对照 fast-gdb 和 GDAL

检查两种接口能否返回相同的地点。选一个小窗口，只覆盖 CBD Center。使用同一份只读快照，避免测试期间编辑源目录。

## 运行并核对

完成[可选的 GDAL 环境](README.md#可选的-gdal-环境)，然后在仓库根目录运行以下命令。

```bash
gdb=test_data/gdb/acceptance_metadata.gdb
./build-ogr-lab/ogr_lab "$gdb"
ogrinfo -ro -if OpenFileGDB -spat 116.45 39.89 116.49 39.94 \
  -where "point_id >= 2" "$gdb" root_points
```

第一条程序命令应打印 `match 3 CBD Center 116.47 39.9`。在第二条的结果里查找 `OGRFeature(root_points):3`、`point_name` 和 `POINT (116.47 39.9)`。

## 两套实现逐步对照

把 [ogr.cpp](../../../examples/reader_lab/labs/ogr.cpp) 中的 `native()` 和 `reference()` 并排阅读。两边都是 C++ 程序，右侧调用 GDAL 的 C 接口。fast-gdb 使用 FastOnly，GDAL 显式限定 OpenFileGDB，防止自动路由把两边送进同一个 Reader。

| 步骤 | fast-gdb | GDAL |
|---|---|---|
| 打开 | `Dataset::open`，指定 FastOnly | `GDALOpenEx`，指定只读、矢量和驱动白名单 |
| 选层 | `open_layer("root_points")` | `GDALDatasetGetLayerByName` |
| 属性 | `q.attribute_filter = "point_id >= 2"` | `OGR_L_SetAttributeFilter`，检查返回码 |
| 范围 | `q.spatial_filter = Envelope{...}` | `OGR_L_SetSpatialFilterRect` |
| 遍历 | `open_cursor` 后检查每次 `next()` | `OGR_L_ResetReading` 后逐个 `OGR_L_GetNextFeature`，结束时检查错误状态 |
| 坐标 | 按长度把 WKB 解成 OGR 点 | 使用要素借出的几何指针 |
| 释放 | 局部对象离开作用域自动关闭 | 每个要素由 `OGR_F_Destroy` 释放，最后 `GDALClose` |

本例让两边共用 OGR 的坐标访问函数，检验的是读取、筛选和输出值的一致性。若要独立验证磁盘坐标解码，可对照[第 1 节](01-bytes.md)的纯 Python 结果。

## 为什么只比较行数还不够

示例用 FID 建表，拒绝重复标识，验证只选中 FID 3，再按相同 FID 比较名称与 XY。欧氏距离阈值为 1e−8 个图层坐标单位，只适用于本次样本。换成投影图层时应重新选择误差阈值。检查对象均为二维点，线和面还需要单独定义方向、环序与精度规则。

如果不一致，先列出只在一侧出现的 FID，再检查属性类型、坐标系和 NULL 几何。最后判断是否只差浮点精度。窗口覆盖全图层时，先约定无坐标记录如何处理，见[全范围对照实验](../04_实战查询与导出.md#6-可选实验换用-gdal-核对结果)。

**练习**　把两套代码的范围都改成 `116.29, 39.94, 116.31, 39.96`，把预期 FID 也改为 2。重新构建应得到 Olympic Park。若只改一套代码，程序应以非零状态退出。

[上一节](04-million.md) · [下一节 · 异常与兼容性](06-failures.md)

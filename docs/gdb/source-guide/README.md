# FileGDB Reader 源码导读

这篇导读面向熟悉基本 C++、想知道 FileGDB 字节如何变成要素的读者。本章从仓库里的 `acceptance_metadata.gdb` 读出 `root_points` 的第一条记录，再用同图层的第四条记录对照 NULL 的处理。格式定义和字节图见[《FileGDB 格式结构教程》](../tutorial/README.md)。本章使用仓库内的 `explorgdb::Reader`，便于直接跟踪原生解析器。应用接入可查 [C++ 组件使用指南](../../tutorial/01_组件库设计与使用.md)。

## 第 1 章　从图层名读到一个二维点

先跟着下表读一遍 ObjectID 1，再用 ObjectID 4 检查同一段代码遇到 NULL 时会走哪个分支。已经在看源码时，可以从 `Reader::open_layer()` 或 `FeatureCursor::next()` 出发，按表中同一行回查相应的格式章节。

| 格式问题 | 在源码中找什么 | 本例应找到什么 |
|---|---|---|
| [逻辑图层名如何对应物理表](../tutorial/README.md#1-对象与系统目录) | `Reader::open()` 建立目录。`Reader::open_layer()` 用 `CatalogResolver::resolve()` 找文件。 [Reader](../../../src/fast_gdb/reader/api/reader.cpp) · [CatalogResolver](../../../src/fast_gdb/reader/format/catalog_resolver.cpp) | `root_points` 对应表号 18，即文件名前缀 `a00000012`。 |
| [行槽怎样找到表里的记录](../tutorial/README.md#2-文件与行定位) | `QueryEngine::open()` 打开表并调用 `load_tablx()`。读记录时 `GdbTableParser::feature_offset()` 查已加载的偏移。 [QueryEngine](../../../src/fast_gdb/reader/query/query_engine.cpp) · [行槽查找](../../../src/fast_gdb/reader/format/gdb_table.h) | ObjectID 1 对应零基行槽 0，该槽指向表偏移 608。 |
| [字段靠什么规则消费记录字节](../tutorial/README.md#3-字段与记录) | `FeatureCursor::Impl::next()` 取得行槽并调用 `read_feature_by_fid()`，后者进入 `read_feature_by_fid_wkb_internal()`。 [游标](../../../src/fast_gdb/reader/api/feature_cursor.cpp) · [读取入口](../../../src/fast_gdb/reader/format/gdb_table_feature_contract.cpp) · [记录解析](../../../src/fast_gdb/reader/format/gdb_table_feature.cpp) | 正文长 46 字节。Shape 长 13 字节，文本字段 `point_name` 为 `Tiananmen`。 |
| [Shape 如何恢复成坐标](../tutorial/README.md#4-几何与空间参考) | `make_geom_decoder()` 从字段描述取原点和比例。`decode_point_raw_coord()` 还原坐标，`write_value_with_options()` 输出 WKB。 [几何描述](../../../src/fast_gdb/reader/format/gdb_table.cpp) · [坐标解码](../../../src/fast_gdb/reader/geometry/gdb_geometry.cpp) · [WKB 输出入口](../../../src/fast_gdb/reader/geometry/gdb_geometry_model.cpp) | 得到点 `(116.4, 39.9)`。 |

### 1.1 系统目录先回答“是哪张表”

`Reader::open()` 让 `GdbCatalog::scan()` 收集目录里的物理文件，再让 `CatalogResolver::load()` 从表号 1 的系统目录提取名称及 ID。`Reader::open_layer("root_points")` 查这张映射，把解析出的表交给 `QueryEngine::open()`。

系统目录给 `root_points` 的表号是十进制 18，写成十六进制就是 `12`，对应文件名前缀 `a00000012`。这个编号选中一对 `.gdbtable` 和 `.gdbtablx` 文件。打开表后，用该表内的 ObjectID 决定读哪条记录。

### 1.2 TABLX 再回答“记录在哪里”

在本样本中，`RowSlot = ObjectID − 1`。前两次定位用到不同的文件坐标。先在 `.gdbtablx` 里找到槽，再把槽内的小端整数当作 `.gdbtable` 中的记录起点。

| ObjectID | 零基行槽 | TABLX 槽位置（16 字节文件头，每槽 5 字节） | GDBTABLE 记录起点 |
|---:|---:|---:|---:|
| 1 | 0 | `16 + 0 × 5 = 16` | 608 |
| 4 | 3 | `16 + 3 × 5 = 31` | 758 |

```bash
gdb=test_data/gdb/acceptance_metadata.gdb
table="$gdb/a00000012"
od -An -tx1 -j 16 -N 5 "$table.gdbtablx"  # 60 02 00 00 00 → 608
od -An -tx1 -j 31 -N 5 "$table.gdbtablx"  # f6 02 00 00 00 → 758
od -An -tx1 -j 608 -N 7 "$table.gdbtable" # 2e 00 00 00 e0 0d 01
od -An -tx1 -j 758 -N 9 "$table.gdbtable" # 15 00 00 00 f1 04 00 00 00
```

源码里的 `fid / 1024` 和 `fid % 1024` 分别得到逻辑块和块内槽。若存在块位图，`feature_offset()` 先判断逻辑块是否存在，再通过 `block_rank_prefix_` 找物理块。样本的两个槽都在第一块，可直接手算。关注按 FID 查记录时，源码里的 `fid` 指零基行槽，GDAL 的 `ogrinfo -fid` 在本样本中使用从 1 开始的 ObjectID。

### 1.3 从读取分支回到字段规则

`read_feature_by_fid_wkb_internal()` 先检查 4 字节长度头和记录正文是否在文件范围内，再按字段描述读取正文。本样本的 `OBJECTID` 由行槽加 1 得到。位图只给可空字段分配位，从最低位开始，依次对应 Shape、`point_id`、`point_name`、`category` 和 `elevation`。

跟踪字段循环时，先找 `if (is_null)`。该分支记录 NULL 并直接 `continue`。因此读 ObjectID 4 时，跳过 Shape 后，游标仍停在位图之后的第一个字节，也就是 `point_id` 的起点。

| ObjectID | 从记录头向后读 | 如何回查源码 |
|---|---|---|
| 1 | `2e 00 00 00` 给出正文长度 46。位图 `e0` 的低五位为 0。接下来的 `0d` 表示 Shape 占 13 字节。 | 先看长度边界检查，再看位图与 `FieldType::Geometry` 分支。记录正文占偏移 `[612, 658)`。 |
| 4 | `15 00 00 00` 给出正文长度 21。位图 `f1` 的低五位中，第 0 位和第 4 位为 1，对应 Shape 与 `elevation`。接下来的 `04 00 00 00` 是 `point_id = 4`。 | 对照 NULL 分支与固定宽度字段分支。若误把 `04` 当作 Shape 长度，就会从错误的位置读 `point_id` 和文本字段。 |

ObjectID 1 的 Shape 从偏移 614 开始，首字节 `01` 表示二维点。后面的两个 VarUInt 分别保存 X、Y 的编码值。跟进 `decode_point_raw_coord()`，本例按 `原点 + (编码值 − 1) / 比例` 还原坐标。原点和比例来自表的几何字段描述，具体字节和计算见 [格式教程中的坐标推导](../tutorial/README.md#42-同一条点记录如何和字段描述接上)。

游标把解码后的几何作为 WKB 返回。示例在输出时才调用 `to_wkt()`，以便和 GDAL 的文本结果对照。FID 4 的 Shape 被标为 `GeometryStatus::Null`，因此示例单独打印 `Shape = NULL`。

### 1.4 跑一遍 Reader 并和 GDAL 对照

在仓库根目录运行。先构建原生 Reader，再把下面的 C++ 保存为 `build/source-guide/read-root-point.cpp`。示例创建默认顺序游标，用 `move_to()` 定位零基行槽，再用 `next()` 读该行。

```bash
build=build/source-guide
cmake -S . -B "$build" -DCMAKE_BUILD_TYPE=Release \
  -DFAST_GDB_WITH_GDAL=OFF -DBUILD_TESTING=OFF -DFAST_GDB_BUILD_TOOLS=OFF
cmake --build "$build" --target fast_gdb_runtime --parallel
```

```cpp
#include "reader.h"

#include <iostream>
#include <string>
#include <variant>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: read-root-point PATH_TO_GDB\n";
        return 1;
    }

    explorgdb::ReaderError error;
    auto reader = explorgdb::Reader::open(argv[1], {}, &error);
    if (!reader) {
        std::cerr << error.message << '\n';
        return 1;
    }
    auto layer = reader->open_layer("root_points", &error);
    if (!layer) {
        std::cerr << error.message << '\n';
        return 1;
    }

    auto cursor = layer->open_cursor(explorgdb::QueryRequest{});
    for (const explorgdb::RowSlot slot : {0U, 3U}) {
        explorgdb::QueryFeature feature;
        if (!cursor.move_to(slot) || !cursor.next(feature)) {
            std::cerr << "Unable to read row slot " << slot << ' '
                      << cursor.error() << '\n';
            return 1;
        }
        std::cout << "RowSlot " << feature.fid << '\n';
        for (std::size_t i = 0; i < layer->fields().size(); ++i) {
            const auto& name = layer->fields()[i].name;
            const auto& value = feature.record.field_values.at(i);
            if (name == "point_name") {
                std::cout << name << " = " << std::get<std::string>(value) << '\n';
            }
            if (name == "elevation") {
                std::cout << name << " = ";
                if (const auto* elevation = std::get_if<double>(&value)) {
                    std::cout << *elevation << '\n';
                } else if (std::holds_alternative<std::nullptr_t>(value)) {
                    std::cout << "NULL\n";
                }
            }
        }
        if (const auto wkt = feature.geometry.to_wkt()) {
            std::cout << *wkt << '\n';
        } else if (feature.geometry.status == explorgdb::GeometryStatus::Null) {
            std::cout << "Shape = NULL\n";
        } else {
            std::cerr << feature.geometry.diagnostic << '\n';
            return 1;
        }
    }
}
```

用 macOS 或 Linux 的 C++ 编译器构建示例。若已安装 GDAL，可再执行最后两条 `ogrinfo` 命令作独立对照。FID 4 在 Reader 中输出 `Shape = NULL`，在 `ogrinfo` 的文本结果里则没有几何行。

```bash
c++ -std=c++17 \
  -Isrc/fast_gdb/common -Isrc/fast_gdb/reader/api \
  -Isrc/fast_gdb/reader/format -Isrc/fast_gdb/reader/query \
  -Isrc/fast_gdb/reader/geometry -Isrc/fast_gdb/reader/index \
  -iquote src/fast_gdb/reader/io \
  "$build/read-root-point.cpp" -L"$build" -lfast_gdb_runtime \
  -Wl,-rpath,"$PWD/$build" -o "$build/read-root-point"
gdb=test_data/gdb/acceptance_metadata.gdb
"$build/read-root-point" "$gdb"
ogrinfo -ro -fid 1 "$gdb" root_points
ogrinfo -ro -fid 4 "$gdb" root_points
```

| 零基行槽 | GDAL FID | `point_name` | `elevation` | Shape |
|---:|---:|---|---:|---|
| 0 | 1 | `Tiananmen` | 44 | `POINT (116.4 39.9)` |
| 3 | 4 | `EmptyPoint` | NULL | NULL |

### 1.5 用测试继续追踪

- 本章的读取路径由 `GdbTableParser::feature_offset()` 查已加载的偏移。配套的 `GdbTablxTest.GetOffset` 单独验证 TABLX 解析器怎样把槽号映射到记录偏移。 [TABLX 测试](../../../tests/fast_gdb/reader/format/test_gdbtablx.cpp)
- 从位图长度的探测循环追到 `NullableBitmapCompatTest.ReadRecordTreatsMissingAddedNullableFieldsAsNull`，考察旧记录缺少后来新增的可空字段时，Reader 怎样继续对齐旧字段。这与本章 FID 4 中位图明确标记 NULL 的情况可作对照。 [位图兼容测试](../../../tests/fast_gdb/reader/format/test_nullable_bitmap_compat.cpp)
- 从二维点解码追到 `GeometryTest.Point2D`，检查测试怎样提供编码坐标与原点、比例，并验证还原结果。 [几何测试](../../../tests/fast_gdb/reader/geometry/test_geometry.cpp)

自测时先合上表格，从 ObjectID 4 算出 TABLX 槽位置，读出 GDBTABLE 记录偏移，再算出 `point_id` 的起点。最后沿 `FeatureCursor::next()` 找到决定是否消费 Shape 字节的分支，用位图解释偏移 763 的 `04 00 00 00`。

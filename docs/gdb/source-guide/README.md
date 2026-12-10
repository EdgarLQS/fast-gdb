# FileGDB Reader 源码导读

这篇导读面向熟悉基本 C++、想知道 FileGDB 字节如何变成要素的读者。全篇使用仓库内的 `explorgdb::Reader` 和 `acceptance_metadata.gdb`，先读点和线，再跟踪属性查询，最后独立追踪一条普通表记录。[FileGDB 格式结构教程](../tutorial/README.md) · [C++ 组件使用指南](../../tutorial/01_组件库设计与使用.md)

- [从图层名读到一个二维点](#第-1-章从图层名读到一个二维点)
- [旧记录与线几何](#第-2-章旧记录与线几何)
- [用同一个条件走扫描和索引](#第-3-章用同一个条件走扫描和索引)
- [独立追踪一条普通表记录](#第-4-章独立追踪一条普通表记录)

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

在仓库根目录运行。先构建原生 Reader，再把下面的 C++ 保存为 `build/source-guide/read-root-point.cpp`。示例创建默认顺序游标，用 `move_to()` 定位零基行槽，再用 `next()` 读该行。后续章节沿用当前终端中的 `build`、`gdb` 和编译函数。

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
compile_reader_example() {
  c++ -std=c++17 \
    -Isrc/fast_gdb/common -Isrc/fast_gdb/reader/api \
    -Isrc/fast_gdb/reader/format -Isrc/fast_gdb/reader/query \
    -Isrc/fast_gdb/reader/geometry -Isrc/fast_gdb/reader/index \
    -iquote src/fast_gdb/reader/io \
    "$build/$1.cpp" -L"$build" -lfast_gdb_runtime \
    -Wl,-rpath,"$PWD/$build" -o "$build/$1"
}
compile_reader_example read-root-point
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

## 第 2 章　旧记录与线几何

### 2.1 新增可空字段后，旧记录从哪里读第一个值

第 1 章的 NULL 由位图明确标出。这里看另一种情况：测试构造的旧记录只有 7 个可空 Int32 字段，当前字段描述已有 9 个。旧正文是 `00 64 00 00 00 65 00 00 00 ... 6a 00 00 00`，共 `1 + 7 × 4 = 29` 字节。首字节 `00` 是旧位图，`64 00 00 00` 是第一个值 100。

沿 `read_record_by_fid()` 进入 `parse_record_without_geometry()`。当前描述给出的最大位图宽度为 2 字节。解析器尝试不同的位图长度和有效位数，检查字段读取和记录末尾的零填充，再选择填充最少的合法布局。这个测试选择 1 字节、7 个有效位，得到 100 到 106，新增的 `value_7` 和 `value_8` 被视为 NULL。[记录解析](../../../src/fast_gdb/reader/format/gdb_table_record.cpp) · [旧记录测试](../../../tests/fast_gdb/reader/format/test_nullable_bitmap_compat.cpp)

自测时把 `64` 算进位图，再从下一个字节读 Int32，看看第一个值为什么会错。第 1 章的游标整要素路径也有单独的位图探测逻辑，可对照两个函数里判断 `nullable_bit >= present_bits` 的位置。[整要素解析](../../../src/fast_gdb/reader/format/gdb_table_feature.cpp)

已安装 GoogleTest 时，可在独立构建目录复跑合成记录的测试。

```bash
tests_build=build/source-guide-tests
cmake -S . -B "$tests_build" -DCMAKE_BUILD_TYPE=Release \
  -DFAST_GDB_WITH_GDAL=OFF -DBUILD_TESTING=ON -DFAST_GDB_BUILD_FULL_TESTS=ON
cmake --build "$tests_build" --target gdb_tutorial_test_runner --parallel
"$tests_build/bin/gdb_tutorial_test_runner" \
  --gtest_filter=NullableBitmapCompatTest.ReadRecordTreatsMissingAddedNullableFieldsAsNull
```

### 2.2 从线的差分字节到 WKB

`roads` 的系统目录表号是 13，物理前缀是 `a0000000d`。ObjectID 1 的行槽在 TABLX 偏移 16，指向 GDBTABLE 偏移 732。长度头占 4 字节，位图占 2 字节，紧跟的 `33` 是 Shape 长度 51。Shape 从表偏移 739 开始。

```bash
table="$gdb/a0000000d"
od -An -tx1 -j 16 -N 5 "$table.gdbtablx"   # dc 02 00 00 00
od -An -tx1 -j 732 -N 7 "$table.gdbtable"  # 89 00 00 00 00 fe 33
od -An -tx1 -j 739 -N 51 "$table.gdbtable"
```

Shape 开头的 `03 03 01` 依次给出线类型、3 个顶点和 1 个部件。随后 4 个 VarUInt 是包围盒数据。读到 `read_part_sizes()` 时，最后一个部件的顶点数用总数减去已分配数。本例只有一个部件，所以得到 3，游标直接从偏移 762 读坐标差分。[几何模型解析](../../../src/fast_gdb/reader/geometry/gdb_geometry_model.cpp) · [部件与坐标读取](../../../src/fast_gdb/reader/geometry/gdb_geometry_cursor.cpp)

`Cursor::read_varint()` 读取有符号差分，`read_xy()` 从零分别累加 X、Y。在本样本中，字段描述里的 XY 原点是 `(-400, -400)`，比例约为 `1e9`。先算 `累计格号 / 比例 + 原点`，再对照三组坐标。[差分整数读取](../../../src/fast_gdb/reader/geometry/gdb_geometry_internal.h)

| 顶点 | 记录中的 X / Y 差分字节（十六进制） | 解码的 X / Y 差分 | 还原坐标 |
|---:|---|---|---|
| 1 | `80 ac 86 de 86 1e` / `80 bc aa c1 cd 19` | 516300000000 / 439900000000 | (116.3, 39.9) |
| 2 | `80 84 af 5f` / `80 b4 89 13` | 100000000 / 20000000 | (116.4, 39.92) |
| 3 | `80 84 af 5f` / `80 b4 89 13` | 100000000 / 20000000 | (116.5, 39.94) |

模型把这 3 个顶点放进一个线部件。WKB 写入端先写 MultiLineString 和部件数 1，再写内部的 LineString 和 3 个坐标。实际使用时可在示例的 `to_wkt()` 处停下来，对照 WKB 写入端的 `write_line()`。[WKB 写入](../../../src/fast_gdb/reader/geometry/wkb_writer.cpp)

把下段代码存为 `build/source-guide/read-road.cpp`，沿用第 1 章的构建目录和 `compile_reader_example`。

```cpp
#include "reader.h"

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    explorgdb::ReaderError error;
    auto reader = explorgdb::Reader::open(argv[1], {}, &error);
    auto layer = reader ? reader->open_layer("roads", &error) : std::nullopt;
    if (!layer) {
        std::cerr << error.message << '\n';
        return 1;
    }
    auto cursor = layer->open_cursor(explorgdb::QueryRequest{});
    explorgdb::QueryFeature feature;
    if (!cursor.move_to(0) || !cursor.next(feature)) {
        std::cerr << cursor.error() << '\n';
        return 1;
    }
    const auto wkt = feature.geometry.to_wkt();
    if (!wkt) {
        std::cerr << feature.geometry.diagnostic << '\n';
        return 1;
    }
    std::cout << "WKB bytes: " << feature.geometry.wkb.size() << '\n';
    std::cout << *wkt << '\n';
}
```

```bash
compile_reader_example read-road
"$build/read-road" "$gdb"
ogrinfo -ro -fid 1 "$gdb" roads
```

Reader 应输出 `WKB bytes: 66`。外层 MultiLineString 和内层 LineString 各有 9 字节的头与计数，三个 XY 顶点各占 16 字节。两边都应得到上述三个顶点。比较坐标数值时可用 `1e-10` 度容差。Reader 的 WKT 可能把 `39.92` 显示为 `39.9200000000001`。

## 第 3 章　用同一个条件走扫描和索引

要查的是 `road_inspections` 中 `road_id = 1` 的记录。其物理表号为 14，前缀为 `a0000000e`。`.gdbindexes` 中的 `idx_ri_road_id` 绑定到 Int32 字段 `road_id`；`.atx` 保存键值和对应的行标识。

| 请求 | 进入的函数与后续动作 | 本例的零基行槽 |
|---|---|---|
| `WhereClause`，用 `road_id = 1` 表示条件 | `query_where()` 绑定字段，用 `scan_result_rows_bounded()` 遍历并调用 `evaluate_where()` | 最终命中 0、1 |
| `AttributeDouble`，指定相等条件、索引名和数值 1 | `query_attribute()` 先从元数据绑定字段类型，然后从有源表上下文的 ATX 读取候选，再以 `scan_field_candidates()` 复核原字段值 | 候选 0、1，复核后仍为 0、1 |

跟读索引路径时，先找 `resolve_direct_index_field()`，再看 `query_double_direct()` 如何使用经验证的目录。回表处的 `matches` 用记录的实际值评估条件。若索引缺失但直接字段仍可绑定，请求可以按同一条件走字段扫描。若索引名无法绑定到字段，可以改用明确写出字段名的 WHERE 请求。[查询分派](../../../src/fast_gdb/reader/query/query_engine.cpp) · [属性与 WHERE 执行](../../../src/fast_gdb/reader/query/query_engine_attributes.cpp) · [ATX 查询实现](../../../src/fast_gdb/reader/index/gdb_attribute_index_query.cpp) · [查询流程与 WKB](../09_Reader查询流程与WKB输出.md)

可以先用 CLI 观察物理索引的键匹配，再用下面的 C++ 对照两条 Reader 路径。CLI 打印的是裸索引键对应的零基行槽，C++ 输出的是各路径最终命中，GDAL 输出的是该样本从 1 开始的 ObjectID。

```bash
cmake -S . -B "$build" -DFAST_GDB_BUILD_TOOLS=ON
cmake --build "$build" --target explorgdb_cli --parallel
"$build/bin/explorgdb_cli" query-atx "$gdb/a0000000e.idx_ri_road_id.atx" '=' 1
ogrinfo -ro -where 'road_id = 1' "$gdb" road_inspections
```

把代码存为 `build/source-guide/compare-attribute.cpp`。

```cpp
#include "reader.h"

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    explorgdb::ReaderError error;
    auto reader = explorgdb::Reader::open(argv[1], {}, &error);
    auto layer = reader ? reader->open_layer("road_inspections", &error)
                        : std::nullopt;
    if (!layer) {
        std::cerr << error.message << '\n';
        return 1;
    }

    explorgdb::QueryRequest where;
    where.kind = explorgdb::QueryKind::WhereClause;
    where.where_clause = "road_id = 1";

    explorgdb::QueryRequest attribute;
    attribute.kind = explorgdb::QueryKind::AttributeDouble;
    attribute.index_name = "idx_ri_road_id";
    attribute.attr_op = explorgdb::AttrOp::Eq;
    attribute.double_value = 1;

    const auto scan = layer->query(where);
    const auto indexed = layer->query(attribute);
    for (const auto* result : {&scan, &indexed}) {
        if (result->status != explorgdb::QueryStatus::Ok) {
            std::cerr << result->error << '\n';
            return 1;
        }
        std::cout << result->execution_path << ':';
        for (const auto slot : result->matched_fids) {
            std::cout << ' ' << slot;
        }
        if (!result->fallback_reason.empty()) {
            std::cout << " (" << result->fallback_reason << ')';
        }
        std::cout << '\n';
    }
    return scan.matched_fids == indexed.matched_fids ? 0 : 1;
}
```

```bash
compile_reader_example compare-attribute
"$build/compare-attribute" "$gdb"
```

```text
where:sequential: 0 1
attribute:atx: 0 1
```

要观察回退，可在构建目录生成不含该 ATX 的样本副本，保留其他文件及字段绑定元数据。再次运行会显示 `attribute:sequential: 0 1 (attribute index missing)`。每次运行打开的是新的 Reader。

```bash
copy=$(python3 - "$gdb" "$build" <<'PY'
from pathlib import Path
from shutil import copytree, ignore_patterns
from tempfile import mkdtemp
import sys

output = Path(mkdtemp(prefix="without-atx-", dir=sys.argv[2])) / "roads.gdb"
copytree(sys.argv[1], output,
         ignore=ignore_patterns("a0000000e.idx_ri_road_id.atx"))
print(output)
PY
)
"$build/compare-attribute" "$copy"
```

自测时，沿 `scan_field_candidates()` 的回调标出从索引来的行槽以及回表读出的 `road_id`。若用调试器单步查看，先把第 1 章的构建类型换成 `Debug` 并重新编译。最后解释为什么缺少 ATX 时仍能按相同字段和条件得到完整结果。

## 第 4 章　独立追踪一条普通表记录

输入为同一份样本中的 `root_table`、ObjectID 4。先写下推导，再用 `ogrinfo` 校验。用第 1 章的方法找系统目录、TABLX 和正文，从字段描述判断如何读取。建议用 10 分自测，四项分别计 2、3、3、2 分。

1. 从系统目录找出表号，写出 TABLX 与 GDBTABLE 文件名。
2. 推导零基行槽和 TABLX 槽位置，读出记录偏移、长度及正文范围，说明各偏移属于哪个文件。
3. 解释 NULL 位图，推导 `record_id`、`record_name`、`record_value` 和 `record_date`，标出消耗了哪些字节。
4. 从 `Layer::query()` 的 `ReadByFid` 分支追到实际解析函数，说明 ObjectID 和正文里的 `record_id` 各从何来。

<details>
<summary>参考推导与评分点</summary>

- 2 分：系统目录 ID 19，对应十六进制 `13`，文件为 `a00000013.gdbtablx` 和 `a00000013.gdbtable`。
- 3 分：ObjectID 4 对应槽 3。TABLX 偏移 `16 + 3 × 5 = 31` 的 `37 01 00 00 00` 指向 GDBTABLE 偏移 311。四字节头 `14 00 00 00` 表示正文长 20，覆盖 `[315, 335)`。
- 3 分：位图 `fc` 的最低四位按字段顺序是 0、0、1、1，最后两个字段为 NULL。位图后的 `04 00 00 00` 是 `record_id = 4`，`0e` 表示紧接的 14 个字符串字节，解为 `Template Value`。
- 2 分：`Layer::query()` 交给 `QueryEngine`，`ReadByFid` 分支调用 `read_by_fid()`，再进入 `read_record_by_fid()` 和 `parse_record_without_geometry()`。ObjectID 由零基槽加 1 生成，`record_id` 从正文读取。[Layer 实现](../../../src/fast_gdb/reader/api/reader.cpp) · [查询分派](../../../src/fast_gdb/reader/query/query_engine.cpp) · [记录解析](../../../src/fast_gdb/reader/format/gdb_table_record.cpp)

```bash
ogrinfo -ro -fid 19 "$gdb" GDB_SystemCatalog
od -An -tx1 -j 31 -N 5 "$gdb/a00000013.gdbtablx"
od -An -tx1 -j 311 -N 24 "$gdb/a00000013.gdbtable"
"$build/bin/explorgdb_cli" dump-records "$gdb/a00000013.gdbtable"
ogrinfo -ro -fid 4 "$gdb" root_table
```

</details>

这道练习可作为格式教程独立自测中「对象与目录」「文件与记录」两项的追加练习。正式成绩仍按原有 100 分能力矩阵记录。[格式教程独立验收](../tutorial/README.md#附录-b独立验收)

> 状态：Current
> 适用版本：v0.2.0+
> 维护入口：docs/gdb/

# GDB 二进制格式图解教程

本文档用图 + 代码链接的方式，直观展示 ESRI File Geodatabase 二进制格式的核心数据结构。

初次系统学习可从 [FileGDB 格式结构教程](tutorial/README.md) 开始，再回到本页查阅偏移、编码和索引页。

---

## 目录

1. [GDB 目录结构概览](#1-gdb-目录结构概览)
2. [GDB 目录标识（magic）](#2-gdb-目录标识magic)
3. [.gdbtable 文件格式](#3-gdbtable-文件格式)
4. [字段类型与值编码](#4-字段类型与值编码)
5. [.gdbtablx 偏移索引](#5-gdbtablx-偏移索引)
6. [.spx 空间索引 B+ 树](#6-spx-空间索引-b-树)
7. [坐标编码与几何解码](#7-坐标编码与几何解码)
8. [完整查询链路](#8-完整查询链路)

## 1. GDB 目录结构概览

在仓库根目录打开 `test_data/gdb/acceptance_metadata.gdb`。先用[只读 CLI](../tutorial/02_只读CLI属性索引.md)查系统目录，再把表编号写成八位十六进制，加前缀 `a`。

| 样本中的表 | 编号 | 文件名前缀 |
|---|---:|---|
| GDB_SystemCatalog | 1 | `a00000001` |
| GDB_Items | 4 | `a00000004` |
| roads | 13 | `a0000000d` |
| root_points | 18 | `a00000012` |

换库后要重新查业务表编号。同一前缀下，`.gdbtable` 存字段描述和记录，`.gdbtablx` 把行槽映射到记录偏移。`.gdbindexes` 描述索引，`.atx` 和 `.spx` 分别用于属性和空间检索。索引文件可能缺失。

## 2. GDB 目录标识（magic）

```bash
od -An -tx1 test_data/gdb/acceptance_metadata.gdb/gdb
```

样本输出 `05 00 00 00`，按小端读取版本号为 5。[GdbCatalog::read_magic](../../src/fast_gdb/reader/format/gdb_catalog.cpp) 最多读取 8 字节，接受读到 4 或 8 字节。只有读到第二个 32 位值时才取其为 magic，否则该值为 0。目录版本和表头版本各自独立。

## 3. .gdbtable 文件格式

以 `root_points` 为例，下面两条命令分别读取表头中的字段区指针和行索引中的第一条记录指针。

```bash
base=test_data/gdb/acceptance_metadata.gdb/a00000012
od -An -tx1 -j 32 -N 8 "$base.gdbtable"
od -An -tx1 -j 16 -N 5 "$base.gdbtablx"
```

字段区从字节 783 开始，第一条记录却在字节 608。两个偏移都以 `.gdbtable` 文件开头为基准。读完字段描述后要按索引定位记录。

### 3.1 File Header

**v3 格式（40 字节）**：

```mermaid
packet-beta
  0-31: "version=3 (uint32)"
  32-63: "nfeatures (uint32)"
  64-95: "largest_size_record (uint32)"
  96-127: "unknown_role=5 (uint32)"
  128-159: "unknown_16 (uint32)"
  160-191: "unknown_20 (uint32)"
  192-255: "file_size (uint64)"
  256-319: "field_desc_offset (uint64)"
```

**v4 表头（GDAL OpenFileGDB 上游读取 40 字节前缀；fast-gdb 已支持表头解析）**：

```mermaid
packet-beta
  0-31: "version=4 (uint32)"
  32-63: "has_deleted_features (+4)"
  64-95: "largest_size_record (+8)"
  96-127: "unknown_role (+12)"
  128-191: "有效记录数 (+16, int64)"
  192-255: "file_size (+24, uint64)"
  256-319: "field_desc_offset (+32, uint64)"
```

**源代码**：GDAL 上游读取 40 字节表头、在偏移 16 取有效记录数并在偏移 32 取字段区偏移：[filegdbtable.cpp](https://github.com/OSGeo/gdal/blob/master/ogr/ogrsf_frmts/openfilegdb/filegdbtable.cpp)。fast-gdb 可解析密集 v4 行槽，也能按 GDAL 已识别的固定 bitmap section 将逻辑 1024 行块映射到紧凑物理偏移块。合成 GDAL 参考样本验证了四条密集记录；额外合成位图只验证映射边界，不是 ArcGIS 原生稀疏记录样本。

带 deleted 标志的 v4 表和未知 bitmap 布局仍 fail closed。真实 64 位 ObjectID 尚未贯通 SPX/ATX、查询候选与对外 API，不能把零基物理行槽当作真实 ObjectID。完整状态和合成样本边界见 [S3.4 格式映射验证记录](../plan/evidence/2026-11-06-S3.4-dense-v4-baseline.md)。

### 3.2 Section Header

字段区开头的 14 字节按下表读取。偏移相对于字段区起点。

| 字节 | 含义 |
|---|---|
| 0–3 | 字段区长度 |
| 4–7 | 版本 |
| 8–11 | 几何类型与图层标志 |
| 12–13 | 字段数量 |

### 3.3 字段描述符结构

依次读取名称长度、名称、别名长度、别名、字段类型和类型专属数据。两个长度和类型各占 1 字节。名称与别名的长度以 UTF-16 码元计，跳过名称时要乘 2。别名长度为 0 时，下一字节就是类型。

### 3.4 Geometry 字段描述符

- 空间参考 WKT 前的 2 字节长度按**字节**计。读取几何标志后，依次取 XY 原点和比例尺，以及标志指示的 M、Z 原点和比例尺。
- 接着读取对应容差。图层范围用双精度浮点数保存，先读 xmin、ymin、xmax、ymax，再按图层标志读取 Z、M 范围。最后核对格网数量和各级分辨率。
- 解码记录时要保留原点和比例尺。第 7 节说明点、坐标数组和记录包围盒如何使用它们。

### 3.5 要素记录格式

1. 跳到行槽指向的偏移，读取 4 字节有符号长度。对有效的正长度记录，长度只计算后面的载荷。样本首行长 46 字节，读取范围为 `[608, 658)`。
2. 先读可空字段位图，再按字段描述顺序取值。NULL 不占值区字节，样本的 ObjectID 由行槽推得。
3. 读取 Shape 的变长长度和对应字节，再读取后续属性。用[首个点实验](../tutorial/labs/01-bytes.md)核对名称、高程和坐标。

### 3.6 记录大小变化时的处理

外部编辑可能让记录迁移。同一个 FID 再次读取时，必须通过当前行索引取得偏移。上例的 658 只是本行结束位置，不能据此定位下一行。

### 3.7 新增字段时记录的变化

可空字段从 8 个增加到 9 个时，位图从 1 字节增加到 2 字节，后续字段的起点也随之改变。按[编辑顺序](../gdal/04_gdal-write-reader-boundary.md)关闭读端、完成外部编辑并重新打开，再读取新字段描述和行索引。

## 4. 字段类型与值编码

### 4.1 17 种字段类型

```mermaid
graph LR
    subgraph "定长类型"
        I16["Int16=0<br/>2 字节 LE"]
        I32["Int32=1<br/>4 字节 LE"]
        F32["Float32=2<br/>4 字节 IEEE 754"]
        F64["Float64=3<br/>8 字节 IEEE 754"]
        I64["Int64=13<br/>8 字节 LE"]
    end

    subgraph "变长类型"
        S4["String=4<br/>varuint(len)+UTF-8"]
        XML["XML=12<br/>varuint(len)+UTF-8"]
        BIN["Binary=8<br/>varuint(len)+raw"]
        GEO["Geometry=7<br/>varuint(len)+blob"]
        RAS["Raster=9<br/>变长"]
    end

    subgraph "时间类型"
        DT["DateTime=5<br/>8 字节 double<br/>OLE DATE"]
        D["Date=14<br/>8 字节 double<br/>OLE DATE"]
        T["Time=15<br/>8 字节 double<br/>OLE DATE"]
        DTO["DateTimeWithOffset=16<br/>8 字节 double<br/>+ 2 字节 int16"]
    end

    subgraph "特殊类型"
        OID["常规 32 位 ObjectId<br/>通常不存储<br/>按已验证映射 = row slot+1"]
        U1["UUID_1=10<br/>16 字节"]
        U2["UUID_2=11<br/>16 字节"]
    end
```

**源代码**：字段类型枚举 → [`src/fast_gdb/common/explorgdb_types.h`](../../src/fast_gdb/common/explorgdb_types.h) `FieldType`

### 4.2 nullable_bitmap 布局

NULL 位图按字段描述顺序为每个可空字段分配一位，从最低位开始。1 表示 NULL，0 表示有值。

| 第一字节 | 位 7 | 位 6 | 位 5 | 位 4 | 位 3 | 位 2 | 位 1 | 位 0 |
|---|---|---|---|---|---|---|---|---|
| 可空字段序号 | 8 | 7 | 6 | 5 | 4 | 3 | 2 | 1 |

例如 `01` 的最低位置位，第一个可空字段为 NULL，记录中跳过该字段的值字节。

### 4.3 字段值编码方式汇总

| 类型 | 存储方式 | 示例 |
|------|----------|------|
| Int16 | 2 字节 LE | `0x2A 0x00` → 42 |
| Int32 | 4 字节 LE | `0x2A 0x00 0x00 0x00` → 42 |
| Float32 | 4 字节 IEEE 754 | |
| Float64 | 8 字节 IEEE 754 | |
| Int64 | 8 字节 LE | |
| String | varuint(len) + UTF-8 字节 | `0x05 "Hello"` |
| DateTime | 8 字节 double (OLE DATE) | 44205.5 → 2021-01-09 12:00:00 |
| Geometry | varuint(len) + 几何 blob | 见第 7 节 |
| 常规 32 位 ObjectId | 通常不存储 | 已验证的常见映射为 row slot + 1；稀疏 64 位映射不由本表描述 |

---

## 5. .gdbtablx 偏移索引

.gdbtablx 将 FID 映射到 .gdbtable 中的文件偏移，是实现按 FID 随机访问的关键。

### 5.1 文件结构

```mermaid
graph LR
    subgraph ".gdbtablx 文件"
        H["Header<br/>16 B (v3)<br/>16 B fixed prefix (v4, GDAL reference)"]
        O["Offset Entries<br/>N × (4/5/6) B"]
        T["Trailer<br/>16 B (v3)<br/>variable/partially reversed (v4)"]
    end

    H --> O
    O --> T
    O -.->|FID 0 → offset_0| R0["记录 0<br/>在 .gdbtable 中"]
    O -.->|FID 1 → offset_1| R1["记录 1"]
    O -.->|FID N → offset_N| RN["记录 N"]
```

GDAL OpenFileGDB 上游按 16 字节固定头读取 v4 `.gdbtablx`：版本号、64 位 1024 块数和偏移宽度；偏移表后包含逻辑行数、bitmap section 长度和可选位图区。fast-gdb 校验 dense 前缀，并识别 GDAL 已知固定 bitmap section 的标记和块数；未知布局拒绝映射，不当作空偏移表。

### 5.2 v3 Header（16 字节）

```mermaid
packet-beta
  0-31: "version=3 (uint32)"
  32-63: "n1024blocks (uint32)<br/>1024-要素块数"
  64-95: "logical row slots (uint32)"
  96-127: "entry_width (uint32)<br/>4/5/6"
```

### 5.3 偏移编码的三种宽度

[行索引解析器](../../src/fast_gdb/reader/format/gdb_tablx.cpp)按表头指定的宽度读取小端无符号偏移。宽度为 4、5、6 字节时，最大可表示偏移依次为 4 GiB、1 TiB、256 TiB 各减 1 字节。

### 5.4 删除与新增时的行为

假设三个连续行槽的偏移为 `608、0、720`。中间的零表示没有可读取的记录。第三个槽仍对应样本中的 FID 3，即使它是遍历时返回的第二条记录。不要用遍历计数代替 FID。

对稀疏表，先把逻辑块映射到物理块，再查块内偏移。遇到未知布局或截断文件，参见[失败与兼容性实验](../tutorial/labs/06-failures.md)。

## 6. .spx 空间索引 B+ 树

### 6.1 B+ 树整体结构

以三层 v1 树为例，文件由多个 4096 字节页面和 22 字节尾部组成。

```mermaid
graph TB
    subgraph "B+ 树根节点（depth=3）"
        RP["Root Page<br/>4096 B<br/>分支页面"]
    end

    subgraph "中间节点（depth=2）"
        IP1["Internal Page 1<br/>分支页面"]
        IP2["Internal Page 2<br/>分支页面"]
    end

    subgraph "叶子节点（depth=1）"
        LP1["Leaf Page 1<br/>FID 数组 + 值数组"]
        LP2["Leaf Page 2"]
        LP3["Leaf Page 3"]
        LP4["Leaf Page 4"]
    end

    subgraph "Trailer"
        TL["22 B<br/>value_size, depth,<br/>total_value_count"]
    end

    RP --> IP1
    RP --> IP2
    IP1 --> LP1
    IP1 --> LP2
    IP2 --> LP3
    IP2 --> LP4
    LP4 -.- TL
```

### 6.2 Trailer 与页面宽度

从文件尾识别版本，核对值宽、树深和条目数。v1 的尾部为 22 字节，页面为 4096 字节，ID 占 4 字节。v2 的页面为 65536 字节，ID 占 8 字节。页头、ID 数组和值数组的位置随版本变化。

### 6.3 分支页与叶子页

分支页用分隔键缩小要访问的子页范围。叶子页存储空间键和对应的要素 ID。同一条道路可能穿过多个格网，因此多个条目可能指向同一个 ID。

### 6.4 空间键与查询

[空间索引解析器](../../src/fast_gdb/reader/index/gdb_spatial_index.cpp)按下面的位序组合 64 位键，最低位编号为 0。

| 位 | 63–62 | 61–31 | 30–0 |
|---|---|---|---|
| 内容 | 格网层级 | 格网 X | 格网 Y |

将查询框换算为各层格网范围，按键范围查找叶子条目，合并并去重候选 ID。格网命中仍需核对记录范围。需要精确几何相交时，还要对几何做相交判断。

### 6.5 LRU 页面缓存

```mermaid
graph TB
    subgraph "LRU Cache（16 slot）"
        L0["depth=0<br/>4 slot（根节点）"]
        L1["depth=1<br/>4 slot"]
        L2["depth=2<br/>4 slot"]
        L3["depth=3<br/>4 slot"]
    end

    REQ["请求页面 (page_id, depth)"] --> HIT{"命中缓存？"}
    HIT -->|"是"| USE["直接使用<br/>更新 LRU 时间戳"]
    HIT -->|"否"| LOAD["mmap 读取页面<br/>驱逐最旧 entry"]
    LOAD --> STORE["存入缓存"]
    STORE --> USE
```

**实现细节**：递归遍历时先提取 child IDs 再递归，避免递归过程中 LRU 驱逐父页面。

**源代码**：LRU 缓存读页面 → [`src/fast_gdb/reader/index/gdb_spatial_index.cpp`](../../src/fast_gdb/reader/index/gdb_spatial_index.cpp) `GdbSpatialIndexParser::read_page()`

---

## 7. 坐标编码与几何解码

### 7.1 坐标编码/解码流程

```mermaid
flowchart LR
    subgraph "写入（编码）"
        R["真实坐标<br/>double"]
        C2I["coord_to_int()<br/>round((real - origin) × scale)"]
        I["整数坐标<br/>int64"]
    end

    subgraph "读取（解码）"
        I2["整数坐标<br/>int64"]
        D2R["decode_coord()<br/>cumulative / scale + origin"]
        R2["真实坐标<br/>double"]
    end

    R --> C2I --> I
    I2 --> D2R --> R2
```

**历史实现**：Writer 编码路径已经退出当前产品；相关背景保留在
[Writer 历史归档](../archive/writer/README.md)。

**源代码**：解码 → [`src/fast_gdb/reader/geometry/gdb_geometry.cpp`](../../src/fast_gdb/reader/geometry/gdb_geometry.cpp) `GdbGeomDecoder::decode_coord()`

### 7.2 三种不同的坐标解码方式

```mermaid
flowchart TD
    subgraph "Point"
        P["raw_x, raw_y (varuint)"]
        P1["real = (raw - 1) / scale + origin<br/>（raw=0 表示 空点）"]
    end

    subgraph "Array (Polyline/Polygon/MultiPoint)"
        A["delta_x[], delta_y[] (svarint)"]
        A1["cumulative += delta<br/>real = cumulative / scale + origin"]
    end

    subgraph "Bbox（多点、线或面记录中）"
        B["xmin, ymin, dx, dy"]
        B1["real = raw / scale + origin<br/>（无 -1 偏移）"]
    end

    P --> P1
    A --> A1
    B --> B1
```

**关键区别**：

- **Point**：`(raw - 1) / scale + origin`，因为 raw=0 保留给 空点
- **Array**：累积 delta 编码，`cumulative / scale + origin`，无偏移
- **Bbox**：最小坐标除以比例尺再加原点。最大坐标由最小坐标加上缩放后的跨度得到。

### 7.3 几何类型码

```mermaid
graph LR
    subgraph "基本类型"
        P1["Point=1"]
        P3["Polyline=3"]
        P5["Polygon=5"]
        P8["MultiPoint=8"]
        P31["MultiPatch=31"]
    end

    subgraph "带 Z/M 变体"
        P9["PointZ=9"]
        P10["PolylineZ=10"]
        P11["PointZM=11"]
        P13["PolylineZM=13"]
        P15["PolygonZM=15"]
    end

    subgraph "General 类型 (50-54)"
        G["GeneralPolyline=50<br/>GeneralPolygon=51<br/>GeneralPoint=52<br/>GeneralMultiPoint=53<br/>GeneralMultiPatch=54"]
    end
```

**General 类型**：Z/M 标志从 geom_type 高 32 位获取（bit31=has_z, bit30=has_m），而非 base_type。

### 7.4 几何解码流程

```mermaid
flowchart TD
    START(["decode(blob)"]) --> GT["读 varuint geom_type"]
    GT --> SWITCH{"基本类型？"}

    SWITCH -->|"Point"| PT["读 x_raw, y_raw<br/>[+ z_raw] [+ m_raw]<br/>→ POINT WKT"]
    SWITCH -->|"MultiPoint"| MP["读 nPoints + BBox<br/>+ XY delta 数组<br/>[+ Z] [+ M]<br/>→ MULTIPOINT WKT"]
    SWITCH -->|"Polyline"| PL["读 nPoints + nParts<br/>+ BBox + part_sizes<br/>+ XY delta 数组<br/>[+ Z] [+ M]<br/>→ MULTILINESTRING WKT"]
    SWITCH -->|"Polygon"| PG["同 Polyline<br/>但环自动闭合<br/>→ MULTIPOLYGON WKT"]
    SWITCH -->|"MultiPatch"| MPCH["读部件类型与坐标<br/>已知结构归一为 TIN/MultiPolygon<br/>未知结构不输出 WKT"]

    PT --> DONE["返回 GdbGeometry<br/>{wkt, type, has_z, has_m}"]
    MP --> DONE
    PL --> DONE
    PG --> DONE
    MPCH --> DONE
```

**源代码**：主解码入口 → [`src/fast_gdb/reader/geometry/gdb_geometry.cpp`](../../src/fast_gdb/reader/geometry/gdb_geometry.cpp) `GdbGeomDecoder::decode()`

### 7.5 轻量 Bbox Peek

不解码全部坐标，只读几何 blob 头部中的 bbox，用于快速空间过滤：

```mermaid
flowchart LR
    subgraph "peek_bbox()"
        GT2["读 geom_type varuint"]
        HEAD["读 nPoints, nParts, BBox varuints"]
        COORDS["跳过坐标数据<br/>（不解码）"]
        RET["返回 GdbBbox<br/>{xmin, ymin, xmax, ymax}"]
    end

    GT2 --> HEAD --> COORDS --> RET
    COORDS -.->|"O(1) varint 操作<br/>不读取全部坐标"| NOTE
```

**源代码**：peek_bbox → [`src/fast_gdb/reader/geometry/gdb_geometry.cpp`](../../src/fast_gdb/reader/geometry/gdb_geometry.cpp) `GdbGeomDecoder::peek_bbox()`

---

## 8. 完整查询链路

先通过统一入口打开数据集并选择图层。下图展示应用侧的两个入口，后端选择和回退条件见[架构说明](../architecture.md)。

```mermaid
flowchart LR
    D[Dataset] --> L[Layer]
    L --> F[read_by_fid] --> R[Feature]
    L --> C[open_cursor] --> N[逐条读取] --> R
```

| 已知条件 | 原生 Reader 怎样找记录 |
|---|---|
| 单个 FID | 由行槽查偏移，读取目标记录 |
| 属性条件 | 可用时通过 `.atx` 缩小候选集，再核对字段值 |
| 空间范围 | 可用时通过 `.spx` 找候选，再核对记录包围盒 |
| 范围和属性 | 由[查询计划](09_Reader查询流程与WKB输出.md#2-spatialwhere)决定先检查哪些条件 |

做一次 [C++ 查询实验](../tutorial/labs/02-query.md)，然后跟着[源码导读](source-guide/README.md)从[后端路由](../../src/fast_gdb/unified/unified_backend.cpp)追到[原生查询引擎](../../src/fast_gdb/reader/query/query_engine.cpp)。

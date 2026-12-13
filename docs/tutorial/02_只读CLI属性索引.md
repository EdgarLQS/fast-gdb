# 只读 CLI 属性索引

在[道路导出练习](04_实战查询与导出.md#4-换成道路和地块)中，4 条开放道路的 FID 是 1、2、5、6。这里从磁盘索引找出相同的记录，再解释为何 CLI 查询会显示 0、1、4、5。可以单独完成本页，不需要先编译 C++ 示例或安装 GDAL。

## 构建并定位工具

从仓库根目录在同一 Bash 终端运行以下各节。首页的 `build-local` 关闭了工具构建，下面只构建 CLI 目标及其依赖。

```bash
cmake -S . -B build-cli -DCMAKE_BUILD_TYPE=Release \
  -DFAST_GDB_WITH_GDAL=OFF -DFAST_GDB_BUILD_TOOLS=ON -DBUILD_TESTING=OFF
cmake --build build-cli --config Release --target explorgdb_cli --parallel
cli=./build-cli/bin/explorgdb_cli
gdb=test_data/gdb/acceptance_metadata.gdb
"$cli" explore "$gdb"
```

检查输出中是否有 `GDB Directory` 和 `File inventory`。使用 Visual Studio 生成器时，程序通常位于 `build-cli\bin\Release\explorgdb_cli.exe`。在 PowerShell 中用 `& $cli` 调用程序。

## GDB 内的索引

### 1. 由表名找文件

```bash
"$cli" dump-atx "$gdb/a00000001.TablesByName.atx" string
```

找到 `FID=13  value="roads"` 和 `FID=18  value="root_points"`。这里手动指定 `string`，因为样本系统目录的名称索引无法直接从普通字段自动绑定。表编号转换为十六进制后，左侧补零到 8 位，加上前缀 `a`。

| 逻辑表 | 目录 ObjectID（十进制） | 文件前缀 | 本次用途 |
|---|---:|---|---|
| roads | 13 | a0000000d | 找到开放道路 |
| root_points | 18 | a00000012 | 将第一行定位到文件偏移 608 |

表编号仅适用于这个样本。换库后从目录重新查找。完整推导见[对象与系统目录](../gdb/tutorial/README.md#1-对象与系统目录)。

### 2. 查索引名和列名

```bash
base="$gdb/a0000000d"
"$cli" dump-indexes "$base.gdbindexes"
"$cli" dump-atx "$base.idx_road_id.atx"
```

第一条输出包含 `name=idx_status col=status` 和 `name=idx_road_id col=road_id`。第二条显示 `type=INT32`、`total_entries=6`。对于这些直接字段索引，CLI 能从索引定义和表结构确定类型。键宽同为 4 字节时也可能分别代表整数和浮点数，不能据此猜类型。

### 3. 从索引候选回到记录

```bash
"$cli" query-atx "$base.idx_status.atx" '=' OPEN
"$cli" query "$gdb" 13 attr idx_status '=' OPEN
```

第一条查物理键，应显示 `Matched FIDs: 4`，随后列出 0、1、4、5。第二条用**十进制表编号和精确索引名**查表，复核字段原值。第一条匹配记录的输出节选如下。

```text
FID 0 (blob_len=137):
  OBJECTID: 1
  Shape: ""
  Shape_Length: 0.203961
  road_id: 1
  name: "Chang'an Avenue"
  status: "OPEN"
```

对照 CSV 时按 `OBJECTID` 核对。这里的 `Shape: ""` 是字段输出的占位符，不能据此判断几何为空。查看几何要通过 [Unified 要素接口](01_组件库设计与使用.md#1-使用-unified-读取要素)读取几何状态。

| 输出位置 | 第一条道路如何显示 | 含义 |
|---|---|---|
| `dump-atx` 的 FID | 1 | 索引中保存的 ObjectID |
| `query-atx`、`query`、`dump-records` 的 FID | 0 | 从 0 开始的行槽 |
| `query` 内的 OBJECTID、Unified 的 FID | 1 | 应用看到的记录标识 |

**自测。** 过滤 `road_id = 3` 应命中哪个槽？先想答案，再运行两条命令。

```bash
"$cli" query-atx "$base.idx_road_id.atx" '=' 3
"$cli" query "$gdb" 13 attr idx_road_id '=' 3
```

<details>
<summary>查看答案和核对方法</summary>

索引中的 ObjectID 为 3，对应槽 2，记录名为 Park Trail A，状态为 CLOSED，因此不会出现在开放道路清单中。这里 road_id 和 ObjectID 恰好同值，应以查出的 ObjectID 做换算。删除槽会造成编号缺口。

</details>

### 4. 把首页的点追到磁盘

```bash
"$cli" dump-tablx "$gdb/a00000012.gdbtablx"
"$cli" dump-records "$gdb/a00000012.gdbtable"
```

在第一份输出里找 `FID 0 -> offset 608` 和 `FID 1 -> offset 658`。第二份里首条记录是 `Tiananmen`，`blob_len=46`。从 608 开始，加上 4 字节长度头和 46 字节内容，刚好到 658。这里只是相邻记录的核对方法，遇到空洞或改写时应以偏移表为准。下一步可跟着[字段与记录](../gdb/tutorial/README.md#3-字段与记录)手工解码。

### 5. 区分空结果与失败

```bash
"$cli" query-atx "$base.idx_road_id.atx" '=' 999
echo "exit=$?"
if "$cli" query-atx "$base.idx_road_id.atx" '=' abc; then
  echo "unexpected success"
else
  echo "exit=$?"
fi
```

第一条查不到记录，匹配数为 0，退出码也是 0。第二条故意给整数索引传入非法文本，退出码为 2。脚本应先检查退出码，再处理结果。

## 独立 ATX 与显式类型

以下为自备文件的参数模板，路径需要替换。缺少源 schema、v9 元数据未支持或函数索引无法绑定直接字段时，自动类型解析会失败。如果已知物理键类型，可以用最后一个参数指定。

```sh
"$cli" dump-atx /data/value.atx int64
"$cli" query-atx /data/value.atx '=' 9007199254740993 int64
"$cli" query-atx /data/id.atx '=' '{12345678-9ABC-DEF0-1234-567890ABCDEF}' uuid
```

类型名为 `int16/int32/int64/float32/float64/string/uuid/globalid/datetime/date/time`。`uuid` 对应 UUID_1，`globalid` 对应 UUID_2。若源 schema 可读，显式类型必须与其一致。手工提供类型不等于已支持 v9 元数据发现。

显式类型还必须匹配物理键宽度和标志；不兼容的宽度或不支持的类型会失败，不会改按其他数值类型解释。C++ 未指定类型的构造入口保留历史兼容解码，不能代替源 schema 绑定。见[校验与回归记录](../plan/evidence/2026-11-08-atx-key-layout.md)。

INT64 使用范围内的整数文本，不经过 double。日期/时间类型的此处查询值为物理日数 double；它不是 SQL typed 日期字面量查询。GUID 接受标准连字符形式，可带花括号，字母大小写等价。

## 字符串的两种查询语义

`query-atx` 查询固定宽度的物理键，按 UTF-16 单元比较。键可能被填充或截断，
多个原值可能共用一个键；dump 也仅显示索引键视图。需要完整字段匹配时使用
`query <gdb_path> <table_id> attr ...`，它会复核实际字符串值。

带表上下文的 `query ... attr` 对字符串、数值、GUID 和日期首次核对索引与原值、FID 唯一性及非 NULL 完整性，再缓存叶页范围；同一目录快照的后续查询按范围选页。独立 `query-atx` 仍扫描物理键。CLI 每次启动会建立新快照，因此独立进程不会共享该验证缓存。超预算或索引不完整时回退字段扫描；外部写入关闭后需要刷新或完整重开。
[目录验证、规模证据与剩余门禁](../plan/evidence/2026-11-08-attribute-integrity.md) 记录了具体边界。

绑定 Int64 字段时 `query ... attr` 使用精确整数入口，可查询 `9007199254740993` 等超出 double 精确范围的值。C++ 对应 `QueryEngine::query_attribute_int64(index_name, value, op)`，仅接受 Int64 字段；普通数值入口仍要求有限 double。

同一快照已有验证目录时，大表的宽范围数值条件可能主动选择完整字段扫描，并报告 `nonselective` 原因。这是执行计划选择，不表示索引损坏；CLI 独立进程的首次冷查询不保证受益。见[选择性策略与实测](../plan/evidence/2026-11-08-adaptive-attribute-scan.md)。

## 输出和错误

`dump-atx` 的 FID 是索引存储的 1-based ObjectID；`query-atx` 和 `query` 的 FID 是 Reader 使用的 0-based row slot。INT64 dump 以十进制整数完整输出，FLOAT64 dump 使用 17 位有效数字；FLOAT32/FLOAT64/日期索引的 `0x60` 标志按数值解码。

本页的 `dump-atx/query-atx/query` 命令成功返回 0，参数数量错误返回 1，类型无法确定、类型冲突、非法操作符/数值/UUID、越界整数和索引读取失败返回 2，并向 stderr 输出原因。不将错误输入当作成功的空结果。

Linux/macOS 原始证据和回归范围见 [CLI 验证记录](../plan/evidence/2026-11-07-cli-typed-atx.md)。Windows 路径、旧版本元数据及未覆盖的完整格式仍按总计划验收。

空间命令 `query-spx` 和 `query ... spatial` 同样在解析、遍历或网格校验失败时返回 2，并且不把失败打印为零匹配。它们保留手工网格下的候选查询语义，不能作为完整几何匹配或 SPX 完整性证明。正数且相同的 XY 网格才接受，见[状态贯通与待修复网格问题](../plan/evidence/2026-11-08-spx-cli-status.md)。

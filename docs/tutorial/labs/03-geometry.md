# 03 线、面、多部件与曲线

两个闭合环能否直接当作两个面？同一条圆弧，为什么有时没有标准 WKB，有时又能读出很多顶点？这一节用三份几何结构已知的小样本回答。

## 用 GDAL 生成独立样本

先完成[可选的 GDAL 环境](README.md#可选的-gdal-环境)。[fixtures.py](../../../examples/reader_lab/labs/fixtures.py) 把 WKT 和编号写成 CSV，再调用 `ogr2ogr` 创建新库。fast-gdb 只负责读取。下列目录第一次运行前必须不存在。

```bash
python3 examples/reader_lab/labs/fixtures.py shapes build-lab/shapes
for name in lines areas arcs; do
  ./build-ogr-lab/ogr_lab "build-lab/shapes/$name.gdb" "$name"
done
```

[ogr.cpp](../../../examples/reader_lab/labs/ogr.cpp) 的 `shapes` 通过 FastOnly 读取首条要素，`parse` 把带长度的 WKB 交给 OGR 解码，`describe` 按部件层级递归打印。子几何由父对象持有，遍历期间保留父对象，不单独释放子对象。

## 断开的线

原始数据含两段线，第一段从 (0, 0) 到 (1, 1)，第二段从 (3, 1) 开始，中间没有连接。可以看到两条独立的线。

```text
MULTILINESTRING
  LINESTRING vertices=2
  LINESTRING vertices=3
```

两段一共有 5 个顶点，但只有 (2 − 1) + (3 − 1) = 3 条线段。把坐标直接拼成一条折线会多出一条不存在的连接。

## 带孔的面和独立的面

```text
MULTIPOLYGON
  POLYGON
    LINEARRING vertices=5
    LINEARRING vertices=5
  POLYGON
    LINEARRING vertices=5
```

在已解码的 OGR Polygon 里，第一个环是外环，后续环是孔。第一个面是边长 6 的正方形，挖去边长 1 的孔。第二个面独立，边长 1。平面坐标下的面积练习结果是 36 − 1 + 1 = 36 平方坐标单位。样本声明了地理坐标系，不能把这个数字当作平方米。

矩形只有四个不同角点。环的最后一个顶点重复起点，所以显示 5。想核对坐标可直接读原库。

```bash
ogrinfo -ro -al build-lab/shapes/areas.gdb areas
```

## 保留圆弧还是输出折线

样本圆弧经过 (0, 0)、(1, 1)、(2, 0)。用下面的命令确认源数据仍含 `CIRCULARSTRING`。如果只看到普通折线，先核对 GDAL 版本和生成步骤。

```bash
ogrinfo -ro -al build-lab/shapes/arcs.gdb arcs
```

在标准 WKB 构建中，本次输出节选如下。

```text
preserved source bytes=70 diagnostic=curve backend is configured to reject native curves
fid=1 source_curve=1 linearized=1 bytes=322
MULTILINESTRING
  LINESTRING vertices=19
```

- `PreserveSource` 下，样本报告 `Unsupported` 并保留 70 字节原始 Shape 载荷。原始载荷不能交给 WKB 解码器。也不能根据 WKB 为空就当作 NULL。
- `Linearize` 下，示例限制角步长 10°、弦误差 0.005 个坐标单位、每条曲线最多 128 段。半圆在这次运行中得到 18 段、19 个顶点。输出 WKB 变为 322 字节。保留 `source_was_curve` 和 `linearized` 可追踪近似来源。

**练习**　把 `max_angle_step_degrees` 改成 5，重新编译并只运行 arcs。比较顶点数与字节数，同时保持其余参数不动。更严格的误差、段数上限和版本都可能影响结果。不要用某个固定字节数判断所有曲线是否正确。

[上一节](02-query.md) · [下一节 · 百万点实验](04-million.md)

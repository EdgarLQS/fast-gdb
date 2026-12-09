// src/fast_gdb/reader/geometry/geometry_model.h
// 几何数据模型 — 定义解码后的拓扑、输出状态和 WKB-first 值对象。

#ifndef EXPLORGDB_GEOMETRY_MODEL_H
#define EXPLORGDB_GEOMETRY_MODEL_H

#include "reader_exports.h"
#include <cstddef>
#include <cstdint>
#include <array>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace explorgdb {

/** Reader 几何模型支持的 ISO 基础类型。 */
enum class GeometryKind : uint32_t {
    Unknown = 0,
    Point = 1,
    LineString = 2,
    Polygon = 3,
    MultiPoint = 4,
    MultiLineString = 5,
    MultiPolygon = 6,
    GeometryCollection = 7,
    PolyhedralSurface = 15,
    TIN = 16,
    Triangle = 17
};

/** 实际完成几何解码或曲线处理的后端。 */
enum class GeometryBackend : uint8_t {
    FastGdb = 0,
    BuiltinCurve = 1,
    Gdal = 2,
    Reject = 3
};

/** 是否保留了无法由标准几何输出表达的源几何载荷。 */
enum class GeometrySourcePayloadState : uint8_t {
    NotPresent = 0,
    Preserved,
    LimitExceeded
};

/** 几何读取的稳定状态；调用方不得用 WKB/WKT 是否为空替代该状态。 */
enum class GeometryStatus : uint8_t {
    Valid = 0,
    Empty,
    Null,
    InvalidEncoding,
    UnsupportedType,
    UnsupportedCurve,
    InvalidTopology,
    DegenerateRing,
    SelfIntersection,
    TouchingRings,
    DuplicateRing,
    NumericOverflow,
    NotRequested
};

/** 单个环在拓扑归一化阶段的校验结果。 */
enum class RingStatus : uint8_t {
    Valid = 0,
    TooFewVertices,
    ZeroArea,
    SelfIntersecting,
    SelfTouching,
    Duplicate
};

/** Polygon/MultiPolygon 整体拓扑构造结果。 */
enum class TopologyStatus : uint8_t {
    Valid = 0,
    Empty,
    DegenerateRing,
    SelfIntersection,
    TouchingRings,
    DuplicateRing,
    ParentCycle
};

/** FileGDB 整数网格到实际坐标的线性变换。 */
struct CoordinateTransform {
    double x_origin = 0.0;
    double y_origin = 0.0;
    double xy_scale = 1.0;
    double z_origin = 0.0;
    double z_scale = 1.0;
    double m_origin = 0.0;
    double m_scale = 1.0;

    /** 将整数网格 X 坐标转换为实际坐标。
     * @param value 整数网格坐标。
     * @return 解码后的 X 坐标。
     */
    double decode_x(int64_t value) const {
        return xy_scale == 0.0
            ? x_origin
            : static_cast<double>(value) / xy_scale + x_origin;
    }

    /** 将整数网格 Y 坐标转换为实际坐标。
     * @param value 整数网格坐标。
     * @return 解码后的 Y 坐标。
     */
    double decode_y(int64_t value) const {
        return xy_scale == 0.0
            ? y_origin
            : static_cast<double>(value) / xy_scale + y_origin;
    }
};

/** 解码阶段使用的整数 XY 与可选 Z/M 坐标。 */
struct GridPoint {
    int64_t x = 0;
    int64_t y = 0;
    double z = 0.0;
    double m = 0.0;
};

/** ArcGIS MultiPatch part type stored in the FileGDB geometry payload. */
enum class MultiPatchPartType : uint8_t {
    TriangleStrip = 0,
    TriangleFan = 1,
    OuterRing = 2,
    InnerRing = 3,
    FirstRing = 4,
    Ring = 5,
    Triangles = 6,
    Unknown = 255
};

/** Ring grouping convention retained from the source part sequence. */
enum class MultiPatchRingEncoding : uint8_t {
    OuterAndInner = 0,
    FirstAndFollowing = 1
};

/** Decoded real-world MultiPatch vertex coordinates. */
struct MultiPatchVertex {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    double m = 0.0;
    int64_t grid_x = 0;
    int64_t grid_y = 0;
};

/** One typed patch over a contiguous range of MultiPatchModel::vertices. */
struct MultiPatchPart {
    MultiPatchPartType type = MultiPatchPartType::Unknown;
    uint64_t raw_type = 0;
    size_t vertex_offset = 0;
    size_t vertex_count = 0;
    size_t triangle_count = 0;

    /** Return one triangle as absolute indices into MultiPatchModel::vertices. */
    bool triangle_vertices(size_t triangle_index,
                           std::array<size_t, 3>& indices) const;
};

/** Consecutive ring parts belonging to one source polygon group. */
struct MultiPatchRingGroup {
    MultiPatchRingEncoding encoding =
        MultiPatchRingEncoding::OuterAndInner;
    std::vector<size_t> part_indices;
};

/** Structured read-only representation of a FileGDB MultiPatch payload. */
struct MultiPatchModel {
    bool present = false;
    bool structure_complete = false;
    uint64_t format_marker = 0;
    std::array<uint64_t, 4> bbox_header{};
    std::vector<MultiPatchVertex> vertices;
    std::vector<MultiPatchPart> parts;
    std::vector<MultiPatchRingGroup> ring_groups;
    size_t opaque_tail_bytes = 0;
};

/** 判断两个网格点的 XY 坐标是否相同。
 * @param lhs 第一个网格点。
 * @param rhs 第二个网格点。
 * @return XY 相同时返回 true。
 */
inline bool same_xy(const GridPoint& lhs, const GridPoint& rhs) {
    return lhs.x == rhs.x && lhs.y == rhs.y;
}

/** 整数网格包围盒；initialized 区分有效零范围与未赋值状态。 */
struct GridBbox {
    int64_t xmin = 0;
    int64_t ymin = 0;
    int64_t xmax = 0;
    int64_t ymax = 0;
    bool initialized = false;

    /** 将一个网格点并入包围盒。
     * @param point 待并入的网格点。
     * @return 无返回值；未初始化包围盒会以该点初始化。
     */
    void expand(const GridPoint& point) {
        if (!initialized) {
            xmin = xmax = point.x;
            ymin = ymax = point.y;
            initialized = true;
            return;
        }
        if (point.x < xmin) xmin = point.x;
        if (point.x > xmax) xmax = point.x;
        if (point.y < ymin) ymin = point.y;
        if (point.y > ymax) ymax = point.y;
    }

    /** 判断当前包围盒是否完全包含另一个包围盒。
     * @param other 待判断的包围盒。
     * @return 完全包含且两者有效时返回 true。
     */
    bool contains(const GridBbox& other) const {
        return initialized && other.initialized &&
               xmin <= other.xmin && ymin <= other.ymin &&
               xmax >= other.xmax && ymax >= other.ymax;
    }

    /** 判断两个包围盒是否不相交。
     * @param other 待判断的包围盒。
     * @return 不相交或任一包围盒未初始化时返回 true。
     */
    bool disjoint(const GridBbox& other) const {
        return !initialized || !other.initialized ||
               xmax < other.xmin || other.xmax < xmin ||
               ymax < other.ymin || other.ymax < ymin;
    }
};

using PointSequence = std::vector<GridPoint>;

/** 源几何在解码实数坐标下的保守包围盒；仅用于索引预筛证明。 */
struct GeometryBounds {
    double xmin = 0.0;
    double ymin = 0.0;
    double xmax = 0.0;
    double ymax = 0.0;
};

/** 归一化后的开放环；写出 WKB/WKT 时再补首点闭合。 */
struct RingModel {
    PointSequence points;
    GridBbox bbox;
    long double signed_area2 = 0.0L;
    int parent = -1;
    int depth = 0;
    RingStatus status = RingStatus::Valid;
};

/** 一个 Polygon 对共享环数组的外环与内环索引。 */
struct PolygonModel {
    size_t exterior_ring = 0;
    std::vector<size_t> interior_rings;
};

/** Polygon/MultiPolygon 共用的拓扑结果。 */
struct MultiPolygonModel {
    std::vector<RingModel> rings;
    std::vector<PolygonModel> polygons;
};

/**
 * Reader 内部的规范几何模型。
 *
 * 解码器、拓扑校验器和 WKB/WKT writer 通过该结构共享当前几何语义；
 * 对外稳定输出由 GeometryValue 承载。
 */
struct GeometryModel {
    GeometryKind kind = GeometryKind::Unknown;
    CoordinateTransform transform;
    int32_t srid = 0;

    bool has_z = false;
    bool has_m = false;
    bool source_was_curve = false;
    bool linearized = false;
    // 原始曲线载荷的保守实数包围盒；缺失时必须回退，不能用线性化采样代替。
    std::optional<GeometryBounds> conservative_source_bounds;
    double linearization_max_chord_error = 0.0;
    double linearization_max_angle_step_degrees = 0.0;
    size_t linearization_max_segments_per_curve = 0;

    GeometryBackend backend = GeometryBackend::FastGdb;
    GeometryStatus status = GeometryStatus::Valid;
    std::string diagnostic;

    GridPoint point;
    std::vector<GridPoint> points;       // MultiPoint
    std::vector<PointSequence> lines;    // LineString/MultiLineString
    MultiPolygonModel multipolygon;
    std::shared_ptr<const MultiPatchModel> multipatch;

    /** 判断几何模型是否为空。
     * @return 状态为空或没有有效几何成员时返回 true。
     */
    bool is_empty() const {
        if (status == GeometryStatus::Empty) return true;
        switch (kind) {
            case GeometryKind::Point:
                return false;
            case GeometryKind::MultiPoint:
                return points.empty();
            case GeometryKind::LineString:
            case GeometryKind::MultiLineString:
                return lines.empty();
            case GeometryKind::Polygon:
            case GeometryKind::MultiPolygon:
                return multipolygon.polygons.empty();
            case GeometryKind::Unknown:
                return !multipatch ||
                       (multipatch->structure_complete &&
                        multipatch->vertices.empty());
            default:
                return true;
        }
    }

    /** 判断几何模型状态是否可供调用方消费。
     * @return Valid、Empty 或 Null 状态时返回 true。
     */
    bool valid() const {
        return status == GeometryStatus::Valid ||
               status == GeometryStatus::Empty ||
               status == GeometryStatus::Null;
    }
};

/**
 * WKB-first 的公开几何值。
 *
 * wkb 是默认且唯一的已物化几何文本/二进制输出；status 独立表达 NULL、
 * Empty、Unsupported 与损坏状态。需要调试或展示文本时显式调用 to_wkt()。
 */
struct GeometryValue {
    std::vector<uint8_t> wkb;  ///< ISO WKB 字节流；失败或未读取时可为空。
    std::vector<uint8_t> source_payload; ///< FileGDB 原始 geometry blob。
    std::shared_ptr<const MultiPatchModel> multipatch;
    ///< 结构化 MultiPatch；非空时有效，跨 Unified 映射共享只读数据。
    GeometrySourcePayloadState source_payload_state =
        GeometrySourcePayloadState::NotPresent;
    int32_t srid = 0;          ///< 空间参考 ID。
    uint32_t geometry_type = 0;///< ISO WKB 类型码（含 Z/M 偏移）。

    bool has_z = false;
    bool has_m = false;
    bool source_was_curve = false;
    bool linearized = false;
    double linearization_max_chord_error = 0.0;
    double linearization_max_angle_step_degrees = 0.0;
    size_t linearization_max_segments_per_curve = 0;

    GeometryBackend backend = GeometryBackend::FastGdb;
    GeometryStatus status = GeometryStatus::Valid;
    std::string diagnostic;

    /** 判断几何值状态是否可供调用方消费。
     * @return Valid、Empty 或 Null 状态时返回 true。
     */
    bool valid() const {
        return status == GeometryStatus::Valid ||
               status == GeometryStatus::Empty ||
               status == GeometryStatus::Null;
    }

    /**
     * 从当前 ISO WKB 按需生成 WKT。
     *
     * 转换不重新读取 FileGDB，也不缓存结果；字节序、类型、嵌套类型、
     * 计数或长度非法时 fail closed。
     *
     * @return 合法 WKT（包括 `... EMPTY`），失败时返回 std::nullopt。
     */
    FAST_GDB_READER_API std::optional<std::string> to_wkt() const;
};

} // namespace explorgdb

#endif // EXPLORGDB_GEOMETRY_MODEL_H

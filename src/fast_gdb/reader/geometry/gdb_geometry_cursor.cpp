// 文件说明：fast-gdb 源码实现。
// 实现职责：GDB 几何 blob 的坐标/部件/曲线描述符读取助手（拆分自 gdb_geometry_model.cpp）。

// 文件说明：fast-gdb 源码实现。
// 实现职责：承载对应模块的内部逻辑，具体接口和边界以头文件及项目文档为准。

#include "gdb_geometry.h"
#include "polygon_topology.h"
#include "spatial_predicate.h"
#include "wkb_writer.h"
#include "explorgdb_constants.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

#include "gdb_geometry_internal.h"

namespace explorgdb {
namespace geometry_detail {


bool geometry_detail::type_has_z(uint8_t base_type, uint64_t geom_type,
                bool layer_has_z) {
    if (base_type >= 50)
        return (geom_type & kGeneralZFlag) != 0;
    return layer_has_z || base_type == 9 || base_type == 10 ||
           base_type == 11 || base_type == 13 || base_type == 15 ||
           base_type == 18 || base_type == 19 || base_type == 20 ||
           base_type == 31 || base_type == 32;
}

bool geometry_detail::type_has_m(uint8_t base_type, uint64_t geom_type,
                bool layer_has_m) {
    if (base_type >= 50)
        return (geom_type & kGeneralMFlag) != 0;
    return layer_has_m || base_type == 11 || base_type == 13 ||
           base_type == 15 || base_type == 18 || base_type == 21 ||
           base_type == 23 || base_type == 25 || base_type == 28 ||
           base_type == 31;
}

bool geometry_detail::curve_header(uint8_t base_type, uint64_t geom_type) {
    return (base_type == 50 || base_type == 51) &&
           (geom_type & kGeneralCurveFlag) != 0;
}

GeometryStatus geometry_detail::topology_geometry_status(TopologyStatus status) {
    switch (status) {
        case TopologyStatus::Valid: return GeometryStatus::Valid;
        case TopologyStatus::Empty: return GeometryStatus::Empty;
        case TopologyStatus::DegenerateRing:
            return GeometryStatus::DegenerateRing;
        case TopologyStatus::SelfIntersection:
            return GeometryStatus::SelfIntersection;
        case TopologyStatus::TouchingRings:
            return GeometryStatus::TouchingRings;
        case TopologyStatus::DuplicateRing:
            return GeometryStatus::DuplicateRing;
        case TopologyStatus::ParentCycle:
            return GeometryStatus::InvalidTopology;
    }
    return GeometryStatus::InvalidTopology;
}

bool geometry_detail::add_checked(int64_t& value, int64_t delta) {
    if ((delta > 0 && value >
         std::numeric_limits<int64_t>::max() - delta) ||
        (delta < 0 && value <
         std::numeric_limits<int64_t>::min() - delta))
        return false;
    value += delta;
    return true;
}

bool geometry_detail::read_bbox(geometry_detail::Cursor& cursor) {
    uint64_t ignored = 0;
    return cursor.read_varuint(ignored) &&
           cursor.read_varuint(ignored) &&
           cursor.read_varuint(ignored) &&
           cursor.read_varuint(ignored);
}

bool geometry_detail::read_part_sizes(geometry_detail::Cursor& cursor, uint64_t point_count,
                     uint64_t part_count,
                     std::vector<size_t>& part_sizes) {
    if (part_count == 0 || part_count > point_count ||
        point_count > std::numeric_limits<uint32_t>::max() ||
        part_count > cursor.remaining() + 1)
        return false;

    part_sizes.assign(static_cast<size_t>(part_count), 0);
    uint64_t assigned = 0;
    for (uint64_t index = 0; index + 1 < part_count; ++index) {
        uint64_t part_size = 0;
        if (!cursor.read_varuint(part_size) || part_size == 0 ||
            part_size > point_count - assigned)
            return false;
        part_sizes[static_cast<size_t>(index)] =
            static_cast<size_t>(part_size);
        assigned += part_size;
    }
    const uint64_t final_size = point_count - assigned;
    if (final_size == 0) return false;
    part_sizes.back() = static_cast<size_t>(final_size);
    return true;
}

bool geometry_detail::read_xy(geometry_detail::Cursor& cursor, size_t count,
             std::vector<GridPoint>& points) {
    if (count > cursor.remaining() / 2) return false;
    points.assign(count, {});
    int64_t x = 0;
    int64_t y = 0;
    for (size_t index = 0; index < count; ++index) {
        int64_t dx = 0;
        int64_t dy = 0;
        if (!cursor.read_varint(dx) || !cursor.read_varint(dy) ||
            !geometry_detail::add_checked(x, dx) || !geometry_detail::add_checked(y, dy))
            return false;
        points[index].x = x;
        points[index].y = y;
    }
    return true;
}

bool geometry_detail::read_z_ordinates(geometry_detail::Cursor& cursor,
                      std::vector<GridPoint>& points,
                      bool has_z,
                      double z_origin, double z_scale) {
    if (!has_z) return true;
    int64_t value = 0;
    for (auto& point : points) {
        int64_t delta = 0;
        if (!cursor.read_varint(delta) ||
            !geometry_detail::add_checked(value, delta))
            return false;
        point.z = z_scale == 0.0
            ? z_origin
            : static_cast<double>(value) / z_scale + z_origin;
    }
    return true;
}

bool geometry_detail::read_m_ordinates(geometry_detail::Cursor& cursor,
                      std::vector<GridPoint>& points,
                      bool has_m,
                      double m_origin, double m_scale) {
    if (!has_m) return true;
    int64_t value = 0;
    for (size_t index = 0; index < points.size(); ++index) {
        int64_t encoded = 0;
        if (!cursor.read_varint(encoded)) return false;
        if (index == 0) value = encoded;
        else if (!geometry_detail::add_checked(value, encoded)) return false;
        points[index].m = m_scale == 0.0
            ? m_origin
            : static_cast<double>(value) / m_scale + m_origin;
    }
    return true;
}

bool geometry_detail::read_ordinates(geometry_detail::Cursor& cursor,
                    std::vector<GridPoint>& points,
                    bool has_z, bool has_m,
                    double z_origin, double z_scale,
                    double m_origin, double m_scale) {
    return geometry_detail::read_z_ordinates(cursor, points, has_z,
                            z_origin, z_scale) &&
           geometry_detail::read_m_ordinates(cursor, points, has_m,
                            m_origin, m_scale);
}

bool geometry_detail::read_curve_descriptors(
    geometry_detail::Cursor& cursor, uint64_t count, uint64_t point_count,
    std::vector<CurveDescriptor>& curves) {
    if (point_count < 2 || count > cursor.remaining() / 2 ||
        count > std::numeric_limits<uint32_t>::max())
        return false;

    curves.clear();
    curves.reserve(static_cast<size_t>(count));
    uint64_t previous = 0;
    for (uint64_t index = 0; index < count; ++index) {
        uint64_t start = 0;
        uint64_t type = 0;
        if (!cursor.read_varuint(start) ||
            !cursor.read_varuint(type) ||
            start >= point_count - 1 ||
            (index > 0 && start <= previous) ||
            start > std::numeric_limits<size_t>::max())
            return false;

        CurveDescriptor descriptor;
        descriptor.start_vertex = static_cast<size_t>(start);
        previous = start;
        if (type == 1) {
            descriptor.kind = CurveSegmentKind::CircularArc;
            if (!cursor.read_le_double(descriptor.values[0]) ||
                !cursor.read_le_double(descriptor.values[1]) ||
                !cursor.read_le_u32(descriptor.flags))
                return false;
        } else if (type == 4) {
            descriptor.kind = CurveSegmentKind::CubicBezier;
            for (size_t value = 0; value < 4; ++value) {
                if (!cursor.read_le_double(descriptor.values[value]))
                    return false;
            }
        } else if (type == 5) {
            descriptor.kind = CurveSegmentKind::EllipticArc;
            for (size_t value = 0; value < 5; ++value) {
                if (!cursor.read_le_double(descriptor.values[value]))
                    return false;
            }
            if (!cursor.read_le_u32(descriptor.flags)) return false;

            // FileGDB extended-shape rotation is clockwise relative to the
            // conventional Cartesian rotation used by the built-in sampler.
            descriptor.values[2] = -descriptor.values[2];
        } else {
            return false;
        }
        curves.push_back(descriptor);
    }
    return true;
}

bool geometry_detail::read_curve_tail(geometry_detail::Cursor& cursor,
                     uint64_t curve_count,
                     uint64_t point_count,
                     std::vector<GridPoint>& points,
                     bool has_m,
                     double m_origin, double m_scale,
                     std::vector<CurveDescriptor>& curves) {
    // Prefer the canonical encoding with one M varint per vertex. Parse on a
    // copy so a failed attempt cannot consume native curve descriptors.
    geometry_detail::Cursor standard_cursor = cursor;
    std::vector<GridPoint> standard_points = points;
    std::vector<CurveDescriptor> standard_curves;
    if (geometry_detail::read_m_ordinates(standard_cursor, standard_points, has_m,
                         m_origin, m_scale) &&
        geometry_detail::read_curve_descriptors(standard_cursor, curve_count,
                               point_count, standard_curves)) {
        cursor = standard_cursor;
        points = std::move(standard_points);
        curves = std::move(standard_curves);
        return true;
    }

    if (!has_m) return false;

    // ArcGIS may persist a 2D curve into an M-enabled feature class. In that
    // case the complete M array is replaced by the single FileGDB no-M marker
    // 0x42, immediately followed by the real curve descriptors. Accept only
    // this exact byte and require the descriptor tail to be fully consumed so
    // damaged ordinates cannot be reinterpreted as a valid curve.
    geometry_detail::Cursor missing_m_cursor = cursor;
    if (!missing_m_cursor.consume_byte(kMissingMArrayMarker)) return false;

    std::vector<GridPoint> missing_m_points = points;
    const double missing = std::numeric_limits<double>::quiet_NaN();
    for (auto& point : missing_m_points) point.m = missing;

    std::vector<CurveDescriptor> missing_m_curves;
    if (!geometry_detail::read_curve_descriptors(missing_m_cursor, curve_count,
                                point_count, missing_m_curves) ||
        missing_m_cursor.remaining() != 0)
        return false;

    cursor = missing_m_cursor;
    points = std::move(missing_m_points);
    curves = std::move(missing_m_curves);
    return true;
}


}  // namespace geometry_detail
}  // namespace explorgdb

// 文件说明：fast-gdb 源码实现。
// 实现职责：承载对应模块的内部逻辑，具体接口和边界以头文件及项目文档为准。

#include "gdb_geometry.h"
#include "gdb_geometry_internal.h"
#include "polygon_topology.h"
#include "spatial_predicate.h"
#include "wkb_writer.h"
#include "explorgdb_constants.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

namespace explorgdb {

bool MultiPatchPart::triangle_vertices(
    size_t triangle_index, std::array<size_t, 3>& indices) const {
    if (triangle_index >= triangle_count) return false;

    std::array<size_t, 3> local{};
    switch (type) {
        case MultiPatchPartType::TriangleStrip:
            local = triangle_index % 2 == 0
                ? std::array<size_t, 3>{triangle_index,
                                        triangle_index + 1,
                                        triangle_index + 2}
                : std::array<size_t, 3>{triangle_index + 1,
                                        triangle_index,
                                        triangle_index + 2};
            break;
        case MultiPatchPartType::TriangleFan:
            local = {0, triangle_index + 1, triangle_index + 2};
            break;
        case MultiPatchPartType::Triangles:
            if (triangle_index >
                std::numeric_limits<size_t>::max() / 3)
                return false;
            local = {triangle_index * 3,
                     triangle_index * 3 + 1,
                     triangle_index * 3 + 2};
            break;
        default:
            return false;
    }

    for (size_t vertex_index : local) {
        if (vertex_index >= vertex_count ||
            vertex_offset > std::numeric_limits<size_t>::max() -
                                vertex_index)
            return false;
    }
    for (size_t index = 0; index < indices.size(); ++index)
        indices[index] = vertex_offset + local[index];
    return true;
}

GeometryModel GdbGeomDecoder::decode_model(
    const uint8_t* data, size_t size) {
    return decode_impl(data, size, nullptr);
}

GeometryStatus GdbGeomDecoder::intersects_window(
    const uint8_t* data, size_t size, double xmin, double ymin,
    double xmax, double ymax, bool& hit) {
    hit = false;
    std::vector<PointSequence> rings;
    const auto model = decode_impl(data, size, &rings);
    if (model.status != GeometryStatus::Valid) return model.status;
    if (!(model.transform.xy_scale > 0)) return GeometryStatus::InvalidEncoding;
    const auto box = QueryGridBbox::from_world(model.transform, xmin, ymin, xmax, ymax);
    if (!std::isfinite(box.xmin) || !std::isfinite(box.ymin) ||
        !std::isfinite(box.xmax) || !std::isfinite(box.ymax) ||
        box.xmin > box.xmax || box.ymin > box.ymax)
        return GeometryStatus::InvalidEncoding;
    if (model.kind == GeometryKind::MultiPolygon && !model.linearized) {
        if (rings.empty()) return GeometryStatus::InvalidEncoding;
        for (const auto& ring : rings)
            if (ring.size() < 3) return GeometryStatus::InvalidTopology;
        hit = SpatialPredicate::rings_intersect_bbox(std::move(rings), box);
    } else {
        hit = SpatialPredicate::intersects_bbox(model, box);
    }
    return GeometryStatus::Valid;
}

GeometryModel GdbGeomDecoder::decode_impl(
    const uint8_t* data, size_t size, std::vector<PointSequence>* window_rings) {
    GeometryModel model;
    model.transform = {xorig_, yorig_, xyscale_,
                       zorig_, zscale_, morig_, mscale_};
    auto fail = [&](GeometryStatus status,
                    const std::string& diagnostic) {
        model.status = status;
        model.diagnostic = diagnostic;
        return model;
    };

    if (data == nullptr || size == 0) {
        model.kind = GeometryKind::Point;
        model.status = GeometryStatus::Empty;
        model.diagnostic = "empty geometry blob";
        return model;
    }

    geometry_detail::Cursor cursor(data, size);
    uint64_t geom_type = 0;
    if (!cursor.read_varuint(geom_type))
        return fail(GeometryStatus::InvalidEncoding,
                    "invalid geometry type varuint");

    const uint8_t base_type =
        static_cast<uint8_t>(geom_type & 0xff);
    model.has_z = geometry_detail::type_has_z(base_type, geom_type, layer_has_z_);
    model.has_m = geometry_detail::type_has_m(base_type, geom_type, layer_has_m_);

    if (base_type == 0) {
        model.kind = GeometryKind::Point;
        model.status = GeometryStatus::Empty;
        return model;
    }

    if (base_type == 1 || base_type == 9 ||
        base_type == 11 || base_type == 21 || base_type == 52) {
        model.kind = GeometryKind::Point;
        uint64_t raw_x = 0;
        uint64_t raw_y = 0;
        if (!cursor.read_varuint(raw_x) ||
            !cursor.read_varuint(raw_y))
            return fail(GeometryStatus::InvalidEncoding,
                        "truncated point coordinates");
        if (raw_x == 0 || raw_y == 0) {
            model.status = GeometryStatus::Empty;
            return model;
        }
        if (raw_x - 1 > static_cast<uint64_t>(
                std::numeric_limits<int64_t>::max()) ||
            raw_y - 1 > static_cast<uint64_t>(
                std::numeric_limits<int64_t>::max()))
            return fail(GeometryStatus::NumericOverflow,
                "point coordinate exceeds integer grid range");

        model.point.x = static_cast<int64_t>(raw_x - 1);
        model.point.y = static_cast<int64_t>(raw_y - 1);
        if (model.has_z) {
            uint64_t raw = 0;
            if (!cursor.read_varuint(raw))
                return fail(GeometryStatus::InvalidEncoding,
                            "truncated point Z");
            model.point.z = raw == 0
                ? std::numeric_limits<double>::quiet_NaN()
                : (zscale_ == 0.0 ? zorig_
                   : static_cast<double>(raw - 1) /
                     zscale_ + zorig_);
        }
        if (model.has_m) {
            uint64_t raw = 0;
            if (!cursor.read_varuint(raw))
                return fail(GeometryStatus::InvalidEncoding,
                            "truncated point M");
            model.point.m = raw == 0
                ? std::numeric_limits<double>::quiet_NaN()
                : (mscale_ == 0.0 ? morig_
                   : static_cast<double>(raw - 1) /
                     mscale_ + morig_);
        }
        return model;
    }

    if (base_type == 8 || base_type == 18 ||
        base_type == 20 || base_type == 28 || base_type == 53) {
        model.kind = GeometryKind::MultiPoint;
        uint64_t point_count = 0;
        if (!cursor.read_varuint(point_count))
            return fail(GeometryStatus::InvalidEncoding,
                        "truncated multipoint count");
        if (point_count == 0) {
            model.status = GeometryStatus::Empty;
            return model;
        }
        if (point_count > std::numeric_limits<uint32_t>::max() ||
            !geometry_detail::read_bbox(cursor))
            return fail(GeometryStatus::InvalidEncoding,
                        "invalid multipoint header");
        if (!geometry_detail::read_xy(cursor, static_cast<size_t>(point_count),
                     model.points) ||
            !geometry_detail::read_ordinates(cursor, model.points,
                            model.has_z, model.has_m,
                            zorig_, zscale_, morig_, mscale_))
            return fail(GeometryStatus::InvalidEncoding,
                        "truncated multipoint coordinate arrays");
        return model;
    }

    const bool line_type = base_type == 3 || base_type == 10 ||
                           base_type == 13 || base_type == 23 ||
                           base_type == 50;
    const bool polygon_type = base_type == 5 || base_type == 15 ||
                              base_type == 19 || base_type == 25 ||
                              base_type == 51;
    if (line_type || polygon_type) {
        model.kind = polygon_type ? GeometryKind::MultiPolygon
                                  : GeometryKind::MultiLineString;
        uint64_t point_count = 0;
        uint64_t part_count = 0;
        uint64_t curve_count = 0;
        if (!cursor.read_varuint(point_count))
            return fail(GeometryStatus::InvalidEncoding,
                        "truncated multipart point count");
        if (point_count == 0) {
            model.status = GeometryStatus::Empty;
            return model;
        }
        if (!cursor.read_varuint(part_count))
            return fail(GeometryStatus::InvalidEncoding,
                        "truncated multipart part count");
        if (geometry_detail::curve_header(base_type, geom_type)) {
            if (!cursor.read_varuint(curve_count))
                return fail(GeometryStatus::InvalidEncoding,
                            "truncated curve count");
            model.source_was_curve = curve_count > 0;
        }
        if (!geometry_detail::read_bbox(cursor))
            return fail(GeometryStatus::InvalidEncoding,
                        "truncated multipart bbox");

        std::vector<size_t> part_sizes;
        if (!geometry_detail::read_part_sizes(cursor, point_count,
                             part_count, part_sizes))
            return fail(GeometryStatus::InvalidEncoding,
                        "invalid multipart sizes");

        std::vector<GridPoint> points;
        if (!geometry_detail::read_xy(cursor, static_cast<size_t>(point_count), points))
            return fail(GeometryStatus::InvalidEncoding,
                        "truncated multipart XY array");
        // A mixed-dimensional layer can contain plain ShapePolygon rows.
        // Only an exact XY end is unambiguous. Explicit Z/M types and
        // partially present ordinate arrays still require full decoding.
        if (base_type == 5 && cursor.remaining() == 0) {
            model.has_z = false;
            model.has_m = false;
        }
        if (!geometry_detail::read_z_ordinates(cursor, points, model.has_z,
                              zorig_, zscale_))
            return fail(GeometryStatus::InvalidEncoding,
                        "truncated multipart coordinate arrays");

        if (curve_count > 0) {
            std::vector<CurveDescriptor> curves;
            if (!geometry_detail::read_curve_tail(cursor, curve_count, point_count,
                                 points, model.has_m,
                                 morig_, mscale_, curves))
                return fail(GeometryStatus::InvalidEncoding,
                    "invalid or truncated curve descriptors");

            CurveRequest request;
            request.points = std::move(points);
            request.part_sizes = part_sizes;
            request.curves = std::move(curves);
            request.transform = model.transform;
            request.polygon = polygon_type;
            request.has_z = model.has_z;
            request.has_m = model.has_m;
            request.options = curve_options_;

            if (curve_backend_mode_ == CurveBackendMode::Reject)
                return RejectCurveBackend().read_geometry(request);
            if (curve_backend_mode_ == CurveBackendMode::Builtin) {
                auto builtin =
                    BuiltinLinearizingCurveBackend().read_geometry(request);
                // Grid rounding can merge a sampled arc with a nearby edge.
                // Retry once at half-grid spacing with the same world-space
                // chord tolerance and budgets. Never repair or drop rings.
                if (polygon_type && (builtin.status == GeometryStatus::TouchingRings ||
                                     builtin.status == GeometryStatus::SelfIntersection) &&
                    request.transform.xy_scale > 0 &&
                    std::isfinite(request.transform.xy_scale * 2)) {
                    const auto safe = [](int64_t v) {
                        return v >= std::numeric_limits<int64_t>::min() / 2 &&
                               v <= std::numeric_limits<int64_t>::max() / 2;
                    };
                    if (std::all_of(request.points.begin(), request.points.end(),
                                    [&](const GridPoint& p) { return safe(p.x) && safe(p.y); })) {
                        if (request.options.max_chord_error <= 0)
                            request.options.max_chord_error = 0.25 / request.transform.xy_scale;
                        request.transform.xy_scale *= 2;
                        for (auto& p : request.points) {
                            p.x *= 2;
                            p.y *= 2;
                        }
                        auto refined = BuiltinLinearizingCurveBackend().read_geometry(request);
                        if (refined.valid()) {
                            builtin = std::move(refined);
                        } else if (window_rings) {
                            request.options = curve_options_;
                            request.transform = model.transform;
                            for (auto& p : request.points) {
                                p.x /= 2;
                                p.y /= 2;
                            }
                        }
                    }
                }
                // Valid curve polygons must use the same model and grid as WKB.
                // Keep the existing even-odd predicate for malformed source
                // rings only. It never publishes an invalid feature geometry.
                if (window_rings && polygon_type && !builtin.valid() &&
                    builtin.status != GeometryStatus::InvalidEncoding) {
                    auto linear = linearize_curves(request);
                    if (!linear.valid()) return fail(linear.status, linear.diagnostic);
                    *window_rings = std::move(linear.parts);
                    return model;
                }
                if (builtin.valid() && !window_rings)
                    builtin.conservative_source_bounds =
                        conservative_curve_bounds(request);
                return builtin;
            }

            model.backend = GeometryBackend::Gdal;
            model.status = GeometryStatus::UnsupportedCurve;
            model.diagnostic =
                "GDAL curve mode requires dataset/layer/FID context";
            return model;
        }

        if (!geometry_detail::read_m_ordinates(cursor, points, model.has_m,
                              morig_, mscale_))
            return fail(GeometryStatus::InvalidEncoding,
                        "truncated multipart coordinate arrays");

        std::vector<PointSequence> parts;
        parts.reserve(part_sizes.size());
        size_t offset = 0;
        for (size_t part_size : part_sizes) {
            parts.emplace_back(
                points.begin() + static_cast<std::ptrdiff_t>(offset),
                points.begin() + static_cast<std::ptrdiff_t>(
                    offset + part_size));
            offset += part_size;
        }
        if (!polygon_type) {
            model.lines = std::move(parts);
            return model;
        }

        if (window_rings) {
            *window_rings = std::move(parts);
            return model;
        }
        PolygonTopologyOptions topology_options;
        topology_options.reject_touching_rings = false;
        auto topology = PolygonTopologyBuilder(topology_options).build(std::move(parts));
        model.multipolygon = std::move(topology.model);
        model.status = geometry_detail::topology_geometry_status(topology.status);
        model.diagnostic = topology.diagnostic;
        return model;
    }

    if (base_type == 31 || base_type == 32 || base_type == 54) {
        auto multipatch = std::make_shared<MultiPatchModel>();
        multipatch->present = true;
        model.multipatch = multipatch;
        uint64_t point_count = 0;
        if (!cursor.read_varuint(point_count))
            return fail(GeometryStatus::InvalidEncoding,
                        "truncated MultiPatch point count");
        if (point_count == 0) {
            multipatch->structure_complete = true;
            model.status = GeometryStatus::Empty;
            return model;
        }

        uint64_t part_count = 0;
        if (!cursor.read_varuint(multipatch->format_marker) ||
            !cursor.read_varuint(part_count) || part_count == 0 ||
            point_count > std::numeric_limits<uint32_t>::max() ||
            point_count > std::numeric_limits<size_t>::max() ||
            part_count > std::numeric_limits<size_t>::max())
            return fail(GeometryStatus::InvalidEncoding,
                        "invalid MultiPatch header");
        for (uint64_t& bbox_value : multipatch->bbox_header) {
            if (!cursor.read_varuint(bbox_value))
                return fail(GeometryStatus::InvalidEncoding,
                            "truncated MultiPatch bbox header");
        }

        std::vector<size_t> part_sizes;
        if (!geometry_detail::read_part_sizes(cursor, point_count, part_count, part_sizes))
            return fail(GeometryStatus::InvalidEncoding,
                        "invalid MultiPatch part sizes");

        std::vector<uint64_t> raw_part_types(
            static_cast<size_t>(part_count));
        for (uint64_t& raw_type : raw_part_types) {
            if (!cursor.read_varuint(raw_type))
                return fail(GeometryStatus::InvalidEncoding,
                            "truncated MultiPatch part types");
        }

        const size_t bytes_per_vertex = 2U + (model.has_z ? 1U : 0U) +
                                        (model.has_m ? 1U : 0U);
        if (point_count > cursor.remaining() / bytes_per_vertex)
            return fail(GeometryStatus::InvalidEncoding,
                        "truncated MultiPatch coordinate arrays");

        multipatch->vertices.reserve(
            static_cast<size_t>(point_count));
        int64_t x = 0;
        int64_t y = 0;
        for (uint64_t index = 0; index < point_count; ++index) {
            int64_t dx = 0;
            int64_t dy = 0;
            if (!cursor.read_varint(dx) || !cursor.read_varint(dy) ||
                !geometry_detail::add_checked(x, dx) || !geometry_detail::add_checked(y, dy))
                return fail(GeometryStatus::InvalidEncoding,
                            "invalid MultiPatch XY coordinates");
            multipatch->vertices.push_back({
                decode_delta_cumulative_coord(x, xorig_, xyscale_),
                decode_delta_cumulative_coord(y, yorig_, xyscale_),
                0.0, 0.0, x, y});
        }

        if (model.has_z) {
            int64_t z = 0;
            for (auto& vertex : multipatch->vertices) {
                int64_t delta = 0;
                if (!cursor.read_varint(delta) || !geometry_detail::add_checked(z, delta))
                    return fail(GeometryStatus::InvalidEncoding,
                                "invalid MultiPatch Z coordinates");
                vertex.z = decode_delta_cumulative_coord(
                    z, zorig_, zscale_);
            }
        }
        if (model.has_m) {
            int64_t m = 0;
            for (auto& vertex : multipatch->vertices) {
                int64_t delta = 0;
                if (!cursor.read_varint(delta) || !geometry_detail::add_checked(m, delta))
                    return fail(GeometryStatus::InvalidEncoding,
                                "invalid MultiPatch M coordinates");
                vertex.m = decode_delta_cumulative_coord(
                    m, morig_, mscale_);
            }
        }

        bool invalid_topology = false;
        bool unknown_part_type = false;
        size_t offset = 0;
        size_t active_ring_group = std::numeric_limits<size_t>::max();
        MultiPatchPartType previous_type = MultiPatchPartType::Unknown;
        for (size_t index = 0; index < part_sizes.size(); ++index) {
            const uint64_t raw_type = raw_part_types[index];
            const uint64_t normalized_type = raw_type & 0x0fU;
            MultiPatchPartType type = MultiPatchPartType::Unknown;
            if (normalized_type <= static_cast<uint64_t>(
                                      MultiPatchPartType::Triangles))
                type = static_cast<MultiPatchPartType>(normalized_type);

            const size_t vertex_count = part_sizes[index];
            size_t triangle_count = 0;
            switch (type) {
                case MultiPatchPartType::TriangleStrip:
                case MultiPatchPartType::TriangleFan:
                    if (vertex_count < 3) invalid_topology = true;
                    else triangle_count = vertex_count - 2;
                    break;
                case MultiPatchPartType::Triangles:
                    if (vertex_count == 0 || vertex_count % 3 != 0)
                        invalid_topology = true;
                    else triangle_count = vertex_count / 3;
                    break;
                case MultiPatchPartType::OuterRing:
                case MultiPatchPartType::InnerRing:
                case MultiPatchPartType::FirstRing:
                case MultiPatchPartType::Ring:
                    if (vertex_count < 3) invalid_topology = true;
                    break;
                case MultiPatchPartType::Unknown:
                    unknown_part_type = true;
                    break;
            }

            multipatch->parts.push_back(
                {type, raw_type, offset, vertex_count, triangle_count});
            if (type == MultiPatchPartType::OuterRing) {
                MultiPatchRingGroup group;
                group.encoding = MultiPatchRingEncoding::OuterAndInner;
                group.part_indices.push_back(index);
                multipatch->ring_groups.push_back(std::move(group));
                active_ring_group =
                    multipatch->ring_groups.size() - 1;
            } else if (type == MultiPatchPartType::InnerRing) {
                const bool follows_outer =
                    active_ring_group < multipatch->ring_groups.size() &&
                    multipatch->ring_groups[active_ring_group].encoding ==
                        MultiPatchRingEncoding::OuterAndInner &&
                    (previous_type == MultiPatchPartType::OuterRing ||
                     previous_type == MultiPatchPartType::InnerRing);
                if (follows_outer)
                    multipatch->ring_groups[active_ring_group]
                        .part_indices.push_back(index);
                else
                    invalid_topology = true;
            } else if (type == MultiPatchPartType::FirstRing) {
                MultiPatchRingGroup group;
                group.encoding =
                    MultiPatchRingEncoding::FirstAndFollowing;
                group.part_indices.push_back(index);
                multipatch->ring_groups.push_back(std::move(group));
                active_ring_group =
                    multipatch->ring_groups.size() - 1;
            } else if (type == MultiPatchPartType::Ring) {
                const bool follows_first =
                    active_ring_group < multipatch->ring_groups.size() &&
                    multipatch->ring_groups[active_ring_group].encoding ==
                        MultiPatchRingEncoding::FirstAndFollowing &&
                    (previous_type == MultiPatchPartType::FirstRing ||
                     previous_type == MultiPatchPartType::Ring);
                if (follows_first)
                    multipatch->ring_groups[active_ring_group]
                        .part_indices.push_back(index);
                else
                    invalid_topology = true;
            } else {
                active_ring_group = std::numeric_limits<size_t>::max();
            }
            offset += vertex_count;
            previous_type = type;
        }

        multipatch->opaque_tail_bytes = cursor.remaining();
        multipatch->structure_complete = true;
        if (invalid_topology)
            return fail(GeometryStatus::InvalidTopology,
                        "invalid MultiPatch ring or triangle structure");
        if (unknown_part_type || multipatch->opaque_tail_bytes != 0U) {
            model.status = GeometryStatus::UnsupportedType;
            model.diagnostic = unknown_part_type
                ? "MultiPatch coordinates decoded; unknown part type retained"
                : "MultiPatch has an opaque tail; normalized WKB is withheld";
            return model;
        }
        model.status = GeometryStatus::Valid;
        model.diagnostic =
            "MultiPatch decoded to ISO WKB TIN and/or MultiPolygon; "
            "real ArcGIS parity remains pending";
        return model;
    }

    model.status = GeometryStatus::UnsupportedType;
    model.diagnostic =
        "geometry type is not supported by the linear model decoder";
    return model;
}

GeometryModel GdbGeomDecoder::decode_model_from_field(
    const uint8_t* data, size_t data_size) {
    if (data == nullptr || data_size == 0)
        return decode_model(nullptr, 0);
    geometry_detail::Cursor cursor(data, data_size);
    uint64_t geometry_size = 0;
    if (!cursor.read_varuint(geometry_size)) {
        GeometryModel model;
        model.status = GeometryStatus::InvalidEncoding;
        model.diagnostic = "invalid field length prefix";
        return model;
    }
    const size_t prefix_size = cursor.consumed(data);
    if (geometry_size > data_size - prefix_size) {
        GeometryModel model;
        model.status = GeometryStatus::InvalidEncoding;
        model.diagnostic =
            "geometry field length exceeds available bytes";
        return model;
    }
    return decode_model(data + prefix_size,
                        static_cast<size_t>(geometry_size));
}

GeometryValue GdbGeomDecoder::decode_value(
    const uint8_t* data, size_t size) {
    return WkbWriter::write(decode_model(data, size));
}

GeometryValue GdbGeomDecoder::decode_value_with_options(
    const uint8_t* data, size_t size,
    const GeometryReadOptions& options) const {
    const GeometryModel model =
        decode_model_with_options(data, size, options);
    return write_value_with_options(model, data, size, options);
}

GeometryModel GdbGeomDecoder::decode_model_with_options(
    const uint8_t* data, size_t size,
    const GeometryReadOptions& options) const {
    GdbGeomDecoder decoder = *this;
    switch (options.curve_policy) {
        case CurveReadPolicy::PreserveSource:
        case CurveReadPolicy::Reject:
            decoder.set_curve_backend(CurveBackendMode::Reject);
            break;
        case CurveReadPolicy::Linearize:
            decoder.set_curve_backend(CurveBackendMode::Builtin);
            decoder.set_curve_linearization_options(
                options.curve_linearization);
            break;
        case CurveReadPolicy::LegacyConfigured:
            break;
    }

    GeometryModel model = decoder.decode_model(data, size);
    if (model.linearized) {
        model.linearization_max_chord_error =
            options.curve_linearization.max_chord_error;
        model.linearization_max_angle_step_degrees =
            options.curve_linearization.max_angle_step_degrees;
        model.linearization_max_segments_per_curve =
            options.curve_linearization.max_segments_per_curve;
    }
    return model;
}

GeometryValue GdbGeomDecoder::write_value_with_options(
    const GeometryModel& model, const uint8_t* data, size_t size,
    const GeometryReadOptions& options) const {
    GeometryValue value = WkbWriter::write(model);
    const bool preserve_payload =
        options.curve_policy == CurveReadPolicy::PreserveSource ||
        (options.curve_policy == CurveReadPolicy::Linearize &&
         options.preserve_source_payload);
    const bool payload_is_needed =
        model.source_was_curve || !model.valid() ||
        model.multipatch != nullptr;
    if (!preserve_payload || !payload_is_needed || data == nullptr ||
        size == 0) {
        return value;
    }

    if (size > options.max_source_payload_bytes) {
        value.source_payload_state =
            GeometrySourcePayloadState::LimitExceeded;
        if (!value.diagnostic.empty()) value.diagnostic += "; ";
        value.diagnostic +=
            "source geometry payload exceeds configured preservation limit";
        return value;
    }

    value.source_payload.assign(data, data + size);
    value.source_payload_state =
        GeometrySourcePayloadState::Preserved;
    return value;
}

GeometryValue GdbGeomDecoder::decode_value_from_field(
    const uint8_t* data, size_t data_size) {
    return WkbWriter::write(
        decode_model_from_field(data, data_size));
}

// 方法实现：具体用途、参数和返回值契约见对应头文件或本文件声明。
// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
void GdbGeomDecoder::set_curve_backend(CurveBackendMode mode) {
    curve_backend_mode_ = mode;
}

CurveBackendMode GdbGeomDecoder::curve_backend() const {
    return curve_backend_mode_;
}

void GdbGeomDecoder::set_curve_linearization_options(
    const CurveLinearizationOptions& options) {
    curve_options_ = options;
}

const CurveLinearizationOptions&
GdbGeomDecoder::curve_linearization_options() const {
    return curve_options_;
}

bool GdbGeomDecoder::model_intersects_bbox(
    const uint8_t* data, size_t size,
    double xmin, double ymin, double xmax, double ymax) {
    if (!std::isfinite(xmin) || !std::isfinite(ymin) ||
        !std::isfinite(xmax) || !std::isfinite(ymax) ||
        xmin > xmax || ymin > ymax || xyscale_ == 0.0)
        return false;

    bool hit = false;
    return intersects_window(data, size, xmin, ymin, xmax, ymax, hit) ==
               GeometryStatus::Valid && hit;
}

} // namespace explorgdb

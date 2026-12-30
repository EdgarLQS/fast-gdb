// src/fast_gdb/reader/geometry/curve_geometry.cpp
// 曲线几何解码与线段化 — 将 Arc/CircularArc/Ellipse 描述符转为 PointSequence。
//
// 算法细节参见 curve_geometry.h 文件头说明和 QUERY_FLOW.md。

#include "curve_geometry.h"
#include "curve_sampling_internal.h"
#include "polygon_topology.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <utility>

namespace explorgdb {

GeometryStatus topology_status(TopologyStatus status) {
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


CurveLinearizationResult linearize_curves(const CurveRequest& request) {
    CurveLinearizationResult result;
    if (request.part_sizes.empty() || request.points.empty()) {
        result.status = GeometryStatus::Empty;
        return result;
    }
    if (request.options.max_segments_per_curve == 0) {
        result.status = GeometryStatus::InvalidEncoding;
        result.diagnostic =
            "maximum curve segment count must be positive";
        return result;
    }

    size_t total = 0;
    for (size_t part_size : request.part_sizes) {
        if (part_size == 0 || part_size > request.points.size() - total) {
            result.status = GeometryStatus::InvalidEncoding;
            result.diagnostic = "invalid curve part sizes";
            return result;
        }
        total += part_size;
    }
    if (total != request.points.size()) {
        result.status = GeometryStatus::InvalidEncoding;
        result.diagnostic =
            "curve part sizes do not cover vertices";
        return result;
    }

    std::vector<size_t> part_ends;
    part_ends.reserve(request.part_sizes.size());
    total = 0;
    for (size_t part_size : request.part_sizes) {
        total += part_size;
        part_ends.push_back(total);
    }

    std::map<size_t, const CurveDescriptor*> by_start;
    for (const auto& curve : request.curves) {
        if (curve.start_vertex >= request.points.size() - 1 ||
            !by_start.emplace(curve.start_vertex, &curve).second) {
            result.status = GeometryStatus::InvalidEncoding;
            result.diagnostic =
                "invalid or duplicate curve start vertex";
            return result;
        }
        const auto part_end = *std::upper_bound(
            part_ends.begin(), part_ends.end(), curve.start_vertex);
        if (curve.start_vertex >= part_end - 1) {
            result.status = GeometryStatus::InvalidEncoding;
            result.diagnostic =
                "curve descriptor crosses a part boundary";
            return result;
        }
    }

    size_t remaining = request.options.max_extra_points;
    // Samplers only need the transform and options. Do not copy source arrays.
    CurveRequest sampling;
    sampling.transform = request.transform;
    sampling.options = request.options;
    size_t offset = 0;
    result.parts.reserve(request.part_sizes.size());
    for (size_t part_size : request.part_sizes) {
        const size_t part_end = offset + part_size;
        PointSequence part;
        part.reserve(part_size);
        curve_sampling_detail::append_unique(part, request.points[offset]);
        for (size_t i = offset; i + 1 < part_end; ++i) {
            const auto descriptor = by_start.find(i);
            if (descriptor == by_start.end()) {
                curve_sampling_detail::append_unique(part, request.points[i + 1]);
                continue;
            }
            // One endpoint is already present in the source. Account for
            // the remaining aggregate budget before allocating samples.
            sampling.options.max_segments_per_curve =
                remaining < request.options.max_segments_per_curve
                    ? remaining + 1 : request.options.max_segments_per_curve;
            std::vector<curve_sampling_detail::RealSample> samples;
            std::string error;
            bool ok = false;
            switch (descriptor->second->kind) {
                case CurveSegmentKind::CircularArc:
                    ok = curve_sampling_detail::sample_circular(*descriptor->second,
                                         request.points[i],
                                         request.points[i + 1],
                                         sampling, samples, error);
                    break;
                case CurveSegmentKind::CubicBezier:
                    ok = curve_sampling_detail::sample_bezier(*descriptor->second,
                                       request.points[i],
                                       request.points[i + 1],
                                       sampling, samples, error);
                    break;
                case CurveSegmentKind::EllipticArc:
                    ok = curve_sampling_detail::sample_ellipse(*descriptor->second,
                                        request.points[i],
                                        request.points[i + 1],
                                        sampling, samples, error);
                    break;
            }
            if (ok && samples.size() > 2) {
                const size_t extra = samples.size() - 2;
                if (extra > remaining) {
                    result.status = GeometryStatus::InvalidEncoding;
                    result.diagnostic = "curve geometry exceeds extra sample budget";
                    return result;
                }
                remaining -= extra;
            }
            if (!ok || !curve_sampling_detail::append_samples(part, samples,
                                       request.points[i],
                                       request.points[i + 1], request)) {
                result.status = GeometryStatus::InvalidEncoding;
                result.diagnostic = "curve at vertex " +
                    std::to_string(i) + ": " +
                    (error.empty()
                         ? "numeric conversion failed" : error);
                return result;
            }
        }
        result.parts.push_back(std::move(part));
        offset = part_end;
    }
    return result;
}

std::optional<GeometryBounds> conservative_curve_bounds(
    const CurveRequest& request) {
    if (request.part_sizes.empty() || request.points.empty())
        return std::nullopt;
    if (!std::isfinite(request.transform.xy_scale) ||
        !(request.transform.xy_scale > 0.0))
        return std::nullopt;

    size_t total = 0;
    std::vector<size_t> part_ends;
    part_ends.reserve(request.part_sizes.size());
    for (size_t part_size : request.part_sizes) {
        if (part_size == 0 || part_size > request.points.size() - total)
            return std::nullopt;
        total += part_size;
        part_ends.push_back(total);
    }
    if (total != request.points.size()) return std::nullopt;

    std::map<size_t, const CurveDescriptor*> by_start;
    for (const auto& curve : request.curves) {
        if (curve.start_vertex >= request.points.size() - 1 ||
            !by_start.emplace(curve.start_vertex, &curve).second)
            return std::nullopt;
        const auto part_end = *std::upper_bound(
            part_ends.begin(), part_ends.end(), curve.start_vertex);
        if (curve.start_vertex >= part_end - 1) return std::nullopt;
    }

    std::optional<GeometryBounds> bounds;
    for (const auto& point : request.points) {
        if (!curve_sampling_detail::add_bound_point(bounds,
                request.transform.decode_x(point.x),
                request.transform.decode_y(point.y)))
            return std::nullopt;
    }
    for (size_t i = 0; i + 1 < request.points.size(); ++i) {
        const auto found = by_start.find(i);
        if (found == by_start.end()) continue;
        const CurveDescriptor& curve = *found->second;
        bool ok = false;
        switch (curve.kind) {
            case CurveSegmentKind::CircularArc:
                ok = curve_sampling_detail::circular_descriptor_bounds(
                    curve, request.points[i], request.points[i + 1],
                    request, bounds);
                break;
            case CurveSegmentKind::CubicBezier:
                ok = curve_sampling_detail::bezier_descriptor_bounds(
                    curve, request.points[i], request.points[i + 1],
                    request, bounds);
                break;
            case CurveSegmentKind::EllipticArc:
                ok = curve_sampling_detail::ellipse_descriptor_bounds(
                    curve, request.points[i], request.points[i + 1],
                    request, bounds);
                break;
        }
        if (!ok) return std::nullopt;
    }
    return bounds;
}

GeometryModel RejectCurveBackend::read_geometry(
    const CurveRequest& request) const {
    GeometryModel model;
    model.kind = request.polygon
        ? GeometryKind::MultiPolygon
        : GeometryKind::MultiLineString;
    model.transform = request.transform;
    model.has_z = request.has_z;
    model.has_m = request.has_m;
    model.source_was_curve = true;
    model.backend = GeometryBackend::Reject;
    model.status = GeometryStatus::UnsupportedCurve;
    model.diagnostic =
        "curve backend is configured to reject native curves";
    return model;
}

GeometryModel BuiltinLinearizingCurveBackend::read_geometry(
    const CurveRequest& request) const {
    GeometryModel model;
    model.kind = request.polygon
        ? GeometryKind::MultiPolygon
        : GeometryKind::MultiLineString;
    model.transform = request.transform;
    model.has_z = request.has_z;
    model.has_m = request.has_m;
    model.source_was_curve = true;
    model.linearized = true;
    model.backend = GeometryBackend::BuiltinCurve;

    auto linearized = linearize_curves(request);
    model.status = linearized.status;
    model.diagnostic = linearized.diagnostic;
    if (!linearized.valid()) return model;
    if (!request.polygon) {
        model.lines = std::move(linearized.parts);
        return model;
    }

    PolygonTopologyOptions options;
    options.reject_touching_rings = false;
    auto topology =
        PolygonTopologyBuilder(options).build(std::move(linearized.parts));
    // Containment alone can promote a detached hole into a new shell.
    // Accept either global direction, but do not silently change the
    // meaning of a curve part with opposite exterior winding.
    if (topology.valid() && topology.mixed_exterior_winding) {
        model.status = GeometryStatus::InvalidTopology;
        model.diagnostic = "inconsistent curve shell winding, possible orphan hole";
        return model;
    }
    model.multipolygon = std::move(topology.model);
    model.status = topology_status(topology.status);
    model.diagnostic = topology.diagnostic;
    return model;
}

} // namespace explorgdb

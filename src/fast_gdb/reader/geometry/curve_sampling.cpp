// 文件说明：fast-gdb 源码实现。
// 实现职责：曲线采样与包围盒辅助（拆分自 curve_geometry.cpp）。

// src/fast_gdb/reader/geometry/curve_geometry.cpp
// 曲线几何解码与线段化 — 将 Arc/CircularArc/Ellipse 描述符转为 PointSequence。
//
// 算法细节参见 curve_geometry.h 文件头说明和 QUERY_FLOW.md。

#include "curve_geometry.h"
#include "polygon_topology.h"
#include "curve_sampling_internal.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <utility>

namespace explorgdb {
namespace curve_sampling_detail {
constexpr double kPi = 3.141592653589793238462643383279502884;
constexpr uint32_t kArcEmpty = 0x1;
constexpr uint32_t kArcCcw = 0x8;
constexpr uint32_t kArcLine = 0x20;
constexpr uint32_t kArcPoint = 0x40;
constexpr uint32_t kArcIntermediatePoint = 0x80;
constexpr uint32_t kEllipseLine = 0x40;
constexpr uint32_t kEllipsePoint = 0x80;
constexpr uint32_t kEllipseCenterTo = 0x200;
constexpr uint32_t kEllipseCenterFrom = 0x400;
constexpr uint32_t kEllipseMinor = 0x1000;
constexpr uint32_t kEllipseComplete = 0x2000;


double normalize_positive(double angle) {
    angle = std::fmod(angle, 2.0 * kPi);
    if (angle < 0.0) angle += 2.0 * kPi;
    return angle;
}

double normalize_signed(double angle) {
    angle = normalize_positive(angle);
    if (angle > kPi) angle -= 2.0 * kPi;
    return angle;
}

double effective_error(const CurveRequest& request) {
    if (request.options.max_chord_error > 0.0)
        return request.options.max_chord_error;
    const double scale = std::fabs(request.transform.xy_scale);
    return scale > 0.0 ? 0.25 / scale : 1e-9;
}

size_t segment_count(double sweep, double radius,
                     const CurveRequest& request) {
    const size_t cap =
        std::max<size_t>(1, request.options.max_segments_per_curve);
    double step = std::max(0.01, request.options.max_angle_step_degrees) *
                  kPi / 180.0;
    const double error = effective_error(request);
    if (radius > 0.0 && error > 0.0 && error < radius) {
        const double chord_step = 2.0 * std::acos(std::max(
            -1.0, std::min(1.0, 1.0 - error / radius)));
        if (std::isfinite(chord_step) && chord_step > 0.0)
            step = std::min(step, chord_step);
    }
    const double required = std::ceil(std::fabs(sweep) / step);
    // A truncated count silently violates the requested tolerance.
    if (!std::isfinite(required) || required > static_cast<double>(cap) ||
        required >= static_cast<double>(std::vector<RealSample>().max_size()))
        return 0;
    return std::max<size_t>(1, static_cast<size_t>(required));
}

bool to_grid(double x, double y, double t,
             const GridPoint& start, const GridPoint& end,
             const CurveRequest& request, GridPoint& output) {
    if (!std::isfinite(x) || !std::isfinite(y)) return false;
    const long double gx =
        (static_cast<long double>(x) - request.transform.x_origin) *
        request.transform.xy_scale;
    const long double gy =
        (static_cast<long double>(y) - request.transform.y_origin) *
        request.transform.xy_scale;
    const long double min_grid =
        static_cast<long double>(std::numeric_limits<int64_t>::min());
    const long double exclusive_max_grid = -min_grid;
    if (gx < min_grid || gx >= exclusive_max_grid ||
        gy < min_grid || gy >= exclusive_max_grid)
        return false;
    output.x = static_cast<int64_t>(std::llround(gx));
    output.y = static_cast<int64_t>(std::llround(gy));
    output.z = start.z + (end.z - start.z) * t;
    output.m = start.m + (end.m - start.m) * t;
    return true;
}

void append_unique(PointSequence& output, const GridPoint& point) {
    if (output.empty() || !same_xy(output.back(), point) ||
        output.back().z != point.z || output.back().m != point.m)
        output.push_back(point);
}

bool append_samples(PointSequence& output,
                    const std::vector<RealSample>& samples,
                    const GridPoint& start, const GridPoint& end,
                    const CurveRequest& request) {
    for (size_t i = 1; i < samples.size(); ++i) {
        if (i + 1 == samples.size()) {
            append_unique(output, end);
            continue;
        }
        GridPoint point;
        if (!to_grid(samples[i].x, samples[i].y, samples[i].t,
                     start, end, request, point))
            return false;
        append_unique(output, point);
    }
    return true;
}

std::vector<RealSample> sample_arc_center(
    double cx, double cy, double radius,
    double start_angle, double sweep,
    const CurveRequest& request) {
    const size_t count = segment_count(sweep, radius, request);
    if (!count) return {};
    std::vector<double> parameters;
    parameters.reserve(count + 5);
    for (size_t i = 0; i <= count; ++i) {
        parameters.push_back(static_cast<double>(i) /
                             static_cast<double>(count));
    }
    const double length = std::fabs(sweep);
    for (size_t quadrant = 0; quadrant < 4; ++quadrant) {
        const double angle = static_cast<double>(quadrant) * kPi / 2.0;
        const double traveled = sweep >= 0.0
            ? normalize_positive(angle - start_angle)
            : normalize_positive(start_angle - angle);
        if (traveled > 1e-12 && traveled < length - 1e-12)
            parameters.push_back(traveled / length);
    }
    std::sort(parameters.begin(), parameters.end());
    parameters.erase(std::unique(parameters.begin(), parameters.end(),
        [](double lhs, double rhs) { return std::fabs(lhs - rhs) < 1e-12; }),
        parameters.end());

    // Quadrant extrema also consume segments.
    if (parameters.size() - 1 > request.options.max_segments_per_curve) return {};
    std::vector<RealSample> samples;
    samples.reserve(parameters.size());
    for (double t : parameters) {
        const double angle = start_angle + sweep * t;
        samples.push_back({cx + radius * std::cos(angle),
                           cy + radius * std::sin(angle), t});
    }
    return samples;
}

bool circle_from_three(double x0, double y0,
                       double xm, double ym,
                       double x1, double y1,
                       double& cx, double& cy, double& radius) {
    // Compute the circumcenter relative to the start to avoid cancellation
    // when short arcs are encoded far from the coordinate origin.
    const double ax = xm - x0, ay = ym - y0;
    const double bx = x1 - x0, by = y1 - y0;
    const double d = 2.0 * (ax * by - ay * bx);
    if (std::fabs(d) <= std::numeric_limits<double>::epsilon() *
        (std::fabs(ax * by) + std::fabs(ay * bx)))
        return false;
    const double aa = ax * ax + ay * ay;
    const double bb = bx * bx + by * by;
    cx = x0 + (by * aa - ay * bb) / d;
    cy = y0 + (ax * bb - bx * aa) / d;
    radius = std::hypot(x0 - cx, y0 - cy);
    return std::isfinite(radius) && radius > 0.0;
}

bool sample_circular(const CurveDescriptor& curve,
                     const GridPoint& start, const GridPoint& end,
                     const CurveRequest& request,
                     std::vector<RealSample>& samples,
                     std::string& error) {
    const double x0 = request.transform.decode_x(start.x);
    const double y0 = request.transform.decode_y(start.y);
    const double x1 = request.transform.decode_x(end.x);
    const double y1 = request.transform.decode_y(end.y);
    if ((curve.flags & (kArcEmpty | kArcPoint)) != 0) {
        error = "empty/point arc descriptor is not a curve";
        return false;
    }
    if ((curve.flags & kArcLine) != 0) {
        samples = {{x0, y0, 0.0}, {x1, y1, 1.0}};
        return true;
    }

    double cx = 0.0, cy = 0.0, radius = 0.0;
    double start_angle = 0.0, sweep = 0.0;
    if ((curve.flags & kArcIntermediatePoint) != 0) {
        const double xm = curve.values[0];
        const double ym = curve.values[1];
        if (x0 == x1 && y0 == y1) {
            cx = (x0 + xm) / 2.0;
            cy = (y0 + ym) / 2.0;
            radius = std::hypot(x0 - cx, y0 - cy);
            if (!(radius > 0.0)) {
                error = "full circle has coincident defining points";
                return false;
            }
            start_angle = std::atan2(y0 - cy, x0 - cx);
            sweep = 2.0 * kPi;
        } else {
            if (!circle_from_three(x0, y0, xm, ym, x1, y1,
                                   cx, cy, radius)) {
                error = "arc defining points are collinear";
                return false;
            }
            start_angle = std::atan2(y0 - cy, x0 - cx);
            const double mid_angle = std::atan2(ym - cy, xm - cx);
            const double end_angle = std::atan2(y1 - cy, x1 - cx);
            const double ccw_mid =
                normalize_positive(mid_angle - start_angle);
            const double ccw_end =
                normalize_positive(end_angle - start_angle);
            sweep = ccw_mid <= ccw_end + 1e-12
                ? ccw_end : ccw_end - 2.0 * kPi;
        }
    } else {
        cx = curve.values[0];
        cy = curve.values[1];
        radius = std::hypot(x1 - cx, y1 - cy);
        if (!(radius > 0.0)) {
            error = "arc center equals endpoint";
            return false;
        }
        start_angle = std::atan2(y0 - cy, x0 - cx);
        const double end_angle = std::atan2(y1 - cy, x1 - cx);
        if (x0 == x1 && y0 == y1) {
            sweep = (curve.flags & kArcCcw)
                ? 2.0 * kPi : -2.0 * kPi;
        } else if ((curve.flags & kArcCcw) != 0) {
            sweep = normalize_positive(end_angle - start_angle);
        } else {
            sweep = -normalize_positive(start_angle - end_angle);
        }
    }

    samples = sample_arc_center(cx, cy, radius,
                                start_angle, sweep, request);
    if (samples.empty()) {
        error = "circular arc exceeds segment budget";
        return false;
    }
    samples.front() = {x0, y0, 0.0};
    samples.back() = {x1, y1, 1.0};
    return true;
}

double point_line_distance(double x, double y,
                           double x0, double y0,
                           double x1, double y1) {
    const double dx = x1 - x0;
    const double dy = y1 - y0;
    const double length = std::hypot(dx, dy);
    if (length == 0.0) return std::hypot(x - x0, y - y0);
    const double ux = dx / length, uy = dy / length;
    const double along = (x - x0) * ux + (y - y0) * uy;
    if (along <= 0.0) return std::hypot(x - x0, y - y0);
    if (along >= length) return std::hypot(x - x1, y - y1);
    return std::fabs((x - x0) * uy - (y - y0) * ux);
}

bool sample_bezier(const CurveDescriptor& curve,
                   const GridPoint& start, const GridPoint& end,
                   const CurveRequest& request,
                   std::vector<RealSample>& samples,
                   std::string& error) {
    const double x0 = request.transform.decode_x(start.x);
    const double y0 = request.transform.decode_y(start.y);
    const double x3 = request.transform.decode_x(end.x);
    const double y3 = request.transform.decode_y(end.y);
    std::vector<BezierNode> stack{{
        x0, y0, curve.values[0], curve.values[1],
        curve.values[2], curve.values[3], x3, y3,
        0.0, 1.0, 0}};
    samples = {{x0, y0, 0.0}};
    const double tolerance = effective_error(request);
    const double max_angle =
        std::max(0.01, request.options.max_angle_step_degrees) *
        kPi / 180.0;
    const size_t cap =
        std::max<size_t>(1, request.options.max_segments_per_curve);

    while (!stack.empty()) {
        const BezierNode node = stack.back();
        stack.pop_back();
        const double flatness = std::max(
            point_line_distance(node.x1, node.y1,
                                node.x0, node.y0, node.x3, node.y3),
            point_line_distance(node.x2, node.y2,
                                node.x0, node.y0, node.x3, node.y3));
        // With repeated endpoints the derivative vanishes. Use the
        // first nonzero control vector in traversal order at each end.
        const auto tangent = [](double dx, double dy, double sx, double sy,
                                double chord_x, double chord_y) {
            if (dx != 0 || dy != 0) return std::atan2(dy, dx);
            if (sx != 0 || sy != 0) return std::atan2(sy, sx);
            return std::atan2(chord_y, chord_x);
        };
        const double angle0 = tangent(node.x1 - node.x0, node.y1 - node.y0,
            node.x2 - node.x0, node.y2 - node.y0, node.x3 - node.x0, node.y3 - node.y0);
        const double angle1 = tangent(node.x3 - node.x2, node.y3 - node.y2,
            node.x3 - node.x1, node.y3 - node.y1, node.x3 - node.x0, node.y3 - node.y0);
        // Control weights sum to 3t(1-t) <= 3/4. Distance to the
        // finite chord is convex, including control-point overshoot.
        const bool acceptable =
            0.75 * flatness <= tolerance &&
            std::fabs(normalize_signed(angle1 - angle0)) <= max_angle;
        if (acceptable) {
            samples.push_back({node.x3, node.y3, node.t1});
            continue;
        }

        // Each pending node needs at least one segment. Splitting
        // adds one more, so stop before producing an oversized prefix.
        if (samples.size() + stack.size() >= cap || node.depth >= 24) {
            error = node.depth >= 24 ? "bezier exceeds subdivision depth"
                                     : "bezier exceeds maximum segment count";
            return false;
        }
        const double x01 = (node.x0 + node.x1) / 2.0;
        const double y01 = (node.y0 + node.y1) / 2.0;
        const double x12 = (node.x1 + node.x2) / 2.0;
        const double y12 = (node.y1 + node.y2) / 2.0;
        const double x23 = (node.x2 + node.x3) / 2.0;
        const double y23 = (node.y2 + node.y3) / 2.0;
        const double x012 = (x01 + x12) / 2.0;
        const double y012 = (y01 + y12) / 2.0;
        const double x123 = (x12 + x23) / 2.0;
        const double y123 = (y12 + y23) / 2.0;
        const double xm = (x012 + x123) / 2.0;
        const double ym = (y012 + y123) / 2.0;
        const double tm = (node.t0 + node.t1) / 2.0;
        stack.push_back({xm, ym, x123, y123, x23, y23,
                         node.x3, node.y3, tm, node.t1,
                         node.depth + 1});
        stack.push_back({node.x0, node.y0, x01, y01,
                         x012, y012, xm, ym,
                         node.t0, tm, node.depth + 1});
    }

    samples.back() = {x3, y3, 1.0};
    return true;
}

bool sample_ellipse(const CurveDescriptor& curve,
                    const GridPoint& start, const GridPoint& end,
                    const CurveRequest& request,
                    std::vector<RealSample>& samples,
                    std::string& error) {
    if ((curve.flags & (kEllipseCenterTo |
                        kEllipseCenterFrom)) != 0) {
        error = "endpoint-vector ellipse form is unsupported";
        return false;
    }
    const double x0 = request.transform.decode_x(start.x);
    const double y0 = request.transform.decode_y(start.y);
    const double x1 = request.transform.decode_x(end.x);
    const double y1 = request.transform.decode_y(end.y);
    if ((curve.flags & kEllipsePoint) != 0) {
        error = "point ellipse descriptor is not a curve";
        return false;
    }
    if ((curve.flags & kEllipseLine) != 0) {
        samples = {{x0, y0, 0.0}, {x1, y1, 1.0}};
        return true;
    }

    const double cx = curve.values[0];
    const double cy = curve.values[1];
    const double rotation = curve.values[2];
    const double semi_major = std::fabs(curve.values[3]);
    const double semi_minor =
        semi_major * std::fabs(curve.values[4]);
    if (!(semi_major > 0.0 && semi_minor > 0.0)) {
        error = "ellipse axes must be positive";
        return false;
    }
    const double cos_rotation = std::cos(rotation);
    const double sin_rotation = std::sin(rotation);
    auto angle = [&](double x, double y) {
        const double dx = x - cx;
        const double dy = y - cy;
        return std::atan2(
            (-sin_rotation * dx + cos_rotation * dy) / semi_minor,
            (cos_rotation * dx + sin_rotation * dy) / semi_major);
    };
    const double start_angle = angle(x0, y0);
    const double end_angle = angle(x1, y1);
    double sweep = 0.0;
    if ((curve.flags & kEllipseComplete) != 0) {
        sweep = -2.0 * kPi;
    } else {
        const double shortest =
            normalize_signed(end_angle - start_angle);
        if ((curve.flags & kEllipseMinor) != 0)
            sweep = shortest;
        else
            sweep = shortest >= 0.0
                ? shortest - 2.0 * kPi
                : shortest + 2.0 * kPi;
    }

    const size_t count = segment_count(
        sweep, std::max(semi_major, semi_minor), request);
    if (!count) {
        error = "ellipse exceeds segment budget";
        return false;
    }
    samples.reserve(count + 1);
    for (size_t i = 0; i <= count; ++i) {
        const double t = static_cast<double>(i) /
                         static_cast<double>(count);
        const double a = start_angle + sweep * t;
        const double cos_a = std::cos(a);
        const double sin_a = std::sin(a);
        samples.push_back({
            cx + semi_major * cos_a * cos_rotation -
                 semi_minor * sin_a * sin_rotation,
            cy + semi_major * cos_a * sin_rotation +
                 semi_minor * sin_a * cos_rotation,
            t});
    }
    samples.front() = {x0, y0, 0.0};
    samples.back() = {x1, y1, 1.0};
    return true;
}

bool add_bound_point(std::optional<GeometryBounds>& bounds,
                     double x, double y) {
    if (!std::isfinite(x) || !std::isfinite(y)) return false;
    if (!bounds) {
        bounds = GeometryBounds{x, y, x, y};
        return true;
    }
    bounds->xmin = std::min(bounds->xmin, x);
    bounds->ymin = std::min(bounds->ymin, y);
    bounds->xmax = std::max(bounds->xmax, x);
    bounds->ymax = std::max(bounds->ymax, y);
    return true;
}

bool add_circle_bounds(std::optional<GeometryBounds>& bounds,
                       double cx, double cy, double radius,
                       double start_angle, double sweep) {
    if (!std::isfinite(cx) || !std::isfinite(cy) ||
        !std::isfinite(radius) || !(radius > 0.0) ||
        !std::isfinite(start_angle) || !std::isfinite(sweep))
        return false;
    if (!add_bound_point(bounds,
            cx + radius * std::cos(start_angle),
            cy + radius * std::sin(start_angle)))
        return false;
    if (!add_bound_point(bounds,
            cx + radius * std::cos(start_angle + sweep),
            cy + radius * std::sin(start_angle + sweep)))
        return false;
    const double length = std::fabs(sweep);
    for (int quadrant = 0; quadrant < 4; ++quadrant) {
        const double angle = static_cast<double>(quadrant) * kPi / 2.0;
        const double traveled = sweep >= 0.0
            ? normalize_positive(angle - start_angle)
            : normalize_positive(start_angle - angle);
        if (traveled > 1e-12 && traveled < length - 1e-12 &&
            !add_bound_point(bounds,
                cx + radius * std::cos(angle),
                cy + radius * std::sin(angle)))
            return false;
    }
    return true;
}

bool circular_descriptor_bounds(const CurveDescriptor& curve,
                                const GridPoint& start,
                                const GridPoint& end,
                                const CurveRequest& request,
                                std::optional<GeometryBounds>& bounds) {
    const double x0 = request.transform.decode_x(start.x);
    const double y0 = request.transform.decode_y(start.y);
    const double x1 = request.transform.decode_x(end.x);
    const double y1 = request.transform.decode_y(end.y);
    if (!add_bound_point(bounds, x0, y0) ||
        !add_bound_point(bounds, x1, y1))
        return false;
    if ((curve.flags & (kArcEmpty | kArcPoint)) != 0) return false;
    if ((curve.flags & kArcLine) != 0) return true;

    double cx = 0.0, cy = 0.0, radius = 0.0;
    double start_angle = 0.0, sweep = 0.0;
    if ((curve.flags & kArcIntermediatePoint) != 0) {
        const double xm = curve.values[0];
        const double ym = curve.values[1];
        if (!add_bound_point(bounds, xm, ym)) return false;
        if (x0 == x1 && y0 == y1) {
            cx = (x0 + xm) / 2.0;
            cy = (y0 + ym) / 2.0;
            radius = std::hypot(x0 - cx, y0 - cy);
            if (!(radius > 0.0)) return false;
            start_angle = std::atan2(y0 - cy, x0 - cx);
            sweep = 2.0 * kPi;
        } else {
            if (!circle_from_three(x0, y0, xm, ym, x1, y1,
                                   cx, cy, radius))
                return false;
            start_angle = std::atan2(y0 - cy, x0 - cx);
            const double mid_angle = std::atan2(ym - cy, xm - cx);
            const double end_angle = std::atan2(y1 - cy, x1 - cx);
            const double ccw_mid =
                normalize_positive(mid_angle - start_angle);
            const double ccw_end =
                normalize_positive(end_angle - start_angle);
            sweep = ccw_mid <= ccw_end + 1e-12
                ? ccw_end : ccw_end - 2.0 * kPi;
        }
    } else {
        cx = curve.values[0];
        cy = curve.values[1];
        radius = std::hypot(x1 - cx, y1 - cy);
        if (!(radius > 0.0)) return false;
        start_angle = std::atan2(y0 - cy, x0 - cx);
        const double end_angle = std::atan2(y1 - cy, x1 - cx);
        if (x0 == x1 && y0 == y1) {
            sweep = (curve.flags & kArcCcw)
                ? 2.0 * kPi : -2.0 * kPi;
        } else if ((curve.flags & kArcCcw) != 0) {
            sweep = normalize_positive(end_angle - start_angle);
        } else {
            sweep = -normalize_positive(start_angle - end_angle);
        }
    }
    return add_circle_bounds(bounds, cx, cy, radius, start_angle, sweep);
}

bool bezier_descriptor_bounds(const CurveDescriptor& curve,
                              const GridPoint& start,
                              const GridPoint& end,
                              const CurveRequest& request,
                              std::optional<GeometryBounds>& bounds) {
    if (!add_bound_point(bounds,
            request.transform.decode_x(start.x),
            request.transform.decode_y(start.y)) ||
        !add_bound_point(bounds,
            request.transform.decode_x(end.x),
            request.transform.decode_y(end.y)))
        return false;
    // The two interior control points complete the convex hull with the
    // start/end vertices added above.
    for (size_t i = 0; i < 2; ++i) {
        if (!add_bound_point(bounds, curve.values[2 * i],
                             curve.values[2 * i + 1]))
            return false;
    }
    return true;
}

bool ellipse_descriptor_bounds(const CurveDescriptor& curve,
                               const GridPoint& start,
                               const GridPoint& end,
                               const CurveRequest& request,
                               std::optional<GeometryBounds>& bounds) {
    if ((curve.flags & (kEllipseCenterTo | kEllipseCenterFrom)) != 0)
        return false;
    const double cx = curve.values[0];
    const double cy = curve.values[1];
    const double rotation = curve.values[2];
    const double semi_major = std::fabs(curve.values[3]);
    const double semi_minor = semi_major * std::fabs(curve.values[4]);
    if ((curve.flags & kEllipsePoint) != 0) return false;
    if (!add_bound_point(bounds,
            request.transform.decode_x(start.x),
            request.transform.decode_y(start.y)) ||
        !add_bound_point(bounds,
            request.transform.decode_x(end.x),
            request.transform.decode_y(end.y)))
        return false;
    if ((curve.flags & kEllipseLine) != 0) return true;
    if (!std::isfinite(cx) || !std::isfinite(cy) ||
        !std::isfinite(rotation) || !(semi_major > 0.0) ||
        !(semi_minor > 0.0))
        return false;
    // A rotated ellipse's axis-aligned extent bounds every arc of that ellipse.
    const double cos_rotation = std::cos(rotation);
    const double sin_rotation = std::sin(rotation);
    const double half_x = std::hypot(
        semi_major * cos_rotation, semi_minor * sin_rotation);
    const double half_y = std::hypot(
        semi_major * sin_rotation, semi_minor * cos_rotation);
    return add_bound_point(bounds, cx - half_x, cy - half_y) &&
        add_bound_point(bounds, cx + half_x, cy + half_y);
}


}  // namespace curve_sampling_detail
}  // namespace explorgdb

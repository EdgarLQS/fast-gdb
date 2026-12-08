// src/fast_gdb/reader/geometry/curve_sampling_internal.h
// 曲线采样与包围盒辅助（curve_geometry.cpp 拆分出的私有 TU 之间共用；不安装）。

#ifndef EXPLORGDB_CURVE_SAMPLING_INTERNAL_H
#define EXPLORGDB_CURVE_SAMPLING_INTERNAL_H

#include "curve_geometry.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace explorgdb {
namespace curve_sampling_detail {

struct RealSample {
    double x = 0.0;
    double y = 0.0;
    double t = 0.0;
};

struct BezierNode {
    double x0, y0, x1, y1, x2, y2, x3, y3;
    double t0, t1;
    unsigned depth;
};

double normalize_positive(double angle);
double normalize_signed(double angle);
double effective_error(const CurveRequest& request);
size_t segment_count(double sweep, double radius, const CurveRequest& request);
bool to_grid(double x, double y, double t, const GridPoint& start, const GridPoint& end, const CurveRequest& request, GridPoint& output);
void append_unique(PointSequence& output, const GridPoint& point);
bool append_samples(PointSequence& output, const std::vector<RealSample>& samples, const GridPoint& start, const GridPoint& end, const CurveRequest& request);
std::vector<RealSample> sample_arc_center(double cx, double cy, double radius, double start_angle, double sweep, const CurveRequest& request);
bool circle_from_three(double x0, double y0, double xm, double ym, double x1, double y1, double& cx, double& cy, double& radius);
bool sample_circular(const CurveDescriptor& curve, const GridPoint& start, const GridPoint& end, const CurveRequest& request, std::vector<RealSample>& samples, std::string& error);
double point_line_distance(double x, double y, double x0, double y0, double x1, double y1);
bool sample_bezier(const CurveDescriptor& curve, const GridPoint& start, const GridPoint& end, const CurveRequest& request, std::vector<RealSample>& samples, std::string& error);
bool sample_ellipse(const CurveDescriptor& curve, const GridPoint& start, const GridPoint& end, const CurveRequest& request, std::vector<RealSample>& samples, std::string& error);
bool add_bound_point(std::optional<GeometryBounds>& bounds, double x, double y);
bool add_circle_bounds(std::optional<GeometryBounds>& bounds, double cx, double cy, double radius, double start_angle, double sweep);
bool circular_descriptor_bounds(const CurveDescriptor& curve, const GridPoint& start, const GridPoint& end, const CurveRequest& request, std::optional<GeometryBounds>& bounds);
bool bezier_descriptor_bounds(const CurveDescriptor& curve, const GridPoint& start, const GridPoint& end, const CurveRequest& request, std::optional<GeometryBounds>& bounds);
bool ellipse_descriptor_bounds(const CurveDescriptor& curve, const GridPoint& start, const GridPoint& end, const CurveRequest& request, std::optional<GeometryBounds>& bounds);

}  // namespace curve_sampling_detail
}  // namespace explorgdb

#endif  // EXPLORGDB_CURVE_SAMPLING_INTERNAL_H

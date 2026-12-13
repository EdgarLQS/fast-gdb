#include "../reader_lab.h"

#include <gdal.h>
#include <ogr_api.h>
#include <cmath>
#include <iostream>
#include <map>
#include <memory>

using namespace fast_gdb::unified;

void describe(OGRGeometryH shape, int depth = 0) {
    const auto children = OGR_G_GetGeometryCount(shape);
    std::cout << std::string(depth * 2, ' ') << OGR_G_GetGeometryName(shape);
    if (!children) std::cout << " vertices=" << OGR_G_GetPointCount(shape);
    std::cout << '\n';
    for (int i = 0; i < children; ++i)
        describe(OGR_G_GetGeometryRef(shape, i), depth + 1);
}

using GeometryPtr = std::unique_ptr<void, decltype(&OGR_G_DestroyGeometry)>;
GeometryPtr parse(const Geometry& value) {
    OGRGeometryH shape = nullptr;
    if (value.state != GeometryState::Value || value.wkb.empty() ||
        OGR_G_CreateFromWkbEx(value.wkb.data(), nullptr, &shape, value.wkb.size()) != OGRERR_NONE)
        throw std::runtime_error("expected decodable WKB");
    return GeometryPtr(shape, OGR_G_DestroyGeometry);
}

void shapes(const Dataset& ds, const std::string& layer_name) {
    auto layer = lab::open(ds, layer_name);
    for (auto policy : {CurveReadPolicy::PreserveSource, CurveReadPolicy::Linearize}) {
        Query q;
        q.geometry.curve_policy = policy;
        q.geometry.max_angle_step_degrees = 10;
        q.geometry.max_chord_error = 0.005;
        q.geometry.max_segments_per_curve = 128;
        auto cursor = lab::checked(layer.open_cursor(q));
        auto row = lab::checked(cursor.next());
        if (!row) throw std::runtime_error("empty layer");
        const auto& g = row->geometry;
        if (policy == CurveReadPolicy::PreserveSource && g.source_was_curve &&
            g.state == GeometryState::Unsupported && !g.source_payload.empty()) {
            std::cout << "preserved source bytes=" << g.source_payload.size()
                      << " diagnostic=" << g.diagnostic << '\n';
            continue;
        }
        auto shape = parse(g);
        std::cout << "fid=" << row->fid << " source_curve=" << g.source_was_curve
                  << " linearized=" << g.linearized << " bytes=" << g.wkb.size() << '\n';
        describe(shape.get());
        if (!g.source_was_curve) break;
    }
}

struct Point { std::string name; double x, y; };
using Points = std::map<Fid, Point>;

Points native(const Dataset& ds) {
    auto layer = lab::open(ds, "root_points");
    const auto& fields = layer.schema().fields;
    std::size_t col = 0;
    while (col < fields.size() && fields[col].name != "point_name") ++col;
    if (col == fields.size()) throw std::runtime_error("missing point_name");
    Query q;
    q.attribute_filter = "point_id >= 2";
    q.spatial_filter = Envelope{116.45, 39.89, 116.49, 39.94};
    auto cursor = lab::checked(layer.open_cursor(q));
    Points points;
    while (auto row = lab::checked(cursor.next())) {
        auto shape = parse(row->geometry);
        const auto& value = row->fields.at(col).value;
        if (!value || !points.emplace(row->fid, Point{std::get<std::string>(*value),
                OGR_G_GetX(shape.get(), 0), OGR_G_GetY(shape.get(), 0)}).second)
            throw std::runtime_error("missing name or repeated FID");
    }
    return points;
}

Points reference(const char* path) {
    const char* drivers[] = {"OpenFileGDB", nullptr};
    std::unique_ptr<void, decltype(&GDALClose)> ds(
        GDALOpenEx(path, GDAL_OF_VECTOR | GDAL_OF_READONLY, drivers, nullptr, nullptr),
        GDALClose);
    if (!ds) throw std::runtime_error("cannot open with OpenFileGDB");
    auto layer = GDALDatasetGetLayerByName(ds.get(), "root_points");
    if (!layer || OGR_L_SetAttributeFilter(layer, "point_id >= 2") != OGRERR_NONE)
        throw std::runtime_error("cannot set filter");
    OGR_L_SetSpatialFilterRect(layer, 116.45, 39.89, 116.49, 39.94);
    OGR_L_ResetReading(layer);
    Points points;
    CPLErrorReset();
    while (auto raw = OGR_L_GetNextFeature(layer)) {
        std::unique_ptr<void, decltype(&OGR_F_Destroy)> row(raw, OGR_F_Destroy);
        auto shape = OGR_F_GetGeometryRef(raw);
        const int col = OGR_F_GetFieldIndex(raw, "point_name");
        if (!shape || OGR_G_IsEmpty(shape)) continue;
        if (col < 0 || !OGR_F_IsFieldSetAndNotNull(raw, col) ||
            !points.emplace(OGR_F_GetFID(raw), Point{OGR_F_GetFieldAsString(raw, col),
                OGR_G_GetX(shape, 0), OGR_G_GetY(shape, 0)}).second)
            throw std::runtime_error("missing name or repeated FID");
    }
    if (CPLGetLastErrorType() >= CE_Failure) throw std::runtime_error(CPLGetLastErrorMsg());
    return points;
}

int main(int argc, char** argv) try {
    if (argc != 2 && argc != 3) throw std::runtime_error("usage: ogr_lab <gdb> [shape-layer]");
    GDALAllRegister();
    OpenOptions options;
    options.backend = BackendPreference::FastOnly;
    auto ds = lab::checked(Dataset::open(argv[1], options));
    if (argc == 3) {
        shapes(ds, argv[2]);
        return 0;
    }
    auto left = native(ds);
    auto right = reference(argv[1]);
    if (left.size() != 1 || !left.count(3) || right.size() != left.size())
        throw std::runtime_error("unexpected selection");
    for (const auto& [fid, a] : left) {
        const auto& b = right.at(fid);
        if (a.name != b.name || !(std::hypot(a.x - b.x, a.y - b.y) <= 1e-8))
            throw std::runtime_error("point mismatch");
        std::cout << "match " << fid << " " << a.name << " " << a.x << " " << a.y << '\n';
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}

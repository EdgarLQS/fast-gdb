// 文件说明：fast-gdb 源码实现。
// 实现职责：承载 GDAL OpenFileGDB 回退后端（仅 FAST_GDB_UNIFIED_WITH_GDAL 构建）。

#include "unified_gdal_internal.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(FAST_GDB_UNIFIED_WITH_GDAL)

namespace fast_gdb {
namespace unified {
namespace unified_detail_impl {

namespace {

void ensure_gdal_initialized() {
    static std::once_flag initialized;
    std::call_once(initialized, [] { GDALAllRegister(); });
}

struct GdalCursor final : detail::CursorState {
    GdalCursor(const std::shared_ptr<detail::LayerState>& state,
               const Query& query)
        : CursorState(state, query), projected_fields(query.projected_fields),
          remaining_skip(query.offset), remaining_limit(query.limit),
          limit_enabled(query.limit != 0), include_geometry(query.include_geometry),
          geometry_options(query.geometry) {}

    Result<std::optional<Feature>> read_next() override;
    std::unique_ptr<OGRFeature> next_source();
    Error stop_error() const;

    // 回退时验证 schema 和遍历使用同一个只读 Dataset，先 GDALClose 再归还租约。
    explorgdb::FastReaderLease lease;
    GdalDatasetPtr gdal_dataset{nullptr, GDALClose};
    OGRLayer* gdal_layer = nullptr;
    std::vector<std::string> projected_fields;
    std::vector<GIntBig> ordered_fids;
    std::size_t ordered_index = 0;
    std::uint64_t remaining_skip;
    std::uint64_t remaining_limit;
    bool limit_enabled;
    bool include_geometry;
    GeometryReadOptions geometry_options;
};

std::string format_ogr_temporal(const OGRField& field, bool date, bool time) {
    std::ostringstream stream;
    if (date) {
        stream << std::setfill('0') << std::setw(4) << field.Date.Year << '-'
               << std::setw(2) << static_cast<int>(field.Date.Month) << '-'
               << std::setw(2) << static_cast<int>(field.Date.Day);
    }
    if (time) {
        if (date) stream << ' ';
        int whole_seconds = static_cast<int>(field.Date.Second);
        int milliseconds = static_cast<int>(std::lround(
            (field.Date.Second - whole_seconds) * 1000.0F));
        if (milliseconds >= 1000) {
            ++whole_seconds;
            milliseconds = 0;
        }
        stream << std::setfill('0') << std::setw(2)
               << static_cast<int>(field.Date.Hour) << ':'
               << std::setw(2) << static_cast<int>(field.Date.Minute) << ':'
               << std::setw(2) << whole_seconds;
        if (milliseconds > 0) {
            stream << '.' << std::setw(3) << milliseconds;
        }
    }
    return stream.str();
}

Field map_gdal_field(const OGRFeature& source, int index) {
    if (!source.IsFieldSet(index)) return {};
    if (source.IsFieldNull(index)) {
        return {ValueState::Null, std::nullopt};
    }
    Field field;
    field.state = ValueState::Value;
    const OGRFieldDefn* definition =
        source.GetDefnRef()->GetFieldDefn(index);
    switch (definition->GetType()) {
        case OFTInteger:
            field.value = static_cast<std::int32_t>(
                source.GetFieldAsInteger(index));
            break;
        case OFTInteger64:
            field.value = static_cast<std::int64_t>(
                source.GetFieldAsInteger64(index));
            break;
        case OFTReal:
            field.value = source.GetFieldAsDouble(index);
            break;
        case OFTBinary: {
            int size = 0;
            const auto* bytes = source.GetFieldAsBinary(index, &size);
            field.value = std::vector<std::uint8_t>(
                bytes, bytes + std::max(size, 0));
            break;
        }
        case OFTDate:
            field.value = DateValue{
                format_ogr_temporal(*source.GetRawFieldRef(index), true, false)};
            break;
        case OFTTime:
            field.value = TimeValue{
                format_ogr_temporal(*source.GetRawFieldRef(index), false, true)};
            break;
        case OFTDateTime: {
            const auto* raw = source.GetRawFieldRef(index);
            std::optional<std::int16_t> offset;
            if (raw->Date.TZFlag > 1) {
                offset = static_cast<std::int16_t>(
                    (raw->Date.TZFlag - 100) * 15);
            }
            field.value = DateTimeValue{
                format_ogr_temporal(*raw, true, true), offset};
            break;
        }
        default:
            field.value = std::string(source.GetFieldAsString(index));
            break;
    }
    return field;
}

Result<Geometry> map_gdal_geometry(const OGRFeature& source,
                                   const LayerSchema& schema,
                                   const GeometryReadOptions& options) {
    Geometry result;
    result.srs_wkt = schema.srs_wkt;
    result.backend = GeometryBackend::Gdal;
    const OGRGeometry* geometry = source.GetGeometryRef();
    if (geometry == nullptr) {
        result.state = GeometryState::Null;
        return result;
    }
    result.source_was_curve = geometry->hasCurveGeometry(TRUE);
    result.type = static_cast<std::uint32_t>(geometry->getGeometryType());
    result.has_z = wkbHasZ(geometry->getGeometryType());
    result.has_m = wkbHasM(geometry->getGeometryType());
    if (result.source_was_curve &&
        options.curve_policy == CurveReadPolicy::Reject) {
        result.state = GeometryState::Unsupported;
        result.diagnostic = "curve geometry rejected by query policy";
        return result;
    }
    if (geometry->IsEmpty()) {
        result.state = GeometryState::Empty;
        return result;
    }
    const OGRGeometry* output_geometry = geometry;
    std::unique_ptr<OGRGeometry> linearized_geometry;
    if (result.source_was_curve &&
        options.curve_policy == CurveReadPolicy::Linearize) {
        if (options.max_chord_error != 0.0 ||
            options.max_segments_per_curve != 0) {
            result.state = GeometryState::Unsupported;
            result.diagnostic =
                "OpenFileGDB linearization cannot enforce chord-error or segment-count limits";
            return result;
        }
        if (!std::isfinite(options.max_angle_step_degrees) ||
            options.max_angle_step_degrees <= 0.0 ||
            options.max_angle_step_degrees > 180.0) {
            result.state = GeometryState::Unsupported;
            result.diagnostic =
                "invalid GDAL max_angle_step_degrees value";
            return result;
        }
        linearized_geometry.reset(
            geometry->getLinearGeometry(options.max_angle_step_degrees));
        if (!linearized_geometry) {
            return make_error(ErrorCode::ReadFailed,
                              "OpenFileGDB curve linearization failed");
        }
        output_geometry = linearized_geometry.get();
        result.linearized = true;
        result.linearization_max_angle_step_degrees =
            options.max_angle_step_degrees;
    }
    const auto size = output_geometry->WkbSize();
    result.wkb.resize(size);
    if (output_geometry->exportToWkb(wkbNDR, result.wkb.data(),
                                     wkbVariantIso) != OGRERR_NONE) {
        return make_error(ErrorCode::ReadFailed,
                          "OpenFileGDB geometry WKB export failed");
    }
    result.state = GeometryState::Value;
    return result;
}

Result<Feature> map_gdal_feature(const OGRFeature& source,
                                 const LayerSchema& schema,
                                 const GeometryReadOptions& options,
                                 bool include_geometry,
                                 const std::vector<std::string>* projection) {
    Feature feature;
    feature.fid = static_cast<Fid>(source.GetFID());
    feature.fields.reserve(schema.fields.size());
    for (int i = 0; i < source.GetFieldCount(); ++i) {
        const auto index = static_cast<std::size_t>(i);
        if (index >= schema.fields.size()) {
            return make_error(ErrorCode::SchemaMismatch,
                              "OpenFileGDB field count differs from frozen schema");
        }
        const bool selected = projection == nullptr ||
            std::find(projection->begin(), projection->end(),
                      schema.fields[index].name) != projection->end();
        feature.fields.push_back(
            selected ? map_gdal_field(source, i) : Field{});
    }
    if (include_geometry) {
        auto geometry = map_gdal_geometry(source, schema, options);
        if (!geometry) return geometry.error();
        feature.geometry = std::move(geometry).value();
    } else {
        feature.geometry.state = GeometryState::NotRequested;
        feature.geometry.backend = GeometryBackend::Gdal;
        feature.geometry.srs_wkt = schema.srs_wkt;
        feature.geometry.diagnostic = "geometry was not requested";
    }
    return feature;
}

std::unique_ptr<OGRFeature> GdalCursor::next_source() {
    if (!ordered_fids.empty()) {
        if (ordered_index >= ordered_fids.size()) return nullptr;
        return std::unique_ptr<OGRFeature>(
            gdal_layer->GetFeature(ordered_fids[ordered_index++]));
    }
    return std::unique_ptr<OGRFeature>(gdal_layer->GetNextFeature());
}

Error GdalCursor::stop_error() const {
    if (deadline && std::chrono::steady_clock::now() >= *deadline) {
        return make_error(ErrorCode::DeadlineExceeded,
                          "OpenFileGDB read deadline exceeded");
    }
    if (cancel_requested && cancel_requested()) {
        return make_error(ErrorCode::Cancelled, "OpenFileGDB read cancelled");
    }
    return {};
}

Result<std::optional<Feature>> GdalCursor::read_next() {
    if (auto error = stop_error()) return error;
    while (remaining_skip > 0) {
        CPLErrorReset();
        auto skipped = next_source();
        if (!skipped) {
            if (CPLGetLastErrorType() >= CE_Failure) {
                return gdal_error(ErrorCode::ReadFailed,
                                  "OpenFileGDB feature skip failed");
            }
            return std::optional<Feature>{};
        }
        if (auto error = stop_error()) return error;
        --remaining_skip;
    }
    if (limit_enabled && remaining_limit == 0) {
        return std::optional<Feature>{};
    }
    CPLErrorReset();
    auto source = next_source();
    if (!source) {
        if (CPLGetLastErrorType() >= CE_Failure) {
            return gdal_error(ErrorCode::ReadFailed,
                              "OpenFileGDB feature read failed");
        }
        return std::optional<Feature>{};
    }
    if (auto error = stop_error()) return error;
    if (limit_enabled) --remaining_limit;
    auto feature = map_gdal_feature(
        *source, layer_state->snapshot->schema, geometry_options,
        include_geometry,
        projected_fields.empty() ? nullptr : &projected_fields);
    if (!feature) return feature.error();
    return std::optional<Feature>{std::move(feature).value()};
}

}  // namespace

Result<Feature> read_gdal_feature_by_fid(
        const std::shared_ptr<detail::LayerState>& state, Fid fid) {
    auto dataset = open_openfilegdb(
        state->dataset->source.normalized_uri,
        state->dataset->options.include_system_tables);
    if (!dataset) {
        return gdal_error(ErrorCode::OpenFailed,
                          "OpenFileGDB Dataset open failed");
    }
    CPLErrorReset();
    OGRLayer* layer = open_gdal_layer_by_path(
        *dataset, state->snapshot->path, state->snapshot->name);
    if (!layer) {
        return gdal_error(ErrorCode::LayerNotFound,
                          "OpenFileGDB Layer open failed");
    }
    CPLErrorReset();
    std::unique_ptr<OGRFeature> feature(layer->GetFeature(fid));
    if (!feature) {
        if (CPLGetLastErrorType() >= CE_Failure) {
            return gdal_error(ErrorCode::ReadFailed,
                              "OpenFileGDB feature read failed");
        }
        return make_error(ErrorCode::FeatureNotFound, "FID does not exist");
    }
    return map_gdal_feature(
        *feature, state->snapshot->schema, GeometryReadOptions{}, true, nullptr);
}

CursorResult open_gdal_cursor(
        const std::shared_ptr<detail::LayerState>& state, const Query& query,
        GdalCursorMode mode) {
    auto cursor_state = std::make_shared<GdalCursor>(state, query);
    if (mode == GdalCursorMode::QueryFallback) {
        auto lease = acquire_fast_reader_lease(
            state->dataset->source.normalized_uri);
        if (!lease) return lease.error();
        if (lease.value().generation() != state->dataset->consistency.generation) {
            return make_error(ErrorCode::SourceChanged,
                              "Dataset generation expired before GDAL fallback");
        }
        cursor_state->lease = std::move(lease).value();
    }

    cursor_state->gdal_dataset = open_openfilegdb(
        state->dataset->source.normalized_uri,
        state->dataset->options.include_system_tables);
    if (!cursor_state->gdal_dataset) {
        return gdal_error(ErrorCode::OpenFailed,
                          "OpenFileGDB Dataset open failed");
    }
    CPLErrorReset();
    cursor_state->gdal_layer = open_gdal_layer_by_path(
        *cursor_state->gdal_dataset, state->snapshot->path, state->snapshot->name);
    if (!cursor_state->gdal_layer) {
        return gdal_error(ErrorCode::LayerNotFound,
                          "OpenFileGDB Layer open failed");
    }
    const auto& schema = state->snapshot->schema;
    if (mode != GdalCursorMode::Direct) {
        const auto candidate = freeze_gdal_schema(*cursor_state->gdal_layer);
        if (!schemas_compatible(schema, candidate)) {
            return make_error(
                ErrorCode::SchemaMismatch,
                "OpenFileGDB fallback schema differs from frozen schema "
                "(geometry types " +
                    std::to_string(schema.geometry_type) + " vs " +
                    std::to_string(candidate.geometry_type) + ")");
        }
        // 仅覆盖本次游标的报告，保留原有 Layer 和 Dataset 快照。
        cursor_state->report.selected = Backend::GdalOpenFileGDB;
        cursor_state->report.reason = RouteReason::FastCapabilityGap;
        cursor_state->report.fallback_reason = FailureKind::UnsupportedQuery;
        if (mode == GdalCursorMode::UnverifiedConcurrentRead) {
            cursor_state->report.fallback_reason = FailureKind::CapabilityGap;
            cursor_state->consistency.consistency =
                Consistency::UnverifiedConcurrentRead;
        }
    }
    if (!query.attribute_filter.empty() &&
        (CPLErrorReset(),
         cursor_state->gdal_layer->SetAttributeFilter(
             query.attribute_filter.c_str())) != OGRERR_NONE) {
        return gdal_error(ErrorCode::Unsupported,
                          "OpenFileGDB attribute filter rejected");
    }
    if (query.spatial_filter) {
        const auto& box = *query.spatial_filter;
        CPLErrorReset();
        cursor_state->gdal_layer->SetSpatialFilterRect(
            box.xmin, box.ymin, box.xmax, box.ymax);
        if (CPLGetLastErrorType() >= CE_Failure) {
            return gdal_error(ErrorCode::Unsupported,
                              "OpenFileGDB spatial filter rejected");
        }
    }
    if (query.attribute_filter.empty() && !query.spatial_filter &&
        (!query.projected_fields.empty() || !query.include_geometry)) {
        std::vector<std::string> ignored_names;
        if (!query.projected_fields.empty()) {
            for (const auto& field : schema.fields) {
                if (std::find(query.projected_fields.begin(),
                              query.projected_fields.end(),
                              field.name) == query.projected_fields.end()) {
                    ignored_names.push_back(field.name);
                }
            }
        }
        if (!query.include_geometry) {
            ignored_names.emplace_back("OGR_GEOMETRY");
        }
        std::vector<const char*> ignored;
        ignored.reserve(ignored_names.size() + 1);
        for (const auto& field : ignored_names) {
            ignored.push_back(field.c_str());
        }
        ignored.push_back(nullptr);
        if (!ignored_names.empty() &&
            cursor_state->gdal_layer->TestCapability(OLCIgnoreFields)) {
            CPLErrorReset();
            if (cursor_state->gdal_layer->SetIgnoredFields(
                    ignored.data()) != OGRERR_NONE) {
                return gdal_error(ErrorCode::Unsupported,
                                  "OpenFileGDB projection rejected");
            }
        }
    }
    if (query.order == ResultOrder::FidAscending) {
        CPLErrorReset();
        while (true) {
            if (auto error = cursor_state->stop_error()) return error;
            auto feature = std::unique_ptr<OGRFeature>(
                cursor_state->gdal_layer->GetNextFeature());
            if (!feature) break;
            if (cursor_state->ordered_fids.size() >=
                query.max_ordered_fid_bytes / sizeof(Fid)) {
                return make_error(
                    ErrorCode::ResultLimitExceeded,
                    "ordered FID materialization exceeds byte budget");
            }
            cursor_state->ordered_fids.push_back(feature->GetFID());
        }
        if (CPLGetLastErrorType() >= CE_Failure) {
            return gdal_error(ErrorCode::ReadFailed,
                              "OpenFileGDB FID materialization failed");
        }
        std::sort(cursor_state->ordered_fids.begin(),
                  cursor_state->ordered_fids.end());
    }
    cursor_state->query_report.execution_path =
        query.order == ResultOrder::FidAscending
            ? "gdal/openfilegdb/fid_ascending"
            : "gdal/openfilegdb/native";
    return std::shared_ptr<detail::CursorState>(std::move(cursor_state));
}

GdalDatasetPtr open_openfilegdb(
        const std::string& uri, bool include_system_tables) {
    ensure_gdal_initialized();
    CPLErrorReset();
    const char* allowed[] = {"OpenFileGDB", nullptr};
    const char* list_all_tables[] = {"LIST_ALL_TABLES=YES", nullptr};
    return {static_cast<GDALDataset*>(GDALOpenEx(
        uri.c_str(), GDAL_OF_VECTOR | GDAL_OF_READONLY,
        allowed, include_system_tables ? list_all_tables : nullptr, nullptr)),
        GDALClose};
}

Error gdal_error(ErrorCode code, std::string prefix) {
    const auto error_number = CPLGetLastErrorNo();
    if (error_number != 0) {
        prefix += ": ";
        prefix += "GDAL error ";
        prefix += std::to_string(error_number);
    }
    return make_error(code, std::move(prefix));
}

Error populate_gdal_groups(
        detail::DatasetState& state,
        const std::shared_ptr<GDALGroup>& group,
        const std::string& path) {
    if (!group) return {};
    CPLErrorReset();
    const auto layer_names = group->GetVectorLayerNames();
    if (CPLGetLastErrorType() >= CE_Failure) {
        return gdal_error(ErrorCode::ReadFailed,
                          "OpenFileGDB Group Layer enumeration failed");
    }
    for (const auto& name : layer_names) {
        if (state.options.include_system_tables ||
            !is_system_layer(name)) {
            index_group_layer(
                state, name,
                path == "/" ? "/" + name : path + "/" + name);
        }
    }
    CPLErrorReset();
    const auto group_names = group->GetGroupNames();
    if (CPLGetLastErrorType() >= CE_Failure) {
        return gdal_error(ErrorCode::ReadFailed,
                          "OpenFileGDB Group enumeration failed");
    }
    for (const auto& name : group_names) {
        const auto child_path =
            path == "/" ? "/" + name : path + "/" + name;
        index_group(state, child_path);
        CPLErrorReset();
        auto child = group->OpenGroup(name);
        if (!child || CPLGetLastErrorType() >= CE_Failure) {
            return gdal_error(ErrorCode::ReadFailed,
                              "OpenFileGDB Group open failed");
        }
        if (auto error = populate_gdal_groups(
                state, child, child_path)) {
            return error;
        }
    }
    return {};
}

Error load_gdal_dataset(detail::DatasetState& state) {
    auto dataset = open_openfilegdb(
        state.source.normalized_uri, state.options.include_system_tables);
    if (!dataset) {
        return gdal_error(ErrorCode::OpenFailed,
                          "OpenFileGDB Dataset open failed");
    }
    for (int i = 0; i < dataset->GetLayerCount(); ++i) {
        OGRLayer* layer = dataset->GetLayer(i);
        if (layer) state.layer_names.push_back(layer->GetName());
    }
    if (auto error = populate_gdal_groups(state, dataset->GetRootGroup(), "/")) {
        return error;
    }
    state.metadata = public_gdal_workspace_metadata(*dataset, state);
    return {};
}

OGRLayer* open_gdal_layer_by_path(GDALDataset& dataset,
                                  std::string_view path,
                                  std::string_view fallback_name) {
    if (path.empty() || path.front() != '/') return nullptr;
    auto group = dataset.GetRootGroup();
    if (!group) {
        return path.find('/', 1) == std::string_view::npos
            ? dataset.GetLayerByName(std::string(fallback_name).c_str())
            : nullptr;
    }
    std::size_t offset = 1;
    while (offset < path.size()) {
        const auto next = path.find('/', offset);
        const auto segment = std::string(path.substr(
            offset, next == std::string_view::npos
                        ? path.size() - offset : next - offset));
        if (next == std::string_view::npos) {
            return group->OpenVectorLayer(segment);
        }
        group = group->OpenGroup(segment);
        if (!group) return nullptr;
        offset = next + 1;
    }
    return nullptr;
}
}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb

#endif  // FAST_GDB_UNIFIED_WITH_GDAL

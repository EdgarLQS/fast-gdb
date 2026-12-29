// 将原生属性、几何和零基行号转换为拥有独立数据的 Unified 要素。

#include "unified_internal.h"
#include "ole_date.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace fast_gdb {
namespace unified {
namespace unified_detail_impl {

Field map_field(const explorgdb::FieldDescriptor& descriptor,
                const explorgdb::FeatureRecord& record,
                std::size_t source_index) {
    if (!record.materialized_fields.empty() &&
        (source_index >= record.materialized_fields.size() ||
         record.materialized_fields[source_index] == 0)) {
        return {};
    }
    if (source_index >= record.field_values.size()) {
        return {};
    }
    const auto& source = record.field_values[source_index];
    if (std::holds_alternative<std::nullptr_t>(source)) {
        return {ValueState::Null, std::nullopt};
    }
    Field result;
    result.state = ValueState::Value;
    if (const auto* value = std::get_if<std::int32_t>(&source)) {
        result.value = *value;
    } else if (const auto* value = std::get_if<std::int64_t>(&source)) {
        result.value = *value;
    } else if (const auto* value = std::get_if<double>(&source)) {
        if (descriptor.type == explorgdb::FieldType::Date) {
            result.value = DateValue{explorgdb::ole_date_only(*value)};
        } else if (descriptor.type == explorgdb::FieldType::Time) {
            result.value = TimeValue{explorgdb::ole_time_only(*value)};
        } else if (descriptor.type == explorgdb::FieldType::DateTime) {
            result.value = DateTimeValue{
                explorgdb::ole_datetime(*value), std::nullopt};
        } else {
            result.value = *value;
        }
    } else if (const auto* value =
                   std::get_if<explorgdb::DateTimeOffsetValue>(&source)) {
        result.value = DateTimeValue{
            explorgdb::ole_datetime(value->date), value->offset_minutes};
    } else if (const auto* value = std::get_if<std::string>(&source)) {
        result.value = *value;
    } else if (const auto* value =
                   std::get_if<std::vector<std::uint8_t>>(&source)) {
        result.value = *value;
    }
    return result;
}

MultiPatch public_multipatch(const explorgdb::MultiPatchModel& source) {
    MultiPatch value;
    value.present = source.present;
    value.structure_complete = source.structure_complete;
    value.format_marker = source.format_marker;
    value.bbox_header = source.bbox_header;
    value.opaque_tail_bytes = source.opaque_tail_bytes;
    value.vertices.reserve(source.vertices.size());
    for (const auto& vertex : source.vertices) {
        value.vertices.push_back(
            {vertex.x, vertex.y, vertex.z, vertex.m, vertex.grid_x,
             vertex.grid_y});
    }
    value.parts.reserve(source.parts.size());
    for (const auto& part : source.parts) {
        value.parts.push_back({static_cast<MultiPatchPartType>(part.type),
                               part.raw_type, part.vertex_offset,
                               part.vertex_count, part.triangle_count});
    }
    value.ring_groups.reserve(source.ring_groups.size());
    for (const auto& group : source.ring_groups) {
        MultiPatchRingGroup mapped;
        mapped.encoding =
            static_cast<MultiPatchRingEncoding>(group.encoding);
        mapped.part_indices = group.part_indices;
        value.ring_groups.push_back(std::move(mapped));
    }
    return value;
}

Geometry map_geometry(explorgdb::GeometryValue&& source) {
    Geometry geometry;
    geometry.type = source.geometry_type;
    geometry.srid = source.srid;
    geometry.has_z = source.has_z;
    geometry.has_m = source.has_m;
    geometry.wkb = std::move(source.wkb);
    geometry.source_payload = std::move(source.source_payload);
    if (source.multipatch) {
        geometry.multipatch = public_multipatch(*source.multipatch);
    }
    geometry.source_was_curve = source.source_was_curve;
    geometry.linearized = source.linearized;
    geometry.linearization_max_chord_error =
        source.linearization_max_chord_error;
    geometry.linearization_max_angle_step_degrees =
        source.linearization_max_angle_step_degrees;
    geometry.linearization_max_segments_per_curve =
        source.linearization_max_segments_per_curve;
    geometry.diagnostic = std::move(source.diagnostic);
    switch (source.backend) {
        case explorgdb::GeometryBackend::FastGdb:
            geometry.backend = GeometryBackend::FastGdb;
            break;
        case explorgdb::GeometryBackend::BuiltinCurve:
            geometry.backend = GeometryBackend::BuiltinCurve;
            break;
        case explorgdb::GeometryBackend::Gdal:
            geometry.backend = GeometryBackend::Gdal;
            break;
        case explorgdb::GeometryBackend::Reject:
            geometry.backend = GeometryBackend::Reject;
            break;
    }
    switch (source.source_payload_state) {
        case explorgdb::GeometrySourcePayloadState::NotPresent:
            geometry.source_payload_state =
                GeometrySourcePayloadState::NotPresent;
            break;
        case explorgdb::GeometrySourcePayloadState::Preserved:
            geometry.source_payload_state =
                GeometrySourcePayloadState::Preserved;
            break;
        case explorgdb::GeometrySourcePayloadState::LimitExceeded:
            geometry.source_payload_state =
                GeometrySourcePayloadState::LimitExceeded;
            break;
    }
    if (source.status == explorgdb::GeometryStatus::NotRequested) {
        geometry.state = GeometryState::NotRequested;
    } else if (source.status == explorgdb::GeometryStatus::Null) {
        geometry.state = GeometryState::Null;
    } else if (source.status == explorgdb::GeometryStatus::Empty) {
        geometry.state = GeometryState::Empty;
    } else if (source.status == explorgdb::GeometryStatus::Valid) {
        geometry.state = geometry.wkb.empty()
            ? GeometryState::Null : GeometryState::Value;
    } else if (source.source_payload_state !=
               explorgdb::GeometrySourcePayloadState::NotPresent) {
        geometry.state = GeometryState::Unsupported;
    } else {
        geometry.state = GeometryState::Unset;
    }
    return geometry;
}

Result<Feature> map_feature(explorgdb::QueryFeature&& source,
                            const detail::LayerStateSnapshot& state,
                            const explorgdb::Layer& layer) {
    if (!same_fast_field_schema(state.source_fields, layer.fields()) ||
        state.source_field_indices.size() != state.schema.fields.size()) {
        return make_error(
            ErrorCode::SchemaMismatch,
            "Reader schema differs from the frozen Layer schema");
    }
    if (source.record.materialized_fields.empty() &&
        source.record.field_values.size() != layer.fields().size()) {
        return make_error(
            ErrorCode::ReadFailed,
            "Reader returned a record with a mismatched field count");
    }
    if (!source.record.materialized_fields.empty() &&
        source.record.materialized_fields.size() != layer.fields().size()) {
        return make_error(
            ErrorCode::ReadFailed,
            "Reader returned an invalid field materialization map");
    }
    Feature feature;
    feature.fid = static_cast<Fid>(source.fid) + 1;
    feature.fields.reserve(state.source_field_indices.size());
    const auto& descriptors = layer.fields();
    for (const auto source_index : state.source_field_indices) {
        if (source_index >= descriptors.size() ||
            (!source.record.materialized_fields.empty() &&
             source.record.materialized_fields[source_index] != 0 &&
             source_index >= source.record.field_values.size())) {
            return make_error(
                ErrorCode::ReadFailed,
                "Reader field mapping is outside the returned record");
        }
        feature.fields.push_back(
            map_field(descriptors[source_index], source.record, source_index));
    }
    feature.geometry = map_geometry(std::move(source.geometry));
    feature.geometry.srs_wkt = state.schema.srs_wkt;
    return feature;
}

}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb

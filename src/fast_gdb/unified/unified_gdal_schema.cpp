// 文件说明：fast-gdb 源码实现。
// 实现职责：OpenFileGDB 后端的结构、元数据与 schema 映射。

#include "unified_gdal_internal.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#if defined(FAST_GDB_UNIFIED_WITH_GDAL)

namespace fast_gdb {
namespace unified {
namespace unified_detail_impl {

std::string gdal_field_value(const OGRField& value, OGRFieldType type) {
    if (OGR_RawField_IsUnset(&value)) return {};
    switch (type) {
        case OFTInteger: return std::to_string(value.Integer);
        case OFTInteger64: return std::to_string(value.Integer64);
        case OFTReal: {
            std::ostringstream stream;
            stream << std::setprecision(
                std::numeric_limits<double>::max_digits10) << value.Real;
            return stream.str();
        }
        case OFTString:
            return value.String == nullptr ? std::string{} : value.String;
        default:
            return {};
    }
}

std::string gdal_domain_type(OGRFieldDomainType type) {
    switch (type) {
        case OFDT_CODED: return "coded";
        case OFDT_RANGE: return "range";
        case OFDT_GLOB: return "glob";
    }
    return "unknown";
}

std::string gdal_domain_split_policy(OGRFieldDomainSplitPolicy policy) {
    switch (policy) {
        case OFDSP_DEFAULT_VALUE: return "default_value";
        case OFDSP_DUPLICATE: return "duplicate";
        case OFDSP_GEOMETRY_RATIO: return "geometry_ratio";
    }
    return "unknown";
}

std::string gdal_domain_merge_policy(OGRFieldDomainMergePolicy policy) {
    switch (policy) {
        case OFDMP_DEFAULT_VALUE: return "default_value";
        case OFDMP_SUM: return "sum";
        case OFDMP_GEOMETRY_WEIGHTED: return "geometry_weighted";
    }
    return "unknown";
}

DomainMetadata public_domain(const OGRFieldDomain& source) {
    DomainMetadata value;
    value.name = source.GetName();
    value.type = gdal_domain_type(source.GetDomainType());
    value.field_type = OGRFieldDefn::GetFieldTypeName(source.GetFieldType());
    value.description = source.GetDescription();
    value.merge_policy = gdal_domain_merge_policy(source.GetMergePolicy());
    value.split_policy = gdal_domain_split_policy(source.GetSplitPolicy());
    if (const auto* coded = dynamic_cast<const OGRCodedFieldDomain*>(&source)) {
        for (const OGRCodedValue* item = coded->GetEnumeration();
             item != nullptr && item->pszCode != nullptr; ++item) {
            value.coded_values.push_back({
                item->pszCode, item->pszValue == nullptr ? "" : item->pszValue});
        }
    } else if (const auto* range =
                   dynamic_cast<const OGRRangeFieldDomain*>(&source)) {
        bool inclusive = false;
        value.min_value = gdal_field_value(
            range->GetMin(inclusive), source.GetFieldType());
        value.max_value = gdal_field_value(
            range->GetMax(inclusive), source.GetFieldType());
    } else if (const auto* glob =
                   dynamic_cast<const OGRGlobFieldDomain*>(&source)) {
        value.raw_xml = glob->GetGlob();
    }
    return value;
}

std::string join_names(const std::vector<std::string>& names) {
    std::string result;
    for (const auto& name : names) {
        if (!result.empty()) result += ",";
        result += name;
    }
    return result;
}

std::string gdal_relationship_cardinality(
        GDALRelationshipCardinality cardinality) {
    switch (cardinality) {
        case GRC_ONE_TO_ONE: return "one-to-one";
        case GRC_ONE_TO_MANY: return "one-to-many";
        case GRC_MANY_TO_ONE: return "many-to-one";
        case GRC_MANY_TO_MANY: return "many-to-many";
    }
    return "unknown";
}

std::string gdal_relationship_type(GDALRelationshipType type) {
    switch (type) {
        case GRT_COMPOSITE: return "composite";
        case GRT_ASSOCIATION: return "association";
        case GRT_AGGREGATION: return "aggregation";
    }
    return "unknown";
}

bool driver_supports_metadata(GDALDataset& dataset,
                              const char* capability) {
    auto* driver = const_cast<GDALDriver*>(dataset.GetDriver());
    const char* value = driver == nullptr
        ? nullptr : driver->GetMetadataItem(capability);
    return value != nullptr && CPLTestBool(value) != 0;
}

void append_gdal_raw_metadata(GDALMajorObject& object,
                              std::string kind,
                              std::string identifier,
                              std::vector<RawMetadataPayload>& output) {
    const auto append_entries = [&kind, &identifier, &output](
                                    std::string domain,
                                    CSLConstList items) {
        for (int index = 0; index < CSLCount(items); ++index) {
            const char* entry = CSLGetField(items, index);
            if (entry == nullptr) continue;
            output.push_back({kind + ":" + domain, identifier, entry, {}});
        }
    };
    append_entries("default", object.GetMetadata());
    char** domains = object.GetMetadataDomainList();
    if (domains == nullptr) return;
    for (int domain_index = 0; domain_index < CSLCount(domains); ++domain_index) {
        const char* domain = CSLGetField(domains, domain_index);
        if (domain == nullptr || *domain == '\0') continue;
        append_entries(domain, object.GetMetadata(domain));
    }
    CSLDestroy(domains);
}

WorkspaceMetadataSnapshot public_gdal_workspace_metadata(
        GDALDataset& dataset,
        const detail::DatasetState& state) {
    WorkspaceMetadataSnapshot result;
    const auto domain_names = dataset.GetFieldDomainNames();
    const bool supports_domains = driver_supports_metadata(
        dataset, GDAL_DCAP_FIELD_DOMAINS);
    result.domains.source = MetadataSource::GdalOpenFileGDB;
    result.domains.status = domain_names.empty()
        ? (supports_domains ? MetadataStatus::Empty
                            : MetadataStatus::Unsupported)
        : MetadataStatus::Available;
    if (result.domains.status == MetadataStatus::Unsupported) {
        result.domains.diagnostic =
            "OpenFileGDB does not advertise field-domain reading for this source";
    }
    for (const auto& name : domain_names) {
        const OGRFieldDomain* domain = dataset.GetFieldDomain(name);
        if (domain == nullptr) continue;
        result.domains.value.push_back(public_domain(*domain));
    }
    if (result.domains.status == MetadataStatus::Available &&
        result.domains.value.empty()) {
        result.domains.status = MetadataStatus::Empty;
    }

    const auto relationship_names = dataset.GetRelationshipNames();
    const bool supports_relationships = driver_supports_metadata(
        dataset, GDAL_DCAP_RELATIONSHIPS);
    result.relationships.source = MetadataSource::GdalOpenFileGDB;
    result.relationships.status = relationship_names.empty()
        ? (supports_relationships ? MetadataStatus::Empty
                                  : MetadataStatus::Unsupported)
        : MetadataStatus::Available;
    if (result.relationships.status == MetadataStatus::Unsupported) {
        result.relationships.diagnostic =
            "OpenFileGDB does not advertise relationship reading for this source";
    } else {
        result.relationships.diagnostic =
            "GDAL relationship records do not expose FileGDB UUIDs or raw XML attributes";
    }
    for (const auto& name : relationship_names) {
        const auto* relationship = dataset.GetRelationship(name);
        if (relationship == nullptr) continue;
        RelationshipClassMetadata value;
        value.name = name;
        value.type =
            gdal_relationship_type(relationship->GetType());
        value.origin_class_names.push_back(relationship->GetLeftTableName());
        value.origin_class_paths.push_back(relationship->GetLeftTableName());
        value.destination_class_names.push_back(relationship->GetRightTableName());
        value.destination_class_paths.push_back(relationship->GetRightTableName());
        value.cardinality =
            gdal_relationship_cardinality(relationship->GetCardinality());
        const auto& left_fields = relationship->GetLeftTableFields();
        const auto& right_fields = relationship->GetRightTableFields();
        value.origin_primary_key = join_names(left_fields);
        value.destination_foreign_key = join_names(right_fields);
        const auto pair_count = std::min(left_fields.size(), right_fields.size());
        for (std::size_t index = 0; index < pair_count; ++index) {
            value.keys.push_back({
                left_fields[index], right_fields[index], "gdal_left_right_pair"});
        }
        for (std::size_t index = pair_count; index < left_fields.size(); ++index) {
            value.keys.push_back(
                {left_fields[index], {}, "gdal_left_table"});
        }
        for (std::size_t index = pair_count; index < right_fields.size(); ++index) {
            value.keys.push_back(
                {{}, right_fields[index], "gdal_right_table"});
        }
        value.is_composite = relationship->GetType() == GRT_COMPOSITE;
        value.is_containment = value.is_composite;
        value.forward_label = relationship->GetForwardPathLabel();
        value.backward_label = relationship->GetBackwardPathLabel();
        result.relationships.value.push_back(std::move(value));
    }
    if (result.relationships.status == MetadataStatus::Available &&
        result.relationships.value.empty()) {
        result.relationships.status = MetadataStatus::Empty;
    }
    result.attachments.source = MetadataSource::GdalOpenFileGDB;
    result.attachments.status = MetadataStatus::Unsupported;
    result.attachments.diagnostic =
        "OpenFileGDB OGR relationships do not expose the ArcGIS attachment flag, UUIDs, or raw Definition XML";
    result.catalog_relationships.source = MetadataSource::GdalOpenFileGDB;
    result.catalog_relationships.status = MetadataStatus::Unsupported;
    result.catalog_relationships.diagnostic =
        "FastGdb system-catalog relationship audit is not exposed by the GDAL adapter";

    result.feature_datasets.source = MetadataSource::GdalOpenFileGDB;
    for (const auto& group : state.groups) {
        FeatureDatasetMetadata feature_dataset;
        feature_dataset.name = group.name;
        feature_dataset.path = group.path;
        const auto members = state.layers_by_group.find(group.path);
        if (members != state.layers_by_group.end()) {
            feature_dataset.members = members->second;
        }
        result.feature_datasets.value.push_back(std::move(feature_dataset));
    }
    result.feature_datasets.status = result.feature_datasets.value.empty()
        ? MetadataStatus::Empty : MetadataStatus::Available;
    result.system_table_audit.source = MetadataSource::GdalOpenFileGDB;
    result.system_table_audit.status = MetadataStatus::Unsupported;
    result.system_table_audit.diagnostic =
        "system-table audit is available only from the FastGdb reader";
    result.catalog_objects.source = MetadataSource::GdalOpenFileGDB;
    result.catalog_objects.status = CatalogInventoryStatus::Unsupported;
    result.catalog_objects.diagnostic =
        "OpenFileGDB does not expose the complete GDB_Items row attributes through the OGR API";
    append_gdal_raw_metadata(
        dataset, "gdal_dataset_metadata", state.source.normalized_uri,
        result.raw_payloads);
    return result;
}

LayerMetadataSnapshot public_gdal_layer_metadata(
        GDALDataset& dataset,
        OGRLayer& layer,
        const detail::LayerState& state) {
    LayerMetadataSnapshot result;
    result.name = state.snapshot->name;
    result.path = state.snapshot->path;
    result.definition.source = MetadataSource::GdalOpenFileGDB;
    result.definition.status = MetadataStatus::Unsupported;
    result.definition.diagnostic =
        "OpenFileGDB does not expose the complete FileGDB layer definition through the OGR API";
    result.definition.value.name = state.snapshot->name;
    result.definition.value.path = state.snapshot->path;
    append_gdal_raw_metadata(
        layer, "gdal_layer_metadata", state.snapshot->path, result.raw_payloads);
    for (const auto& payload : result.raw_payloads) {
        if (payload.kind == "gdal_layer_metadata:xml:ESRI") {
            result.definition.status = MetadataStatus::Available;
            result.definition.diagnostic.clear();
            break;
        }
    }

    result.field_domains.source = MetadataSource::GdalOpenFileGDB;
    const bool supports_domains = driver_supports_metadata(
        dataset, GDAL_DCAP_FIELD_DOMAINS);
    result.field_domains.status = supports_domains
        ? MetadataStatus::Empty : MetadataStatus::Unsupported;
    if (!supports_domains) {
        result.field_domains.diagnostic =
            "OpenFileGDB does not advertise field-domain reading for this source";
    }
    for (const auto& field : state.snapshot->schema.fields) {
        if (!field.domain_name || field.domain_name->empty()) continue;
        FieldDomainBinding binding;
        binding.field_name = field.name;
        binding.domain_name = *field.domain_name;
        if (const auto* domain = dataset.GetFieldDomain(binding.domain_name)) {
            binding.domain = public_domain(*domain);
        }
        result.field_domains.value.push_back(std::move(binding));
    }
    if (supports_domains && !result.field_domains.value.empty()) {
        result.field_domains.status = MetadataStatus::Available;
    }

    result.subtypes.source = MetadataSource::GdalOpenFileGDB;
    result.subtypes.status = MetadataStatus::Unsupported;
    result.subtypes.diagnostic =
        "ArcGIS subtype field defaults and domain overrides are not exposed by this GDAL layer API";

    result.relationships.source = MetadataSource::GdalOpenFileGDB;
    result.relationships.status = state.dataset->metadata.relationships.status;
    result.relationships.diagnostic =
        state.dataset->metadata.relationships.diagnostic;
    for (const auto& relationship :
         state.dataset->metadata.relationships.value) {
        const bool related_to_layer =
            std::any_of(
                relationship.origin_class_names.begin(),
                relationship.origin_class_names.end(),
                [&state](const std::string& name) {
                    return ascii_equal(name, state.snapshot->name);
                }) ||
            std::any_of(
                relationship.destination_class_names.begin(),
                relationship.destination_class_names.end(),
                [&state](const std::string& name) {
                    return ascii_equal(name, state.snapshot->name);
                });
        if (related_to_layer) {
            result.relationships.value.push_back(relationship);
        }
    }
    if (!result.relationships.value.empty()) {
        result.relationships.status = MetadataStatus::Available;
    } else if (result.relationships.status == MetadataStatus::Available) {
        result.relationships.status = MetadataStatus::Empty;
    }
    result.attachments.source = MetadataSource::GdalOpenFileGDB;
    result.attachments.status = MetadataStatus::Unsupported;
    result.attachments.diagnostic =
        "OpenFileGDB OGR relationships do not expose the ArcGIS attachment flag, UUIDs, or raw Definition XML";
    return result;
}

FieldType public_field_type(OGRFieldType type) {
    switch (type) {
        case OFTInteger:
            return FieldType::Integer;
        case OFTInteger64:
            return FieldType::Integer64;
        case OFTReal:
            return FieldType::Real;
        case OFTBinary:
            return FieldType::Binary;
        case OFTDate:
            return FieldType::Date;
        case OFTTime:
            return FieldType::Time;
        case OFTDateTime:
            return FieldType::DateTime;
        default:
            return FieldType::String;
    }
}

LayerSchema freeze_gdal_schema(OGRLayer& layer) {
    LayerSchema schema;
    OGRFeatureDefn* definition = layer.GetLayerDefn();
    schema.name = definition->GetName();
    for (int i = 0; i < definition->GetFieldCount(); ++i) {
        const OGRFieldDefn* source = definition->GetFieldDefn(i);
        FieldDefinition field;
        field.name = source->GetNameRef();
        field.alias = source->GetAlternativeNameRef();
        field.type = public_field_type(source->GetType());
        field.nullable = source->IsNullable();
        if (source->GetDefault() != nullptr) {
            field.default_value = source->GetDefault();
        }
        if (!source->GetDomainName().empty()) {
            field.domain_name = source->GetDomainName();
        }
        schema.fields.push_back(std::move(field));
    }
    if (definition->GetGeomFieldCount() > 0) {
        const OGRGeomFieldDefn* geometry = definition->GetGeomFieldDefn(0);
        schema.geometry_field = 0;
        const auto geometry_type = geometry->GetType();
        schema.geometry_type =
            static_cast<std::uint32_t>(wkbFlatten(geometry_type)) +
            (OGR_GT_HasZ(geometry_type) && OGR_GT_HasM(geometry_type)
                ? 3000U
                : (OGR_GT_HasZ(geometry_type)
                    ? 1000U
                    : (OGR_GT_HasM(geometry_type) ? 2000U : 0U)));
        if (geometry->GetSpatialRef() != nullptr) {
            char* wkt = nullptr;
            if (geometry->GetSpatialRef()->exportToWkt(&wkt) == OGRERR_NONE &&
                wkt != nullptr) {
                schema.srs_wkt = wkt;
            }
            CPLFree(wkt);
        }
    }
    return schema;
}

Result<LayerMetadataSnapshot> read_gdal_layer_metadata(
        const detail::LayerState& state) {
    auto dataset = open_openfilegdb(
        state.dataset->source.normalized_uri,
        state.dataset->options.include_system_tables);
    if (!dataset) {
        return gdal_error(ErrorCode::ReadFailed,
                          "OpenFileGDB metadata open failed");
    }
    OGRLayer* layer = open_gdal_layer_by_path(
        *dataset, state.snapshot->path, state.snapshot->name);
    if (layer == nullptr) {
        return gdal_error(ErrorCode::LayerNotFound,
                          "OpenFileGDB metadata Layer open failed");
    }
    return public_gdal_layer_metadata(*dataset, *layer, state);
}

Error load_gdal_layer_schema(const detail::DatasetState& dataset_state,
                             detail::LayerStateSnapshot& layer_state,
                             FailureKind reason) {
    auto dataset = open_openfilegdb(
        dataset_state.source.normalized_uri,
        dataset_state.options.include_system_tables);
    if (!dataset) {
        return gdal_error(ErrorCode::OpenFailed,
                          "OpenFileGDB schema open failed");
    }
    CPLErrorReset();
    OGRLayer* layer = open_gdal_layer_by_path(
        *dataset, layer_state.path, layer_state.name);
    if (!layer) {
        return gdal_error(ErrorCode::LayerNotFound,
                          "OpenFileGDB schema Layer open failed");
    }
    layer_state.schema = freeze_gdal_schema(*layer);
    layer_state.report.selected = Backend::GdalOpenFileGDB;
    if (reason != FailureKind::None) {
        layer_state.report.reason = RouteReason::FastCapabilityGap;
        layer_state.report.fallback_reason = reason;
    }
    return {};
}

bool schemas_compatible(const LayerSchema& frozen,
                        const LayerSchema& candidate) {
    if (frozen.fields.size() != candidate.fields.size()) return false;
    for (std::size_t i = 0; i < frozen.fields.size(); ++i) {
        const auto& lhs = frozen.fields[i];
        const auto& rhs = candidate.fields[i];
        if (lhs.name != rhs.name || lhs.alias != rhs.alias ||
            lhs.type != rhs.type ||
            lhs.nullable != rhs.nullable ||
            lhs.default_value != rhs.default_value ||
            lhs.domain_name != rhs.domain_name) {
            return false;
        }
    }
    if (frozen.geometry_field.has_value() !=
        candidate.geometry_field.has_value()) {
        return false;
    }
    if (frozen.geometry_type != candidate.geometry_type) {
        return false;
    }
    if (frozen.srs_wkt == candidate.srs_wkt) return true;
    if (frozen.srs_wkt.empty() || candidate.srs_wkt.empty()) return false;
    OGRSpatialReference frozen_srs;
    OGRSpatialReference candidate_srs;
    if (frozen_srs.SetFromUserInput(frozen.srs_wkt.c_str()) != OGRERR_NONE ||
        candidate_srs.SetFromUserInput(candidate.srs_wkt.c_str()) !=
            OGRERR_NONE) {
        return false;
    }
    return frozen_srs.IsSame(&candidate_srs);
}

}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb

#endif  // FAST_GDB_UNIFIED_WITH_GDAL

// 文件说明：fast-gdb 源码实现。
// 实现职责：承载 GDAL OpenFileGDB 回退后端（仅 FAST_GDB_UNIFIED_WITH_GDAL 构建）。

#include "unified_internal.h"

#if defined(FAST_GDB_UNIFIED_WITH_GDAL)

namespace fast_gdb {
namespace unified {
namespace unified_detail_impl {



void ensure_gdal_initialized() {
    static std::once_flag initialized;
    std::call_once(initialized, [] { GDALAllRegister(); });
}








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
    result.name = state.name;
    result.path = state.path;
    result.definition.source = MetadataSource::GdalOpenFileGDB;
    result.definition.status = MetadataStatus::Unsupported;
    result.definition.diagnostic =
        "OpenFileGDB does not expose the complete FileGDB layer definition through the OGR API";
    result.definition.value.name = state.name;
    result.definition.value.path = state.path;
    append_gdal_raw_metadata(
        layer, "gdal_layer_metadata", state.path, result.raw_payloads);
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
    for (const auto& field : state.schema->fields) {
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
                    return ascii_equal(name, state.name);
                }) ||
            std::any_of(
                relationship.destination_class_names.begin(),
                relationship.destination_class_names.end(),
                [&state](const std::string& name) {
                    return ascii_equal(name, state.name);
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

Error load_gdal_layer_schema(
        const std::shared_ptr<detail::LayerState>& state,
        FailureKind reason) {
    std::unique_ptr<GDALDataset, decltype(&GDALClose)> dataset(
        open_openfilegdb(
            state->dataset->source.normalized_uri,
            state->dataset->options.include_system_tables),
        GDALClose);
    if (!dataset) {
        return gdal_error(ErrorCode::OpenFailed,
                          "OpenFileGDB schema open failed");
    }
    CPLErrorReset();
    OGRLayer* layer = open_gdal_layer_by_path(
        *dataset, state->path, state->name);
    if (!layer) {
        return gdal_error(ErrorCode::LayerNotFound,
                          "OpenFileGDB schema Layer open failed");
    }
    state->schema = std::make_shared<const LayerSchema>(
        freeze_gdal_schema(*layer));
    state->report.selected = Backend::GdalOpenFileGDB;
    if (reason != FailureKind::None) {
        state->report.reason = RouteReason::FastCapabilityGap;
        state->report.fallback_reason = reason;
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

Result<Feature> map_gdal_feature(const OGRFeature& source,
                                 const detail::LayerState& state,
                                 const GeometryReadOptions& options,
                                 bool include_geometry = true,
                                 const std::vector<std::string>* projection =
                                     nullptr);

Result<std::shared_ptr<detail::LayerState>> make_gdal_fallback_state(
        const std::shared_ptr<detail::LayerState>& state,
        FailureKind reason,
        bool allow_unverified_concurrent_read) {
    std::optional<explorgdb::FastReaderLease> lease;
    if (allow_unverified_concurrent_read) {
        if (state->dataset->options.concurrent_read !=
            ConcurrentReadPolicy::GdalUnverified) {
            return make_error(
                ErrorCode::SourceBusy,
                "unverified concurrent GDAL reads were not enabled");
        }
    } else {
        auto lease_result = acquire_fast_reader_lease(
            state->dataset->source.normalized_uri);
        if (!lease_result) return lease_result.error();
        lease.emplace(std::move(lease_result).value());
        if (lease->generation() !=
            state->dataset->consistency.generation) {
            return make_error(
                ErrorCode::SourceChanged,
                "Dataset generation expired before GDAL fallback");
        }
    }
    std::unique_ptr<GDALDataset, decltype(&GDALClose)> dataset(
        open_openfilegdb(
            state->dataset->source.normalized_uri,
            state->dataset->options.include_system_tables),
        GDALClose);
    if (!dataset) {
        return gdal_error(ErrorCode::OpenFailed,
                          "OpenFileGDB fallback open failed");
    }
    CPLErrorReset();
    OGRLayer* layer = open_gdal_layer_by_path(
        *dataset, state->path, state->name);
    if (!layer) {
        return gdal_error(ErrorCode::LayerNotFound,
                          "OpenFileGDB fallback Layer open failed");
    }
    const auto candidate = freeze_gdal_schema(*layer);
    if (!state->schema || !schemas_compatible(*state->schema, candidate)) {
        return make_error(
            ErrorCode::SchemaMismatch,
            "OpenFileGDB fallback schema differs from frozen schema "
            "(geometry types " +
                std::to_string(state->schema->geometry_type) + " vs " +
                std::to_string(candidate.geometry_type) + ")");
    }
    auto fallback = std::make_shared<detail::LayerState>(*state);
    fallback->dataset =
        std::make_shared<detail::DatasetState>(*state->dataset);
    fallback->report.selected = Backend::GdalOpenFileGDB;
    fallback->report.reason = RouteReason::FastCapabilityGap;
    fallback->report.fallback_reason = reason;
    return fallback;
}

Result<Feature> read_gdal_feature_by_fid(
        const std::shared_ptr<detail::LayerState>& state, Fid fid) {
    std::unique_ptr<GDALDataset, decltype(&GDALClose)> dataset(
        open_openfilegdb(
            state->dataset->source.normalized_uri,
            state->dataset->options.include_system_tables),
        GDALClose);
    if (!dataset) {
        return gdal_error(ErrorCode::OpenFailed,
                          "OpenFileGDB Dataset open failed");
    }
    CPLErrorReset();
    OGRLayer* layer = open_gdal_layer_by_path(
        *dataset, state->path, state->name);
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
        *feature, *state, GeometryReadOptions{}, true, nullptr);
}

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
                                 const detail::LayerState& state,
                                 const GeometryReadOptions& options,
                                 bool include_geometry,
                                 const std::vector<std::string>* projection) {
    Feature feature;
    feature.fid = static_cast<Fid>(source.GetFID());
    if (!state.schema) {
        return make_error(ErrorCode::SchemaMismatch,
                          "frozen Layer schema is unavailable");
    }
    feature.fields.reserve(state.schema->fields.size());
    for (int i = 0; i < source.GetFieldCount(); ++i) {
        const auto index = static_cast<std::size_t>(i);
        if (index >= state.schema->fields.size()) {
            return make_error(ErrorCode::SchemaMismatch,
                              "OpenFileGDB field count differs from frozen schema");
        }
        const bool selected = projection == nullptr ||
            std::find(projection->begin(), projection->end(),
                      state.schema->fields[index].name) != projection->end();
        feature.fields.push_back(
            selected ? map_gdal_field(source, i) : Field{});
    }
    if (include_geometry) {
        auto geometry = map_gdal_geometry(source, *state.schema, options);
        if (!geometry) return geometry.error();
        feature.geometry = std::move(geometry).value();
    } else {
        feature.geometry.state = GeometryState::NotRequested;
        feature.geometry.backend = GeometryBackend::Gdal;
        feature.geometry.srs_wkt = state.schema->srs_wkt;
        feature.geometry.diagnostic = "geometry was not requested";
    }
    return feature;
}

std::unique_ptr<OGRFeature> next_gdal_source(detail::CursorState& state) {
    if (!state.ordered_fids.empty()) {
        if (state.ordered_index >= state.ordered_fids.size()) return nullptr;
        return std::unique_ptr<OGRFeature>(
            state.gdal_layer->GetFeature(
                state.ordered_fids[state.ordered_index++]));
    }
    return std::unique_ptr<OGRFeature>(state.gdal_layer->GetNextFeature());
}

Result<std::optional<Feature>> next_gdal(detail::CursorState& state) {
    const auto stop_error = [&]() -> std::optional<Error> {
        if (state.deadline &&
            std::chrono::steady_clock::now() >= *state.deadline) {
            return make_error(ErrorCode::DeadlineExceeded,
                              "OpenFileGDB read deadline exceeded");
        }
        if (state.cancel_requested && state.cancel_requested()) {
            return make_error(ErrorCode::Cancelled,
                              "OpenFileGDB read cancelled");
        }
        return std::nullopt;
    };
    if (auto error = stop_error()) return *error;
    while (state.remaining_skip > 0) {
        CPLErrorReset();
        auto skipped = next_gdal_source(state);
        if (!skipped) {
            if (CPLGetLastErrorType() >= CE_Failure) {
                return gdal_error(ErrorCode::ReadFailed,
                                  "OpenFileGDB feature skip failed");
            }
            return std::optional<Feature>{};
        }
        if (auto error = stop_error()) return *error;
        --state.remaining_skip;
    }
    if (state.limit_enabled && state.remaining_limit == 0) {
        return std::optional<Feature>{};
    }
    CPLErrorReset();
    auto source = next_gdal_source(state);
    if (!source) {
        if (CPLGetLastErrorType() >= CE_Failure) {
            return gdal_error(ErrorCode::ReadFailed,
                              "OpenFileGDB feature read failed");
        }
        return std::optional<Feature>{};
    }
    if (auto error = stop_error()) return *error;
    if (state.limit_enabled) --state.remaining_limit;
    auto feature = map_gdal_feature(
        *source, *state.layer_state, state.geometry_options,
        state.include_geometry,
        state.projected_fields.empty() ? nullptr : &state.projected_fields);
    if (!feature) return feature.error();
    return std::optional<Feature>{std::move(feature).value()};
}

Result<FeatureCursor> open_gdal_cursor(
        const std::shared_ptr<detail::LayerState>& state,
        const Query& query,
        detail::CursorRegistration registration) {
    auto cursor_state = std::make_unique<detail::CursorState>();
    cursor_state->registration.emplace(std::move(registration));
    cursor_state->cancel_requested = query.cancel_requested;
    cursor_state->deadline = query.deadline;
    cursor_state->geometry_options = query.geometry;
    cursor_state->include_geometry = query.include_geometry;
    cursor_state->gdal_dataset =
        open_openfilegdb(
            state->dataset->source.normalized_uri,
            state->dataset->options.include_system_tables);
    if (!cursor_state->gdal_dataset) {
        return gdal_error(ErrorCode::OpenFailed,
                          "OpenFileGDB Dataset open failed");
    }
    CPLErrorReset();
    cursor_state->gdal_layer = open_gdal_layer_by_path(
        *cursor_state->gdal_dataset, state->path, state->name);
    if (!cursor_state->gdal_layer) {
        return gdal_error(ErrorCode::LayerNotFound,
                          "OpenFileGDB Layer open failed");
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
            for (const auto& field : state->schema->fields) {
                if (std::find(query.projected_fields.begin(),
                              query.projected_fields.end(),
                              field.name) == query.projected_fields.end()) {
                    ignored_names.push_back(field.name);
                }
            }
            for (const auto& name : query.projected_fields) {
                const auto field = std::find_if(
                    state->schema->fields.begin(),
                    state->schema->fields.end(),
                    [&name](const FieldDefinition& candidate) {
                        return candidate.name == name;
                    });
                if (field == state->schema->fields.end()) {
                    return make_error(ErrorCode::InvalidRequest,
                                      "projected field does not exist: " + name);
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
    cursor_state->projected_fields = query.projected_fields;
    if (query.order == ResultOrder::FidAscending) {
        CPLErrorReset();
        while (true) {
            if (cursor_state->deadline &&
                std::chrono::steady_clock::now() >=
                    *cursor_state->deadline) {
                return make_error(ErrorCode::DeadlineExceeded,
                                  "OpenFileGDB read deadline exceeded");
            }
            if (cursor_state->cancel_requested &&
                cursor_state->cancel_requested()) {
                return make_error(ErrorCode::Cancelled,
                                  "OpenFileGDB read cancelled");
            }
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
    cursor_state->remaining_skip = query.offset;
    cursor_state->remaining_limit = query.limit;
    cursor_state->limit_enabled = query.limit != 0;
    cursor_state->layer_state = state;
    cursor_state->report = state->report;
    cursor_state->consistency = state->dataset->consistency;
    cursor_state->query_report.execution_path =
        query.order == ResultOrder::FidAscending
            ? "gdal/openfilegdb/fid_ascending"
            : "gdal/openfilegdb/native";
    auto prefetched = next_gdal(*cursor_state);
    if (!prefetched) return prefetched.error();
    if (prefetched.value()) {
        cursor_state->prefetched = std::move(*prefetched.value());
    }
    return FeatureCursor::make_from(
        impl_access<detail::CursorState>::owned(std::move(cursor_state)));
}

GDALDataset* open_openfilegdb(
        const std::string& uri, bool include_system_tables) {
    ensure_gdal_initialized();
    CPLErrorReset();
    const char* allowed[] = {"OpenFileGDB", nullptr};
    const char* list_all_tables[] = {"LIST_ALL_TABLES=YES", nullptr};
    return static_cast<GDALDataset*>(GDALOpenEx(
        uri.c_str(), GDAL_OF_VECTOR | GDAL_OF_READONLY,
        allowed, include_system_tables ? list_all_tables : nullptr, nullptr));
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

// 文件说明：fast-gdb 源码实现。
// 实现职责：承载 explorgdb 结构到公共元数据/分组视图的映射。

#include "unified_internal.h"

namespace fast_gdb {
namespace unified {
namespace unified_detail_impl {

bool is_system_layer(std::string_view name) {
    return name.size() >= 4 &&
           (name[0] == 'G' || name[0] == 'g') &&
           (name[1] == 'D' || name[1] == 'd') &&
           (name[2] == 'B' || name[2] == 'b') &&
           name[3] == '_';
}

std::string canonical_path(std::string value) {
    std::replace(value.begin(), value.end(), '\\', '/');
    if (value.empty() || value.front() != '/') value.insert(value.begin(), '/');
    while (value.size() > 1 && value.back() == '/') value.pop_back();
    return value;
}

std::string parent_path(std::string_view path) {
    const auto separator = path.find_last_of('/');
    if (separator == std::string_view::npos || separator == 0) return "/";
    return std::string(path.substr(0, separator));
}

std::string path_name(std::string_view path) {
    const auto separator = path.find_last_of('/');
    return std::string(path.substr(separator + 1));
}

bool ascii_equal(std::string_view lhs, std::string_view rhs) {
    return lhs.size() == rhs.size() &&
           std::equal(lhs.begin(), lhs.end(), rhs.begin(),
                      [](unsigned char left, unsigned char right) {
                          return std::tolower(left) == std::tolower(right);
                      });
}

bool valid_canonical_path(std::string_view path) {
    if (path.empty() || path.front() != '/' ||
        path.find('\0') != std::string_view::npos ||
        path.find('\\') != std::string_view::npos ||
        path.find("//") != std::string_view::npos) {
        return false;
    }
    std::size_t offset = 1;
    while (offset <= path.size()) {
        const auto next = path.find('/', offset);
        const auto segment = path.substr(
            offset, next == std::string_view::npos
                        ? path.size() - offset : next - offset);
        if (segment.empty() || segment == "." || segment == "..") {
            return false;
        }
        if (next == std::string_view::npos) break;
        offset = next + 1;
    }
    return true;
}

void index_group_layer(detail::DatasetState& state,
                       std::string name,
                       std::string path) {
    path = canonical_path(std::move(path));
    state.layers_by_group[parent_path(path)].push_back({name, path});
    state.paths_by_name[std::move(name)].push_back(std::move(path));
}

void index_group(detail::DatasetState& state, std::string group_path) {
    group_path = canonical_path(std::move(group_path));
    if (group_path == "/") return;
    std::string current;
    std::size_t offset = 1;
    while (offset < group_path.size()) {
        const auto next = group_path.find('/', offset);
        const auto length = next == std::string::npos
            ? group_path.size() : next;
        current = group_path.substr(0, length);
        const auto found = std::find_if(
            state.groups.begin(), state.groups.end(),
            [&current](const GroupInfo& group) {
                return group.path == current;
            });
        if (found == state.groups.end()) {
            state.groups.push_back({path_name(current), current});
        }
        if (next == std::string::npos) break;
        offset = next + 1;
    }
}

Error reader_error(const explorgdb::ReaderError& error);

const explorgdb::MetadataTableAudit* find_audit(
        const std::vector<explorgdb::MetadataTableAudit>& audits,
        std::string_view table_name) {
    const auto found = std::find_if(
        audits.begin(), audits.end(), [table_name](const auto& audit) {
            return ascii_equal(audit.table_name, table_name);
        });
    return found == audits.end() ? nullptr : &*found;
}

MetadataStatus audit_status(const explorgdb::MetadataTableAudit* audit) {
    if (audit == nullptr || audit->status == "missing") {
        return MetadataStatus::Missing;
    }
    if (audit->status == "unreadable") return MetadataStatus::Unavailable;
    if (audit->status == "empty") return MetadataStatus::Empty;
    return MetadataStatus::Available;
}

MetadataStatus metadata_status(explorgdb::MetadataXmlStatus status) {
    switch (status) {
        case explorgdb::MetadataXmlStatus::Unavailable:
            return MetadataStatus::Unavailable;
        case explorgdb::MetadataXmlStatus::Missing:
            return MetadataStatus::Missing;
        case explorgdb::MetadataXmlStatus::Empty:
            return MetadataStatus::Empty;
        case explorgdb::MetadataXmlStatus::Available:
            return MetadataStatus::Available;
        case explorgdb::MetadataXmlStatus::Malformed:
            return MetadataStatus::Malformed;
        case explorgdb::MetadataXmlStatus::UnknownStructure:
            return MetadataStatus::UnknownStructure;
    }
    return MetadataStatus::Unavailable;
}

CatalogInventoryStatus catalog_inventory_status(
        explorgdb::CatalogInventoryStatus status) {
    switch (status) {
        case explorgdb::CatalogInventoryStatus::Unavailable:
            return CatalogInventoryStatus::Unavailable;
        case explorgdb::CatalogInventoryStatus::Empty:
            return CatalogInventoryStatus::Empty;
        case explorgdb::CatalogInventoryStatus::Complete:
            return CatalogInventoryStatus::Complete;
        case explorgdb::CatalogInventoryStatus::Partial:
            return CatalogInventoryStatus::Partial;
    }
    return CatalogInventoryStatus::Unavailable;
}

CatalogObjectLookupStatus catalog_object_status(
        explorgdb::CatalogObjectReadStatus status) {
    switch (status) {
        case explorgdb::CatalogObjectReadStatus::Available:
            return CatalogObjectLookupStatus::Available;
        case explorgdb::CatalogObjectReadStatus::Partial:
            return CatalogObjectLookupStatus::Partial;
        case explorgdb::CatalogObjectReadStatus::InvalidArgument:
            return CatalogObjectLookupStatus::InvalidArgument;
        case explorgdb::CatalogObjectReadStatus::NotFound:
            return CatalogObjectLookupStatus::NotFound;
        case explorgdb::CatalogObjectReadStatus::Ambiguous:
            return CatalogObjectLookupStatus::Ambiguous;
        case explorgdb::CatalogObjectReadStatus::Unavailable:
            return CatalogObjectLookupStatus::Unavailable;
    }
    return CatalogObjectLookupStatus::Unavailable;
}

std::string catalog_integrity_issue_code(
        explorgdb::CatalogIntegrityIssueCode code) {
    switch (code) {
        case explorgdb::CatalogIntegrityIssueCode::MissingRequiredField:
            return "missing_required_field";
        case explorgdb::CatalogIntegrityIssueCode::RowReadFailed:
            return "row_read_failed";
        case explorgdb::CatalogIntegrityIssueCode::RowShapeMismatch:
            return "row_shape_mismatch";
        case explorgdb::CatalogIntegrityIssueCode::EmptyUuid:
            return "empty_uuid";
        case explorgdb::CatalogIntegrityIssueCode::DuplicateUuid:
            return "duplicate_uuid";
    }
    return "unknown";
}

CatalogObjectSummaryMetadata public_catalog_object_summary(
        const explorgdb::CatalogObjectSummary& source) {
    CatalogObjectSummaryMetadata result;
    result.row_slot = source.row_slot;
    result.uuid = source.uuid;
    result.name = source.name;
    result.physical_name = source.physical_name;
    result.path = source.path;
    result.type = source.type;
    result.type_name = source.type_name;
    result.dataset_type = source.dataset_type;
    result.geometry_type = source.geometry_type;
    result.advanced_kind =
        static_cast<AdvancedObjectKind>(source.advanced_kind);
    result.semantic_status =
        static_cast<AdvancedObjectSemanticStatus>(source.semantic_status);
    result.physical_table_resolves = source.physical_table_resolves;
    result.definition_present = source.definition_present;
    result.definition_size = source.definition_size;
    return result;
}

CatalogIntegrityIssueMetadata public_catalog_integrity_issue(
        const explorgdb::CatalogIntegrityIssue& source) {
    return {source.row_slot, source.uuid,
            catalog_integrity_issue_code(source.code), source.diagnostic};
}

CatalogObjectMetadata public_catalog_object(
        const explorgdb::CatalogObject& source) {
    CatalogObjectMetadata result;
    result.summary = public_catalog_object_summary(source.summary);
    result.definition_present = source.definition_present;
    result.raw_definition = source.raw_definition;
    result.attributes.reserve(source.attributes.size());
    for (const auto& attribute : source.attributes) {
        CatalogObjectAttributeMetadata value;
        value.name = attribute.name;
        value.source_type = explorgdb::field_type_name(attribute.type);
        if (const auto* integer = std::get_if<std::int32_t>(&attribute.value)) {
            value.value = *integer;
        } else if (const auto* integer64 =
                       std::get_if<std::int64_t>(&attribute.value)) {
            value.value = *integer64;
        } else if (const auto* real = std::get_if<double>(&attribute.value)) {
            value.value = *real;
        } else if (const auto* offset =
                       std::get_if<explorgdb::DateTimeOffsetValue>(
                           &attribute.value)) {
            value.value = CatalogDateTimeOffset{
                offset->date, offset->offset_minutes};
        } else if (const auto* text =
                       std::get_if<std::string>(&attribute.value)) {
            value.value = *text;
        } else if (const auto* bytes =
                       std::get_if<std::vector<std::uint8_t>>(
                           &attribute.value)) {
            value.value = *bytes;
        } else {
            value.is_null = true;
        }
        result.attributes.push_back(std::move(value));
    }
    return result;
}

std::string audit_diagnostic(
        const explorgdb::MetadataTableAudit* audit,
        std::string_view table_name) {
    if (audit == nullptr) {
        return "metadata audit has no entry for " + std::string(table_name);
    }
    if (!audit->diagnostic.empty()) return audit->diagnostic;
    if (audit->status == "missing") {
        return std::string(table_name) + " is missing from GDB_SystemCatalog";
    }
    if (audit->status == "unreadable") {
        return std::string(table_name) + " could not be read";
    }
    return {};
}

DomainMetadata public_domain(const explorgdb::DomainInfo& source) {
    DomainMetadata value;
    value.name = source.name;
    value.type = source.type;
    value.field_type = source.field_type;
    value.description = source.description;
    value.merge_policy = source.merge_policy;
    value.split_policy = source.split_policy;
    value.min_value = source.min_value;
    value.max_value = source.max_value;
    value.raw_xml = source.raw_xml;
    value.coded_values.reserve(source.coded_values.size());
    for (const auto& coded : source.coded_values) {
        value.coded_values.push_back({coded.code, coded.name});
    }
    return value;
}

RelationshipClassMetadata public_relationship(
        const explorgdb::RelationshipClassInfo& source) {
    RelationshipClassMetadata value;
    value.uuid = source.uuid;
    value.name = source.name;
    value.path = source.path;
    value.type = source.type;
    value.origin_class_names = source.origin_class_names;
    value.origin_class_paths = source.origin_class_paths;
    value.destination_class_names = source.destination_class_names;
    value.destination_class_paths = source.destination_class_paths;
    value.cardinality = source.cardinality;
    value.notification = source.notification;
    value.forward_label = source.forward_path_label;
    value.backward_label = source.backward_path_label;
    value.key_type = source.key_type;
    value.class_key = source.class_key;
    value.is_attributed = source.is_attributed;
    value.is_composite = source.is_composite;
    value.is_containment = source.is_composite;
    value.is_reflexive = source.is_reflexive;
    value.is_attachment_relationship = source.is_attachment_relationship;
    value.change_tracked = source.change_tracked;
    value.replica_tracked = source.replica_tracked;
    value.raw_definition = source.raw_definition;
    for (const auto& key : source.keys) {
        value.keys.push_back({
            key.object_key_name, key.class_key_name, key.key_role});
        if (key.key_role == "esriRelKeyRoleOriginPrimary") {
            value.origin_primary_key = key.object_key_name;
        } else if (key.key_role == "esriRelKeyRoleOriginForeign") {
            value.destination_foreign_key = key.object_key_name;
        } else if (key.key_role == "esriRelKeyRoleDestinationPrimary") {
            value.destination_primary_key = key.object_key_name;
        } else if (key.key_role == "esriRelKeyRoleDestinationForeign") {
            value.origin_foreign_key = key.object_key_name;
        }
    }
    return value;
}

AttachmentRelationshipMetadata public_attachment_relationship(
        const explorgdb::AttachmentRelationshipInfo& source) {
    AttachmentRelationshipMetadata value;
    value.relationship_uuid = source.relationship_uuid;
    value.relationship_name = source.relationship_name;
    value.relationship_path = source.relationship_path;
    value.origin_class_uuid = source.origin_class_uuid;
    value.origin_class_name = source.origin_class_name;
    value.origin_class_path = source.origin_class_path;
    value.attachment_table_uuid = source.attachment_table_uuid;
    value.attachment_table_name = source.attachment_table_name;
    value.attachment_table_path = source.attachment_table_path;
    value.cardinality = source.cardinality;
    value.raw_definition = source.raw_definition;
    value.attachment_table_inferred = source.attachment_table_inferred;
    value.attachment_table_present = source.attachment_table_present;
    value.keys.reserve(source.keys.size());
    for (const auto& key : source.keys) {
        value.keys.push_back({
            key.object_key_name, key.class_key_name, key.key_role});
    }
    return value;
}

WorkspaceMetadataSnapshot public_workspace_metadata(
        const explorgdb::WorkspaceMetadataSnapshot& source) {
    WorkspaceMetadataSnapshot result;
    const auto* items_audit = find_audit(source.system_table_audit, "GDB_Items");
    const auto* relationships_audit = find_audit(
        source.system_table_audit, "GDB_ItemRelationships");

    result.domains.source = MetadataSource::FastGdb;
    const auto domains_table_status = audit_status(items_audit);
    result.domains.status = domains_table_status;
    if (domains_table_status == MetadataStatus::Available ||
        domains_table_status == MetadataStatus::Empty) {
        result.domains.status = metadata_status(source.domains_xml.status);
        result.domains.diagnostic = source.domains_xml.diagnostic;
        if (result.domains.status == MetadataStatus::Available &&
            source.domains.empty()) {
            result.domains.status = MetadataStatus::UnknownStructure;
            result.domains.diagnostic =
                "recognized domain XML produced no structured domain values";
        }
        result.domains.value.reserve(source.domains.size());
        for (const auto& domain : source.domains) {
            result.domains.value.push_back(public_domain(domain));
            if (!domain.raw_xml.empty()) {
                result.raw_payloads.push_back(
                    {"domain_definition", domain.name, domain.raw_xml, {}});
            }
        }
    } else {
        result.domains.diagnostic = audit_diagnostic(items_audit, "GDB_Items");
    }

    result.relationships.source = MetadataSource::FastGdb;
    const auto relationships_table_status = audit_status(items_audit);
    result.relationships.status = relationships_table_status;
    if (relationships_table_status == MetadataStatus::Available ||
        relationships_table_status == MetadataStatus::Empty) {
        result.relationships.status =
            metadata_status(source.relationship_classes_xml.status);
        result.relationships.diagnostic =
            source.relationship_classes_xml.diagnostic;
        if (result.relationships.status == MetadataStatus::Available &&
            source.relationship_classes.empty()) {
            result.relationships.status = MetadataStatus::UnknownStructure;
            result.relationships.diagnostic =
                "recognized relationship XML produced no structured definitions";
        }
    } else {
        result.relationships.diagnostic =
            audit_diagnostic(items_audit, "GDB_Items");
    }
    result.relationships.value.reserve(source.relationship_classes.size());
    for (const auto& relationship : source.relationship_classes) {
        result.relationships.value.push_back(public_relationship(relationship));
    }
    if (result.relationships.status == MetadataStatus::Available) {
        for (const auto& relationship : result.relationships.value) {
            if (!relationship.raw_definition.empty()) {
                result.raw_payloads.push_back({
                    "relationship_class_definition", relationship.uuid,
                    relationship.raw_definition, {}});
            }
        }
    }

    result.attachments.source = MetadataSource::FastGdb;
    result.attachments.status = relationships_table_status;
    if (relationships_table_status == MetadataStatus::Available ||
        relationships_table_status == MetadataStatus::Empty) {
        result.attachments.status =
            metadata_status(source.attachments_xml.status);
        result.attachments.diagnostic = source.attachments_xml.diagnostic;
        result.attachments.value.reserve(source.attachments.size());
        for (const auto& attachment : source.attachments) {
            result.attachments.value.push_back(
                public_attachment_relationship(attachment));
            if (!attachment.raw_definition.empty()) {
                result.raw_payloads.push_back({
                    "attachment_relationship_definition",
                    attachment.relationship_uuid,
                    attachment.raw_definition, {}});
            }
        }
    } else {
        result.attachments.diagnostic =
            audit_diagnostic(items_audit, "GDB_Items");
    }

    result.catalog_relationships.source = MetadataSource::FastGdb;
    const auto catalog_relationship_status = audit_status(relationships_audit);
    result.catalog_relationships.status = catalog_relationship_status;
    if (catalog_relationship_status == MetadataStatus::Available ||
        catalog_relationship_status == MetadataStatus::Empty) {
        for (const auto& relationship : source.relationships) {
            result.catalog_relationships.value.push_back({
                relationship.uuid, relationship.type_uuid,
                relationship.type_name, relationship.forward_label,
                relationship.backward_label, relationship.is_containment,
                relationship.origin_uuid, relationship.origin_name,
                relationship.origin_path, relationship.destination_uuid,
                relationship.destination_name, relationship.destination_path});
        }
        result.catalog_relationships.status =
            result.catalog_relationships.value.empty()
                ? MetadataStatus::Empty : MetadataStatus::Available;
    } else {
        result.catalog_relationships.diagnostic =
            audit_diagnostic(relationships_audit, "GDB_ItemRelationships");
    }

    result.feature_datasets.source = MetadataSource::FastGdb;
    result.feature_datasets.status = audit_status(items_audit);
    if (result.feature_datasets.status == MetadataStatus::Available ||
        result.feature_datasets.status == MetadataStatus::Empty) {
        result.feature_datasets.status =
            metadata_status(source.feature_datasets_xml.status);
        result.feature_datasets.diagnostic =
            source.feature_datasets_xml.diagnostic;
        result.feature_datasets.value.reserve(source.dataset_groups.size());
        for (const auto& group : source.dataset_groups) {
            FeatureDatasetMetadata dataset;
            dataset.path = canonical_path(group.group_path);
            dataset.name = path_name(dataset.path);
            if (!group.raw_definition.empty()) {
                result.raw_payloads.push_back({
                    "feature_dataset_definition", dataset.path,
                    group.raw_definition, {}});
            }
            for (std::size_t index = 0; index < group.member_names.size(); ++index) {
                const std::string member_path = index < group.member_paths.size()
                    ? canonical_path(group.member_paths[index])
                    : dataset.path + "/" + group.member_names[index];
                dataset.members.push_back(
                    {group.member_names[index], member_path});
                if (index < group.member_raw_definitions.size() &&
                    !group.member_raw_definitions[index].empty()) {
                    result.raw_payloads.push_back({
                        "feature_dataset_member_definition", member_path,
                        group.member_raw_definitions[index], {}});
                }
            }
            result.feature_datasets.value.push_back(std::move(dataset));
        }
        if (result.feature_datasets.status == MetadataStatus::Available &&
            result.feature_datasets.value.empty()) {
            result.feature_datasets.status = MetadataStatus::UnknownStructure;
            result.feature_datasets.diagnostic =
                "recognized Feature Dataset XML produced no group summaries";
        }
    } else {
        result.feature_datasets.diagnostic =
            audit_diagnostic(items_audit, "GDB_Items");
    }

    result.system_table_audit.source = MetadataSource::FastGdb;
    result.system_table_audit.status = source.system_table_audit.empty()
        ? MetadataStatus::Unavailable : MetadataStatus::Available;
    result.system_table_audit.value.reserve(source.system_table_audit.size());
    for (const auto& audit : source.system_table_audit) {
        result.system_table_audit.value.push_back({
            audit.table_name, audit.status, audit.diagnostic,
            audit.row_count, audit.digest});
    }

    result.catalog_objects.source = MetadataSource::FastGdb;
    result.catalog_objects.status =
        catalog_inventory_status(source.catalog_objects.status);
    result.catalog_objects.diagnostic = source.catalog_objects.diagnostic;
    result.catalog_objects.physical_row_slots =
        source.catalog_objects.physical_row_slots;
    result.catalog_objects.active_rows = source.catalog_objects.active_rows;
    result.catalog_objects.decoded_rows = source.catalog_objects.decoded_rows;
    result.catalog_objects.objects.reserve(source.catalog_objects.objects.size());
    for (const auto& object : source.catalog_objects.objects) {
        result.catalog_objects.objects.push_back(
            public_catalog_object_summary(object));
    }
    result.catalog_objects.issues.reserve(source.catalog_objects.issues.size());
    for (const auto& issue : source.catalog_objects.issues) {
        result.catalog_objects.issues.push_back(
            public_catalog_integrity_issue(issue));
    }
    return result;
}

LayerMetadataSnapshot public_layer_metadata(
        const explorgdb::LayerMetadataSnapshot& source,
        std::string path) {
    LayerMetadataSnapshot result;
    result.name = source.name;
    result.path = std::move(path);
    result.definition.source = MetadataSource::FastGdb;
    if (source.layer) {
        const auto& layer = *source.layer;
        result.definition.status = metadata_status(source.definition_xml.status);
        result.definition.diagnostic = source.definition_xml.diagnostic;
        result.definition.value = {
            layer.name, layer.path, layer.physical_name, layer.uuid, layer.type,
            layer.catalog_path, layer.dataset_type, layer.items};
        if (layer.definition_present) {
            result.raw_payloads.push_back(
                {"layer_definition", layer.name, layer.definition, {}});
        }
        if (!layer.documentation.empty()) {
            result.raw_payloads.push_back(
                {"layer_documentation", layer.name, layer.documentation, {}});
        }
        for (const auto& item : layer.items) {
            const auto raw = layer.raw_items.find(item.first);
            if (raw == layer.raw_items.end()) continue;
            result.raw_payloads.push_back(
                {"metadata_item", item.first, item.second, raw->second});
        }
    } else {
        result.definition.status = MetadataStatus::Missing;
        result.definition.diagnostic = "layer item is missing from GDB_Items";
    }

    result.field_domains.source = MetadataSource::FastGdb;
    if (source.layer) {
        result.field_domains.status = metadata_status(
            source.field_domains_xml.status);
        result.field_domains.diagnostic = source.field_domains_xml.diagnostic;
    } else {
        result.field_domains.status = MetadataStatus::Missing;
    }
    result.field_domains.value.reserve(source.field_domains.size());
    for (const auto& binding : source.field_domains) {
        FieldDomainBinding value;
        value.field_name = binding.field_name;
        value.domain_name = binding.domain_name;
        if (binding.domain) value.domain = public_domain(*binding.domain);
        result.field_domains.value.push_back(std::move(value));
    }

    result.subtypes.source = MetadataSource::FastGdb;
    if (source.layer) {
        result.subtypes.status = metadata_status(source.subtypes_xml.status);
        result.subtypes.diagnostic = source.subtypes_xml.diagnostic;
    } else {
        result.subtypes.status = MetadataStatus::Missing;
    }
    result.subtypes.value.reserve(source.subtypes.size());
    for (const auto& subtype : source.subtypes) {
        SubtypeMetadata value;
        value.code = subtype.code;
        value.name = subtype.name;
        if (!subtype.default_value.empty()) {
            value.default_value = subtype.default_value;
        }
        value.raw_xml = subtype.raw_xml;
        value.field_overrides.reserve(subtype.field_overrides.size());
        for (const auto& field : subtype.field_overrides) {
            SubtypeFieldOverride override_value;
            override_value.field_name = field.field_name;
            override_value.default_value = field.default_value;
            override_value.domain_name = field.domain_name;
            if (field.domain) {
                override_value.domain = public_domain(*field.domain);
            }
            value.field_overrides.push_back(std::move(override_value));
        }
        if (!value.raw_xml.empty()) {
            result.raw_payloads.push_back(
                {"subtype_definition", std::to_string(value.code),
                 value.raw_xml, {}});
        }
        result.subtypes.value.push_back(std::move(value));
    }

    result.relationships.source = MetadataSource::FastGdb;
    const auto* items_audit = find_audit(
        source.system_table_audit, "GDB_Items");
    result.relationships.status = audit_status(items_audit);
    if (result.relationships.status == MetadataStatus::Available ||
        result.relationships.status == MetadataStatus::Empty) {
        result.relationships.status = metadata_status(
            source.relationship_classes_xml.status);
        result.relationships.diagnostic =
            source.relationship_classes_xml.diagnostic;
    } else {
        result.relationships.diagnostic =
            audit_diagnostic(items_audit, "GDB_Items");
    }
    for (const auto& relationship : source.relationship_classes) {
        if (!source.layer ||
            (std::none_of(
                 relationship.origin_class_names.begin(),
                 relationship.origin_class_names.end(),
                 [&source](const std::string& name) {
                     return ascii_equal(name, source.name);
                 }) &&
             std::none_of(
                 relationship.destination_class_names.begin(),
                 relationship.destination_class_names.end(),
                 [&source](const std::string& name) {
                     return ascii_equal(name, source.name);
                 }))) {
            continue;
        }
        result.relationships.value.push_back(public_relationship(relationship));
    }
    if (!result.relationships.value.empty() &&
        result.relationships.status != MetadataStatus::Malformed &&
        result.relationships.status != MetadataStatus::UnknownStructure) {
        result.relationships.status = MetadataStatus::Available;
    } else if (result.relationships.value.empty() &&
               result.relationships.status == MetadataStatus::Available) {
        result.relationships.status = MetadataStatus::Empty;
    }
    result.attachments.source = MetadataSource::FastGdb;
    result.attachments.status = source.layer
        ? metadata_status(source.attachments_xml.status)
        : MetadataStatus::Missing;
    result.attachments.diagnostic = source.attachments_xml.diagnostic;
    for (const auto& attachment : source.attachments) {
        if (!source.layer ||
            (!ascii_equal(attachment.origin_class_name, source.name) &&
             !ascii_equal(attachment.attachment_table_name, source.name))) {
            continue;
        }
        result.attachments.value.push_back(
            public_attachment_relationship(attachment));
        if (!attachment.raw_definition.empty()) {
            result.raw_payloads.push_back({
                "attachment_relationship_definition",
                attachment.relationship_uuid, attachment.raw_definition, {}});
        }
    }
    if (result.attachments.status == MetadataStatus::Available &&
        result.attachments.value.empty()) {
        result.attachments.status = MetadataStatus::Empty;
        result.attachments.diagnostic.clear();
    }
    return result;
}

Error populate_fast_groups(detail::DatasetState& state,
                           explorgdb::Reader& reader) {
    std::set<std::string> grouped_names;
    const auto metadata = reader.read_workspace_metadata();
    if (!metadata.ok()) return reader_error(metadata.error);
    state.metadata = public_workspace_metadata(metadata.snapshot);
    for (const auto& group : metadata.snapshot.dataset_groups) {
        const auto group_path = canonical_path(group.group_path);
        index_group(state, group_path);
        for (std::size_t i = 0; i < group.member_names.size(); ++i) {
            if (std::find(state.layer_names.begin(),
                          state.layer_names.end(),
                          group.member_names[i]) == state.layer_names.end()) {
                continue;
            }
            const auto path = i < group.member_paths.size()
                ? group.member_paths[i]
                : group_path + "/" + group.member_names[i];
            index_group_layer(state, group.member_names[i], path);
            grouped_names.insert(group.member_names[i]);
        }
    }
    for (const auto& name : state.layer_names) {
        if (grouped_names.find(name) == grouped_names.end()) {
            index_group_layer(state, name, "/" + name);
        }
    }
    return {};
}

Error reader_error(const explorgdb::ReaderError& error) {
    switch (error.status) {
        case explorgdb::ReaderStatus::SourceNotFound:
            return make_error(ErrorCode::SourceNotFound, error.message);
        case explorgdb::ReaderStatus::LayerNotFound:
            return make_error(ErrorCode::LayerNotFound, error.message);
        case explorgdb::ReaderStatus::SourceChanged:
            return make_error(ErrorCode::SourceChanged, error.message);
        case explorgdb::ReaderStatus::FidRangeUnsupported:
            return make_error(ErrorCode::Unsupported, error.message);
        default:
            return make_error(ErrorCode::OpenFailed, error.message);
    }
}

FieldType public_field_type(explorgdb::FieldType type) {
    switch (type) {
        case explorgdb::FieldType::Int16:
        case explorgdb::FieldType::Int32:
        case explorgdb::FieldType::ObjectId:
            return FieldType::Integer;
        case explorgdb::FieldType::Int64:
            return FieldType::Integer64;
        case explorgdb::FieldType::Float32:
        case explorgdb::FieldType::Float64:
            return FieldType::Real;
        case explorgdb::FieldType::Binary:
            return FieldType::Binary;
        case explorgdb::FieldType::Date:
            return FieldType::Date;
        case explorgdb::FieldType::Time:
            return FieldType::Time;
        case explorgdb::FieldType::DateTime:
        case explorgdb::FieldType::DateTimeWithOffset:
            return FieldType::DateTime;
        default:
            return FieldType::String;
    }
}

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

Geometry map_geometry(const explorgdb::GeometryValue& source) {
    Geometry geometry;
    geometry.type = source.geometry_type;
    geometry.srid = source.srid;
    geometry.has_z = source.has_z;
    geometry.has_m = source.has_m;
    geometry.wkb = source.wkb;
    geometry.source_payload = source.source_payload;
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
    geometry.diagnostic = source.diagnostic;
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
        geometry.state = source.wkb.empty()
            ? GeometryState::Null : GeometryState::Value;
    } else if (source.source_payload_state !=
               explorgdb::GeometrySourcePayloadState::NotPresent) {
        geometry.state = GeometryState::Unsupported;
    } else {
        geometry.state = GeometryState::Unset;
    }
    return geometry;
}


Result<Feature> map_feature(const explorgdb::QueryFeature& source,
                            const detail::LayerState& state,
                            const explorgdb::Layer& layer) {
    if (!same_fast_field_schema(state.source_fields, layer.fields()) ||
        !state.schema ||
        state.source_field_indices.size() != state.schema->fields.size()) {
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
    feature.geometry = map_geometry(source.geometry);
    feature.geometry.srs_wkt = state.schema->srs_wkt;
    return feature;
}

Error validate_query(const Query& query, const detail::LayerState& state,
                     explorgdb::QueryRequest& request) {
    if (query.offset > std::numeric_limits<std::size_t>::max() ||
        query.limit > std::numeric_limits<std::size_t>::max()) {
        return make_error(ErrorCode::ResultLimitExceeded,
                          "offset or limit exceeds platform range");
    }
    request.offset = static_cast<std::size_t>(query.offset);
    request.limit = static_cast<std::size_t>(query.limit);
    request.sort_fids = query.order == ResultOrder::FidAscending;
    if (request.sort_fids) {
        const auto max_fids = query.max_ordered_fid_bytes / sizeof(Fid);
        request.max_result_features = static_cast<std::size_t>(
            std::min<std::uint64_t>(
                max_fids, std::numeric_limits<std::size_t>::max()));
    }
    request.cancel_requested = query.cancel_requested;
    if (query.deadline) {
        const auto deadline = *query.deadline;
        const auto cancelled = request.cancel_requested;
        request.cancel_requested = [deadline, cancelled] {
            return (cancelled && cancelled()) ||
                   std::chrono::steady_clock::now() >= deadline;
        };
    }
    if (!query.projected_fields.empty()) {
        std::vector<std::size_t> projection;
        for (const auto& name : query.projected_fields) {
            auto found = std::find_if(
                state.schema->fields.begin(), state.schema->fields.end(),
                [&name](const FieldDefinition& field) {
                    return field.name == name;
                });
            if (found == state.schema->fields.end()) {
                return make_error(ErrorCode::Unsupported,
                                  "projected field does not exist: " + name);
            }
            const auto public_index = static_cast<std::size_t>(
                std::distance(state.schema->fields.begin(), found));
            projection.push_back(state.source_field_indices[public_index]);
        }
        request.field_projection = std::move(projection);
    }
    if (query.spatial_filter && !query.attribute_filter.empty()) {
        request.kind = explorgdb::QueryKind::SpatialWhere;
    } else if (query.spatial_filter) {
        request.kind = explorgdb::QueryKind::SpatialBbox;
    } else if (!query.attribute_filter.empty()) {
        request.kind = explorgdb::QueryKind::WhereClause;
    } else {
        request.kind = explorgdb::QueryKind::SequentialScan;
    }
    request.where_clause = query.attribute_filter;
    request.include_geometry = query.include_geometry;
    if (query.spatial_filter) {
        request.xmin = query.spatial_filter->xmin;
        request.ymin = query.spatial_filter->ymin;
        request.xmax = query.spatial_filter->xmax;
        request.ymax = query.spatial_filter->ymax;
    }
    return {};
}

using LayerDefinitionDefaults = explorgdb::LayerDefinitionDefaults;

LayerDefinitionDefaults parse_layer_definition_defaults(
        const std::optional<explorgdb::LayerMetadata>& metadata) {
    return metadata
        ? explorgdb::MetadataReader::decode_layer_definition_defaults(
              metadata->definition)
        : LayerDefinitionDefaults{};
}

std::optional<std::string> numeric_xml_default(
        const LayerDefinitionDefaults& defaults,
        std::string_view field_name) {
    const auto found = std::find_if(
        defaults.field_defaults.begin(), defaults.field_defaults.end(),
        [field_name](const auto& value) {
            return ascii_equal(value.first, field_name);
        });
    if (found == defaults.field_defaults.end()) return std::nullopt;
    return found->second;
}

std::string quote_sql_string(
        const std::vector<std::uint8_t>& bytes) {
    std::string result("'");
    result.reserve(bytes.size() + 2);
    for (const auto byte : bytes) {
        const char value = static_cast<char>(byte);
        result.push_back(value);
        if (value == '\'') result.push_back('\'');
    }
    result.push_back('\'');
    return result;
}

template <typename T>
std::optional<T> read_little_endian_scalar(
        const std::vector<std::uint8_t>& bytes) {
    if (bytes.size() < sizeof(T)) return std::nullopt;
    using Bits = std::conditional_t<sizeof(T) == 2, std::uint16_t,
        std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>>;
    Bits bits = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        bits |= static_cast<Bits>(bytes[i]) << (i * 8U);
    }
    T value{};
    std::memcpy(&value, &bits, sizeof(T));
    return value;
}

std::optional<std::string> date_default(
        const explorgdb::FieldDescriptor& descriptor) {
    const auto value =
        read_little_endian_scalar<double>(descriptor.default_value_raw);
    if (!value) return std::nullopt;
    std::string text;
    if (descriptor.type == explorgdb::FieldType::Date) {
        text = explorgdb::ole_date_only(*value);
    } else if (descriptor.type == explorgdb::FieldType::Time) {
        text = explorgdb::ole_time_only(*value);
    } else {
        text = explorgdb::ole_datetime(*value);
    }
    std::replace(text.begin(), text.end(), '-', '/');
    if (descriptor.type == explorgdb::FieldType::DateTimeWithOffset) {
        const auto offset = descriptor.default_value_raw.size() >= 10
            ? static_cast<std::int16_t>(
                  descriptor.default_value_raw[8] |
                  (descriptor.default_value_raw[9] << 8U))
            : 0;
        std::ostringstream zone;
        if (text.find('.') == std::string::npos) text += ".000";
        zone << (offset >= 0 ? '+' : '-')
             << std::setfill('0') << std::setw(2)
             << std::abs(offset) / 60 << ':'
             << std::setw(2) << std::abs(offset) % 60;
        text += zone.str();
    }
    return "'" + text + "'";
}

std::optional<std::string> public_default_value(
        const explorgdb::FieldDescriptor& descriptor,
        const LayerDefinitionDefaults& defaults) {
    if (ascii_equal(descriptor.name, defaults.area_field) &&
        public_field_type(descriptor.type) == FieldType::Real) {
        return "FILEGEODATABASE_SHAPE_AREA";
    }
    if (ascii_equal(descriptor.name, defaults.length_field) &&
        public_field_type(descriptor.type) == FieldType::Real) {
        return "FILEGEODATABASE_SHAPE_LENGTH";
    }
    if (descriptor.type == explorgdb::FieldType::String ||
        descriptor.type == explorgdb::FieldType::XML) {
        if (descriptor.default_value_raw.empty()) return std::nullopt;
        return quote_sql_string(descriptor.default_value_raw);
    }
    if (descriptor.type == explorgdb::FieldType::DateTime ||
        descriptor.type == explorgdb::FieldType::Date ||
        descriptor.type == explorgdb::FieldType::Time ||
        descriptor.type == explorgdb::FieldType::DateTimeWithOffset) {
        return date_default(descriptor);
    }
    switch (descriptor.type) {
        case explorgdb::FieldType::Int16:
            if (const auto value = read_little_endian_scalar<std::int16_t>(
                    descriptor.default_value_raw))
                return std::to_string(*value);
            break;
        case explorgdb::FieldType::Int32:
            if (const auto value = read_little_endian_scalar<std::int32_t>(
                    descriptor.default_value_raw))
                return std::to_string(*value);
            break;
        case explorgdb::FieldType::Int64:
            if (const auto value = read_little_endian_scalar<std::int64_t>(
                    descriptor.default_value_raw))
                return std::to_string(*value);
            break;
        case explorgdb::FieldType::Float32:
            if (const auto value = read_little_endian_scalar<float>(
                    descriptor.default_value_raw)) {
                std::ostringstream stream;
                stream << std::setprecision(
                    std::numeric_limits<float>::max_digits10) << *value;
                return stream.str();
            }
            break;
        case explorgdb::FieldType::Float64:
            if (const auto value = read_little_endian_scalar<double>(
                    descriptor.default_value_raw)) {
                std::ostringstream stream;
                stream << std::setprecision(
                    std::numeric_limits<double>::max_digits10) << *value;
                return stream.str();
            }
            break;
        default:
            break;
    }
    return numeric_xml_default(defaults, descriptor.name);
}

Result<LayerSchema> freeze_schema(
        explorgdb::Layer& layer,
        std::vector<std::size_t>& indices,
        explorgdb::LayerMetadataSnapshot* metadata_snapshot) {
    LayerSchema schema;
    schema.name = layer.name();
    const auto metadata = layer.read_metadata();
    if (!metadata.ok()) return reader_error(metadata.error);
    if (metadata_snapshot != nullptr) {
        *metadata_snapshot = metadata.snapshot;
    }
    const auto defaults =
        parse_layer_definition_defaults(metadata.snapshot.layer);
    const auto& descriptors = layer.fields();
    for (std::size_t i = 0; i < descriptors.size(); ++i) {
        const auto& descriptor = descriptors[i];
        if (descriptor.type == explorgdb::FieldType::Geometry) {
            schema.geometry_field = 0;
            // 跳过 GUID 形式的未知空间参考（如 {B286C06B-0879-11D2-AACA-00C04FA33C20}），
            // 使其与 OpenFileGDB 的 null 空间参考行为一致。仅保留有效 WKT。
            if (!descriptor.wkt.empty() && descriptor.wkt.front() != '{') {
                schema.srs_wkt = descriptor.wkt;
            }
            continue;
        }
        if (descriptor.type == explorgdb::FieldType::Raster ||
            descriptor.type == explorgdb::FieldType::ObjectId) {
            continue;
        }
        FieldDefinition field;
        field.name = descriptor.name;
        field.alias = descriptor.alias;
        field.type = public_field_type(descriptor.type);
        field.nullable = (descriptor.flag & 0x01U) != 0;
        field.default_value = public_default_value(descriptor, defaults);
        const auto binding = std::find_if(
            metadata.snapshot.field_domains.begin(),
            metadata.snapshot.field_domains.end(),
            [&descriptor](const explorgdb::FieldDomainBinding& value) {
                return value.field_name == descriptor.name;
            });
        if (binding != metadata.snapshot.field_domains.end()) {
            field.domain_name = binding->domain_name;
        }
        indices.push_back(i);
        schema.fields.push_back(std::move(field));
    }
    if (schema.geometry_field && defaults.geometry_type) {
        schema.geometry_type = *defaults.geometry_type;
    } else if (schema.geometry_field) {
        explorgdb::QueryRequest request;
        request.kind = explorgdb::QueryKind::SequentialScan;
        request.limit = 1;
        auto cursor = layer.open_cursor(request);
        explorgdb::QueryFeature feature;
        if (cursor.next(feature)) {
            schema.geometry_type = feature.geometry.geometry_type;
        }
    }
    return schema;
}

bool same_fast_field_schema(
        const std::vector<explorgdb::FieldDescriptor>& frozen,
        const std::vector<explorgdb::FieldDescriptor>& current) {
    if (frozen.size() != current.size()) return false;
    for (std::size_t index = 0; index < frozen.size(); ++index) {
        const auto& lhs = frozen[index];
        const auto& rhs = current[index];
        if (lhs.name != rhs.name || lhs.alias != rhs.alias ||
            lhs.type != rhs.type || lhs.width != rhs.width ||
            lhs.flag != rhs.flag || lhs.default_value != rhs.default_value ||
            lhs.default_value_raw != rhs.default_value_raw ||
            lhs.wkt != rhs.wkt || lhs.xorig != rhs.xorig ||
            lhs.yorig != rhs.yorig || lhs.xyscale != rhs.xyscale ||
            lhs.xytolerance != rhs.xytolerance ||
            lhs.zorig != rhs.zorig || lhs.zscale != rhs.zscale ||
            lhs.ztolerance != rhs.ztolerance ||
            lhs.morig != rhs.morig || lhs.mscale != rhs.mscale ||
            lhs.mtolerance != rhs.mtolerance ||
            lhs.grid_sizes != rhs.grid_sizes) {
            return false;
        }
    }
    return true;
}

Error changed_layer_error(
        const std::shared_ptr<detail::LayerState>& state) {
    if (!state || state->report.selected != Backend::FastGdb) {
        return changed_source_error();
    }
    explorgdb::ReaderError status;
    auto reader = explorgdb::Reader::open(
        state->dataset->source.normalized_uri, {}, &status);
    if (!reader) return reader_error(status);
    auto layer = reader->open_layer(state->name, &status);
    if (!layer) return reader_error(status);
    if (!same_fast_field_schema(state->source_fields, layer->fields())) {
        return make_error(
            ErrorCode::SchemaMismatch,
            "Reader field schema differs from the frozen Layer schema");
    }
    return changed_source_error();
}


}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb

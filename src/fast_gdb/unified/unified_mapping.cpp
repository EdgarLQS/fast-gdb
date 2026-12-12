// 将原生目录、工作空间和图层元数据映射到 Unified 快照。

#include "unified_internal.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace fast_gdb {
namespace unified {
namespace unified_detail_impl {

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

}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb

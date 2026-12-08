// 文件说明：fast-gdb 源码实现。
// 实现职责：承载系统表审计与元数据 XML 检查（metadata_reader 拆分子 TU，不安装、不导出）。

#include "metadata_reader_internal.h"
#include "gdb_table.h"
#include "pugixml.hpp"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <map>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace explorgdb {
namespace metadata_detail {
}  // namespace metadata_detail

using namespace metadata_detail;

std::vector<MetadataTableAudit> MetadataReader::audit_system_tables() const {
    const std::vector<std::string> names = {
        "GDB_Items", "GDB_ItemRelationships", "GDB_ItemRelationshipTypes",
        "GDB_ItemTypes", "GDB_Datasets", "GDB_DatasetRelationships"};
    std::vector<MetadataTableAudit> audits;
    audits.reserve(names.size());
    for (const auto& name : names) {
        MetadataTableAudit audit;
        audit.table_name = name;
        const auto resolved = resolver_.resolve(name);
        if (!resolved) {
            audit.status = "missing";
            audit.diagnostic = "system table is not present in GDB_SystemCatalog";
            audits.push_back(std::move(audit));
            continue;
        }
        metadata_detail::ParsedTableRows rows;
        if (!metadata_detail::load_table_rows(resolver_, name, rows)) {
            audit.status = "unreadable";
            audit.diagnostic = "system table or tablx could not be parsed";
        } else {
            audit.status = "ok";
            audit.row_count = rows.rows.size();
            audit.digest = metadata_detail::digest_rows(rows);
            if (rows.rows.empty()) audit.status = "empty";
        }
        audits.push_back(std::move(audit));
    }
    return audits;
}

/** 从图层 XML Definition 中解析字段-域绑定关系。 */
std::vector<FieldDomainBinding> MetadataReader::decode_field_domain_bindings_xml(
        const std::string& xml,
        const std::vector<DomainInfo>& workspace_domains) {
    std::vector<FieldDomainBinding> bindings;
    pugi::xml_document document;
    if (!metadata_detail::parse_xml(xml, document)) return bindings;
    std::vector<pugi::xml_node> field_elements;
    metadata_detail::find_elements(document, "GPFieldInfoEx", field_elements);
    if (field_elements.empty()) {
        metadata_detail::find_elements(document, "FieldInfo", field_elements);
    }

    for (const auto element : field_elements) {
        FieldDomainBinding binding;
        binding.field_name = metadata_detail::node_text(metadata_detail::find_element(element, "Name"));
        binding.domain_name = metadata_detail::node_text(metadata_detail::find_element(element, "DomainName"));
        if (binding.field_name.empty() || binding.domain_name.empty()) continue;

        if (const auto* domain = metadata_detail::find_domain_by_name(workspace_domains, binding.domain_name)) {
            binding.domain = *domain;
        }
        bindings.push_back(std::move(binding));
    }
    return bindings;
}

/** 从关系类 XML Attributes 中解析基数、外键等定义。 */
RelationshipClassDefinition MetadataReader::decode_relationship_class_attributes_xml(
        const std::string& xml) {
    RelationshipClassDefinition def;
    pugi::xml_document document;
    if (!metadata_detail::parse_xml(xml, document)) return def;
    def.cardinality = metadata_detail::node_text(metadata_detail::find_element(document, "Cardinality"));
    def.notification = metadata_detail::node_text(metadata_detail::find_element(document, "Notification"));
    def.origin_primary_key = metadata_detail::node_text(metadata_detail::find_element(document, "OriginPrimaryKey"));
    if (def.origin_primary_key.empty()) {
        def.origin_primary_key = metadata_detail::node_text(metadata_detail::find_element(document, "OriginClassKeys"));
    }
    def.origin_foreign_key = metadata_detail::node_text(metadata_detail::find_element(document, "OriginForeignKey"));
    def.destination_primary_key =
        metadata_detail::node_text(metadata_detail::find_element(document, "DestinationPrimaryKey"));
    if (def.destination_primary_key.empty()) {
        def.destination_primary_key =
            metadata_detail::node_text(metadata_detail::find_element(document, "DestinationClassKeys"));
    }
    def.destination_foreign_key =
        metadata_detail::node_text(metadata_detail::find_element(document, "DestinationForeignKey"));
    return def;
}

RelationshipClassInfo MetadataReader::decode_relationship_class_definition_xml(
        const LayerMetadata& item) {
    RelationshipClassInfo result;
    result.uuid = item.uuid;
    result.name = item.name;
    result.path = item.catalog_path.empty() ? item.path : item.catalog_path;
    result.type = item.dataset_type;
    result.raw_definition = item.definition;
    pugi::xml_document document;
    if (!metadata_detail::parse_xml(item.definition, document)) return result;
    result.cardinality = metadata_detail::node_text(metadata_detail::find_element(document, "Cardinality"));
    result.notification = metadata_detail::node_text(metadata_detail::find_element(document, "Notification"));
    result.key_type = metadata_detail::node_text(metadata_detail::find_element(document, "KeyType"));
    result.class_key = metadata_detail::node_text(metadata_detail::find_element(document, "ClassKey"));
    result.forward_path_label = metadata_detail::node_text(metadata_detail::find_element(document, "ForwardPathLabel"));
    result.backward_path_label = metadata_detail::node_text(metadata_detail::find_element(document, "BackwardPathLabel"));
    result.is_attributed = metadata_detail::xml_boolean(metadata_detail::node_text(metadata_detail::find_element(document, "IsAttributed")));
    result.is_composite = metadata_detail::xml_boolean(metadata_detail::node_text(metadata_detail::find_element(document, "IsComposite")));
    result.is_reflexive = metadata_detail::xml_boolean(metadata_detail::node_text(metadata_detail::find_element(document, "IsReflexive")));
    result.is_attachment_relationship =
        metadata_detail::xml_boolean(metadata_detail::node_text(metadata_detail::find_element(document, "IsAttachmentRelationship")));
    result.change_tracked = metadata_detail::xml_boolean(metadata_detail::node_text(metadata_detail::find_element(document, "ChangeTracked")));
    result.replica_tracked = metadata_detail::xml_boolean(metadata_detail::node_text(metadata_detail::find_element(document, "ReplicaTracked")));

    const auto names_in = [&document](const std::string& container_name) {
        std::vector<std::string> names;
        std::vector<pugi::xml_node> containers;
        metadata_detail::find_elements(document, container_name, containers);
        for (const auto container : containers) {
            std::vector<pugi::xml_node> name_elements;
            metadata_detail::find_elements(container, "Name", name_elements);
            for (const auto name_element : name_elements) {
                auto name = metadata_detail::node_text(name_element);
                if (!name.empty()) names.push_back(std::move(name));
            }
        }
        return names;
    };
    result.origin_class_names = names_in("OriginClassNames");
    result.destination_class_names = names_in("DestinationClassNames");

    const auto append_keys = [&result, &document](const std::string& container_name) {
        std::vector<pugi::xml_node> containers;
        metadata_detail::find_elements(document, container_name, containers);
        for (const auto container : containers) {
            std::vector<pugi::xml_node> key_elements;
            metadata_detail::find_elements(container, "RelationshipClassKey", key_elements);
            for (const auto key_element : key_elements) {
                RelationshipClassKeyInfo key;
                key.object_key_name =
                    metadata_detail::node_text(metadata_detail::find_element(key_element, "ObjectKeyName"));
                key.class_key_name =
                    metadata_detail::node_text(metadata_detail::find_element(key_element, "ClassKeyName"));
                key.key_role = metadata_detail::node_text(metadata_detail::find_element(key_element, "KeyRole"));
                result.keys.push_back(std::move(key));
            }
        }
    };
    append_keys("OriginClassKeys");
    append_keys("DestinationClassKeys");
    return result;
}

LayerDefinitionDefaults MetadataReader::decode_layer_definition_defaults(
        const std::string& xml) {
    LayerDefinitionDefaults result;
    pugi::xml_document document;
    if (!metadata_detail::parse_xml(xml, document)) return result;

    result.area_field = metadata_detail::node_text(metadata_detail::find_element(document, "AreaFieldName"));
    result.length_field = metadata_detail::node_text(metadata_detail::find_element(document, "LengthFieldName"));
    const auto shape_type = metadata_detail::node_text(metadata_detail::find_element(document, "ShapeType"));
    uint32_t base_type = 0;
    if (metadata_detail::lower(shape_type) == "esrigeometrypoint") base_type = 1;
    if (metadata_detail::lower(shape_type) == "esrigeometrymultipoint") base_type = 4;
    if (metadata_detail::lower(shape_type) == "esrigeometrypolyline") base_type = 5;
    if (metadata_detail::lower(shape_type) == "esrigeometrypolygon") base_type = 6;
    if (base_type != 0) {
        const bool has_z = metadata_detail::xml_boolean(
            metadata_detail::node_text(metadata_detail::find_element(document, "HasZ")));
        const bool has_m = metadata_detail::xml_boolean(
            metadata_detail::node_text(metadata_detail::find_element(document, "HasM")));
        result.geometry_type = base_type + (has_z && has_m
            ? 3000U : (has_z ? 1000U : (has_m ? 2000U : 0U)));
    }

    std::vector<pugi::xml_node> field_elements;
    metadata_detail::find_elements(document, "GPFieldInfoEx", field_elements);
    for (const auto field : field_elements) {
        const auto name = metadata_detail::node_text(metadata_detail::find_element(field, "Name"));
        auto value = metadata_detail::node_text(metadata_detail::find_element(field, "DefaultValueNumeric"));
        if (value.empty()) value = metadata_detail::node_text(metadata_detail::find_element(field, "DefaultValue"));
        if (value.empty()) {
            value = metadata_detail::node_text(metadata_detail::find_element(field, "DefaultValueInteger"));
        }
        if (!name.empty() && !value.empty()) {
            result.field_defaults.emplace_back(name, value);
        }
    }
    return result;
}

MetadataXmlInspection MetadataReader::inspect_metadata_xml(
        std::optional<std::string_view> xml, MetadataXmlKind kind) {
    if (!xml) {
        return {MetadataXmlStatus::Missing, "XML payload is missing"};
    }
    if (xml->find_first_not_of(" \t\r\n") == std::string_view::npos) {
        return {MetadataXmlStatus::Empty, "XML payload is empty"};
    }

    pugi::xml_document document;
    const auto parsed = document.load_buffer(
        xml->data(), xml->size(), pugi::parse_default, pugi::encoding_auto);
    if (!parsed) {
        return {MetadataXmlStatus::Malformed,
                std::string("pugixml parse error: ") + parsed.description() +
                    " at byte " + std::to_string(parsed.offset)};
    }

    const auto root = document.document_element();
    if (!root) {
        return {MetadataXmlStatus::Malformed,
                "XML document has no root element"};
    }
    const std::string root_name(metadata_detail::local_name(root.name()));
    const auto has = [&document](std::string_view name) {
        std::vector<pugi::xml_node> elements;
        metadata_detail::find_elements(document, name, elements);
        return !elements.empty();
    };
    const auto known_layer_root = [&root_name]() {
        return root_name == "DEFeatureClassInfo" ||
               root_name == "DETableInfo" ||
               root_name == "DERelationshipClassInfo" ||
               root_name == "DEFeatureDataset" ||
               root_name == "DEFeatureDatasetInfo";
    };

    switch (kind) {
        case MetadataXmlKind::WorkspaceDomains:
            if (root_name == "Domain" || root_name == "Domain2" ||
                root_name == "GPCodedValueDomain2" ||
                root_name == "GPRangeDomain2" ||
                root_name == "GPBooleanDomain2") {
                return {MetadataXmlStatus::Available, {}};
            }
            if (root_name == "DEWorkspace" || root_name == "Domains" ||
                root_name == "ArrayOfDomain") {
                return has("Domain")
                    ? MetadataXmlInspection{MetadataXmlStatus::Available, {}}
                    : MetadataXmlInspection{MetadataXmlStatus::Empty,
                                            "workspace XML contains no domains"};
            }
            break;
        case MetadataXmlKind::LayerDefinition:
            if (known_layer_root() || root_name == "Domain2") {
                return {MetadataXmlStatus::Available, {}};
            }
            break;
        case MetadataXmlKind::FieldDomainBindings:
            if (root_name == "DEFeatureClassInfo" ||
                root_name == "DETableInfo") {
                std::vector<pugi::xml_node> fields;
                metadata_detail::find_elements(document, "GPFieldInfoEx", fields);
                if (fields.empty()) metadata_detail::find_elements(document, "FieldInfo", fields);
                if (fields.empty()) {
                    return {MetadataXmlStatus::Missing,
                            "field-domain binding elements are absent"};
                }
                for (const auto field : fields) {
                    if (!metadata_detail::node_text(metadata_detail::find_element(field, "DomainName")).empty()) {
                        return {MetadataXmlStatus::Available, {}};
                    }
                }
                return {MetadataXmlStatus::Empty,
                        "field metadata is present but no domain is bound"};
            }
            break;
        case MetadataXmlKind::Subtypes:
            if (root_name == "DEFeatureClassInfo" ||
                root_name == "DETableInfo") {
                if (has("Subtype")) {
                    return {MetadataXmlStatus::Available, {}};
                }
                if (has("Subtypes")) {
                    return {MetadataXmlStatus::Empty,
                            "subtype container is empty"};
                }
                return {MetadataXmlStatus::Missing,
                        "subtype definition is absent"};
            }
            break;
        case MetadataXmlKind::RelationshipClass:
            if (root_name == "DERelationshipClassInfo") {
                return {MetadataXmlStatus::Available, {}};
            }
            break;
        case MetadataXmlKind::FeatureDataset:
            if (root_name == "DEFeatureDataset" ||
                root_name == "DEFeatureDatasetInfo") {
                return {MetadataXmlStatus::Available, {}};
            }
            break;
    }

    return {MetadataXmlStatus::UnknownStructure,
            "well-formed XML has an unrecognized root element: " + root_name};
}


}  // namespace explorgdb

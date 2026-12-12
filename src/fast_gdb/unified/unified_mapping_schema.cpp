// 冻结原生图层结构，解析默认值并复核重开后的字段。

#include "unified_internal.h"
#include "ole_date.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace fast_gdb {
namespace unified {
namespace unified_detail_impl {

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

explorgdb::LayerDefinitionDefaults parse_layer_definition_defaults(
        const std::optional<explorgdb::LayerMetadata>& metadata) {
    return metadata
        ? explorgdb::MetadataReader::decode_layer_definition_defaults(
              metadata->definition)
        : explorgdb::LayerDefinitionDefaults{};
}

std::optional<std::string> numeric_xml_default(
        const explorgdb::LayerDefinitionDefaults& defaults,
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
        const explorgdb::LayerDefinitionDefaults& defaults) {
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
        explorgdb::LayerMetadataSnapshot& metadata_snapshot) {
    LayerSchema schema;
    schema.name = layer.name();
    auto metadata = layer.read_metadata();
    if (!metadata.ok()) return reader_error(metadata.error);
    metadata_snapshot = std::move(metadata.snapshot);
    const auto defaults =
        parse_layer_definition_defaults(metadata_snapshot.layer);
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
            metadata_snapshot.field_domains.begin(),
            metadata_snapshot.field_domains.end(),
            [&descriptor](const explorgdb::FieldDomainBinding& value) {
                return value.field_name == descriptor.name;
            });
        if (binding != metadata_snapshot.field_domains.end()) {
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

}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb

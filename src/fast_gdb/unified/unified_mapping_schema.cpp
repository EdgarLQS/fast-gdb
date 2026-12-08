// 文件说明：fast-gdb 源码实现。
// 实现职责：承载图层默认值与 schema 冻结（fast 后端），拆分自 unified_mapping.cpp。

#include "unified_internal.h"

namespace fast_gdb {
namespace unified {
namespace unified_detail_impl {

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


}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb

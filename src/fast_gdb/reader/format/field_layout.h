// 文件说明：fast-gdb 源码实现。
// 实现职责：承载对应模块的内部逻辑，具体接口和边界以头文件及项目文档为准。

#ifndef EXPLORGDB_FIELD_LAYOUT_H
#define EXPLORGDB_FIELD_LAYOUT_H

#include "binary_reader.h"
#include "explorgdb_types.h"
#include <cstddef>

namespace explorgdb {

// A legacy bitmap must use its final byte. Otherwise the first byte of
// the next field can be mistaken for an extra bitmap byte, shifting every
// subsequent value even when the misaligned parse ends exactly at row end.
inline constexpr int minimum_present_bits(size_t bitmap_bytes) noexcept {
    return bitmap_bytes == 0 ? 0 : static_cast<int>((bitmap_bytes - 1) * 8 + 1);
}

// Some edited v3 feature classes retain bytes after the last managed
// measurement. Only consider this after a complete current-schema decode.
// Rank it below every exact or zero-padded interpretation, including old
// shorter bitmaps. The suffix is opaque and never exposed as a field.
inline bool allow_managed_row_tail(uint32_t version,
                                   const std::vector<FieldDescriptor>& fields,
                                   int nullable_count, int present_bits,
                                   const uint8_t* bitmap, size_t consumed,
                                   size_t trailing) noexcept {
    if (version != 3 || present_bits != nullable_count || nullable_count < 2 ||
        !bitmap || !trailing || trailing > consumed || fields.size() < 3 ||
        fields.front().type != FieldType::ObjectId) return false;

    size_t geom = fields.size() - 1;
    while (geom > 0 && fields[geom].type == FieldType::Float64 &&
           fields[geom].flag == 3U) --geom;
    const size_t metrics = fields.size() - geom - 1;
    if (metrics < 1 || metrics > 2 || fields[geom].type != FieldType::Geometry ||
        fields[geom].flag != 7U || nullable_count <= static_cast<int>(metrics))
        return false;
    // The geometry and its one or two generated measurements must be present.
    for (int bit = nullable_count - static_cast<int>(metrics) - 1;
         bit < nullable_count; ++bit) {
        if (bitmap[bit / 8] & (1U << (bit % 8))) return false;
    }
    return true;
}

// The single source of truth for physical field widths in a row blob.
// A return value of 0 means variable-width or implicit storage.
/** 获取字段类型在行记录中的固定物理宽度。
 * @param type 字段物理类型。
 * @return 固定字节宽度；变长或隐式存储返回 0。
 */
inline constexpr size_t fixed_physical_width(FieldType type) noexcept {
    switch (type) {
        case FieldType::Int16: return 2;
        case FieldType::Int32:
        case FieldType::Float32: return 4;
        case FieldType::Int64:
        case FieldType::Float64:
        case FieldType::DateTime:
        case FieldType::Date:
        case FieldType::Time: return 8;
        case FieldType::DateTimeWithOffset: return 10; // double + int16 UTC offset minutes
        case FieldType::UUID_1:
        case FieldType::UUID_2: return 16;
        default: return 0;
    }
}

/** 跳过一个字段的物理值并推进读取器。
 * @param reader 当前行记录读取器。
 * @param type 字段物理类型。
 * @return 成功跳过时返回 true；数据不足或类型不支持时返回 false。
 */
inline bool skip_field_value(BinaryReader& reader, FieldType type) {
    const size_t width = fixed_physical_width(type);
    if (width != 0) {
        if (!reader.can_read(width)) return false;
        reader.skip(width);
        return true;
    }

    switch (type) {
        case FieldType::ObjectId:
            return true; // implicit, occupies no row bytes
        case FieldType::String:
        case FieldType::XML:
        case FieldType::Binary:
        case FieldType::Raster:
        case FieldType::Geometry: {
            const uint64_t length = reader.read_varuint();
            if (!reader.can_read(static_cast<size_t>(length))) return false;
            reader.skip(static_cast<size_t>(length));
            return true;
        }
        default:
            return false;
    }
}

} // namespace explorgdb

#endif

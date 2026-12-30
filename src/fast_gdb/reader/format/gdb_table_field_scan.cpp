// 文件说明：fast-gdb 源码实现。
// 实现职责：承载对应模块的内部逻辑，具体接口和边界以头文件及项目文档为准。

#include "projected_scan.h"
#include "field_layout.h"

#include <algorithm>
#include <bitset>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

namespace explorgdb {
namespace {

using detail::CandidateRow;

bool read_varuint_checked(const uint8_t*& cursor,
                          const uint8_t* end,
                          uint64_t& value) {
    value = 0;
    unsigned shift = 0;
    while (cursor < end && shift <= 63U) {
        const uint8_t byte = *cursor++;
        // Only bit 63 remains in the tenth byte; reject overflow before shifting.
        if (shift == 63U && (byte & 0xfeU) != 0) return false;
        value |= static_cast<uint64_t>(byte & 0x7fU) << shift;
        if ((byte & 0x80U) == 0) return true;
        shift += 7U;
    }
    return false;
}

bool set_fixed_field_ref(const uint8_t*& cursor,
                         const uint8_t* end,
                         FieldType type,
                         FieldRef& ref) {
    if (type == FieldType::ObjectId) {
        ref.data = nullptr;
        ref.byte_len = 0;
        return true;
    }
    const size_t width = fixed_physical_width(type);
    if (width == 0 || width > static_cast<size_t>(end - cursor)) return false;
    ref.data = cursor;
    ref.byte_len = width;
    cursor += width;
    return true;
}

bool all_zero(const uint8_t* cursor, const uint8_t* end) {
    while (cursor < end) {
        if (*cursor++ != 0) return false;
    }
    return true;
}

size_t bitmap_bytes_for(int nullable_count) {
    return static_cast<size_t>((nullable_count + 7) / 8);
}

// Compact physical layout for repeated candidate reads. An unselected
// column still consumes its null bit, length prefix and payload bytes.
using detail::ColumnStep;

std::vector<ColumnStep> projection_plan(const std::vector<FieldDescriptor>& fields,
                                        const std::vector<size_t>& selected) {
    if (selected.empty() || fields.size() <= 8 || selected.size() >= fields.size())
        return {};
    std::vector<ColumnStep> steps;
    steps.reserve(fields.size());
    std::vector<bool> needed(fields.size());
    for (size_t index : selected) needed[index] = true;
    int bit = 0;
    for (size_t i = 0; i < fields.size(); ++i) {
        const auto& f = fields[i];
        const auto width = fixed_physical_width(f.type);
        if (!width && f.type != FieldType::ObjectId && f.type != FieldType::String &&
            f.type != FieldType::XML && f.type != FieldType::Binary &&
            f.type != FieldType::Geometry && f.type != FieldType::Raster) return {};
        const int null_bit = (f.flag & 1U) ? bit++ : -1;
        const auto mask = static_cast<uint8_t>(null_bit < 0 ? 0 : 1U << (null_bit % 8));
        // Combine unused equal-width columns only within one bitmap byte.
        if (!needed[i] && width && !steps.empty()) {
            auto& prev = steps.back();
            if (!prev.selected && prev.width == width &&
                ((null_bit < 0 && prev.null_bit < 0) ||
                 (null_bit >= 0 && prev.null_bit >= 0 && null_bit / 8 == prev.null_bit / 8))) {
                ++prev.count;
                prev.null_mask |= mask;
                continue;
            }
        }
        steps.push_back({f.type, static_cast<uint8_t>(width), null_bit, needed[i], i, 1, mask});
    }
    return steps;
}

// Only accept the canonical decoder's first interpretation with zero padding.
// Shortened bitmaps, padded rows and malformed data need the full decoder.
bool parse_projected_refs(const std::vector<ColumnStep>& steps, size_t bitmap_bytes,
                          RowSlot fid, const uint8_t* row, size_t size,
                          std::vector<FieldRef>& refs) {
    if (!row || size < bitmap_bytes) return false;
    const auto* cursor = row + bitmap_bytes;
    const auto* end = row + size;
    for (const auto& step : steps) {
        const auto nulls = step.null_bit < 0 ? 0 : row[step.null_bit / 8] & step.null_mask;
        if (step.count > 1) {
            const size_t present = step.count - (nulls ? std::bitset<8>(nulls).count() : 0);
            const uint64_t skip = static_cast<uint64_t>(present) * step.width;
            if (skip > static_cast<uint64_t>(end - cursor)) return false;
            cursor += skip;
            continue;
        }
        const bool missing = nulls != 0;
        const bool implicit = step.type == FieldType::ObjectId;
        uint64_t bytes = 0;
        if (!missing && !implicit) {
            bytes = step.width;
            if (!bytes && !read_varuint_checked(cursor, end, bytes)) return false;
            if (bytes > static_cast<uint64_t>(end - cursor)) return false;
        }
        if (step.selected) {
            const bool is_null = missing || step.type == FieldType::Raster;
            const bool stored = !is_null && !implicit;
            refs[step.index] = FieldRef{
                step.type, stored ? cursor : nullptr,
                stored ? static_cast<size_t>(bytes) : 0, is_null,
                static_cast<int64_t>(fid + 1U)};
        }
        cursor += bytes;
    }
    return cursor == end;
}

bool parse_row_refs(const std::vector<FieldDescriptor>& fields, uint32_t version,
                    int nullable_count,
                    RowSlot fid,
                    const uint8_t* row_begin,
                    size_t row_size,
                    std::vector<FieldRef>& output,
                    std::vector<FieldRef>& scratch) {
    const int field_count = static_cast<int>(fields.size());
    if (output.size() != fields.size()) output.resize(fields.size());
    if (scratch.size() != fields.size()) scratch.resize(fields.size());

    if (row_size == 0) {
        for (int index = 0; index < field_count; ++index) {
            const FieldDescriptor& field =
                fields[static_cast<size_t>(index)];
            const bool is_object_id = field.type == FieldType::ObjectId;
            const bool is_nullable = (field.flag & 1U) != 0;
            if (!is_object_id && field.type != FieldType::Geometry &&
                !is_nullable) {
                return false;
            }
            output[static_cast<size_t>(index)] = FieldRef{
                field.type,
                nullptr,
                0,
                !is_object_id,
                static_cast<int64_t>(fid + 1U)};
        }
        return true;
    }
    if (row_begin == nullptr) return false;

    const uint8_t* row_end = row_begin + row_size;
    const size_t max_bitmap_bytes = bitmap_bytes_for(nullable_count);
    size_t best_padding = row_size + 1U;
    bool accepted = false;

    for (size_t bitmap_bytes = max_bitmap_bytes;; --bitmap_bytes) {
        if (bitmap_bytes <= row_size) {
            const int max_present_bits = std::min(
                nullable_count, static_cast<int>(bitmap_bytes * 8U));
            for (int present_bits = max_present_bits;
                 present_bits >= minimum_present_bits(bitmap_bytes);
                 --present_bits) {
                const uint8_t* cursor = row_begin + bitmap_bytes;
                const uint8_t* bitmap =
                    bitmap_bytes == 0 ? nullptr : row_begin;
                int nullable_bit = 0;
                bool valid = true;

                for (int index = 0; index < field_count; ++index) {
                    const FieldDescriptor& field =
                        fields[static_cast<size_t>(index)];
                    FieldRef& ref = scratch[static_cast<size_t>(index)];
                    ref = FieldRef{};
                    ref.type = field.type;
                    ref.implicit_value = static_cast<int64_t>(fid + 1U);

                    if ((field.flag & 1U) != 0) {
                        const size_t byte_index =
                            static_cast<size_t>(nullable_bit / 8);
                        const unsigned bit_index =
                            static_cast<unsigned>(nullable_bit % 8);
                        ref.is_null = nullable_bit >= present_bits ||
                            bitmap == nullptr || byte_index >= bitmap_bytes ||
                            ((bitmap[byte_index] >> bit_index) & 1U) != 0;
                        ++nullable_bit;
                    }
                    if (ref.is_null) continue;

                    if (field.type == FieldType::ObjectId ||
                        fixed_physical_width(field.type) != 0) {
                        valid = set_fixed_field_ref(
                            cursor, row_end, field.type, ref);
                        if (!valid) break;
                        continue;
                    }

                    switch (field.type) {
                        case FieldType::String:
                        case FieldType::XML:
                        case FieldType::Binary:
                        case FieldType::Geometry:
                        case FieldType::Raster: {
                            uint64_t encoded_size = 0;
                            if (!read_varuint_checked(
                                    cursor, row_end, encoded_size) ||
                                encoded_size > static_cast<uint64_t>(
                                    row_end - cursor) ||
                                encoded_size > static_cast<uint64_t>(
                                    std::numeric_limits<size_t>::max())) {
                                valid = false;
                                break;
                            }
                            const size_t value_size =
                                static_cast<size_t>(encoded_size);
                            if (field.type == FieldType::Raster) {
                                ref.is_null = true;
                            } else {
                                ref.data = cursor;
                                ref.byte_len = value_size;
                            }
                            cursor += value_size;
                            break;
                        }
                        default:
                            valid = false;
                            break;
                    }
                    if (!valid) break;
                }

                if (!valid) continue;
                size_t padding = static_cast<size_t>(row_end - cursor);
                if (!all_zero(cursor, row_end)) {
                    if (!allow_managed_row_tail(version, fields, nullable_count,
                            present_bits, row_begin, cursor - row_begin, padding)) continue;
                    padding = row_size;
                }
                if (padding >= best_padding) continue;
                best_padding = padding;
                // The next attempt overwrites every accepted field. Keep the
                // best interpretation without copying all refs on every row.
                output.swap(scratch);
                accepted = true;
                if (padding == 0) break;
            }
        }
        if (accepted && best_padding == 0) break;
        if (bitmap_bytes == 0) break;
    }

    return accepted;
}

} // namespace

std::optional<uint64_t> GdbTableParser::try_scan_mapped_ranges(
    const std::vector<FieldRange>& ranges, const ScanCallback& callback) const {
    if (!mapped_data_ || !active_feature_fids_dense_ || !feature_offsets_ ||
        !feature_block_bitmap_.empty()) return std::nullopt;
    if (!callback || ranges.empty() || fields_.empty()) return 0;

    RowSlot previous_end = 0;
    for (const auto& range : ranges) {
        if (range.begin < previous_end || range.begin > range.end ||
            range.end > logical_row_count_ || range.end > feature_offsets_->size())
            return 0;
        previous_end = range.end;
    }

    // No sparse block translation. Traverse in logical FID order even when
    // an updated record lives at a lower physical offset than its predecessor.
    const auto* offsets = feature_offsets_->data();
    const auto bytes = static_cast<uint64_t>(file_size_);
    const int nullable = nullable_field_count();
    std::vector<FieldRef> refs(fields_.size()), scratch(fields_.size());
    uint64_t scanned = 0;
    for (const auto& range : ranges) {
        for (RowSlot fid = range.begin; fid < range.end; ++fid) {
            const uint64_t offset = offsets[fid];
            if (!offset || offset > bytes || bytes - offset < 4U) return scanned;
            uint32_t size;
            std::memcpy(&size, mapped_data_ + offset, sizeof(size));
            if (size > bytes - offset - 4U) return scanned;
            if (!parse_row_refs(fields_, header_.version, nullable, fid, mapped_data_ + offset + 4U,
                                size, refs, scratch) ||
                !callback(fid, refs.data(), static_cast<int>(refs.size()))) return scanned;
            ++scanned;
        }
    }
    return scanned;
}

uint64_t GdbTableParser::scan_field_candidates(
    const std::vector<RowSlot>& candidates,
    ScanCallback callback) {
    return scan_projected_candidates(candidates, {}, std::move(callback));
}

uint64_t GdbTableParser::scan_projected_candidates(
    const std::vector<RowSlot>& candidates,
    const std::vector<size_t>& selected, ScanCallback callback) {
    if (!callback || candidates.empty()) return 0;
    return detail::ProjectedScan(*this, selected).scan(candidates, callback);
}

detail::ProjectedScan::ProjectedScan(GdbTableParser& table, const std::vector<size_t>& selected)
    : table_(table), nullable_count_(table.nullable_field_count()) {
    for (size_t index : selected)
        if (index >= table.fields_.size()) return;
    steps_ = projection_plan(table.fields_, selected);
    refs_.resize(table.fields_.size());
    valid_ = !table.fields_.empty();
}

uint64_t detail::ProjectedScan::scan(const std::vector<RowSlot>& candidates,
                                     const GdbTableParser::ScanCallback& callback) {
    if (!valid_ || !callback || candidates.empty() || !table_.active_feature_count()) return 0;
    const auto& fields_ = table_.fields_;
    const uint64_t file_size64 = static_cast<uint64_t>(table_.file_size_);
    const int field_count = static_cast<int>(fields_.size());
    const int nullable_count = nullable_count_;
    auto& refs = refs_;
    auto& scratch = scratch_;
    std::vector<uint8_t> oversized;
    uint64_t scanned = 0;
    const auto& steps = steps_;
    const size_t bitmap_bytes = bitmap_bytes_for(nullable_count);
    auto emit_candidate = [&](RowSlot fid,
                              const uint8_t* row_begin,
                              size_t row_size) -> bool {
        const bool projected = !steps.empty() &&
            parse_projected_refs(steps, bitmap_bytes, fid, row_begin, row_size, refs);
        if (!projected && !parse_row_refs(fields_, table_.header_.version, nullable_count, fid,
                                         row_begin, row_size, refs, scratch)) {
            return false;
        }
        if (capture_) {
            layout_.length = 0;
            if (projected && bitmap_bytes <= sizeof(layout_.flags)) {
                layout_.length = static_cast<uint32_t>(row_size);
                layout_.count = static_cast<uint8_t>(bitmap_bytes);
                if (bitmap_bytes) std::memcpy(layout_.flags, row_begin, bitmap_bytes);
            }
        }
        if (!callback(fid, refs.data(), field_count)) return false;
        ++scanned;
        return true;
    };

    bool physical_offsets_monotonic = true;
    uint64_t previous_offset = 0;
    bool have_previous_offset = false;
    for (RowSlot fid : candidates) {
        const uint64_t offset = table_.feature_offset(fid);
        if (offset == 0 || offset > file_size64 ||
            file_size64 - offset < 4U) {
            return 0;
        }
        if (have_previous_offset && offset < previous_offset)
            physical_offsets_monotonic = false;
        previous_offset = offset;
        have_previous_offset = true;
    }

    // The common Linux/macOS path has a full mmap and candidates already sorted
    // by FID. When their physical offsets are also monotonic, scanning them
    // directly avoids allocating and sorting a second candidate vector.
    if (table_.mapped_data_ != nullptr && physical_offsets_monotonic) {
        for (RowSlot fid : candidates) {
            const uint64_t offset = table_.feature_offset(fid);
            uint32_t row_size = 0;
            std::memcpy(&row_size, table_.mapped_data_ + offset, sizeof(row_size));
            if (static_cast<uint64_t>(row_size) >
                file_size64 - offset - 4U) {
                return 0;
            }
            const uint8_t* row_begin = row_size == 0
                ? nullptr
                : table_.mapped_data_ + offset + 4U;
            if (!emit_candidate(fid, row_begin, row_size)) break;
        }
        return scanned;
    }

    auto& physical = physical_;
    physical.clear();
    physical.reserve(candidates.size());
    for (RowSlot fid : candidates)
        physical.push_back(CandidateRow{fid, table_.feature_offset(fid)});
    std::sort(physical.begin(), physical.end(),
              [](const CandidateRow& left, const CandidateRow& right) {
                  if (left.offset != right.offset)
                      return left.offset < right.offset;
                  return left.fid < right.fid;
              });

    for (const CandidateRow& candidate : physical) {
        uint32_t row_size = 0;
        const uint8_t* row_begin = nullptr;

        if (table_.mapped_data_ != nullptr) {
            std::memcpy(&row_size,
                        table_.mapped_data_ + candidate.offset,
                        sizeof(row_size));
            if (static_cast<uint64_t>(row_size) >
                file_size64 - candidate.offset - 4U) {
                return 0;
            }
            row_begin = row_size == 0
                ? nullptr
                : table_.mapped_data_ + candidate.offset + 4U;
        } else {
            uint8_t prefix[4];
            if (!table_.read_at(candidate.offset, prefix, sizeof(prefix))) return 0;
            std::memcpy(&row_size, prefix, sizeof(row_size));
            if (static_cast<uint64_t>(row_size) >
                file_size64 - candidate.offset - 4U) {
                return 0;
            }
            constexpr size_t max_retained = 1024 * 1024;
            auto& row_bytes = row_size > max_retained ? oversized : bytes_;
            if (row_size <= max_retained && row_size > bytes_.capacity())
                bytes_.reserve(max_retained < 2ULL * row_size ? max_retained : 2ULL * row_size);
            row_bytes.resize(row_size);
            if (row_size != 0 &&
                !table_.read_at(candidate.offset + 4U,
                         row_bytes.data(), row_bytes.size())) {
                return 0;
            }
            row_begin = row_size == 0 ? nullptr : row_bytes.data();
        }

        if (!emit_candidate(candidate.fid, row_begin, row_size)) break;
    }
    return scanned;
}

bool GdbTableParser::read_binary_field_by_fid(
        RowSlot fid,
        size_t field_index,
        size_t max_bytes,
        std::vector<uint8_t>& output,
        size_t& value_size,
        bool& is_null,
        bool& limit_exceeded) {
    output.clear();
    value_size = 0;
    is_null = false;
    limit_exceeded = false;
    if (fid >= logical_row_count_ || field_index >= fields_.size() ||
        fields_[field_index].type != FieldType::Binary ||
        feature_offset(fid) == 0) {
        return false;
    }

    const uint64_t row_offset = feature_offset(fid);
    const uint64_t file_size64 = static_cast<uint64_t>(file_size_);
    if (row_offset > file_size64 || file_size64 - row_offset < 4U) {
        return false;
    }
    uint32_t row_size = 0;
    if (!read_at(row_offset, &row_size, sizeof(row_size)) ||
        static_cast<uint64_t>(row_size) > file_size64 - row_offset - 4U) {
        return false;
    }
    if (row_size == 0) {
        is_null = true;
        return true;
    }

    const uint64_t row_begin = row_offset + 4U;
    const uint64_t row_end = row_begin + row_size;
    const int field_count = static_cast<int>(fields_.size());
    const int nullable_count = nullable_field_count();
    const size_t max_bitmap_bytes =
        static_cast<size_t>((nullable_count + 7) / 8);
    const auto read_byte = [this](uint64_t offset, uint8_t& value) {
        if (mapped_data_ != nullptr) {
            if (offset >= static_cast<uint64_t>(file_size_)) return false;
            value = mapped_data_[static_cast<size_t>(offset)];
            return true;
        }
        return read_at(offset, &value, sizeof(value));
    };
    const auto is_zero_range = [this](uint64_t begin, uint64_t end) {
        if (begin > end || end > static_cast<uint64_t>(file_size_))
            return false;
        if (mapped_data_ != nullptr) {
            for (uint64_t offset = begin; offset < end; ++offset) {
                if (mapped_data_[static_cast<size_t>(offset)] != 0)
                    return false;
            }
            return true;
        }
        uint8_t buffer[256];
        while (begin < end) {
            const size_t chunk = static_cast<size_t>(std::min<uint64_t>(
                end - begin, sizeof(buffer)));
            if (!read_at(begin, buffer, chunk)) return false;
            for (size_t index = 0; index < chunk; ++index) {
                if (buffer[index] != 0) return false;
            }
            begin += chunk;
        }
        return true;
    };
    const auto read_varuint = [&read_byte](uint64_t& offset,
                                          uint64_t end,
                                          uint64_t& value) {
        value = 0;
        unsigned shift = 0;
        for (unsigned index = 0; index < 10; ++index) {
            if (offset >= end) return false;
            uint8_t byte = 0;
            if (!read_byte(offset, byte)) return false;
            ++offset;
            if (shift == 63U && (byte & 0x7eU) != 0) return false;
            value |= static_cast<uint64_t>(byte & 0x7fU) << shift;
            if ((byte & 0x80U) == 0) return true;
            shift += 7U;
        }
        return false;
    };

    size_t best_padding = static_cast<size_t>(row_size) + 1U;
    uint64_t best_value_offset = 0;
    size_t best_value_size = 0;
    bool best_is_null = false;
    bool accepted = false;

    for (size_t bitmap_bytes = max_bitmap_bytes;; --bitmap_bytes) {
        if (bitmap_bytes <= static_cast<size_t>(row_size)) {
            std::vector<uint8_t> bitmap(bitmap_bytes);
            if (bitmap_bytes != 0 &&
                !read_at(row_begin, bitmap.data(), bitmap_bytes)) {
                return false;
            }
            const int max_present_bits = std::min(
                nullable_count, static_cast<int>(bitmap_bytes * 8U));
            for (int present_bits = max_present_bits;
                 present_bits >= minimum_present_bits(bitmap_bytes);
                 --present_bits) {
                uint64_t cursor = row_begin + bitmap_bytes;
                int nullable_bit = 0;
                bool valid = true;
                bool target_is_null = false;
                uint64_t target_offset = 0;
                size_t target_size = 0;

                for (int index = 0; index < field_count; ++index) {
                    const auto& field = fields_[static_cast<size_t>(index)];
                    bool field_is_null = false;
                    if ((field.flag & 1U) != 0) {
                        const size_t byte_index =
                            static_cast<size_t>(nullable_bit / 8);
                        const unsigned bit_index =
                            static_cast<unsigned>(nullable_bit % 8);
                        field_is_null = nullable_bit >= present_bits ||
                            bitmap.empty() || byte_index >= bitmap_bytes ||
                            ((bitmap[byte_index] >> bit_index) & 1U) != 0;
                        ++nullable_bit;
                    }
                    if (static_cast<size_t>(index) == field_index) {
                        target_is_null = field_is_null;
                    }
                    if (field_is_null) continue;

                    if (field.type == FieldType::ObjectId) continue;
                    const size_t fixed_width = fixed_physical_width(field.type);
                    if (fixed_width != 0) {
                        if (fixed_width > row_end - cursor) {
                            valid = false;
                            break;
                        }
                        cursor += fixed_width;
                        continue;
                    }

                    switch (field.type) {
                        case FieldType::String:
                        case FieldType::XML:
                        case FieldType::Binary:
                        case FieldType::Geometry:
                        case FieldType::Raster: {
                            uint64_t encoded_size = 0;
                            if (!read_varuint(cursor, row_end, encoded_size) ||
                                encoded_size > row_end - cursor ||
                                encoded_size > static_cast<uint64_t>(
                                    std::numeric_limits<size_t>::max())) {
                                valid = false;
                                break;
                            }
                            if (static_cast<size_t>(index) == field_index) {
                                target_offset = cursor;
                                target_size =
                                    static_cast<size_t>(encoded_size);
                                target_is_null = false;
                            }
                            cursor += encoded_size;
                            break;
                        }
                        default:
                            valid = false;
                            break;
                    }
                    if (!valid) break;
                }

                if (!valid || cursor > row_end) continue;
                size_t padding = static_cast<size_t>(row_end - cursor);
                if (!is_zero_range(cursor, row_end)) {
                    if (!allow_managed_row_tail(header_.version, fields_, nullable_count,
                            present_bits, bitmap.data(), cursor - row_begin, padding)) continue;
                    padding = row_size;
                }
                if (padding >= best_padding) continue;
                best_padding = padding;
                best_value_offset = target_offset;
                best_value_size = target_size;
                best_is_null = target_is_null;
                accepted = true;
                if (padding == 0) break;
            }
        }
        if (accepted && best_padding == 0) break;
        if (bitmap_bytes == 0) break;
    }

    if (!accepted) return false;
    is_null = best_is_null;
    value_size = best_is_null ? 0 : best_value_size;
    if (is_null) return true;
    if (best_value_size > max_bytes) {
        limit_exceeded = true;
        return true;
    }
    if (best_value_size != 0) {
        output.resize(best_value_size);
        if (!read_at(best_value_offset, output.data(), output.size())) {
            output.clear();
            return false;
        }
    }
    return true;
}

} // namespace explorgdb

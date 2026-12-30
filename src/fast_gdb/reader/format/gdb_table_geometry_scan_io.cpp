// 文件说明：fast-gdb 源码实现。
// 实现职责：几何扫描的记录定位、批量读取与追踪辅助（拆分自 gdb_table_geometry_scan.cpp）。

#include "gdb_table_geometry_scan_internal.h"
#include "field_layout.h"
#include "explorgdb_constants.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <deque>
#include <future>
#endif

namespace explorgdb {
namespace geometry_scan_detail {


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

bool skip_value(const FieldDescriptor& field,
                const uint8_t*& cursor,
                const uint8_t* end,
                const uint8_t** value_data,
                size_t* value_size) {
    if (value_data != nullptr) *value_data = nullptr;
    if (value_size != nullptr) *value_size = 0;
    if (field.type == FieldType::ObjectId) return true;

    const size_t fixed_width = fixed_physical_width(field.type);
    if (fixed_width != 0) {
        if (fixed_width > static_cast<size_t>(end - cursor)) return false;
        if (value_data != nullptr) *value_data = cursor;
        if (value_size != nullptr) *value_size = fixed_width;
        cursor += fixed_width;
        return true;
    }

    switch (field.type) {
        case FieldType::String:
        case FieldType::XML:
        case FieldType::Binary:
        case FieldType::Raster:
        case FieldType::Geometry: {
            uint64_t encoded_size = 0;
            if (!read_varuint_checked(cursor, end, encoded_size)) return false;
            if (encoded_size > static_cast<uint64_t>(end - cursor) ||
                encoded_size > static_cast<uint64_t>(
                    std::numeric_limits<size_t>::max())) {
                return false;
            }
            const size_t size = static_cast<size_t>(encoded_size);
            if (value_data != nullptr) *value_data = cursor;
            if (value_size != nullptr) *value_size = size;
            cursor += size;
            return true;
        }
        default:
            return false;
    }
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

bool null_bit(const uint8_t* bitmap,
              size_t bitmap_bytes,
              int nullable_bit,
              int present_bits) {
    if (nullable_bit >= present_bits) return true;
    const size_t byte_index = static_cast<size_t>(nullable_bit / 8);
    if (bitmap == nullptr || byte_index >= bitmap_bytes) return true;
    const unsigned bit_index = static_cast<unsigned>(nullable_bit % 8);
    return ((bitmap[byte_index] >> bit_index) & 1U) != 0;
}

GeometryLocation locate_geometry(const std::vector<FieldDescriptor>& fields,
                                 int geometry_field_index,
                                 uint32_t version, int nullable_count,
                                 const uint8_t* row_begin,
                                 const uint8_t* row_end) {
    GeometryLocation result;
    const size_t max_bitmap_bytes = bitmap_bytes_for(nullable_count);
    size_t best_padding = static_cast<size_t>(row_end - row_begin) + 1;

    for (size_t bitmap_bytes = max_bitmap_bytes;; --bitmap_bytes) {
        if (bitmap_bytes <= static_cast<size_t>(row_end - row_begin)) {
            const int max_present_bits = std::min(
                nullable_count, static_cast<int>(bitmap_bytes * 8));
            for (int present_bits = max_present_bits;
                 present_bits >= minimum_present_bits(bitmap_bytes);
                 --present_bits) {
                const uint8_t* cursor = row_begin + bitmap_bytes;
                const uint8_t* bitmap = bitmap_bytes == 0 ? nullptr : row_begin;
                const uint8_t* geometry = nullptr;
                size_t geometry_size = 0;
                bool geometry_null = true;
                int nullable_bit = 0;
                bool valid = true;

                for (size_t field_index = 0;
                     field_index < fields.size();
                     ++field_index) {
                    const FieldDescriptor& field = fields[field_index];
                    bool is_null = false;
                    if ((field.flag & 1U) != 0) {
                        is_null = null_bit(bitmap, bitmap_bytes,
                                           nullable_bit, present_bits);
                        ++nullable_bit;
                    }
                    if (is_null) {
                        if (static_cast<int>(field_index) ==
                            geometry_field_index) {
                            geometry_null = true;
                        }
                        continue;
                    }

                    const uint8_t* value_data = nullptr;
                    size_t value_size = 0;
                    if (!skip_value(field, cursor, row_end,
                                    &value_data, &value_size)) {
                        valid = false;
                        break;
                    }
                    if (static_cast<int>(field_index) ==
                        geometry_field_index) {
                        geometry = value_data;
                        geometry_size = value_size;
                        geometry_null = false;
                    }
                }

                if (!valid) continue;
                size_t padding = static_cast<size_t>(row_end - cursor);
                if (!all_zero(cursor, row_end)) {
                    if (!allow_managed_row_tail(version, fields, nullable_count,
                            present_bits, row_begin, cursor - row_begin, padding)) continue;
                    padding = static_cast<size_t>(row_end - row_begin);
                }
                if (padding >= best_padding) continue;

                result.accepted = true;
                result.geometry = geometry;
                result.geometry_size = geometry_size;
                result.geometry_null = geometry_null;
                best_padding = padding;
                if (padding == 0) break;
            }
        }
        if (result.accepted && best_padding == 0) break;
        if (bitmap_bytes == 0) break;
    }
    return result;
}

size_t bounded_window_bytes(const char* env_name,
                            size_t default_mebibytes) {
    constexpr size_t kMiB = 1024U * 1024U;
    constexpr size_t kMaximumWindowMiB = 8U;
    const char* value = std::getenv(env_name);
    if (value == nullptr || *value == '\0') return default_mebibytes * kMiB;

    char* end = nullptr;
    const unsigned long parsed = std::strtoul(value, &end, 10);
    if (end == value || *end != '\0' || parsed == 0)
        return default_mebibytes * kMiB;
    return std::min<size_t>(static_cast<size_t>(parsed), kMaximumWindowMiB) * kMiB;
}

size_t dense_batch_bytes() {
    return bounded_window_bytes("FAST_GDB_WINDOWS_BATCH_MB", 4U);
}

size_t sparse_batch_bytes() {
    return bounded_window_bytes("FAST_GDB_WINDOWS_SPARSE_WINDOW_MB", 1U);
}

bool io_trace_enabled() {
    const char* value = std::getenv("FAST_GDB_WINDOWS_IO_TRACE");
    return value != nullptr && value[0] == '1';
}

#ifdef _WIN32
size_t async_depth() {
    constexpr size_t kDefaultDepth = 4U;
    constexpr size_t kMaximumDepth = 8U;
    const char* enabled = std::getenv("FAST_GDB_WINDOWS_ASYNC_IO");
    if (enabled == nullptr || enabled[0] != '1') return 1U;

    const char* value = std::getenv("FAST_GDB_WINDOWS_ASYNC_DEPTH");
    if (value == nullptr || *value == '\0') return kDefaultDepth;
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(value, &end, 10);
    if (end == value || *end != '\0' || parsed == 0) return kDefaultDepth;
    return std::min<size_t>(static_cast<size_t>(parsed), kMaximumDepth);
}

bool force_async_launch_failure() {
    const char* value = std::getenv("FAST_GDB_FORCE_ASYNC_LAUNCH_FAILURE");
    return value != nullptr && value[0] == '1';
}

#endif

bool has_record_prefix(uint64_t offset, uint64_t file_size) {
    return offset <= file_size && file_size - offset >= 4U;
}

bool valid_record_size(uint64_t offset, uint32_t row_size,
                       uint64_t file_size) {
    return has_record_prefix(offset, file_size) &&
           static_cast<uint64_t>(row_size) <= file_size - offset - 4U;
}

bool row_prefix_fits(const ReadBatch& batch, uint64_t offset) {
    if ((!batch.active_count && batch.rows.empty()) || offset < batch.offset) return false;
    const uint64_t local64 = offset - batch.offset;
    if (local64 > std::numeric_limits<size_t>::max()) return false;
    const size_t local = static_cast<size_t>(local64);
    return local <= batch.size && batch.size - local >= 4U;
}

ReadBatch start_batch(uint64_t offset, uint64_t file_size,
                      size_t batch_limit) {
    ReadBatch batch;
    batch.offset = offset;
    batch.size = static_cast<size_t>(std::min<uint64_t>(
        batch_limit, file_size - offset));
    return batch;
}

std::vector<ReadBatch> build_sparse_batches(
    const std::vector<RowRef>& rows,
    uint64_t file_size,
    size_t batch_limit) {
    std::vector<ReadBatch> batches;
    ReadBatch current;
    for (const RowRef& row : rows) {
        if (!row_prefix_fits(current, row.offset)) {
            if (!current.rows.empty()) batches.push_back(std::move(current));
            current = start_batch(row.offset, file_size, batch_limit);
        }
        current.rows.push_back(row);
    }
    if (!current.rows.empty()) batches.push_back(std::move(current));
    return batches;
}

void trace_scan(const char* scanner,
                const char* mode,
                uint64_t records,
                const IoCounters& counters,
                bool failed) {
    if (!io_trace_enabled()) return;
    std::fprintf(stderr,
                 "fast-gdb windows %s: mode=%s records=%llu "
                 "batch_reads=%llu bytes=%llu exact_reads=%llu "
                 "exact_bytes=%llu overlapped_batches=%llu "
                 "async_depth=%zu failed=%s\n",
                 scanner,
                 mode,
                 static_cast<unsigned long long>(records),
                 static_cast<unsigned long long>(counters.batch_reads),
                 static_cast<unsigned long long>(counters.batch_bytes),
                 static_cast<unsigned long long>(counters.exact_reads),
                 static_cast<unsigned long long>(counters.exact_bytes),
                 static_cast<unsigned long long>(counters.overlapped_batches),
                 counters.actual_async_depth,
                 failed ? "true" : "false");
}


}  // namespace geometry_scan_detail
}  // namespace explorgdb

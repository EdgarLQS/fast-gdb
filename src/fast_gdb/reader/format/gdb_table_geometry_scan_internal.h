// 文件说明：fast-gdb 源码实现。
// 实现职责：几何扫描的记录定位、批量读取与追踪助手声明
// （gdb_table_geometry_scan.cpp 拆分出的私有 TU 之间共用；不安装、不导出）。

#ifndef EXPLORGDB_GDB_TABLE_GEOMETRY_SCAN_INTERNAL_H
#define EXPLORGDB_GDB_TABLE_GEOMETRY_SCAN_INTERNAL_H

#include "gdb_table.h"
#ifdef _WIN32
#include "windows_sliding_map.h"
#endif

#include <cstddef>
#include <cstdint>
#include <vector>

namespace explorgdb {
namespace geometry_scan_detail {

struct GeometryLocation {
    bool accepted = false;
    const uint8_t* geometry = nullptr;
    size_t geometry_size = 0;
    bool geometry_null = true;
};

#ifdef _WIN32
struct SlidingMapReset {
    explicit SlidingMapReset(FastGdbSlidingMap& map) : map_(map) {}
    ~SlidingMapReset() { map_.reset(); }
    FastGdbSlidingMap& map_;
};
#endif

struct RowRef {
    RowSlot fid = 0;
    uint64_t offset = 0;
};

struct ReadBatch {
    uint64_t offset = 0;
    size_t size = 0;
    // Sequential batches address the parser's existing active-FID array.
    // Sparse batches own an explicit physical ordering instead.
    size_t first_active = 0;
    size_t active_count = 0;
    std::vector<RowRef> rows;
};

struct BatchResult {
    ReadBatch batch;
    std::vector<uint8_t> bytes;
    bool ok = false;
    bool overlapped_attempted = false;
};

struct IoCounters {
    uint64_t batch_reads = 0;
    uint64_t batch_bytes = 0;
    uint64_t exact_reads = 0;
    uint64_t exact_bytes = 0;
    uint64_t overlapped_batches = 0;
    size_t actual_async_depth = 0;
};

bool read_varuint_checked(const uint8_t*& cursor, const uint8_t* end,
                          uint64_t& value);
bool skip_value(const FieldDescriptor& field, const uint8_t*& cursor,
                const uint8_t* end, const uint8_t** value_data,
                size_t* value_size);
bool all_zero(const uint8_t* cursor, const uint8_t* end);
size_t bitmap_bytes_for(int nullable_count);
bool null_bit(const uint8_t* bitmap, size_t bitmap_bytes, int nullable_bit,
              int present_bits);
GeometryLocation locate_geometry(const std::vector<FieldDescriptor>& fields,
                                 int geometry_field_index,
                                 uint32_t version, int nullable_count, const uint8_t* row_begin,
                                 const uint8_t* row_end);
size_t bounded_window_bytes(const char* env_name, size_t default_mebibytes);
size_t dense_batch_bytes();
size_t sparse_batch_bytes();
bool io_trace_enabled();
size_t async_depth();
bool force_async_launch_failure();
bool has_record_prefix(uint64_t offset, uint64_t file_size);
bool valid_record_size(uint64_t offset, uint32_t row_size,
                       uint64_t file_size);
bool row_prefix_fits(const ReadBatch& batch, uint64_t offset);
ReadBatch start_batch(uint64_t offset, uint64_t file_size,
                      size_t batch_limit);
std::vector<ReadBatch> build_sparse_batches(const std::vector<RowRef>& rows,
                                            uint64_t file_size,
                                            size_t batch_limit);
void trace_scan(const char* scanner, const char* mode, uint64_t records,
                const IoCounters& counters, bool failed);

}  // namespace geometry_scan_detail
}  // namespace explorgdb

#endif  // EXPLORGDB_GDB_TABLE_GEOMETRY_SCAN_INTERNAL_H

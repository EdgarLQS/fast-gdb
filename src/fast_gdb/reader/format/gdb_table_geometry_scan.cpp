// src/fast_gdb/reader/format/gdb_table_geometry_scan.cpp
// 几何字段扫描 — 零拷贝跳过 Geometry blob、按需物化 GeometryValue 的扫描器实现。

#include "gdb_table.h"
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

#include "gdb_table_geometry_scan_internal.h"

namespace explorgdb {
namespace {
// The canonical locator tries all present nullable bits first and accepts
// an exact-length match immediately. Only specialize that first attempt.
struct FixedGeometryLayout {
    size_t prefix = 0, suffix = 0;
    bool enabled = false;
    geometry_scan_detail::GeometryLocation locate(
        const std::vector<FieldDescriptor>& fields, int index, uint32_t version,
        int nullable, const uint8_t* begin, const uint8_t* end) const {
        if (enabled && static_cast<size_t>(end - begin) > prefix + suffix &&
            (!nullable || !(begin[0] & ((1U << nullable) - 1U)))) {
            const size_t length = begin[prefix];
            if (length && length < 128 && prefix + 1 + length + suffix == static_cast<size_t>(end - begin))
                return {true, begin + prefix + 1, length, false};
        }
        return geometry_scan_detail::locate_geometry(fields, index, version, nullable, begin, end);
    }
};

FixedGeometryLayout fixed_geometry_layout(const std::vector<FieldDescriptor>& fields,
                                          int index, int nullable) {
    if (nullable < 0 || nullable > 8) return {};
    FixedGeometryLayout layout;
    layout.prefix = nullable ? 1 : 0;
    for (size_t i = 0; i < fields.size(); ++i) {
        if (i == static_cast<size_t>(index) || fields[i].type == FieldType::ObjectId) continue;
        const size_t width = fixed_physical_width(fields[i].type);
        if (!width) return {};
        (i < static_cast<size_t>(index) ? layout.prefix : layout.suffix) += width;
    }
    layout.enabled = true;
    return layout;
}
} // namespace

// 方法实现：具体用途、参数和返回值契约见对应头文件或本文件声明。
// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
uint64_t GdbTableParser::scan_geometry_blobs(GeometryScanCallback callback) {
    if (!callback || fields_.empty() || active_feature_count() == 0 ||
        geometry_field_index_ < 0 ||
        geometry_field_index_ >= static_cast<int>(fields_.size())) {
        return 0;
    }

    const uint64_t file_size64 = static_cast<uint64_t>(file_size_);
    const int nullable_count = nullable_field_count();
    const auto layout = fixed_geometry_layout(fields_, geometry_field_index_, nullable_count);
    uint64_t scanned = 0;

    // A dense table has no missing logical blocks. Use its validated offsets
    // directly, but do not assume edits preserved physical order.
    const size_t active_rows = active_feature_count();
    const uint64_t* dense = active_feature_fids_dense_ && feature_offsets_ &&
        feature_block_bitmap_.empty() && active_rows <= feature_offsets_->size()
        ? feature_offsets_->data() : nullptr;

    auto emit_row = [&](RowSlot fid,
                        const uint8_t* row_begin,
                        size_t row_size) -> bool {
        if (row_size == 0) {
            if (!callback(fid, nullptr, 0, true)) return false;
            ++scanned;
            return true;
        }
        if (row_begin == nullptr) return false;
        const auto located = layout.locate(
            fields_, geometry_field_index_, header_.version, nullable_count,
            row_begin, row_begin + row_size);
        if (!located.accepted) {
            if (!callback(fid, nullptr, 0, false)) return false;
        } else if (!callback(fid, located.geometry, located.geometry_size,
                             located.geometry_null)) {
            return false;
        }
        ++scanned;
        return true;
    };

    if (mapped_data_ != nullptr) {
        for (size_t active_index = 0;
             active_index < active_feature_count(); ++active_index) {
            const RowSlot fid = dense ? active_index : active_feature_fid_at(active_index);
            const uint64_t offset = dense ? dense[active_index] : feature_offset(fid);
            if (offset == 0 || offset >= file_size64) continue;
            if (!geometry_scan_detail::has_record_prefix(offset, file_size64)) return 0;

            uint32_t row_size = 0;
            std::memcpy(&row_size, mapped_data_ + offset, sizeof(row_size));
            if (!geometry_scan_detail::valid_record_size(offset, row_size, file_size64)) return 0;
            if (!emit_row(fid, mapped_data_ + offset + 4U, row_size)) break;
        }
        geometry_scan_detail::trace_scan("dense-scan", "mmap", scanned, geometry_scan_detail::IoCounters{}, false);
        return scanned;
    }

#ifdef _WIN32
    if (fd_ >= 0) {
        sliding_map_.reset();
        if (sliding_map_.open(fd_)) {
            geometry_scan_detail::SlidingMapReset reset(sliding_map_);
            const size_t preferred = geometry_scan_detail::dense_batch_bytes();
            for (size_t active_index = 0;
                 active_index < active_feature_count(); ++active_index) {
                const RowSlot fid = active_feature_fid_at(active_index);
                const uint64_t offset = feature_offset(fid);
                if (offset == 0 || offset >= file_size64) continue;
                if (!geometry_scan_detail::has_record_prefix(offset, file_size64)) return 0;

                const uint8_t* prefix = sliding_map_.map(offset, 4U, preferred);
                if (prefix == nullptr) return 0;
                uint32_t row_size = 0;
                std::memcpy(&row_size, prefix, sizeof(row_size));
                if (!geometry_scan_detail::valid_record_size(offset, row_size, file_size64)) return 0;

                if (row_size == 0) {
                    if (!emit_row(fid, nullptr, 0)) break;
                    continue;
                }
                const uint8_t* row = sliding_map_.map(
                    offset + 4U,
                    static_cast<size_t>(row_size),
                    std::max(preferred, static_cast<size_t>(row_size)));
                if (row == nullptr) return 0;
                if (!emit_row(fid, row, row_size)) break;
            }
            geometry_scan_detail::trace_scan("dense-scan", "mmap-windowed", scanned,
                       geometry_scan_detail::IoCounters{}, false);
            return scanned;
        }
    }
#endif

    if (fd_ < 0) return 0;

    const size_t batch_limit = geometry_scan_detail::dense_batch_bytes();
    geometry_scan_detail::ReadBatch current;
    geometry_scan_detail::IoCounters counters;
    bool io_failed = false;
    bool callback_stopped = false;

    auto read_sync = [&](geometry_scan_detail::ReadBatch batch) -> geometry_scan_detail::BatchResult {
        geometry_scan_detail::BatchResult result;
        result.batch = std::move(batch);
        try {
            result.bytes.resize(result.batch.size);
            result.ok = result.batch.size != 0 &&
                        read_at(result.batch.offset,
                                result.bytes.data(),
                                result.batch.size);
        } catch (...) {
            result.ok = false;
        }
        return result;
    };

#ifdef _WIN32
    auto read_overlapped = [&](geometry_scan_detail::ReadBatch batch) -> geometry_scan_detail::BatchResult {
        geometry_scan_detail::BatchResult result;
        result.batch = std::move(batch);
        result.overlapped_attempted = true;
        try {
            result.bytes.resize(result.batch.size);
            result.ok = result.batch.size != 0 &&
                fast_gdb_pread_overlapped(
                    fd_, result.bytes.data(), result.batch.size,
                    static_cast<__int64>(result.batch.offset)) ==
                static_cast<ssize_t>(result.batch.size);
        } catch (...) {
            result.ok = false;
        }
        return result;
    };
#endif

    auto process_batch = [&](geometry_scan_detail::BatchResult& result) -> bool {
        if (result.overlapped_attempted) ++counters.overlapped_batches;
        if (!result.ok) result = read_sync(std::move(result.batch));
        if (!result.ok) {
            io_failed = true;
            return false;
        }

        ++counters.batch_reads;
        counters.batch_bytes += result.bytes.size();
        for (size_t i = 0; i < result.batch.active_count; ++i) {
            const size_t index = result.batch.first_active + i;
            const RowSlot fid = dense ? index : active_feature_fid_at(index);
            const geometry_scan_detail::RowRef row{fid, dense ? dense[index] : feature_offset(fid)};
            if (row.offset < result.batch.offset) {
                io_failed = true;
                return false;
            }
            const uint64_t local64 = row.offset - result.batch.offset;
            if (local64 > result.bytes.size()) {
                io_failed = true;
                return false;
            }
            const size_t local = static_cast<size_t>(local64);
            if (local + 4U > result.bytes.size()) {
                io_failed = true;
                return false;
            }

            uint32_t row_size = 0;
            std::memcpy(&row_size,
                        result.bytes.data() + local,
                        sizeof(row_size));
            if (!geometry_scan_detail::valid_record_size(row.offset, row_size, file_size64)) {
                io_failed = true;
                return false;
            }

            if (row_size <= result.bytes.size() - local - 4U) {
                if (!emit_row(row.fid,
                              result.bytes.data() + local + 4U,
                              row_size)) {
                    callback_stopped = true;
                    return false;
                }
                continue;
            }

            std::vector<uint8_t> exact;
            try {
                exact.resize(row_size);
            } catch (...) {
                io_failed = true;
                return false;
            }
            if (row_size != 0 &&
                !read_at(row.offset + 4U,
                         exact.data(), exact.size())) {
                io_failed = true;
                return false;
            }
            ++counters.exact_reads;
            counters.exact_bytes += exact.size();
            if (!emit_row(row.fid, exact.data(), exact.size())) {
                callback_stopped = true;
                return false;
            }
        }
        return true;
    };

#ifdef _WIN32
    struct PendingRead {
        geometry_scan_detail::ReadBatch retry_batch;
        std::future<geometry_scan_detail::BatchResult> future;
    };

    const size_t requested_depth = geometry_scan_detail::async_depth();
    std::deque<PendingRead> pending;

    auto consume_front = [&]() -> bool {
        if (pending.empty()) return true;
        PendingRead item = std::move(pending.front());
        pending.pop_front();
        geometry_scan_detail::BatchResult result;
        try {
            result = item.future.get();
        } catch (...) {
            result.batch = std::move(item.retry_batch);
            result.ok = false;
            result.overlapped_attempted = true;
        }
        return process_batch(result);
    };

    auto submit_batch = [&](geometry_scan_detail::ReadBatch batch) -> bool {
        if (!batch.active_count) return true;
        if (requested_depth <= 1U) {
            geometry_scan_detail::BatchResult result = read_sync(std::move(batch));
            return process_batch(result);
        }

        PendingRead item;
        item.retry_batch = batch;
        try {
            if (geometry_scan_detail::force_async_launch_failure())
                throw std::runtime_error("forced async launch failure");
            item.future = std::async(
                std::launch::async,
                [&, async_batch = std::move(batch)]() mutable {
                    return read_overlapped(std::move(async_batch));
                });
        } catch (...) {
            geometry_scan_detail::BatchResult result = read_sync(std::move(item.retry_batch));
            return process_batch(result);
        }
        pending.push_back(std::move(item));
        counters.actual_async_depth = std::max(
            counters.actual_async_depth, pending.size());
        if (pending.size() >= requested_depth) return consume_front();
        return true;
    };
#else
    const size_t requested_depth = 1U;
    auto submit_batch = [&](geometry_scan_detail::ReadBatch batch) -> bool {
        if (!batch.active_count) return true;
        geometry_scan_detail::BatchResult result = read_sync(std::move(batch));
        return process_batch(result);
    };
#endif

    auto finish_current = [&]() -> bool {
        if (!current.active_count) return true;
        geometry_scan_detail::ReadBatch batch = std::move(current);
        current = geometry_scan_detail::ReadBatch{};
        return submit_batch(std::move(batch));
    };

    // The ordered case finds one boundary per batch instead of constructing
    // a second per-row plan. Keep logical order for scattered updates.
    const bool ordered = dense && std::is_sorted(dense, dense + active_rows);
    for (size_t begin = 0; begin < active_rows;) {
        const uint64_t offset = dense ? dense[begin] : feature_offset(active_feature_fid_at(begin));
        if (!offset || !geometry_scan_detail::has_record_prefix(offset, file_size64)) {
            io_failed = true;
            break;
        }
        current = geometry_scan_detail::start_batch(offset, file_size64, batch_limit);
        current.first_active = begin;
        current.active_count = 1;
        if (ordered) {
            const uint64_t last_prefix = offset + current.size - 4;
            const auto* next = std::upper_bound(dense + begin + 1, dense + active_rows, last_prefix);
            current.active_count = static_cast<size_t>(next - (dense + begin));
        } else {
            while (begin + current.active_count < active_rows) {
                const auto fid = active_feature_fid_at(begin + current.active_count);
                if (!geometry_scan_detail::row_prefix_fits(current, feature_offset(fid))) break;
                ++current.active_count;
            }
        }
        begin += current.active_count;
        if (!finish_current()) {
            if (!callback_stopped) io_failed = true;
            break;
        }
    }

#ifdef _WIN32
    while (!pending.empty()) {
        if (!callback_stopped && !io_failed) {
            if (!consume_front()) io_failed = true;
        } else {
            try {
                pending.front().future.wait();
            } catch (...) {
            }
            pending.pop_front();
        }
    }
#endif

    const char* mode = requested_depth > 1U
        ? "fallback-overlapped" : "fallback-sync";
    geometry_scan_detail::trace_scan("dense-scan", mode, scanned, counters, io_failed);
    return io_failed ? 0 : scanned;
}

uint64_t GdbTableParser::scan_geometry_candidates(
    const std::vector<RowSlot>& candidates,
    GeometryScanCallback callback) {
    if (!callback || candidates.empty() || mapped_data_ != nullptr || fd_ < 0 ||
        fields_.empty() || geometry_field_index_ < 0 ||
        geometry_field_index_ >= static_cast<int>(fields_.size())) {
        return 0;
    }

    const uint64_t file_size64 = static_cast<uint64_t>(file_size_);
    std::vector<geometry_scan_detail::RowRef> physical;
    physical.reserve(candidates.size());
    for (RowSlot fid : candidates) {
        const uint64_t offset = feature_offset(fid);
        if (offset == 0 || !geometry_scan_detail::has_record_prefix(offset, file_size64)) return 0;
        physical.push_back(geometry_scan_detail::RowRef{fid, offset});
    }
    const auto order = [](const auto& left, const auto& right) {
        if (left.offset != right.offset) return left.offset < right.offset;
        return left.fid < right.fid;
    };
    if (!std::is_sorted(physical.begin(), physical.end(), order))
        std::sort(physical.begin(), physical.end(), order);

    const int nullable_count = nullable_field_count();
    const auto layout = fixed_geometry_layout(fields_, geometry_field_index_, nullable_count);
    uint64_t scanned = 0;
    auto emit_candidate = [&](RowSlot fid,
                              const uint8_t* row_begin,
                              size_t row_size) -> bool {
        if (row_size == 0) {
            if (!callback(fid, nullptr, 0, true)) return false;
            ++scanned;
            return true;
        }
        if (row_begin == nullptr) return false;
        const auto located = layout.locate(
            fields_, geometry_field_index_, header_.version, nullable_count,
            row_begin, row_begin + row_size);
        if (!located.accepted) {
            if (!callback(fid, nullptr, 0, false)) return false;
        } else if (!callback(fid, located.geometry, located.geometry_size,
                             located.geometry_null)) {
            return false;
        }
        ++scanned;
        return true;
    };

#ifdef _WIN32
    sliding_map_.reset();
    if (sliding_map_.open(fd_)) {
        geometry_scan_detail::SlidingMapReset reset(sliding_map_);
        const size_t preferred = geometry_scan_detail::sparse_batch_bytes();
        for (const geometry_scan_detail::RowRef& row_ref : physical) {
            const uint8_t* prefix = sliding_map_.map(
                row_ref.offset, 4U, preferred);
            if (prefix == nullptr) return 0;
            uint32_t row_size = 0;
            std::memcpy(&row_size, prefix, sizeof(row_size));
            if (!geometry_scan_detail::valid_record_size(row_ref.offset, row_size, file_size64))
                return 0;

            if (row_size == 0) {
                if (!emit_candidate(row_ref.fid, nullptr, 0)) return scanned;
                continue;
            }
            const uint8_t* row = sliding_map_.map(
                row_ref.offset + 4U,
                static_cast<size_t>(row_size),
                std::max(preferred, static_cast<size_t>(row_size)));
            if (row == nullptr) return 0;
            if (!emit_candidate(row_ref.fid, row, row_size)) return scanned;
        }
        geometry_scan_detail::trace_scan("sparse-batch", "mmap-windowed", scanned,
                   geometry_scan_detail::IoCounters{}, false);
        return scanned;
    }
#endif

    const size_t batch_limit = geometry_scan_detail::sparse_batch_bytes();
    std::vector<geometry_scan_detail::ReadBatch> batches = geometry_scan_detail::build_sparse_batches(
        physical, file_size64, batch_limit);
    geometry_scan_detail::IoCounters counters;
    bool failed = false;

    auto read_sync = [&](geometry_scan_detail::ReadBatch batch) -> geometry_scan_detail::BatchResult {
        geometry_scan_detail::BatchResult result;
        result.batch = std::move(batch);
        try {
            result.bytes.resize(result.batch.size);
            result.ok = result.batch.size != 0 &&
                        read_at(result.batch.offset,
                                result.bytes.data(),
                                result.batch.size);
        } catch (...) {
            result.ok = false;
        }
        return result;
    };

#ifdef _WIN32
    auto read_overlapped = [&](geometry_scan_detail::ReadBatch batch) -> geometry_scan_detail::BatchResult {
        geometry_scan_detail::BatchResult result;
        result.batch = std::move(batch);
        result.overlapped_attempted = true;
        try {
            result.bytes.resize(result.batch.size);
            result.ok = result.batch.size != 0 &&
                fast_gdb_pread_overlapped(
                    fd_, result.bytes.data(), result.batch.size,
                    static_cast<__int64>(result.batch.offset)) ==
                static_cast<ssize_t>(result.batch.size);
        } catch (...) {
            result.ok = false;
        }
        return result;
    };
    const size_t requested_depth = geometry_scan_detail::async_depth();
#else
    const size_t requested_depth = 1U;
#endif

    auto process_batch = [&](geometry_scan_detail::BatchResult& result) -> bool {
        if (result.overlapped_attempted) ++counters.overlapped_batches;
        if (!result.ok) result = read_sync(std::move(result.batch));
        if (!result.ok) return false;

        ++counters.batch_reads;
        counters.batch_bytes += result.bytes.size();
        for (const geometry_scan_detail::RowRef& row_ref : result.batch.rows) {
            if (row_ref.offset < result.batch.offset) return false;
            const uint64_t local64 = row_ref.offset - result.batch.offset;
            if (local64 > result.bytes.size()) return false;
            const size_t local = static_cast<size_t>(local64);
            if (local + 4U > result.bytes.size()) return false;

            uint32_t row_size = 0;
            std::memcpy(&row_size,
                        result.bytes.data() + local,
                        sizeof(row_size));
            if (!geometry_scan_detail::valid_record_size(row_ref.offset, row_size, file_size64))
                return false;

            if (row_size <= result.bytes.size() - local - 4U) {
                if (!emit_candidate(row_ref.fid,
                                    result.bytes.data() + local + 4U,
                                    row_size)) {
                    return false;
                }
                continue;
            }

            std::vector<uint8_t> exact;
            try {
                exact.resize(row_size);
            } catch (...) {
                return false;
            }
            if (row_size != 0 &&
                !read_at(row_ref.offset + 4U,
                         exact.data(), exact.size())) {
                return false;
            }
            ++counters.exact_reads;
            counters.exact_bytes += exact.size();
            if (!emit_candidate(row_ref.fid, exact.data(), exact.size()))
                return false;
        }
        return true;
    };

#ifdef _WIN32
    struct PendingRead {
        geometry_scan_detail::ReadBatch retry_batch;
        std::future<geometry_scan_detail::BatchResult> future;
    };
    std::deque<PendingRead> pending;

    auto consume_front = [&]() -> bool {
        PendingRead item = std::move(pending.front());
        pending.pop_front();
        geometry_scan_detail::BatchResult result;
        try {
            result = item.future.get();
        } catch (...) {
            result.batch = std::move(item.retry_batch);
            result.ok = false;
            result.overlapped_attempted = true;
        }
        return process_batch(result);
    };

    for (geometry_scan_detail::ReadBatch& source : batches) {
        geometry_scan_detail::ReadBatch batch = std::move(source);
        if (requested_depth <= 1U) {
            geometry_scan_detail::BatchResult result = read_sync(std::move(batch));
            if (!process_batch(result)) {
                failed = true;
                break;
            }
            continue;
        }

        PendingRead item;
        item.retry_batch = batch;
        try {
            if (geometry_scan_detail::force_async_launch_failure())
                throw std::runtime_error("forced async launch failure");
            item.future = std::async(
                std::launch::async,
                [&, async_batch = std::move(batch)]() mutable {
                    return read_overlapped(std::move(async_batch));
                });
        } catch (...) {
            geometry_scan_detail::BatchResult result = read_sync(std::move(item.retry_batch));
            if (!process_batch(result)) {
                failed = true;
                break;
            }
            continue;
        }
        pending.push_back(std::move(item));
        counters.actual_async_depth = std::max(
            counters.actual_async_depth, pending.size());
        if (pending.size() >= requested_depth && !consume_front()) {
            failed = true;
            break;
        }
    }

    while (!pending.empty()) {
        if (!failed) {
            if (!consume_front()) failed = true;
        } else {
            try {
                pending.front().future.wait();
            } catch (...) {
            }
            pending.pop_front();
        }
    }
#else
    for (geometry_scan_detail::ReadBatch& batch : batches) {
        geometry_scan_detail::BatchResult result = read_sync(std::move(batch));
        if (!process_batch(result)) {
            failed = true;
            break;
        }
    }
#endif

    const char* mode = requested_depth > 1U
        ? "fallback-overlapped" : "fallback-sync";
    geometry_scan_detail::trace_scan("sparse-batch", mode, scanned, counters, failed);
    return failed ? 0 : scanned;
}

} // namespace explorgdb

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
    uint64_t scanned = 0;

    auto emit_row = [&](RowSlot fid,
                        const uint8_t* row_begin,
                        size_t row_size) -> bool {
        if (row_size == 0) {
            if (!callback(fid, nullptr, 0, true)) return false;
            ++scanned;
            return true;
        }
        if (row_begin == nullptr) return false;
        const geometry_scan_detail::GeometryLocation located = geometry_scan_detail::locate_geometry(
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
            const RowSlot fid = active_feature_fid_at(active_index);
            const uint64_t offset = feature_offset(fid);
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
        for (const geometry_scan_detail::RowRef& row : result.batch.rows) {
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
        if (batch.rows.empty()) return true;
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
        if (batch.rows.empty()) return true;
        geometry_scan_detail::BatchResult result = read_sync(std::move(batch));
        return process_batch(result);
    };
#endif

    auto finish_current = [&]() -> bool {
        if (current.rows.empty()) return true;
        geometry_scan_detail::ReadBatch batch = std::move(current);
        current = geometry_scan_detail::ReadBatch{};
        return submit_batch(std::move(batch));
    };

    for (size_t active_index = 0;
         active_index < active_feature_count(); ++active_index) {
        const RowSlot fid = active_feature_fid_at(active_index);
        const uint64_t offset = feature_offset(fid);
        if (offset == 0 || offset >= file_size64) continue;
        if (!geometry_scan_detail::has_record_prefix(offset, file_size64)) {
            io_failed = true;
            break;
        }
        if (!geometry_scan_detail::row_prefix_fits(current, offset)) {
            if (!finish_current()) break;
            current = geometry_scan_detail::start_batch(offset, file_size64, batch_limit);
        }
        current.rows.push_back(geometry_scan_detail::RowRef{fid, offset});
    }

    if (!callback_stopped && !io_failed) {
        if (!finish_current()) io_failed = true;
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
    std::sort(physical.begin(), physical.end(),
              [](const geometry_scan_detail::RowRef& left, const geometry_scan_detail::RowRef& right) {
                  if (left.offset != right.offset)
                      return left.offset < right.offset;
                  return left.fid < right.fid;
              });

    const int nullable_count = nullable_field_count();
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
        const geometry_scan_detail::GeometryLocation located = geometry_scan_detail::locate_geometry(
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

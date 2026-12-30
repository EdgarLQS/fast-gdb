#include "gdb_spatial_source_index.h"
#include "gdb_spatial_index.h"
#include "file_stamp.h"
#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <sys/mman.h>
#include <unistd.h>

namespace explorgdb::detail {
namespace {
uint64_t integer(const uint8_t* bytes, size_t width) {
    uint64_t value = 0;
    for (size_t i = 0; i < width; ++i) value |= uint64_t(bytes[i]) << (8 * i);
    return value;
}
}
SpatialSourceIndex::~SpatialSourceIndex() = default;

size_t SpatialSourceIndex::bytes() const {
    return sizeof(*this) + path_.capacity() + sizeof(GdbSpatialIndexParser) +
        parser_->file_path_.capacity() + directory_->bytes();
}

size_t SpatialSourceIndex::leaves() const {
    return directory_ ? directory_->leaves().size() : 0;
}

size_t SpatialSourceIndex::entries() const {
    return directory_ ? directory_->entries() : 0;
}

bool SpatialSourceIndex::stable() const {
    return parser_ &&
        file_source_is_current(parser_->fd_, path_, identity_);
}

bool SpatialSourceIndex::read(ObjectId page, std::vector<uint8_t>& buffer) const {
    if (!page || page > parser_->page_count_ || page - 1 >
        uint64_t(std::numeric_limits<off_t>::max()) / parser_->trailer_.page_size) return false;
    buffer.resize(parser_->trailer_.page_size);
    return pread(parser_->fd_, buffer.data(), buffer.size(),
        static_cast<off_t>((page - 1) * buffer.size())) == static_cast<ssize_t>(buffer.size());
}

SpatialSourceBuildResult SpatialSourceIndex::build(const std::string& path, const SpatialSourceInput& source) {
    using Clock = std::chrono::steady_clock;
    const auto started = Clock::now();
    SpatialSourceBuildResult result;
    if (!source.source_stable || !source.read_bounds || !source.scan_source) {
        result.reason = "source callbacks unavailable"; return result;
    }
    try {
        auto index = std::shared_ptr<SpatialSourceIndex>(new SpatialSourceIndex);
        index->path_ = path;
        index->slots_ = source.slots;
        if (!source.source_stable() || !TablxCache::make_key(path, index->identity_)) {
            result.reason = "source identity unavailable or changed"; return result;
        }
        index->parser_ = std::make_unique<GdbSpatialIndexParser>(path);
        if (!index->parser_->parse() || !index->stable()) {
            result.reason = "SPX parse or identity validation failed"; return result;
        }
        // This adapter only uses pread and metadata. Retaining the raw parser's
        // mapping/page buffers would defeat the cache's retained-payload budget.
        for (auto& cached : index->parser_->page_cache_) std::vector<uint8_t>().swap(cached.data);
        const auto& parser = *index->parser_;
        const auto& trailer = parser.trailer_;
        SpatialSourceDirectoryBuilder builder(source.slots, source.active_rows,
            parser.page_count_, trailer.total_value_count);
        if (builder.state() != SpatialSourceDirectoryBuilder::State::Building) {
            result.state = builder.state(); result.reason = "source directory limits exceeded"; return result;
        }
        std::vector<bool> visited(parser.page_count_, false);
        std::vector<uint8_t> page;
        size_t pages_read = 0;
        const auto visit = [&](ObjectId id) {
            if (!id || id > parser.page_count_ || visited[id - 1] || !index->read(id, page)) return false;
            visited[id - 1] = true;
            ++pages_read;
            return true;
        };
        ObjectId id = 1;
        for (uint32_t depth = trailer.tree_depth; depth > 1; --depth) {
            if (!visit(id)) { result.reason = "invalid SPX branch route"; return result; }
            const auto count = integer(page.data() + trailer.object_id_size, 4);
            if (!count || count > parser.max_per_page_) { result.reason = "invalid SPX branch count"; return result; }
            id = integer(page.data() + (trailer.version == 1 ? 8 : 12), trailer.object_id_size);
        }
        const bool dense = source.dense_point_source && source.slots >= 4096 &&
            builder.can_map_dense();
        const bool shared = !dense && source.allow_shared_leaves && builder.can_map_shared();
        while (id) {
            if (!visit(id)) { result.reason = "invalid or cyclic SPX leaf chain"; return result; }
            const size_t count = integer(page.data() + trailer.object_id_size, 4);
            if (count > parser.max_per_page_) { result.reason = "invalid SPX leaf count"; return result; }
            std::vector<RowSlot> fids;
            const size_t header = trailer.version == 1 ? 12 : 20;
            for (size_t i = 0; i < count; ++i) {
                const ObjectId oid = integer(page.data() + header + i * trailer.object_id_size, trailer.object_id_size);
                if (!oid || oid - 1 >= source.slots) { result.reason = "invalid SPX row slot"; return result; }
                fids.push_back(oid - 1);
            }
            if (dense || shared) {
                const bool added = dense ? builder.add_dense_leaf(id, fids)
                                         : builder.add_shared_leaf(id, fids);
                if (!added) {
                    result.reason = builder.failure_reason();
                    return result; // caller falls back to the exact source scan
                }
                id = integer(page.data(), trailer.object_id_size);
                continue;
            }
            std::vector<SpatialSourceEntry> entries;
            if (!fids.empty() && !source.read_bounds(fids, entries)) { result.reason = "source bounds read failed"; return result; }
            if (entries.size() != fids.size()) { result.reason = "source bounds count differs"; return result; }
            for (size_t i = 0; i < count; ++i) {
                if (entries[i].fid != fids[i]) { result.reason = "source bounds FID differs"; return result; }
            }
            if (!builder.add_leaf(id, entries)) {
                result.reason = "source leaf validation failed";
                if (!builder.failure_reason().empty())
                    result.reason += ": " + builder.failure_reason();
                return result;
            }
            id = integer(page.data(), trailer.object_id_size);
        }
        const auto scan_start = Clock::now();
        if (!source.scan_source([&](RowSlot fid, const std::optional<GdbBbox>& bounds) {
                return builder.observe_source(fid, bounds);
            })) {
            result.reason = "complete source scan failed";
            if (!builder.failure_reason().empty())
                result.reason += ": " + builder.failure_reason();
            return result;
        }
        const auto scan_end = Clock::now();
        index->directory_ = builder.finish();
        if (!index->directory_) {
            result.pages_read = pages_read;
            result.reason = "source coverage proof failed";
            if (!builder.failure_reason().empty())
                result.reason += ": " + builder.failure_reason();
            return result;
        }
        if (!index->stable() || !source.source_stable()) {
            result.pages_read = pages_read;
            result.reason = "source identity changed during proof";
            return result;
        }
        result.state = SpatialSourceDirectoryBuilder::State::Ready;
        result.pages_read = pages_read;
        result.index = std::move(index);
        if (const char* trace = std::getenv("FAST_GDB_TRACE_PROOF"); trace && *trace == '1') {
            using Ms = std::chrono::duration<double, std::milli>;
            std::fprintf(stderr, "proof rows=%zu index_ms=%.2f scan_validate_ms=%.2f finish_ms=%.2f\n",
                         source.active_rows, Ms(scan_start - started).count(),
                         Ms(scan_end - scan_start).count(), Ms(Clock::now() - scan_end).count());
        }
    } catch (const std::bad_alloc&) {
        result.state = SpatialSourceDirectoryBuilder::State::BudgetExceeded;
        result.reason = "source directory allocation failed";
    } catch (const std::exception&) {
        result.reason = "source directory callback or I/O failed";
    }
    return result;
}

bool SpatialSourceIndex::query(const GdbBbox& box, const std::function<bool()>& source_stable,
    std::vector<RowSlot>& output, size_t max_candidates, size_t* pages_read,
    std::string* reason) const {
    if (pages_read) *pages_read = 0;
    if (reason) reason->clear();
    size_t pages = 0;
    const auto fail = [&](std::string message) {
        if (pages_read) *pages_read = pages;
        if (reason) *reason = std::move(message);
        return false;
    };
    if (!source_stable || !std::isfinite(box.xmin) || !std::isfinite(box.ymin) ||
        !std::isfinite(box.xmax) || !std::isfinite(box.ymax) ||
        box.xmin > box.xmax || box.ymin > box.ymax)
        return fail("invalid spatial query bbox");
    try {
        if (!stable()) return fail("spatial source index identity changed");
        if (!source_stable()) return fail("spatial source changed");
        std::vector<RowSlot> candidates;
        max_candidates = std::min(max_candidates, kMaxCandidateBytes / sizeof(RowSlot));
        std::vector<uint8_t> seen(slots_ / 8 + (slots_ % 8 != 0), 0);
        std::vector<uint8_t> page;
        const auto& trailer = parser_->trailer_;
        const size_t header = trailer.version == 1 ? 12 : 20;
        for (size_t selected : directory_->select(box)) {
            const auto& leaf = directory_->leaves()[selected];
            if (!read(leaf.page, page)) return fail("spatial source index page read failed");
            ++pages;
            if (integer(page.data() + trailer.object_id_size, 4) != leaf.entries)
                return fail("spatial source index leaf count changed");
            for (size_t i = 0; i < leaf.entries; ++i) {
                const ObjectId oid = integer(page.data() + header + i * trailer.object_id_size, trailer.object_id_size);
                if (!oid || oid - 1 >= slots_)
                    return fail("spatial source index row slot out of range");
                const RowSlot fid = oid - 1;
                auto& byte = seen[fid / 8];
                const auto bit = static_cast<uint8_t>(1U << (fid % 8));
                if (!(byte & bit)) {
                    if (candidates.size() >= max_candidates)
                        return fail("spatial source candidate budget exceeded");
                    byte |= bit;
                    candidates.push_back(fid);
                }
            }
        }
        if (!stable()) return fail("spatial source index identity changed");
        if (!source_stable()) return fail("spatial source changed during candidate read");
        // For broad selections, emit the deduplication bitmap in FID order.
        // Keep comparison sorting for small windows on a large slot domain.
        if (candidates.size() > seen.size() / 8) {
            size_t pos = 0;
            for (size_t i = 0; i < seen.size(); ++i) {
                unsigned bits = seen[i];
                for (unsigned j = 0; bits; ++j, bits >>= 1) {
                    if (bits & 1U) candidates[pos++] = i * 8 + j;
                }
            }
        } else {
            std::sort(candidates.begin(), candidates.end());
        }
        output = std::move(candidates);
        if (pages_read) *pages_read = pages;
        return true;
    } catch (const std::exception&) {
        return fail("spatial source candidate read exception");
    }
}
} // namespace explorgdb::detail

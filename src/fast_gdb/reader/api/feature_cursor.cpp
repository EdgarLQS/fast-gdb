// src/fast_gdb/reader/api/feature_cursor.cpp
// FeatureCursor — 管理查询结果遍历、引擎租约和 WKB-first 完整要素读取。

#include "query_engine.h"
#include "query_engine_internal.h"
#include "forward_where.h"
#include "attribute_index_binding.h"
#include "gdb_attribute_value_cache.h"
#include "gdb_catalog.h"
#include "cursor_fids.h"

#include "explorgdb_constants.h"

#include <algorithm>
#include <exception>
#include <functional>
#include <limits>
#include <sstream>
#include <utility>

namespace explorgdb {
namespace {

// Only direct, unambiguous Int32 equality can use this shortcut.
std::string integer_index_path(const GdbCatalog& catalog, uint32_t table_id,
                               const GdbTableParser& table, const IntegerPredicate& p) {
    if (p.op != AttrOp::Eq || p.literals.size() != 1 ||
        p.literals.front() < std::numeric_limits<int32_t>::min() ||
        p.literals.front() > std::numeric_limits<int32_t>::max() ||
        table.fields().at(p.field).type != FieldType::Int32) return {};
    std::vector<IndexEntry> metadata;
    if (!catalog.read_index_metadata(table_id, metadata)) return {};
    for (const auto& entry : metadata) {
        if (!detail::ascii_iequals(entry.column_name, table.fields()[p.field].name))
            continue;
        FieldType type{};
        size_t field = 0;
        if (detail::resolve_direct_index_field(metadata, entry.name, table.fields(), type, field)
                != detail::DirectIndexBinding::Bound || field != p.field) continue;
        const auto* atx = catalog.find_atx(table_id, entry.name);
        if (atx) return catalog.path() + "/" + atx->filename;
    }
    return {};
}

// Do not charge a one-off scan for proving every index entry. A new literal
// can still reuse a validated directory for the exact same source generation.
bool directory_ready(const std::string& path, const detail::AttributeValueQueryContext& context) {
    TablxCacheKey identity;
    detail::AttributeDirectoryKey key;
    return context.cache && TablxCache::make_key(path, identity) &&
           context.key(identity, key) && context.cache->get(key);
}

bool has_invalid_execution_path(const QueryResult& result) {
    static const std::string suffix = ":invalid";
    return result.execution_path.size() >= suffix.size() &&
           result.execution_path.compare(
               result.execution_path.size() - suffix.size(),
               suffix.size(), suffix) == 0;
}

bool query_result_is_error(const QueryRequest& request,
                           const QueryResult& result) {
    if (result.status != QueryStatus::Ok) return true;
    if (has_invalid_execution_path(result) ||
        result.execution_path == kPathQueryBlocked ||
        result.fallback_reason == kFallbackInvalidQueryKind) {
        return true;
    }
    if (request.kind == QueryKind::WhereClause &&
        !result.fallback_reason.empty()) {
        return true;
    }
    if (request.kind == QueryKind::SpatialBbox &&
        (result.execution_path == kPathBboxUnavailable ||
         result.execution_path == kPathBboxModelUnavailable)) {
        return true;
    }
    return result.execution_path.empty() &&
           !result.fallback_reason.empty();
}

std::string fid_error(const char* prefix, RowSlot fid) {
    std::ostringstream stream;
    stream << prefix << " " << fid;
    return stream.str();
}

// Predefined fid error prefixes
constexpr const char* kErrReadFailed = "failed to read full feature for fid";
constexpr const char* kErrDecodeFailed = "failed to decode geometry for fid";
constexpr const char* kErrFidMismatch = "feature record fid mismatch for fid";
constexpr const char* kErrFieldCountMismatch = "feature field count mismatch for fid";

} // namespace

/** FeatureCursor 的状态机和 QueryEngine 单游标租约实现。 */
class FeatureCursor::Impl {
public:
    enum class State {
        Ready,
        Exhausted,
        Failed
    };

    enum class Mode {
        CandidateFids,
        Sequential
    };

    using AcquireCallback = std::function<uint64_t()>;
    using ReleaseCallback = std::function<void(uint64_t)>;
    using EngineValidCallback = std::function<bool()>;

    void set_where(std::unique_ptr<detail::ForwardWhere> stream) {
        disable_seek();
        where_ = std::move(stream);
    }

    void disable_seek() noexcept { forward_only_ = true; }

    void set_forward_window(size_t offset, size_t count) noexcept {
        disable_seek();
        next_active_fid_index_ = offset;
        forward_end_ = offset + count; // count is bounded by active_count - offset
    }

    void set_cancel_callback(std::function<bool()> callback) {
        cancel_requested_ = std::move(callback);
    }

    void set_field_projection(const std::optional<std::vector<size_t>>& projection) {
        field_projection_ = projection;
    }

    void set_geometry_read_options(const GeometryReadOptions& options) {
        geometry_read_options_ = options;
    }

    void set_include_geometry(bool include) noexcept {
        include_geometry_ = include;
    }

    void set_fids_sorted(bool sorted) noexcept { fids_sorted_ = sorted; }

    Impl(QueryResult query_result, std::string error)
        : state_(State::Failed),
          query_result_(std::move(query_result)),
          error_(std::move(error)) {}

    explicit Impl(QueryResult query_result)
        : state_(State::Exhausted),
          query_result_(std::move(query_result)) {}

    Impl(GdbTableParser* table,
         uint64_t generation,
         AcquireCallback acquire,
         ReleaseCallback release,
         EngineValidCallback engine_valid,
         QueryResult query_result,
         bool profile_enabled)
        : table_(table),
          generation_(generation),
          acquire_(std::move(acquire)),
          release_(std::move(release)),
          engine_valid_(std::move(engine_valid)),
          query_result_(std::move(query_result)),
          profile_enabled_(profile_enabled),
          mode_(Mode::CandidateFids) {
        if (query_result_.matched_fids.empty()) {
            state_ = State::Exhausted;
            release_lease();
        }
    }

    Impl(GdbTableParser* table,
         uint64_t generation,
         AcquireCallback acquire,
         ReleaseCallback release,
         EngineValidCallback engine_valid,
         QueryResult query_result,
         bool profile_enabled,
         RowSlot feature_limit)
        : table_(table),
          generation_(generation),
          acquire_(std::move(acquire)),
          release_(std::move(release)),
          engine_valid_(std::move(engine_valid)),
          query_result_(std::move(query_result)),
          feature_limit_(feature_limit),
          profile_enabled_(profile_enabled),
          mode_(Mode::Sequential) {
        if (feature_limit_ == 0 ||
            (table_ != nullptr && table_->active_feature_count() == 0)) {
            state_ = State::Exhausted;
            release_lease();
        }
    }

    // Acquire only after constructing the callbacks and the cursor. If
    // allocating those throws, no active lease has been registered yet.
    void activate() { if (state_ == State::Ready) ensure_lease(); }

    ~Impl() {
        release_lease();
    }

    bool next(QueryFeature& output) try {
        if (state_ != State::Ready) return false;
        if (!engine_is_current()) return false;
        // A completed window cannot be retroactively cancelled.
        if ((forward_end_ && next_active_fid_index_ >= *forward_end_) ||
            (where_ && where_->finished(table_->active_feature_count())) ||
            (mode_ == Mode::CandidateFids && fid_index_ >= query_result_.matched_fids.size())) {
            exhaust();
            return false;
        }
        if (cancel_requested_ && cancel_requested_()) {
            query_result_.status = QueryStatus::Cancelled;
            query_result_.error = "query cancelled";
            fail(query_result_.error);
            return false;
        }

        RowSlot fid = 0;
        if (!next_fid(fid)) {
            if (state_ == State::Ready) exhaust();
            return false;
        }

        QueryFeature candidate;
        candidate.fid = fid;
        GdbTableParser* parser = table_;
        if (parser == nullptr) {
            fail(kFallbackTableUnavailable);
            return false;
        }

        FeatureReadMetrics metrics;
        FeatureReadMetrics* metrics_ptr =
            profile_enabled_ ? &metrics : nullptr;
        if (where_ && where_->materialize(fid, parser->fields().size(), candidate.record)) {
            candidate.geometry.status = GeometryStatus::NotRequested;
            candidate.geometry.diagnostic = "geometry was not requested";
        } else if (!parser->read_feature_by_fid(
                fid, candidate.record, candidate.geometry, metrics_ptr,
                field_projection_.has_value() ? &*field_projection_ : nullptr,
                geometry_read_options_, include_geometry_)) {
            std::string message = candidate.geometry.diagnostic.empty()
                ? fid_error(kErrReadFailed, fid)
                : fid_error(kErrDecodeFailed, fid) +
                    kErrorMessageSeparator + candidate.geometry.diagnostic;
            fail(std::move(message));
            return false;
        }
        if (candidate.record.fid != fid) {
            fail(fid_error(kErrFidMismatch, fid));
            return false;
        }
        if (candidate.record.field_values.size() != parser->fields().size()) {
            fail(fid_error(kErrFieldCountMismatch, fid));
            return false;
        }

        if (profile_enabled_) add_metrics(metrics);
        output = std::move(candidate);
        return true;
    } catch (...) {
        // A callback may throw after advancing a scan. Never resume a partial
        // batch or keep the engine leased. Preserve the original exception.
        state_ = State::Failed;
        where_.reset();
        release_lease();
        query_result_.status = QueryStatus::Unsupported;
        error_ = query_result_.error = "cursor iteration threw";
        throw;
    }

    bool move_to(RowSlot fid) {
        if (forward_only_) return false;
        if (state_ == State::Failed) return false;
        if (!engine_is_current() || !ensure_lease()) return false;

        if (mode_ == Mode::CandidateFids) {
            const auto& fids = query_result_.matched_fids;
            if (fids_sorted_) {
                const auto iterator =
                    std::lower_bound(fids.begin(), fids.end(), fid);
                fid_index_ = static_cast<size_t>(iterator - fids.begin());
                if (iterator == fids.end()) {
                    exhaust();
                    return false;
                }
            } else {
                fid_index_ = 0;
                while (fid_index_ < fids.size() && fids[fid_index_] < fid) {
                    ++fid_index_;
                }
                if (fid_index_ == fids.size()) {
                    exhaust();
                    return false;
                }
            }
            if (fid_index_ >= fids.size()) {
                exhaust();
                return false;
            }
        } else {
            GdbTableParser* parser = table_;
            if (parser == nullptr) {
                fail(kFallbackTableUnavailable);
                return false;
            }
            if (parser->active_feature_fids_are_dense()) {
                if (fid >= feature_limit_) {
                    exhaust();
                    return false;
                }
                next_active_fid_index_ = static_cast<size_t>(fid);
            } else {
                next_active_fid_index_ = detail::live_lower_bound(*parser, fid);
                if (next_active_fid_index_ == parser->active_feature_count() ||
                    parser->active_feature_fid_at(next_active_fid_index_) >= feature_limit_) {
                    exhaust();
                    return false;
                }
            }
        }

        state_ = State::Ready;
        return true;
    }

    bool done() const noexcept {
        return state_ != State::Ready || (engine_valid_ && !engine_valid_());
    }

    const QueryResult& query_result() const noexcept {
        return query_result_;
    }

    const std::string& error() const noexcept {
        return error_;
    }

private:
    void add_metrics(const FeatureReadMetrics& metrics) {
        FeatureCursorMetrics& total =
            query_result_.feature_cursor_metrics;
        ++total.feature_count;
        total.row_lookup_ms += metrics.row_lookup_ms;
        total.field_materialization_ms +=
            metrics.field_materialization_ms;
        total.geometry_decode_ms += metrics.geometry_decode_ms;
        total.wkb_write_ms += metrics.wkb_write_ms;
    }

    bool engine_is_current() {
        if (!engine_valid_ || engine_valid_()) return true;
        query_result_.status = QueryStatus::EngineNotOpen;
        fail("query engine was closed or reopened");
        return false;
    }

    bool ensure_lease() {
        if (!engine_is_current()) return false;
        if (generation_ != 0) return true;
        if (!acquire_) {
            fail(kFallbackCursorCannotReacquire);
            return false;
        }
        generation_ = acquire_();
        if (generation_ == 0) {
            query_result_.status = QueryStatus::CursorActive;
            fail(kFallbackAnotherCursorActive);
            return false;
        }
        return true;
    }

    bool next_fid(RowSlot& fid) {
        if (where_) {
            where_->start_index(query_result_);
            using Step = detail::ForwardWhere::Step;
            const auto step = where_->next(*table_, cancel_requested_, fid);
            if (step == Step::Match) return true;
            if (step == Step::End) return false;
            query_result_.status = step == Step::Cancelled
                ? QueryStatus::Cancelled : QueryStatus::Unsupported;
            query_result_.error = step == Step::Cancelled
                ? "query cancelled" : "forward predicate scan failed";
            fail(query_result_.error);
            return false;
        }
        if (mode_ == Mode::CandidateFids) {
            const auto& fids = query_result_.matched_fids;
            if (fid_index_ >= fids.size()) return false;
            fid = fids[fid_index_++];
            return true;
        }

        GdbTableParser* parser = table_;
        if (parser == nullptr) {
            fail(kFallbackTableUnavailable);
            return false;
        }
        if (parser->active_feature_fids_are_dense()) {
            if (next_active_fid_index_ < feature_limit_) {
                fid = next_active_fid_index_++;
                return true;
            }
        } else {
            const size_t active_count = parser->active_feature_count();
            while (next_active_fid_index_ < active_count) {
                const RowSlot current =
                    parser->active_feature_fid_at(next_active_fid_index_++);
                if (current >= feature_limit_) continue;
                fid = current;
                return true;
            }
        }
        return false;
    }

    void exhaust() noexcept {
        if (state_ == State::Failed) return;
        state_ = State::Exhausted;
        where_.reset();
        release_lease();
    }

    void fail(std::string message) {
        if (state_ == State::Failed) return;
        state_ = State::Failed;
        where_.reset();
        release_lease();
        if (query_result_.status == QueryStatus::Ok)
            query_result_.status = QueryStatus::Unsupported;
        error_ = std::move(message);
        query_result_.error = error_;
    }

    void release_lease() noexcept {
        if (generation_ == 0) return;
        const uint64_t generation = generation_;
        generation_ = 0;
        if (release_) release_(generation);
    }

    GdbTableParser* table_ = nullptr;
    uint64_t generation_ = 0;
    AcquireCallback acquire_;
    ReleaseCallback release_;
    EngineValidCallback engine_valid_;
    State state_ = State::Ready;
    QueryResult query_result_;
    std::string error_;
    std::function<bool()> cancel_requested_;
    std::optional<std::vector<size_t>> field_projection_;
    GeometryReadOptions geometry_read_options_;
    bool include_geometry_ = true;
    bool fids_sorted_ = true;
    size_t fid_index_ = 0;
    std::unique_ptr<detail::ForwardWhere> where_;
    bool forward_only_ = false;
    std::optional<size_t> forward_end_;
    size_t next_active_fid_index_ = 0;
    RowSlot feature_limit_ = 0;
    bool profile_enabled_ = false;
    Mode mode_ = Mode::CandidateFids;
};

FeatureCursor::FeatureCursor(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}

FeatureCursor::FeatureCursor() = default;
// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
FeatureCursor FeatureCursor::failed(QueryResult result, std::string error) {
    return FeatureCursor(std::make_unique<FeatureCursor::Impl>(
        std::move(result), std::move(error)));
}
FeatureCursor::FeatureCursor(FeatureCursor&& other) noexcept = default;
FeatureCursor& FeatureCursor::operator=(FeatureCursor&& other) noexcept = default;
FeatureCursor::~FeatureCursor() = default;

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
bool FeatureCursor::next(QueryFeature& feature) {
    return impl_ != nullptr && impl_->next(feature);
}

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
bool FeatureCursor::move_to(RowSlot fid) {
    return impl_ != nullptr && impl_->move_to(fid);
}

bool FeatureCursor::done() const noexcept {
    return impl_ == nullptr || impl_->done();
}

const QueryResult& FeatureCursor::query_result() const noexcept {
    static const QueryResult empty;
    return impl_ != nullptr ? impl_->query_result() : empty;
}

const std::string& FeatureCursor::error() const noexcept {
    static const std::string empty;
    return impl_ != nullptr ? impl_->error() : empty;
}

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
FeatureCursor QueryEngine::open_cursor(const QueryRequest& request) {
    return open_cursor_impl(request, false);
}

FeatureCursor QueryEngine::open_forward_cursor(const QueryRequest& request) {
    return open_cursor_impl(request, true);
}

FeatureCursor QueryEngine::open_forward_after(const QueryRequest& request, RowSlot last_fid) {
    return open_cursor_impl(request, true, last_fid);
}

FeatureCursor QueryEngine::open_cursor_impl(const QueryRequest& request, bool forward,
                                             std::optional<RowSlot> after) {
    QueryResult result;
    if (parser_ == nullptr) {
        result.status = QueryStatus::EngineNotOpen;
        result.error = kFallbackTableNotOpen;
        result.execution_path = kPathCursorInvalid;
        result.fallback_reason = kFallbackTableNotOpen;
        return FeatureCursor(std::make_unique<FeatureCursor::Impl>(
            std::move(result), kFallbackTableNotOpen));
    }
    if (cursor_control_->feature_cursor_active()) {
        result.status = QueryStatus::CursorActive;
        result.error = kFallbackAnotherCursorActive;
        result.execution_path = kPathCursorInvalid;
        result.fallback_reason = kFallbackAnotherCursorActive;
        return FeatureCursor(std::make_unique<FeatureCursor::Impl>(
            std::move(result), kFallbackAnotherCursorActive));
    }

    const uint64_t planned_open_generation =
        cursor_control_->open_generation;
    CursorControl* const control = cursor_control_.get();
    const std::weak_ptr<const int> lifetime = control->lifetime;
    auto acquire = [control, lifetime]() noexcept -> uint64_t {
        return lifetime.expired() ? 0 : control->register_feature_cursor();
    };
    auto release = [control, lifetime](uint64_t generation) noexcept {
        if (!lifetime.expired()) control->release_feature_cursor(generation);
    };
    auto engine_valid = [control, lifetime, planned_open_generation]() noexcept {
        return !lifetime.expired() && control->open_generation == planned_open_generation;
    };

    const bool spatial_page = forward && request.limit &&
        (request.kind == QueryKind::SpatialBbox || request.kind == QueryKind::SpatialWhere);
    const bool where = forward && request.kind == QueryKind::WhereClause;
    // A budget that might reject the result must be checked before publishing rows.
    const bool preflight = where && request.max_result_features &&
        (!request.limit || request.limit > request.max_result_features);
    std::unique_ptr<detail::ForwardWhere> stream;
    if (after && (request.offset || preflight || (!where && request.kind != QueryKind::SequentialScan))) {
        result.status = QueryStatus::InvalidRequest;
        result.error = "resume requires sequential or WHERE with zero offset and a compatible budget";
        return FeatureCursor::failed(result, result.error);
    }
    size_t forward_offset = request.offset;
    if (after) forward_offset = *after >= parser_->feature_count()
        ? parser_->active_feature_count() : detail::live_lower_bound(*parser_, *after + 1);
    size_t forward_count = 0;
    if (forward && !spatial_page && !preflight) {
        auto reject = [&](QueryStatus status, const char* message) {
            result.status = status;
            result.error = result.fallback_reason = message;
            result.execution_path = kPathCursorInvalid;
            return FeatureCursor::failed(std::move(result), message);
        };
        if (!where && request.kind != QueryKind::SequentialScan)
            return reject(QueryStatus::Unsupported, "unsupported forward cursor request");
        if (!projection_is_valid(request, parser_.get()))
            return reject(QueryStatus::InvalidRequest, "field projection index is out of range");
        if (request.cancel_requested && request.cancel_requested())
            return reject(QueryStatus::Cancelled, "query cancelled");
        if (where) {
            auto expression = prepare_where(request.where_clause, &result.query_preparation_cache_hit);
            if (!expression.valid()) return reject(QueryStatus::InvalidRequest, expression.error().c_str());
            // Keep paged, resumable and cancellable reads streaming. Bound
            // temporary FID storage even if every row has the same value.
            const bool repeated = result.query_preparation_cache_hit;
            const auto cache = catalog_.attribute_value_cache();
            const bool probe = !after && !request.offset && !request.limit &&
                !request.cancel_requested && (repeated || (cache && cache->entries())) &&
                parser_->feature_count() <= detail::AttributeValueCache::kMaxBytes / sizeof(RowSlot);
            const auto predicate = probe ? expression.integer_predicate() : std::nullopt;
            stream = std::make_unique<detail::ForwardWhere>(
                std::move(expression), *parser_, request.offset, request.limit, after ? forward_offset : 0);
            if (predicate) {
                const auto path = integer_index_path(catalog_, resolved_.id, *parser_, *predicate);
                if (!path.empty()) {
                    auto context = make_value_context(predicate->field, false, true);
                    if (context && (repeated || directory_ready(path, *context))) {
                        stream->set_index(path, predicate->literals.front(),
                            static_cast<size_t>(parser_->feature_count()), std::move(context));
                    }
                }
            }
            if (!request.include_geometry && !request.profile_feature_reads && request.field_projection)
                stream->reuse_numeric_projection(*request.field_projection, *parser_);
        }
        const size_t active = parser_->active_feature_count();
        forward_count = active - std::min(active, forward_offset);
        if (request.limit) forward_count = std::min(forward_count, request.limit);
        if (request.max_result_features && forward_count > request.max_result_features)
            return reject(QueryStatus::ResultLimitExceeded, "query result exceeds max_result_features");
        if (!forward_count) {
            result.execution_path = where ? "where:forward" : kPathCursorSequential;
            auto cursor = std::make_unique<FeatureCursor::Impl>(std::move(result));
            cursor->set_forward_window(0, 0);
            return FeatureCursor(std::move(cursor));
        }
    }

    const bool materialized_options = request.offset != 0 ||
        request.limit != 0 || request.max_result_features != 0 ||
        request.sort_fids || request.field_projection.has_value() ||
        static_cast<bool>(request.cancel_requested);
    if (stream || (request.kind == QueryKind::SequentialScan && (forward || !materialized_options))) {
        result.execution_path = stream ? stream->path() : kPathCursorSequential;
        const RowSlot feature_limit = parser_->feature_count();
        if (parser_->active_feature_count() == 0) {
            return FeatureCursor(std::make_unique<FeatureCursor::Impl>(
                parser_.get(), 0, std::move(acquire),
                std::move(release), std::move(engine_valid),
                std::move(result), request.profile_feature_reads,
                RowSlot(0)));
        }

        auto cursor = std::make_unique<FeatureCursor::Impl>(
            parser_.get(), 0, std::move(acquire),
            std::move(release), std::move(engine_valid),
            std::move(result), request.profile_feature_reads,
            feature_limit);
        if (forward) {
            if (stream) cursor->set_where(std::move(stream));
            else cursor->set_forward_window(forward_offset, forward_count);
            cursor->set_field_projection(request.field_projection);
            cursor->set_cancel_callback(request.cancel_requested);
        }
        cursor->set_geometry_read_options(request.geometry_read_options);
        cursor->set_include_geometry(request.include_geometry);
        cursor->activate();
        return FeatureCursor(std::move(cursor));
    }

    result = spatial_page ? query_impl(request, std::nullopt, true) : query(request);
    if (query_result_is_error(request, result)) {
        std::string error = result.error.empty() ? result.fallback_reason : result.error;
        if (error.empty()) error = kFallbackInvalidRequest;
        if (result.status == QueryStatus::Ok) {
            result.status = QueryStatus::InvalidRequest;
            result.error = error;
        }
        return FeatureCursor(std::make_unique<FeatureCursor::Impl>(
            std::move(result), std::move(error)));
    }

    const bool sorted = detail::normalize_cursor_fids(result.matched_fids, request.sort_fids);
    result.record.reset();
    if (result.matched_fids.empty()) {
        auto empty = std::make_unique<FeatureCursor::Impl>(
            parser_.get(), 0, std::move(acquire),
            std::move(release), std::move(engine_valid),
            std::move(result), request.profile_feature_reads);
        if (forward) empty->disable_seek();
        return FeatureCursor(std::move(empty));
    }

    auto cursor = std::make_unique<FeatureCursor::Impl>(
        parser_.get(), 0, std::move(acquire),
        std::move(release), std::move(engine_valid),
        std::move(result), request.profile_feature_reads);
    cursor->set_cancel_callback(request.cancel_requested);
    cursor->set_field_projection(request.field_projection);
    cursor->set_geometry_read_options(request.geometry_read_options);
    cursor->set_include_geometry(request.include_geometry);
    if (forward) cursor->disable_seek();
    cursor->set_fids_sorted(sorted);
    cursor->activate();
    return FeatureCursor(std::move(cursor));
}

uint64_t QueryEngine::register_feature_cursor() noexcept {
    return cursor_control_ != nullptr
        ? cursor_control_->register_feature_cursor()
        : 0;
}

void QueryEngine::release_feature_cursor(uint64_t generation) noexcept {
    if (cursor_control_ != nullptr) {
        cursor_control_->release_feature_cursor(generation);
    }
}

bool QueryEngine::feature_cursor_active() const noexcept {
    return cursor_control_ != nullptr &&
           cursor_control_->feature_cursor_active();
}

bool QueryEngine::peek_bbox_source(RowSlot fid,
                                   const uint8_t*& blob,
                                   size_t& size) {
    if (feature_cursor_active()) return false;
    return parser_ && parser_->peek_geometry_blob(fid, blob, size);
}

} // namespace explorgdb

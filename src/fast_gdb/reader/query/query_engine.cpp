// src/fast_gdb/reader/query/query_engine.cpp
// 查询引擎主分派 — 管理表打开、游标互斥和基础查询入口。

#include "query_engine.h"
#include "query_engine_internal.h"
#include <cmath>

#include "attribute_index_binding.h"
#include "catalog_resolver.h"
#include "explorgdb_constants.h"
#include "file_stamp.h"
#include "gdb_geometry.h"
#include "gdb_indexes.h"
#include "query_where_internal.h"
#include "gdb_attribute_value_cache.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <list>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace explorgdb {

const char* query_status_name(QueryStatus status) noexcept {
    switch (status) {
        case QueryStatus::Ok: return "ok";
        case QueryStatus::InvalidRequest: return "invalid_request";
        case QueryStatus::EngineNotOpen: return "engine_not_open";
        case QueryStatus::CursorActive: return "cursor_active";
        case QueryStatus::Unsupported: return "unsupported";
        case QueryStatus::SourceChanged: return "source_changed";
        case QueryStatus::Cancelled: return "cancelled";
        case QueryStatus::ResultLimitExceeded: return "result_limit_exceeded";
    }
    return "unknown";
}


namespace detail {

class QueryPreparationCache {
public:
    CompiledWhere get_or_compile(
        uint32_t table_id,
        const std::string& text,
        const std::vector<FieldDescriptor>& fields,
        bool* cache_hit) {
        if (cache_hit != nullptr) *cache_hit = false;

        std::string key = std::to_string(table_id);
        key.push_back('\0');
        for (const FieldDescriptor& field : fields) {
            key += std::to_string(field.name.size());
            key.push_back(':');
            key += field.name;
            key.push_back(':');
            key += std::to_string(static_cast<unsigned>(field.type));
            key.push_back(';');
        }
        key.push_back('\0');
        key += text;
        if (key.size() > kMaxKeyBytes) {
            return compile_where(text, fields);
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto found = entries_.find(key);
            if (found != entries_.end()) {
                lru_.splice(lru_.begin(), lru_, found->second.lru_position);
                if (cache_hit != nullptr) *cache_hit = true;
                return found->second.expression;
            }
        }

        CompiledWhere compiled = compile_where(text, fields);
        std::lock_guard<std::mutex> lock(mutex_);
        const auto raced = entries_.find(key);
        if (raced != entries_.end()) {
            lru_.splice(lru_.begin(), lru_, raced->second.lru_position);
            if (cache_hit != nullptr) *cache_hit = true;
            return raced->second.expression;
        }
        lru_.push_front(key);
        entries_.emplace(
            key, Entry{compiled, lru_.begin()});
        while (entries_.size() > kMaxEntries) {
            entries_.erase(lru_.back());
            lru_.pop_back();
        }
        return compiled;
    }

private:
    struct Entry {
        CompiledWhere expression;
        std::list<std::string>::iterator lru_position;
    };

    static constexpr std::size_t kMaxEntries = 128;
    static constexpr std::size_t kMaxKeyBytes = 64U * 1024U;
    std::mutex mutex_;
    std::list<std::string> lru_;
    std::unordered_map<std::string, Entry> entries_;
};

std::shared_ptr<QueryPreparationCache> make_query_preparation_cache() {
    return std::make_shared<QueryPreparationCache>();
}

}  // namespace detail

// ────────────────────────────────────────────────
// 1. 引擎与游标代次控制
// ────────────────────────────────────────────────

QueryEngine::QueryEngine(const GdbCatalog& catalog,
                         const ResolvedTable& table,
                         std::shared_ptr<detail::QueryPreparationCache>
                             query_preparation_cache)
    : query_preparation_cache_(
          query_preparation_cache != nullptr
              ? std::move(query_preparation_cache)
              : detail::make_query_preparation_cache()),
      catalog_(catalog), resolved_(table) {
    cursor_control_ = std::make_unique<CursorControl>();
}

CompiledWhere QueryEngine::prepare_where(
        const std::string& text, bool* cache_hit) const {
    if (!parser_ || query_preparation_cache_ == nullptr) {
        if (cache_hit != nullptr) *cache_hit = false;
        return compile_where(text, parser_ ? parser_->fields()
                                          : std::vector<FieldDescriptor>{});
    }
    return query_preparation_cache_->get_or_compile(
        resolved_.id, text, parser_->fields(), cache_hit);
}

uint64_t QueryEngine::CursorControl::register_feature_cursor() noexcept {
    if (active_cursor_generation != 0) return 0;

    // 0 作为“无租约”哨兵；自然溢出后主动跳过 0。
    ++next_cursor_generation;
    if (next_cursor_generation == 0) ++next_cursor_generation;
    active_cursor_generation = next_cursor_generation;
    return active_cursor_generation;
}

void QueryEngine::CursorControl::release_feature_cursor(
    uint64_t generation) noexcept {
    // 只允许持有当前代次的游标释放租约，防止迟到析构误清理新游标。
    if (generation != 0 && active_cursor_generation == generation) {
        active_cursor_generation = 0;
    }
}

bool QueryEngine::CursorControl::feature_cursor_active() const noexcept {
    return active_cursor_generation != 0;
}

// ────────────────────────────────────────────────
// 2. 打开与能力检查
// ────────────────────────────────────────────────

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
bool QueryEngine::open() {
    // 活动游标持有 parser 映射和计划代次，期间禁止重开引擎。
    if (cursor_control_ == nullptr || feature_cursor_active()) return false;

    ++cursor_control_->open_generation;
    if (cursor_control_->open_generation == 0) {
        ++cursor_control_->open_generation;
    }
    opened_ = false;
    atx_history_.clear();
    atx_cardinalities_.clear();
    point_histogram_.reset();
    attribute_stats_.reset();
    scattered_ = contiguous_ = {};
    window_counts_.clear();
    spatial_proof_.reset();
    std::vector<GdbBbox>().swap(scan_blocks_);
    std::vector<uint64_t>().swap(scan_masks_);
    scan_clause_.clear();
    histogram_failed_ = false;
    deferred_point_proof_ = false;
    parser_.reset();
    source_tablx_identity_.reset();
    capabilities_ = CapabilityReport{};

    if (resolved_.table_path.empty() || resolved_.tablx_path.empty()) {
        return false;
    }

    TablxCacheKey tablx_before, tablx_after;
    if (!TablxCache::make_key(resolved_.tablx_path, tablx_before)) return false;
    parser_ = std::make_unique<GdbTableParser>(resolved_.table_path);
    if (!parser_->open() || !parser_->load_tablx(resolved_.tablx_path) ||
        !TablxCache::make_key(resolved_.tablx_path, tablx_after) || !(tablx_before == tablx_after)) {
        parser_.reset();
        return false;
    }
    source_tablx_identity_ = tablx_after;

    // Resolver 已缓存空间参考可用性时直接复用，避免每次 fresh-open 重扫目录。
    if (resolved_.has_spatial_refs.has_value()) {
        capabilities_ = CapabilityReport::inspect(
            catalog_, *resolved_.has_spatial_refs, resolved_.id, *parser_);
    } else {
        CatalogResolver resolver(catalog_);
        resolver.load();
        capabilities_ = CapabilityReport::inspect(
            catalog_, resolver, resolved_.id, *parser_);
    }
    if (resolved_.has_spatial_index == false) {
        capabilities_.spatial_index = {
            CapabilityState::Degraded,
            kDiagnosticSpatialIndexNotDeclared};
    }

    opened_ = capabilities_.can_read_layer();
    if (!opened_) parser_.reset();
    return opened_;
}

// ────────────────────────────────────────────────
// 3. 统一查询分派
// ────────────────────────────────────────────────

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
void QueryEngine::ScanRate::learn(double ms, size_t rows) {
    if (rows < 256 || !std::isfinite(ms) || ms <= 0) return;
    const double rate = ms / rows;
    ms_per_row = samples ? 0.75 * ms_per_row + 0.25 * rate : rate;
    if (samples < 2) ++samples;
}

QueryResult QueryEngine::query(const QueryRequest& request) {
    return query_impl(request, std::nullopt);
}

QueryResult QueryEngine::query_attribute_int64(const std::string& index_name, int64_t value, AttrOp op) {
    QueryRequest request;
    request.kind = QueryKind::AttributeDouble;
    request.index_name = index_name;
    request.attr_op = op;
    return query_impl(request, value);
}

QueryResult QueryEngine::query_impl(const QueryRequest& request, std::optional<int64_t> integer_value,
                                    bool spatial_page) {
    // FeatureCursor 依赖底层映射和共享扫描状态，活动期间阻止旁路查询。
    if (feature_cursor_active()) {
        QueryResult result;
        result.status = QueryStatus::CursorActive;
        result.error = kFallbackCursorActive;
        result.execution_path = kPathQueryBlocked;
        result.fallback_reason = kFallbackCursorActive;
        return result;
    }
    if (!parser_) {
        QueryResult result;
        result.status = QueryStatus::EngineNotOpen;
        result.error = kFallbackTableNotOpen;
        result.fallback_reason = kFallbackTableNotOpen;
        return result;
    }
    const bool check_sources = request.kind == QueryKind::AttributeDouble ||
                                      request.kind == QueryKind::AttributeString ||
                                      request.kind == QueryKind::SpatialBbox ||
                                      request.kind == QueryKind::SpatialWhere;
    const auto changed_result = [] {
        QueryResult result;
        result.status = QueryStatus::SourceChanged;
        result.error = "query source changed; reopen the dataset";
        return result;
    };
    if (check_sources && !source_current()) return changed_result();
    if (!projection_is_valid(request, parser_.get())) {
        QueryResult result;
        result.status = QueryStatus::InvalidRequest;
        result.error = "field projection index is out of range";
        result.fallback_reason = result.error;
        return result;
    }

    QueryResult result;
    // Avoid sampling or opening an index for an already cancelled joint query.
    if ((spatial_page || request.kind == QueryKind::SpatialWhere) && request.cancel_requested &&
        request.cancel_requested()) {
        result.status = QueryStatus::Cancelled;
        result.error = "query cancelled";
        return result;
    }
    if (spatial_page) {
        if (auto page = try_spatial_page(request)) {
            if (!source_current()) return changed_result();
            // Partial counts must never reach the adaptive observers below.
            return apply_request_options(std::move(*page), request, parser_.get(), true);
        }
    }
    switch (request.kind) {
        case QueryKind::ReadByFid: {
            result.execution_path = kPathReadByFid;
            FeatureRecord record;
            if (read_by_fid(request.fid, record)) {
                result.record = record;
                result.matched_fids.push_back(request.fid);
            } else {
                result.fallback_reason = kFallbackFidNotFound;
            }
            break;
        }
        case QueryKind::SequentialScan:
            result = query_sequential_scan(request);
            break;
        case QueryKind::SpatialBbox:
            result = query_spatial(request);
            break;
        case QueryKind::AttributeDouble:
        case QueryKind::AttributeString:
            result = query_attribute(request, integer_value);
            break;
        case QueryKind::WhereClause:
            result = query_where(request);
            break;
        case QueryKind::SpatialWhere:
            result = query_spatial_where(request);
            break;
        default:
            result.status = QueryStatus::InvalidRequest;
            result.error = kFallbackInvalidQueryKind;
            result.fallback_reason = kFallbackInvalidQueryKind;
            break;
    }
    if (check_sources && !source_current()) return changed_result();
    classify_query_status(request, result);
    const bool window_applied = request.kind == QueryKind::SequentialScan ||
                                request.kind == QueryKind::WhereClause;
    auto output = apply_request_options(std::move(result), request, parser_.get(), window_applied);
    if (request.kind == QueryKind::SpatialWhere && request.atx_policy == AtxPolicy::Adaptive &&
        output.status == QueryStatus::Ok)
        observe_atx(request, output);
    if (request.kind == QueryKind::SpatialWhere && request.calibrate_order &&
        request.atx_policy == AtxPolicy::AutoOrder && !request.profile_fused_scan &&
        output.status == QueryStatus::Ok) {
        const auto& m = output.combined_metrics;
        if (output.execution_path == "spatial-where:atx-first" ||
            output.execution_path == "spatial-where:source-mask")
            scattered_.learn(m.fused_candidate_scan_ms, m.fused_candidate_count);
        else if (output.execution_path == "spatial-where:cold-fused")
            contiguous_.learn(m.fused_candidate_scan_ms, m.fused_candidate_count);
        else if (output.execution_path == "spatial-where:scan-blocks" &&
                 m.fused_candidate_count == output.spatial_metrics.candidate_count)
            contiguous_.learn(m.fused_candidate_scan_ms, m.fused_candidate_count);
    }
    // Only complete spatial stages are independent of WHERE. Masks, sparse
    // blocks and ATX-first have already discarded some window members.
    if (request.kind == QueryKind::SpatialWhere && request.use_window_feedback &&
        request.atx_policy == AtxPolicy::AutoOrder && output.status == QueryStatus::Ok &&
        !request.cancel_requested && !request.max_result_features &&
        (!output.combined_metrics.fused_spatial_attribute_scan ||
         output.execution_path == "spatial-where:cold-fused" ||
         output.execution_path == "spatial-where:spatial-candidates")) {
        const size_t rows = output.combined_metrics.spatial_match_count;
        auto found = std::find_if(window_counts_.begin(), window_counts_.end(),
            [&](const WindowCount& item) { return item.matches(request); });
        if (found != window_counts_.end()) found->rows = rows;
        else {
            if (window_counts_.size() == 16) window_counts_.erase(window_counts_.begin());
            window_counts_.push_back({request.xmin, request.ymin, request.xmax, request.ymax, rows});
        }
    }
    // Only learn global counts from complete validated index reads. Neither
    // pagination nor the spatial window changes this pre-intersection count.
    if (request.kind == QueryKind::SpatialWhere && request.atx_policy == AtxPolicy::AutoOrder &&
        output.status == QueryStatus::Ok && output.combined_metrics.used_attribute_index &&
        request.where_clause.size() <= 4096) {
        auto it = std::find_if(atx_cardinalities_.begin(), atx_cardinalities_.end(),
            [&](const auto& item) { return item.clause == request.where_clause; });
        const size_t n = output.combined_metrics.attribute_candidate_count;
        if (it != atx_cardinalities_.end()) it->candidates = n;
        else {
            if (atx_cardinalities_.size() == 16) atx_cardinalities_.erase(atx_cardinalities_.begin());
            atx_cardinalities_.push_back({request.where_clause, n});
        }
    }
    return output;
}

bool QueryEngine::source_current() const {
    return parser_ && source_tablx_identity_ &&
        source_path_matches_stamp(
            resolved_.table_path, parser_->source_identity()) &&
        source_path_matches_stamp(
            resolved_.tablx_path, *source_tablx_identity_);
}

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
bool QueryEngine::read_by_fid(RowSlot fid, FeatureRecord& record) {
    if (feature_cursor_active()) return false;
    return parser_ && parser_->read_record_by_fid(fid, record);
}

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
uint64_t QueryEngine::scan(GdbTableParser::ScanCallback callback) {
    if (feature_cursor_active()) return 0;
    return parser_ ? parser_->sequential_scan(std::move(callback)) : 0;
}

QueryResult QueryEngine::query_sequential_scan(const QueryRequest& request) const {
    QueryResult result;
    result.execution_path = kPathScanSequential;
    if (!parser_) {
        result.fallback_reason = kFallbackTableNotOpen;
        return result;
    }

    scan_result_rows_bounded(
        *parser_, request, result,
        [](RowSlot, const FieldRef*, int) { return true; });
    return result;
}

// ────────────────────────────────────────────────
// 4. 基础空间查询
// ────────────────────────────────────────────────

const FieldDescriptor* QueryEngine::geometry_field() const {
    if (!parser_) return nullptr;
    for (const auto& field : parser_->fields()) {
        if (field.type == FieldType::Geometry) return &field;
    }
    return nullptr;
}

bool QueryEngine::feature_intersects(
    RowSlot fid,
    double xmin,
    double ymin,
    double xmax,
    double ymax,
    bool* skipped_unsupported_curve) {
    const auto* geom_field = geometry_field();
    if (!geom_field || !parser_) return false;

    const uint8_t* blob = nullptr;
    size_t size = 0;
    if (!parser_->peek_geometry_blob(fid, blob, size)) return false;

    const bool has_z =
        ((parser_->header().geom_type_full >> 24U) & (1U << 7U)) != 0;
    const bool has_m =
        ((parser_->header().geom_type_full >> 24U) & (1U << 6U)) != 0;
    GdbGeomDecoder decoder(
        geom_field->xorig,
        geom_field->yorig,
        geom_field->xyscale,
        geom_field->zorig,
        geom_field->zscale,
        geom_field->morig,
        geom_field->mscale,
        has_z,
        has_m);

    // 该旧入口只支持可由快速 peek 精确判断的线性几何；曲线由统一路径处理。
    if (decoder.has_unsupported_curve_geometry(blob, size)) {
        if (skipped_unsupported_curve != nullptr) {
            *skipped_unsupported_curve = true;
        }
        return false;
    }
    return decoder.intersects_with_peek(
        blob, size, xmin, ymin, xmax, ymax);
}

std::vector<RowSlot> QueryEngine::query_bbox(
    double xmin,
    double ymin,
    double xmax,
    double ymax,
    bool* skipped_unsupported_curve) {
    if (feature_cursor_active()) return {};
    if (skipped_unsupported_curve != nullptr) {
        *skipped_unsupported_curve = false;
    }
    return query_bbox_unified(xmin, ymin, xmax, ymax).matched_fids;
}

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
QueryResult QueryEngine::query_spatial(const QueryRequest& request) {
    QueryResult result = query_bbox_prepared(
        request.xmin, request.ymin, request.xmax, request.ymax, nullptr, estimate_points(request));

    // 对外保留历史 SpatialBbox execution_path 名称，内部 model 路径不泄露。
    if (result.execution_path == kPathBboxModelInvalid) {
        result.execution_path = kPathBboxInvalid;
    } else if (result.execution_path == kPathBboxModelUnavailable) {
        result.execution_path = kPathBboxUnavailable;
    }
    return result;
}

// ────────────────────────────────────────────────
// 5. 属性索引与 WHERE
// ────────────────────────────────────────────────

std::vector<RowSlot> QueryEngine::query_attribute_double(
    const std::string& index_name, double value, AttrOp op) {
    if (feature_cursor_active() || !parser_) return {};
    QueryRequest request;
    request.kind = QueryKind::AttributeDouble;
    request.index_name = index_name;
    request.double_value = value;
    request.attr_op = op;
    return query(request).matched_fids;
}

std::vector<RowSlot> QueryEngine::query_attribute_string(
    const std::string& index_name, const std::string& value, AttrOp op) {
    if (feature_cursor_active() || !parser_) return {};
    QueryRequest request;
    request.kind = QueryKind::AttributeString;
    request.index_name = index_name;
    request.string_value = value;
    request.attr_op = op;
    return query(request).matched_fids;
}

std::shared_ptr<const detail::AttributeValueQueryContext>
QueryEngine::make_value_context(size_t field, bool temporal, bool allow_full_scan) const {
    if (!parser_ || !source_tablx_identity_ || field >= parser_->fields().size()) return {};
    auto context = std::make_shared<detail::AttributeValueQueryContext>();
    context->cache = catalog_.attribute_value_cache();
    context->table_path = resolved_.table_path;
    context->tablx_path = resolved_.tablx_path;
    context->field = field;
    const auto type = parser_->fields()[field].type;
    context->domain = type == FieldType::String ? attribute_value::Domain::String :
        (type == FieldType::UUID_1 || type == FieldType::UUID_2) ? attribute_value::Domain::Uuid :
        temporal ? attribute_value::Domain::Temporal : type == FieldType::Int64 ?
        attribute_value::Domain::Integer : attribute_value::Domain::Floating;
    context->allow_full_field_scan = allow_full_scan &&
        (type == FieldType::Int16 || type == FieldType::Int32 || type == FieldType::Int64 ||
         type == FieldType::Float32 || type == FieldType::Float64);
    const auto domain = context->domain;
    context->index_value = [type, domain](const uint8_t* data, size_t width, std::string& result) {
        return attribute_value::index(data, width, type, domain, result);
    };
    context->active_rows = parser_->active_feature_count();
    context->expected_table = parser_->source_identity();
    context->expected_tablx = *source_tablx_identity_;
    detail::AttributeDirectoryKey current;
    if (!context->key({}, current)) return {};
    auto* table = parser_.get();
    context->read_values = [table, field, domain](const std::vector<RowSlot>& fids,
        const detail::AttributeValueQueryContext::ValueCallback& callback) {
        bool ok = true;
        const auto count = table->scan_field_candidates(fids, [&](RowSlot fid, const FieldRef* fields, int size) {
            if (field >= static_cast<size_t>(size) || fields[field].is_null) {
                ok = false;
                return false;
            }
            std::string encoded;
            const bool valid = domain == attribute_value::Domain::String ?
                fields[field].type == FieldType::String && callback(fid, fields[field].as_string_view()) :
                attribute_value::field(fields[field], domain, encoded) && callback(fid, encoded);
            if (!valid) ok = false;
            return valid;
        });
        return ok && count == fids.size();
    };
    context->count_values = [table, field](uint64_t& values) {
        values = 0;
        const auto rows = table->sequential_scan([&](RowSlot, const FieldRef* fields, int size) {
            if (field < static_cast<size_t>(size) && !fields[field].is_null) ++values;
            return true;
        });
        return rows == table->active_feature_count();
    };
    context->scan_values = [table, field, domain](
        const detail::AttributeValueQueryContext::RowScanCallback& callback) {
        bool ok = true;
        const auto rows = table->sequential_scan([&](RowSlot fid, const FieldRef* fields, int size) {
            if (field >= static_cast<size_t>(size) || fields[field].is_null) return true;
            std::string encoded;
            if (!attribute_value::field(fields[field], domain, encoded) || !callback(fid, encoded)) {
                ok = false;
                return false;
            }
            return true;
        });
        return ok && rows == table->active_feature_count();
    };
    return context;
}

} // namespace explorgdb

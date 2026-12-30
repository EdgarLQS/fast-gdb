// src/fast_gdb/reader/query/query_engine.h
// 查询引擎公开接口 — 统一 FID 查询、联合查询与 WKB-first FeatureCursor。
// 稳定面：QueryRequest/QueryResult/FeatureCursor（Layer::open_cursor 的返回类型）。
// 新代码优先使用 fast_gdb::unified 的 Layer::open_cursor；直接构造 QueryEngine
// 属于线性 Reader 的扩展面。

#ifndef EXPLORGDB_QUERY_ENGINE_H
#define EXPLORGDB_QUERY_ENGINE_H

#include "reader_exports.h"
#include "capability_report.h"
#include "gdb_attribute_index.h"
#include "gdb_spatial_index.h"
#include "gdb_table.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace explorgdb {

class CompiledWhere;

namespace detail {
class QueryPreparationCache;
struct IntegerStats;
class SpatialSourceIndex;
std::shared_ptr<QueryPreparationCache> make_query_preparation_cache();
}  // namespace detail

/** QueryRequest 的执行类型。 */
enum class QueryKind {
    ReadByFid,
    SequentialScan,
    SpatialBbox,
    AttributeDouble,
    AttributeString,
    WhereClause,
    SpatialWhere
};

/** 查询执行的结构化结果状态；fallback_reason 仅保留兼容诊断文本。 */
enum class QueryStatus {
    Ok,
    InvalidRequest,
    EngineNotOpen,
    CursorActive,
    Unsupported,
    SourceChanged,
    Cancelled,
    ResultLimitExceeded
};

const char* query_status_name(QueryStatus status) noexcept;

// AutoOrder learns global ATX cardinality after a successful spatial-first probe.
// AttributeFirst explicitly tries ATX before spatial filtering. Both may fall back.
enum class AtxPolicy { Legacy, RecheckOnly, PreferIndex, Cost, Adaptive, AutoOrder, AttributeFirst };
enum class AtxDecision {
    NotApplicable, Fused, Unavailable, LegacySkip, LegacyProbe,
    RequestedSkip, RequestedProbe, CostSkip, CostProbe, InvalidEstimate, AttributeFirst, DenseSkip
};

// Caller-supplied estimates in microseconds, for the current predicate.
// Include validation, candidate ordering and merge in index_and_merge_us.
struct AtxEstimate {
    double index_and_merge_us = -1;
    double recheck_per_row_us = -1;
    double expected_survivors = -1;
};

// Stage one compares estimated work in row units. Stage two compares
// elapsed microseconds only when caller or adaptive estimates are available.
enum class OrderReason {
    NotApplicable, Forced, NoHistory, InvalidEstimate, CandidateCap,
    AttributeDensity, SpatialCheaper, AttributeCheaper
};

struct CandidateOrderPlan {
    OrderReason reason = OrderReason::NotApplicable;
    double spatial_rows = -1;
    double attribute_work_rows = -1;
    size_t attribute_rows = 0;
    size_t candidate_cap = 0;
    bool from_sample = false;
    double read_weight = 3.0;
    bool attribute_first() const {
        return reason == OrderReason::Forced || reason == OrderReason::AttributeCheaper;
    }
};

struct AtxTrace {
    AtxDecision decision = AtxDecision::NotApplicable;
    size_t input_rows = 0;
    double direct_us = -1;
    double indexed_us = -1;
    // Adaptive only: estimates before execution, measured cost after execution.
    size_t prior_samples = 0;
    double estimated_candidate_ratio = -1;
    double observed_stage_us = -1;
    bool sampling = false;
};

/** 查询参数；不同 QueryKind 只读取与自身相关的字段。 */
struct QueryRequest {
    QueryKind kind = QueryKind::SequentialScan;
    RowSlot fid = 0;
    double xmin = 0;
    double ymin = 0;
    double xmax = 0;
    double ymax = 0;
    std::string index_name;
    double double_value = 0;
    std::string string_value;
    std::string where_clause;
    AttrOp attr_op = AttrOp::Eq;

    // 空值表示返回全部字段；非空时只保证列出字段有值，其余槽位为 NULL，
    // FeatureRecord::materialized_fields 标明哪些槽位实际物化。
    std::optional<std::vector<size_t>> field_projection;
    size_t offset = 0;
    size_t limit = 0;
    size_t max_result_features = 0;
    bool sort_fids = false;
    std::function<bool()> cancel_requested;

    // Cursor geometry defaults to source preservation. Older direct table
    // methods keep their build-configured behavior unless options are passed.
    GeometryReadOptions geometry_read_options =
        GeometryReadOptions::preserve_source();
    // Applies to FeatureCursor output; geometry needed by a spatial predicate
    // is still decoded by the query planner.
    bool include_geometry = true;

    // 显式启用 Cursor 阶段计时；默认关闭以避免 steady_clock 热路径开销。
    bool profile_feature_reads = false;
    AtxPolicy atx_policy = AtxPolicy::Legacy;
    AtxEstimate atx_estimate;
    // Opt in to bounded stratified sampling for spatial point queries.
    bool sample_point_density = false;
    // Per-row clocks are expensive. Only profile fused candidate scans on request.
    bool profile_fused_scan = false;
    // Opt in to bounded sampling of one integer WHERE column in SpatialWhere.
    bool sample_attribute_density = false;
    bool sample_joint_density = false;
    bool calibrate_order = false;
    bool use_window_feedback = false;
    unsigned scan_workers = 1;
};

struct AttributeEstimate {
    size_t joint_samples = 0, window_samples = 0, joint_hits = 0;
    double joint_rows = 0, joint_ms = 0;
    std::optional<size_t> observed_spatial_rows;
    size_t samples = 0;
    double null_ratio = 0;
    double distinct_values = 0;
    double estimated_rows = 0;
    double build_ms = 0;
    bool cache_hit = false;
};

struct SpatialEstimate {
    size_t samples = 0;
    double ratio = -1;
    double build_ms = 0;
    bool index_warm = false;
    double planning_ratio(double area) const {
        // Keep the area plan within two percentage points of the sample.
        if (!samples || (ratio <= area + 0.02 && area <= ratio + 0.02)) return area;
        return index_warm || ratio > area ? ratio : area;
    }
};

/** 空间查询候选、精确过滤和回退路径的诊断指标。 */
struct SpatialQueryMetrics {
    size_t feature_count = 0;
    size_t candidate_count = 0;
    size_t bbox_rejected = 0;
    size_t bbox_contained = 0;
    size_t exact_tested = 0;
    size_t invalid_geometries = 0;
    double estimated_coverage = 0.0;
    bool spx_bypassed = false;
    bool geometry_only_scan = false;
    bool source_directory_hit = false;
    size_t source_directory_bytes = 0;
    double source_directory_build_ms = 0.0;
    size_t source_directory_leaves = 0;
    size_t source_directory_entries = 0;
    size_t source_index_pages_read = 0;
    double candidate_ratio = 0.0;
    double candidate_lookup_ms = 0.0;
    double geometry_scan_ms = 0.0;
    double blob_lookup_ms = 0.0;
    double bbox_filter_ms = 0.0;
    double exact_filter_ms = 0.0;
    double total_ms = 0.0;
    SpatialEstimate point_estimate;
};

/** SpatialWhere 规划、索引和融合扫描的诊断指标。 */
struct CombinedQueryMetrics {
    size_t spatial_candidate_count = 0;
    size_t spatial_match_count = 0;
    size_t attribute_candidate_count = 0;
    size_t attribute_tested = 0;
    size_t final_match_count = 0;
    size_t fused_candidate_count = 0;

    size_t attribute_index_page_count = 0;
    size_t attribute_index_pages_visited = 0;
    size_t attribute_index_entries_scanned = 0;

    double spatial_ms = 0.0;
    double attribute_ms = 0.0;
    double intersection_ms = 0.0;
    std::string intersection_method;
    double total_ms = 0.0;
    double fused_candidate_scan_ms = 0.0;

    double attribute_metadata_ms = 0.0;
    double attribute_index_file_load_ms = 0.0;
    double attribute_index_navigation_ms = 0.0;
    double attribute_index_scan_ms = 0.0;
    double attribute_candidate_order_ms = 0.0;
    double attribute_recheck_ms = 0.0;

    bool used_spatial_index = false;
    bool used_attribute_index = false;
    bool attribute_index_bypassed = false;
    bool fused_spatial_attribute_scan = false;
    bool attribute_validated_directory_hit = false;
    size_t attribute_index_validation_rows = 0;
    size_t attribute_validated_directory_bytes = 0;
    bool attribute_string_directory_hit = false;
    size_t attribute_string_validation_rows = 0;
    size_t attribute_string_directory_bytes = 0;
    AtxTrace atx_trace;

    // Only populated after a complete, profiled joint candidate scan.
    bool fused_scan_profiled = false;
    double fused_spatial_predicate_ms = 0.0;
    double fused_where_ms = 0.0;
    // Residual includes batching, row lookup, field refs and callback overhead.
    double fused_row_overhead_ms = 0.0;
    double fused_sort_unique_ms = 0.0;
    CandidateOrderPlan order_plan;
    AttributeEstimate attribute_estimate;
    unsigned scan_workers_used = 1;
};

/** 仅在 QueryRequest::profile_feature_reads=true 时累计。 */
struct FeatureCursorMetrics {
    size_t feature_count = 0;
    double row_lookup_ms = 0.0;
    double field_materialization_ms = 0.0;
    double geometry_decode_ms = 0.0;
    double wkb_write_ms = 0.0;
};

/** 查询结果、执行路径和可选完整记录。 */
struct QueryResult {
    QueryStatus status = QueryStatus::Ok;
    std::string error;
    std::vector<RowSlot> matched_fids;
    std::optional<FeatureRecord> record;
    std::string execution_path;
    std::string fallback_reason;
    SpatialQueryMetrics spatial_metrics;
    CombinedQueryMetrics combined_metrics;
    AttributeIndexQueryMetrics attribute_index_metrics;
    FeatureCursorMetrics feature_cursor_metrics;
    bool query_preparation_cache_hit = false;
};

// Post-execution explanation. The recorded intent can differ from actual
// index use if validation failed. See QueryResult::fallback_reason for details.
inline std::string explain_spatial_where(const QueryResult& result) {
    const auto& m = result.combined_metrics;
    const auto& t = m.atx_trace;
    const char* reason = "not_applicable";
    switch (t.decision) {
        case AtxDecision::AttributeFirst: reason = "attribute_first"; break;
        case AtxDecision::DenseSkip: reason = "dense_skip"; break;
        case AtxDecision::NotApplicable: break;
        case AtxDecision::Fused: reason = "fused"; break;
        case AtxDecision::Unavailable: reason = "unavailable"; break;
        case AtxDecision::LegacySkip: reason = "legacy_skip"; break;
        case AtxDecision::LegacyProbe: reason = "legacy_probe"; break;
        case AtxDecision::RequestedSkip: reason = "requested_skip"; break;
        case AtxDecision::RequestedProbe: reason = "requested_probe"; break;
        case AtxDecision::CostSkip: reason = "cost_skip"; break;
        case AtxDecision::CostProbe: reason = "cost_probe"; break;
        case AtxDecision::InvalidEstimate: reason = "invalid_estimate_use_threshold"; break;
    }
    std::string text = result.execution_path + " atx_decision=" + reason +
        " input_rows=" + std::to_string(t.input_rows) +
        " used_atx=" + (m.used_attribute_index ? "true" : "false") +
        " atx_candidates=" + std::to_string(m.attribute_candidate_count) +
        " spatial_candidates=" + std::to_string(m.spatial_candidate_count) +
        " tested=" + std::to_string(m.attribute_tested) +
        " matched=" + std::to_string(m.final_match_count) +
        " total_ms=" + std::to_string(m.total_ms);
    if (m.scan_workers_used > 1)
        text += " scan_workers=" + std::to_string(m.scan_workers_used);
    const auto& stats = m.attribute_estimate;
    if (stats.observed_spatial_rows)
        text += " observed_spatial_rows=" + std::to_string(*stats.observed_spatial_rows);
    if (stats.joint_samples) {
        text += " joint_samples=" + std::to_string(stats.joint_samples) +
                " window_samples=" + std::to_string(stats.window_samples) +
                " joint_hits=" + std::to_string(stats.joint_hits) +
                " estimated_joint_rows=" + std::to_string(stats.joint_rows) +
                " joint_ms=" + std::to_string(stats.joint_ms);
    }
    if (stats.samples) {
        text += " attribute_samples=" + std::to_string(stats.samples) +
                " null_ratio=" + std::to_string(stats.null_ratio) +
                " estimated_ndv=" + std::to_string(stats.distinct_values) +
                " estimated_where_rows=" + std::to_string(stats.estimated_rows) +
                " stats_build_ms=" + std::to_string(stats.build_ms) +
                " stats_cache_hit=" + (stats.cache_hit ? "true" : "false");
    }
    const auto& order = m.order_plan;
    if (order.reason != OrderReason::NotApplicable) {
        const char* label = "unknown";
        switch (order.reason) {
            case OrderReason::NotApplicable: break;
            case OrderReason::Forced: label = "forced"; break;
            case OrderReason::NoHistory: label = "no_history"; break;
            case OrderReason::InvalidEstimate: label = "invalid_estimate"; break;
            case OrderReason::CandidateCap: label = "candidate_cap"; break;
            case OrderReason::AttributeDensity: label = "attribute_density"; break;
            case OrderReason::SpatialCheaper: label = "spatial_cost_or_tie"; break;
            case OrderReason::AttributeCheaper: label = "attribute_cost"; break;
        }
        text += std::string(" planned_first=") + (order.attribute_first() ? "atx" : "spatial") +
                " order_reason=" + label;
        if (order.spatial_rows >= 0)
            text += " estimated_spatial_rows=" + std::to_string(order.spatial_rows);
        if (order.attribute_work_rows >= 0)
            text += std::string(order.from_sample ? " sampled_plan_rows=" : " prior_atx_rows=") +
                    std::to_string(order.attribute_rows) +
                    " read_weight=" + std::to_string(order.read_weight) +
                    " weighted_atx_rows=" + std::to_string(order.attribute_work_rows) +
                    " atx_cap=" + std::to_string(order.candidate_cap);
    }
    if (!m.intersection_method.empty())
        text += " intersection=" + m.intersection_method +
                " intersection_ms=" + std::to_string(m.intersection_ms);
    const auto& spatial = result.spatial_metrics;
    if (spatial.point_estimate.samples) {
        text += " area_ratio=" + std::to_string(spatial.estimated_coverage) +
                " point_ratio=" + std::to_string(spatial.point_estimate.ratio) +
                " planning_ratio=" + std::to_string(spatial.point_estimate.planning_ratio(
                    spatial.estimated_coverage)) +
                " histogram_build_ms=" + std::to_string(spatial.point_estimate.build_ms);
    }
    if (t.direct_us >= 0) {
        text += std::string(" cost_source=") + (t.prior_samples ? "adaptive" : "caller");
        text += " direct_us=" + std::to_string(t.direct_us) +
                " indexed_us=" + std::to_string(t.indexed_us);
    }
    if (t.observed_stage_us >= 0) {
        text += " prior_samples=" + std::to_string(t.prior_samples) +
                " sampling=" + (t.sampling ? "true" : "false") +
                " observed_stage_us=" + std::to_string(t.observed_stage_us);
        if (t.estimated_candidate_ratio >= 0)
            text += " estimated_candidate_ratio=" + std::to_string(t.estimated_candidate_ratio);
    }
    if (!result.fallback_reason.empty()) text += " fallback=" + result.fallback_reason;
    return text;
}

/** FeatureCursor 返回的完整对象；几何独立由 WKB-first GeometryValue 承载。 */
struct QueryFeature {
    RowSlot fid = 0;
    FeatureRecord record;
    GeometryValue geometry;
};

class QueryEngine;

/**
 * QueryEngine 的单活动游标。
 *
 * 游标可移动但不可复制；其生命周期占用 QueryEngine 的独占游标租约，避免
 * reopen 或另一个游标改变底层映射状态。引擎销毁后游标失效，next 和
 * move_to 不再读取。调用期间不得并发或从回调重入销毁引擎或游标。
 */
class FAST_GDB_READER_API FeatureCursor {
public:
    /** 创建空游标。
     * @return 未绑定查询结果的游标。
     */
    FeatureCursor();
    /** 创建失败状态的游标。
     * @param result 查询失败状态。
     * @param error 面向调用方的错误信息。
     * @return 已保存失败状态的游标。
     */
    static FeatureCursor failed(QueryResult result, std::string error);
    /** 移动构造游标并转移底层租约。
     * @param other 被移动的游标；移动后不再拥有底层资源。
     */
    FeatureCursor(FeatureCursor&& other) noexcept;
    /** 移动赋值并释放当前游标资源。
     * @param other 被移动的游标。
     * @return 当前游标对象的引用。
     */
    FeatureCursor& operator=(FeatureCursor&& other) noexcept;
    FeatureCursor(const FeatureCursor&) = delete;
    FeatureCursor& operator=(const FeatureCursor&) = delete;
    ~FeatureCursor();

    /** 读取下一条查询结果。
     * @param feature 接收要素 ID、属性和几何的输出对象。
     * @return 成功读取一条记录时返回 true，游标结束或失败时返回 false。
     */
    bool next(QueryFeature& feature);

    /**
     * 按零基 FID 重定位；下一次成功 next() 返回 FID >= 请求值的首条结果。
     * 支持前进、后退和任意跳转，move_to(0) 等价于回绕。
     */
    /** 将游标定位到不小于指定 FID 的下一条结果。
     * @param fid 目标零基 FID。
     * @return 定位成功时返回 true，否则返回 false。
     */
    bool move_to(RowSlot fid);

    /** 判断游标是否已经结束或失效。
     * @return 游标不可再读取时返回 true。
     */
    bool done() const noexcept;
    /** 获取查询结果状态。
     * @return 查询状态的只读引用。
     */
    const QueryResult& query_result() const noexcept;
    /** 获取游标错误信息。
     * @return 错误文本的只读引用；无错误时为空。
     */
    const std::string& error() const noexcept;

private:
    class Impl;
    explicit FeatureCursor(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;

    friend class QueryEngine;
};

/** FileGDB 表上的查询规划与执行入口。 */
class QueryEngine {
public:
    /** 创建指定 FileGDB 表的查询引擎。
     * @param catalog 已完成扫描的目录对象。
     * @param table 解析得到的目标表描述。
     */
    FAST_GDB_READER_API QueryEngine(
        const GdbCatalog& catalog,
        const ResolvedTable& table,
        std::shared_ptr<detail::QueryPreparationCache>
            query_preparation_cache = {});
    QueryEngine(const QueryEngine&) = delete;
    QueryEngine& operator=(const QueryEngine&) = delete;
    QueryEngine(QueryEngine&&) noexcept = default;
    QueryEngine& operator=(QueryEngine&&) noexcept = delete;

    /** 打开目标表及其可用索引。
     * @return 打开成功时返回 true。
     */
    bool open();
    /** 按请求类型执行查询并返回物化结果。
     * @param request 查询类型、过滤条件和结果限制。
     * @return 包含状态、记录和诊断指标的查询结果。
     */
    QueryResult query(const QueryRequest& request);
    // Optional application-managed snapshot. Contains sampled column values.
    std::string export_attribute_stats() const;
    bool import_attribute_stats(const std::string& snapshot);
    void clear_attribute_stats() { attribute_stats_.reset(); }
    // Exact Int64 index predicate, with the same status/source/cursor guards as query().
    FAST_GDB_READER_API QueryResult query_attribute_int64(
        const std::string& index_name, int64_t value, AttrOp op);
    /** 创建单活动游标以流式读取查询结果。
     * @param request 查询类型、过滤条件和结果限制。
     * @return 查询游标；请求无效或引擎未打开时返回失败游标。
     */
    FAST_GDB_READER_API FeatureCursor open_cursor(const QueryRequest& request);
    /** Forward-only scan, without move_to. Sequential scans do not store FIDs.
     * WhereClause filters lazily unless a result budget requires preflight.
     * SpatialBbox and SpatialWhere require a limit and retain the page FIDs.
     * On ordered-page paths metrics count visited rows only, never full totals. */
    FAST_GDB_READER_API FeatureCursor open_forward_cursor(const QueryRequest& request);
    /** Resume a sequential or WHERE cursor strictly after a zero-based FID. */
    FAST_GDB_READER_API FeatureCursor open_forward_after(const QueryRequest& request, RowSlot last_fid);
    /** 按 FID 读取单条记录。
     * @param fid 要读取的零基 FID。
     * @param record 接收属性字段的输出对象。
     * @return 找到并成功解析时返回 true。
     */
    bool read_by_fid(RowSlot fid, FeatureRecord& record);
    /** 顺序扫描表中的记录。
     * @param callback 每读取一条记录时调用的回调函数。
     * @return 实际扫描的记录数量。
     */
    uint64_t scan(GdbTableParser::ScanCallback callback);

    /** 使用空间索引或几何回退路径查询包围盒。
     * @param xmin 查询框最小 X。
     * @param ymin 查询框最小 Y。
     * @param xmax 查询框最大 X。
     * @param ymax 查询框最大 Y。
     * @param skipped_unsupported_curve 可选输出，记录是否跳过不支持曲线。
     * @return 命中的 FID 列表。
     */
    std::vector<RowSlot> query_bbox(
        double xmin, double ymin, double xmax, double ymax,
        bool* skipped_unsupported_curve = nullptr);

    /** 以统一 QueryResult 形式执行包围盒查询。
     * @param xmin 查询框最小 X。
     * @param ymin 查询框最小 Y。
     * @param xmax 查询框最大 X。
     * @param ymax 查询框最大 Y。
     * @return 包含状态、FID 和空间查询指标的结果。
     */
    QueryResult query_bbox_unified(double xmin, double ymin,
                                   double xmax, double ymax);

    /** 使用数值属性索引查询 FID。
     * @param index_name 属性索引名称。
     * @param value 比较值。
     * @param op 比较操作符。
     * @return 满足条件的 FID 列表。
     */
    std::vector<RowSlot> query_attribute_double(
        const std::string& index_name, double value, AttrOp op);
    /** 使用字符串属性索引查询 FID。
     * @param index_name 属性索引名称。
     * @param value 比较值。
     * @param op 比较操作符。
     * @return 满足条件的 FID 列表。
     */
    std::vector<RowSlot> query_attribute_string(
        const std::string& index_name,
        const std::string& value, AttrOp op);

    /** 获取指定 FID 的原始几何 blob，不复制数据。
     * @param fid 要读取的零基 FID。
     * @param blob 输出原始 blob 首地址，由引擎管理生命周期。
     * @param size 输出 blob 长度，单位为字节。
     * @return 成功定位几何数据时返回 true。
     */
    bool peek_bbox_source(RowSlot fid,
                          const uint8_t*& blob, size_t& size);

    static bool should_fallback_spatial_index(bool spx_exists,
                                               bool spx_parse_ok) {
        return !spx_exists || !spx_parse_ok;
    }

    /** 获取当前引擎能力报告。
     * @return 能力报告的只读引用。
     */
    const CapabilityReport& capabilities() const { return capabilities_; }
    GdbTableParser* table() { return parser_.get(); }
    const GdbTableParser* table() const { return parser_.get(); }

private:
    FeatureCursor open_cursor_impl(const QueryRequest& request, bool forward,
                                   std::optional<RowSlot> after = std::nullopt);
    CompiledWhere prepare_where(const std::string& text,
                                bool* cache_hit = nullptr) const;
    bool source_current() const;
    bool spatial_candidates(const GdbBbox& box, std::vector<RowSlot>& output,
                            std::string& reason, SpatialQueryMetrics& metrics);
    struct SpatialCandidatePlan {
        bool succeeded = false;
        std::vector<RowSlot> fids;
        std::string reason;
        SpatialQueryMetrics metrics;
    };
    QueryResult query_bbox_prepared(double xmin, double ymin, double xmax, double ymax,
                                   SpatialCandidatePlan* prepared, SpatialEstimate estimate = {},
                                   bool collect_blocks = false);
    // Engine-local unions of the same bounds used by the sequential filter.
    // Never substitute these for a validated SPX directory.
    static constexpr size_t kRowsPerBlock = 64;
    static constexpr size_t kMaxBlockBytes = 8U * 1024U * 1024U;
    std::vector<GdbBbox> scan_blocks_;
    // Per-open, global (before spatial filtering) WHERE bits from one
    // complete dense source scan. Used only to prune, never as final hits.
    std::vector<uint64_t> scan_masks_;
    std::string scan_clause_;
    static bool append_scan_bound(std::vector<GdbBbox>& blocks, size_t index,
                                  const std::optional<GdbBbox>& bounds);
    std::optional<QueryResult> cold_joint_scan(const QueryRequest& request,
        const CompiledWhere& expression, const FieldDescriptor& geometry,
        size_t field, size_t rows, double coverage, SpatialEstimate estimate);
    struct PointHistogram;
    std::shared_ptr<const PointHistogram> point_histogram_;
    struct ScanRate {
        double ms_per_row = 0;
        unsigned samples = 0;
        void learn(double ms, size_t rows);
    };
    ScanRate scattered_, contiguous_;
    struct WindowCount {
        double xmin, ymin, xmax, ymax;
        size_t rows;
        bool matches(const QueryRequest& r) const {
            return xmin == r.xmin && ymin == r.ymin && xmax == r.xmax && ymax == r.ymax;
        }
    };
    std::vector<WindowCount> window_counts_;
    std::shared_ptr<const detail::IntegerStats> attribute_stats_;
    AttributeEstimate estimate_attribute(const CompiledWhere& expression);
    std::weak_ptr<const detail::SpatialSourceIndex> spatial_proof_;
    bool histogram_failed_ = false;
    bool deferred_point_proof_ = false;
    SpatialEstimate estimate_points(const QueryRequest& request);
    const FieldDescriptor* geometry_field() const;
    bool feature_intersects(RowSlot fid,
                            double xmin, double ymin,
                            double xmax, double ymax,
                            bool* skipped_unsupported_curve = nullptr);
    QueryResult query_sequential_scan(const QueryRequest& request) const;
    QueryResult query_spatial(const QueryRequest& request);
    QueryResult query_impl(const QueryRequest& request, std::optional<int64_t> integer_value,
                           bool spatial_page = false);
    std::optional<QueryResult> try_spatial_page(const QueryRequest& request);
    QueryResult query_attribute(const QueryRequest& request, std::optional<int64_t> integer_value = std::nullopt);
    QueryResult query_where(const QueryRequest& request);
    QueryResult query_spatial_where(const QueryRequest& request);

    uint64_t register_feature_cursor() noexcept;
    void release_feature_cursor(uint64_t generation) noexcept;
    bool feature_cursor_active() const noexcept;

    // Per-open engine. Cache only exact query shapes, never FIDs or result data.
    struct AtxHistory {
        std::string clause;
        double xmin, ymin, xmax, ymax;
        size_t rows;
        size_t direct_count = 0, indexed_count = 0;
        double direct_us = -1, indexed_us = -1, ratio = -1;
        bool matches(const QueryRequest&, size_t) const;
    };
    std::vector<AtxHistory> atx_history_;
    struct AtxCardinality {
        std::string clause;
        size_t candidates;
    };
    std::vector<AtxCardinality> atx_cardinalities_;
    AtxTrace adaptive_atx(const QueryRequest&, size_t, bool) const;
    void observe_atx(const QueryRequest&, const QueryResult&);

    /** 引擎重开代次与单游标租约状态。 */
    struct CursorControl {
        // Stable across engine moves. Cursors observe expiry without keeping
        // the parser, mappings or catalog alive.
        std::shared_ptr<const int> lifetime = std::make_shared<const int>(0);
        uint64_t open_generation = 0;
        uint64_t next_cursor_generation = 0;
        uint64_t active_cursor_generation = 0;

        uint64_t register_feature_cursor() noexcept;
        void release_feature_cursor(uint64_t generation) noexcept;
        bool feature_cursor_active() const noexcept;
    };
    std::unique_ptr<CursorControl> cursor_control_;
    std::shared_ptr<detail::QueryPreparationCache>
        query_preparation_cache_;

    const GdbCatalog& catalog_;
    ResolvedTable resolved_;
    std::unique_ptr<GdbTableParser> parser_;
    std::optional<TablxCacheKey> source_tablx_identity_;
    std::shared_ptr<const detail::AttributeValueQueryContext> make_value_context(size_t field, bool temporal = false, bool allow_full_scan = false) const;
    bool opened_ = false;
    CapabilityReport capabilities_;
};

} // namespace explorgdb

#endif // EXPLORGDB_QUERY_ENGINE_H

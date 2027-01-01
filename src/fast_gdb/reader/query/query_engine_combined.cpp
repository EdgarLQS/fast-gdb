// 文件说明：fast-gdb 源码实现。
// 实现职责：承载对应模块的内部逻辑，具体接口和边界以头文件及项目文档为准。

#include "query_engine.h"
#include "query_cost.h"
#include "projected_scan.h"
#include "query_engine_internal.h"
#include "attribute_stats.h"
#include "block_filter.h"
#include "fid_intersection.h"
#include "gdb_indexes.h"
#include "gdb_spatial_source_table.h"
#include "gdb_attribute_value_cache.h"
#include "query_where_internal.h"
#include "spatial_predicate.h"
#include "explorgdb_constants.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <limits>
#include <optional>
#include <sstream>
#include <locale>
#include <future>
#include <system_error>
#include <string>
#include <utility>
#include <type_traits>

namespace explorgdb {
namespace {

using CombinedClock = std::chrono::steady_clock;

double elapsed_ms(CombinedClock::time_point start) {
    return std::chrono::duration<double, std::milli>(
        CombinedClock::now() - start).count();
}

std::string lower_copy(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char ch) {
                       return static_cast<char>(std::tolower(ch));
                   });
    return value;
}

void append_reason(std::string& target, const std::string& reason) {
    if (reason.empty()) return;
    if (!target.empty()) target += "; ";
    target += reason;
}

bool used_spx_path(const std::string& path) {
    return path.find(":spx-") != std::string::npos;
}

bool numeric_atx_supported(FieldType type) {
    switch (type) {
        case FieldType::Int16:
        case FieldType::Float32:
        case FieldType::Int32:
        case FieldType::Int64:
        case FieldType::Float64:
        case FieldType::DateTime:
        case FieldType::Date:
        case FieldType::Time:
            return true;
        default:
            return false;
    }
}

bool is_exactly_representable_as_double(int64_t value) {
    const double converted = static_cast<double>(value);
    constexpr double kInt64Min = -0x1p63;
    constexpr double kInt64UpperBound = 0x1p63;
    if (converted < kInt64Min || converted >= kInt64UpperBound)
        return false;
    return static_cast<int64_t>(converted) == value;
}

bool bbox_disjoint(const GdbBbox& bounds,
                   double xmin, double ymin,
                   double xmax, double ymax) {
    return bounds.xmax < xmin || bounds.xmin > xmax ||
           bounds.ymax < ymin || bounds.ymin > ymax;
}

bool bbox_contained_by_query(const GdbBbox& bounds,
                             double xmin, double ymin,
                             double xmax, double ymax) {
    return bounds.xmin >= xmin && bounds.ymin >= ymin &&
           bounds.xmax <= xmax && bounds.ymax <= ymax;
}

double query_coverage_ratio(const FieldDescriptor& field,
                            double xmin, double ymin,
                            double xmax, double ymax) {
    const double width = field.xmax - field.xmin;
    const double height = field.ymax - field.ymin;
    if (!std::isfinite(width) || !std::isfinite(height) ||
        width < 0.0 || height < 0.0) {
        return 0.0;
    }
    // A horizontal/vertical layer still has one-dimensional selectivity;
    // treating every flat extent as zero would fuse even whole-layer queries.
    if (width == 0.0 || height == 0.0) {
        if (xmax < field.xmin || xmin > field.xmax ||
            ymax < field.ymin || ymin > field.ymax) return 0.0;
        const double x = width == 0.0 ? 1.0 :
            std::max(0.0, std::min(xmax, field.xmax) - std::max(xmin, field.xmin)) / width;
        const double y = height == 0.0 ? 1.0 :
            std::max(0.0, std::min(ymax, field.ymax) - std::max(ymin, field.ymin)) / height;
        return std::clamp(x * y, 0.0, 1.0);
    }

    const double overlap_xmin = std::max(xmin, field.xmin);
    const double overlap_ymin = std::max(ymin, field.ymin);
    const double overlap_xmax = std::min(xmax, field.xmax);
    const double overlap_ymax = std::min(ymax, field.ymax);
    if (overlap_xmax <= overlap_xmin || overlap_ymax <= overlap_ymin)
        return 0.0;

    const long double layer_area =
        static_cast<long double>(width) * static_cast<long double>(height);
    const long double overlap_area =
        static_cast<long double>(overlap_xmax - overlap_xmin) *
        static_cast<long double>(overlap_ymax - overlap_ymin);
    const long double ratio = overlap_area / layer_area;
    if (!std::isfinite(static_cast<double>(ratio))) return 0.0;
    return std::clamp(static_cast<double>(ratio), 0.0, 1.0);
}

enum class SpatialRefDecision {
    Reject,
    Match,
    Invalid
};

SpatialRefDecision evaluate_spatial_ref(
    const FieldRef& geometry,
    GdbGeomDecoder& decoder,
    double xmin, double ymin,
    double xmax, double ymax,
    SpatialQueryMetrics& metrics,
    std::optional<GdbBbox>* observed = nullptr) {
    if (geometry.is_null || geometry.data == nullptr ||
        geometry.byte_len == 0) {
        ++metrics.invalid_geometries;
        return SpatialRefDecision::Reject;
    }

    const std::optional<GdbBbox> bounds = decoder.peek_bbox(
        geometry.data, geometry.byte_len);
    if (observed) *observed = bounds;
    if (bounds.has_value()) {
        if (bbox_disjoint(*bounds, xmin, ymin, xmax, ymax)) {
            ++metrics.bbox_rejected;
            return SpatialRefDecision::Reject;
        }
        if (bbox_contained_by_query(*bounds, xmin, ymin, xmax, ymax)) {
            ++metrics.bbox_contained;
            return SpatialRefDecision::Match;
        }
    }

    ++metrics.exact_tested;
    bool hit = false;
    const auto status = decoder.intersects_window(geometry.data, geometry.byte_len,
        xmin, ymin, xmax, ymax, hit);
    if (status != GeometryStatus::Valid && status != GeometryStatus::Empty &&
        status != GeometryStatus::Null) {
        ++metrics.invalid_geometries;
        return SpatialRefDecision::Invalid;
    }
    return hit ? SpatialRefDecision::Match : SpatialRefDecision::Reject;
}

// A sample can veto a speculative range probe, never supply matches.
// The planner still checks the exact count before choosing ATX-first.
bool range_probe_worthwhile(GdbTableParser& table, const CompiledWhere& expression) {
    const auto slots = detail::sample_active_slots(table, table.active_feature_count(), 256);
    size_t hits = 0;
    const auto scanned = table.scan_projected_candidates(slots, expression.referenced_field_indexes(),
        [&](RowSlot, const FieldRef* fields, int n) {
            if (!fields) return false;
            if (evaluate_where(expression, fields, n)) ++hits;
            return hits <= slots.size() / kAtxBypassRatioDenominator;
        });
    return scanned == slots.size() && hits <= slots.size() / kAtxBypassRatioDenominator;
}

struct AttributeCandidatePlan {
    bool available = false;
    bool used = false;
    std::string atx_path;
    std::vector<RowSlot> fids;
    std::string reason;
    double metadata_ms = 0.0;
    AttributeIndexQueryMetrics index_metrics;
};

AttributeCandidatePlan resolve_attribute_index(
    const GdbCatalog& catalog,
    uint32_t table_id,
    const std::vector<FieldDescriptor>& fields,
    const IndexableWherePredicate& predicate) {
    AttributeCandidatePlan plan;
    const auto metadata_start = CombinedClock::now();
    auto fail = [&](std::string reason) {
        plan.reason = std::move(reason);
        plan.metadata_ms = elapsed_ms(metadata_start);
        return plan;
    };

    if (predicate.field_index >= fields.size()) {
        return fail("attribute field metadata unavailable");
    }
    const FieldType field_type = fields[predicate.field_index].type;
    const bool uuid_field = field_type == FieldType::UUID_1 || field_type == FieldType::UUID_2;
    // Numeric NaN and padded/truncated string keys make != candidates unsafe.
    // Fixed canonical GUID keys do not have those ambiguities.
    if (predicate.op == AttrOp::Ne && !uuid_field) {
        return fail(
            "not-equal is not safely indexable; spatial candidates evaluated");
    }

    if (predicate.is_string) {
        if (field_type != FieldType::String && !uuid_field) {
            return fail(
                "attribute index type mismatch; spatial candidates evaluated");
        }
    } else if (!numeric_atx_supported(field_type)) {
        return fail(
            "numeric field encoding is not safely indexable; spatial candidates evaluated");
    } else if (field_type == FieldType::Int64 &&
               (!predicate.numeric_is_integer ||
                predicate.numeric_integer_overflow)) {
        return fail(
            "INT64 index requires an in-range integer literal; spatial candidates evaluated");
    } else if ((field_type == FieldType::Float32 ||
                field_type == FieldType::Float64 ||
                field_type == FieldType::DateTime ||
                field_type == FieldType::Date ||
                field_type == FieldType::Time) &&
               predicate.numeric_is_integer &&
               !predicate.numeric_integer_overflow &&
               !is_exactly_representable_as_double(
                   predicate.integer_value)) {
        return fail(
            "integer literal is not exactly representable by the indexed floating field; spatial candidates evaluated");
    }

    if (catalog.find_indexes(table_id) == nullptr) {
        return fail(
            "attribute index metadata missing; spatial candidates evaluated");
    }

    std::vector<IndexEntry> metadata_entries;
    if (!catalog.read_index_metadata(table_id, metadata_entries)) {
        return fail(
            "attribute index metadata could not be parsed; spatial candidates evaluated");
    }

    std::vector<std::string> index_names;
    bool functional_index_found = false;
    const std::string target = lower_copy(predicate.field_name);
    for (const IndexEntry& entry : metadata_entries) {
        const std::string indexed_field =
            GdbIndexesParser::field_name_from_expression(entry.column_name);
        if (lower_copy(indexed_field) != target) continue;
        if (!GdbIndexesParser::is_direct_field_expression(entry.column_name)) {
            functional_index_found = true;
            continue;
        }
        if (std::find(index_names.begin(), index_names.end(), entry.name) ==
            index_names.end())
            index_names.push_back(entry.name);
    }

    if (index_names.empty()) {
        return fail(functional_index_found
            ? "functional attribute index is not semantically equivalent to the direct WHERE comparison; spatial candidates evaluated"
            : "attribute field has no .atx index; spatial candidates evaluated");
    }
    // Multiple declarations for one field are legitimate; use the first one
    // that has an actual index file instead of failing on a missing first name.
    const CatalogEntry* atx = nullptr;
    for (const std::string& candidate : index_names) {
        atx = catalog.find_atx(table_id, candidate);
        if (atx != nullptr) break;
    }
    if (atx == nullptr) {
        return fail(
            "attribute index file missing; spatial candidates evaluated");
    }

    plan.available = true;
    plan.atx_path = catalog.path() + "/" + atx->filename;
    plan.metadata_ms = elapsed_ms(metadata_start);
    return plan;
}

bool query_attribute_candidates(
    AttributeCandidatePlan& plan,
    size_t max_fid_count,
    const IndexableWherePredicate& predicate,
    std::shared_ptr<const detail::AttributeValueQueryContext> value_context) {
    if (!value_context) {
        plan.reason = "attribute source unavailable; spatial candidates evaluated";
        return false;
    }
    try {
        GdbAttributeIndexParser index(plan.atx_path, predicate.field_type);
        index.set_value_context(std::move(value_context));
        bool ok = false;
        if (predicate.temporal_milliseconds.has_value()) {
            ok = index.query_temporal_direct(
                *predicate.temporal_milliseconds, predicate.op,
                max_fid_count, plan.fids, &plan.index_metrics);
        } else if (predicate.is_string) {
            ok = predicate.field_type == FieldType::String
                ? index.query_string_candidates(predicate.string_value, predicate.op,
                    max_fid_count, plan.fids, &plan.index_metrics)
                : index.query_string_direct(predicate.string_value, predicate.op,
                    max_fid_count, plan.fids, &plan.index_metrics);
        } else if (predicate.field_type == FieldType::Int64) {
            ok = index.query_int64_direct(
                predicate.integer_value, predicate.op,
                max_fid_count, plan.fids, &plan.index_metrics);
        } else {
            ok = index.query_double_direct(
                predicate.numeric_value, predicate.op,
                max_fid_count, plan.fids, &plan.index_metrics);
        }
        if (!ok) {
            plan.reason =
                "attribute index could not be parsed; spatial candidates evaluated";
            plan.fids.clear();
            return false;
        }
        plan.used = true;
        return true;
    } catch (...) {
        plan.reason =
            "attribute index could not be parsed; spatial candidates evaluated";
        plan.fids.clear();
        return false;
    }
}

void record_attribute_index_metrics(
    const AttributeCandidatePlan& plan,
    CombinedQueryMetrics& metrics) {
    metrics.attribute_metadata_ms = plan.metadata_ms;
    metrics.attribute_index_page_count = plan.index_metrics.page_count;
    metrics.attribute_index_pages_visited = plan.index_metrics.pages_visited;
    metrics.attribute_index_entries_scanned =
        plan.index_metrics.entries_scanned;
    metrics.attribute_index_file_load_ms =
        plan.index_metrics.file_load_ms;
    metrics.attribute_index_navigation_ms =
        plan.index_metrics.tree_navigation_ms;
    metrics.attribute_index_scan_ms = plan.index_metrics.leaf_scan_ms;
    metrics.attribute_candidate_order_ms =
        plan.index_metrics.candidate_order_ms;
    metrics.attribute_validated_directory_hit = plan.index_metrics.validated_directory_hit;
    metrics.attribute_index_validation_rows = plan.index_metrics.index_validation_rows;
    metrics.attribute_validated_directory_bytes = plan.index_metrics.validated_directory_bytes;
    metrics.attribute_string_directory_hit = plan.index_metrics.string_directory_hit;
    metrics.attribute_string_validation_rows = plan.index_metrics.string_validation_rows;
    metrics.attribute_string_directory_bytes = plan.index_metrics.string_directory_bytes;
}

// Retain one range per contiguous run, not one FID per qualifying row.
// The caller decides whether to use SPX before reading any candidate rows.
struct BlockRuns {
    std::vector<GdbTableParser::FieldRange> ranges;
    // Only cold_joint_scan certifies a usable bbox for every parsed row.
    const std::vector<GdbBbox>* certified_blocks = nullptr;
    size_t rows = 0;

    size_t size() const { return rows; }

    void append(size_t begin, size_t end) {
        if (!ranges.empty() && ranges.back().end == begin)
            ranges.back().end = end;
        else
            ranges.push_back({begin, end});
        rows += end - begin;
    }
};

constexpr size_t kBlockBatchRows = 16384;

uint64_t scan_rows(GdbTableParser& table, const BlockRuns& runs,
                   const GdbTableParser::ScanCallback& visit) {
    if (auto scanned = table.try_scan_mapped_ranges(runs.ranges, visit)) return *scanned;
    std::vector<RowSlot> batch;
    batch.reserve(std::min(runs.size(), kBlockBatchRows));
    uint64_t scanned = 0;
    const auto flush = [&] {
        const auto n = table.scan_field_candidates(batch, visit);
        scanned += n;
        if (n != batch.size()) return false;
        batch.clear();
        return true;
    };
    for (const auto& range : runs.ranges) {
        for (RowSlot fid = range.begin; fid < range.end; ++fid) {
            batch.push_back(fid);
            if (batch.size() == kBlockBatchRows && !flush()) return scanned;
        }
    }
    if (!batch.empty()) flush();
    return scanned;
}

GdbGeomDecoder joint_decoder(GdbTableParser& table, const FieldDescriptor* geom_field) {
    const bool has_z =
        ((table.header().geom_type_full >> 24U) &
         (1U << 7U)) != 0;
    const bool has_m =
        ((table.header().geom_type_full >> 24U) &
         (1U << 6U)) != 0;
    return GdbGeomDecoder(
        geom_field->xorig, geom_field->yorig,
        geom_field->xyscale,
        geom_field->zorig, geom_field->zscale,
        geom_field->morig, geom_field->mscale,
        has_z, has_m);
}

// Both index orders re-evaluate the complete WHERE and exact spatial predicate.
// No partial rows are published when a candidate read is incomplete.
template <typename Candidates>
std::optional<QueryResult> scan_joint_candidates(
    GdbTableParser& table, const QueryRequest& request, const CompiledWhere& expression,
    const FieldDescriptor* geom_field, size_t geometry_field_index,
    const Candidates& candidates, QueryResult fused, double candidate_lookup_ms,
    CombinedClock::time_point total_start) {
    auto decoder = joint_decoder(table, geom_field);
    const auto scan_start = CombinedClock::now();
    fused.matched_fids.reserve(std::min(candidates.size(), kBlockBatchRows));
    CombinedClock::duration spatial_time{}, where_time{};
    // Dispatch once per scan. The ordinary callback has no per-row clock reads.
    const auto scan = [&](auto profile) {
        constexpr bool timed = decltype(profile)::value;
        const auto visit = [&](RowSlot fid, const FieldRef* fields, int field_count) {
            if (!fields || geometry_field_index >= static_cast<size_t>(field_count))
                return false;

            CombinedClock::time_point start;
            if constexpr (timed) start = CombinedClock::now();
            bool enclosed = false;
            if constexpr (std::is_same_v<Candidates, BlockRuns>) {
                if (candidates.certified_blocks) {
                    constexpr size_t rows_per_mask = std::numeric_limits<uint64_t>::digits;
                    const auto& box = (*candidates.certified_blocks)[fid / rows_per_mask];
                    enclosed = bbox_contained_by_query(box, request.xmin, request.ymin,
                                                       request.xmax, request.ymax);
                }
            }
            SpatialRefDecision decision = SpatialRefDecision::Match;
            if (enclosed) {
                ++fused.spatial_metrics.bbox_contained;
            } else {
                decision = evaluate_spatial_ref(
                    fields[geometry_field_index], decoder,
                    request.xmin, request.ymin, request.xmax, request.ymax,
                    fused.spatial_metrics);
            }
            if constexpr (timed) spatial_time += CombinedClock::now() - start;
            if (decision == SpatialRefDecision::Invalid) {
                fused.status = QueryStatus::Unsupported;
                fused.error = "source geometry predicate could not be evaluated completely";
                return false;
            }
            if (decision != SpatialRefDecision::Match) return true;

            ++fused.combined_metrics.spatial_match_count;
            ++fused.combined_metrics.attribute_tested;
            if constexpr (timed) start = CombinedClock::now();
            const bool match = evaluate_where(expression, fields, field_count);
            if constexpr (timed) where_time += CombinedClock::now() - start;
            if (match) fused.matched_fids.push_back(fid);
            return true;
        };
        if constexpr (std::is_same_v<Candidates, BlockRuns>) {
            return scan_rows(table, candidates, visit);
        } else {
            if (table.fields().size() <= 8) return table.scan_field_candidates(candidates, visit);
            auto selected = expression.referenced_field_indexes();
            selected.push_back(geometry_field_index);
            return table.scan_projected_candidates(candidates, selected, visit);
        }
    };
    const uint64_t scanned = request.profile_fused_scan
        ? scan(std::true_type{}) : scan(std::false_type{});
    const double fused_scan_ms = elapsed_ms(scan_start);

    if (fused.status != QueryStatus::Ok) {
        fused.matched_fids.clear();
        fused.combined_metrics.total_ms = elapsed_ms(total_start);
        return fused;
    }

    if (scanned == candidates.size()) {
        CombinedClock::time_point sort_start;
        if (request.profile_fused_scan) sort_start = CombinedClock::now();
        std::sort(fused.matched_fids.begin(),
                  fused.matched_fids.end());
        fused.matched_fids.erase(
            std::unique(fused.matched_fids.begin(),
                        fused.matched_fids.end()),
            fused.matched_fids.end());
        if (request.profile_fused_scan) {
            auto& m = fused.combined_metrics;
            m.fused_sort_unique_ms = elapsed_ms(sort_start);
            m.fused_scan_profiled = true;
            using Millis = std::chrono::duration<double, std::milli>;
            m.fused_spatial_predicate_ms = Millis(spatial_time).count();
            m.fused_where_ms = Millis(where_time).count();
            m.fused_row_overhead_ms = std::max(0.0, fused_scan_ms - Millis(spatial_time + where_time).count());
        }
        fused.combined_metrics.final_match_count =
            fused.matched_fids.size();
        fused.combined_metrics.fused_candidate_scan_ms =
            fused_scan_ms;
        fused.combined_metrics.spatial_ms =
            candidate_lookup_ms + fused_scan_ms;
        fused.spatial_metrics.geometry_scan_ms =
            fused_scan_ms;
        fused.spatial_metrics.total_ms =
            candidate_lookup_ms + fused_scan_ms;
        fused.combined_metrics.total_ms =
            elapsed_ms(total_start);

        if (fused.spatial_metrics.invalid_geometries != 0) {
            fused.fallback_reason =
                std::to_string(
                    fused.spatial_metrics.invalid_geometries) +
                " candidate geometries had explicit "
                "decode/topology errors";
        }
        return fused;
    }
    return std::nullopt;
}

} // namespace

// 方法实现：具体用途、参数和返回值契约见对应头文件或本文件声明。
// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
bool QueryEngine::AtxHistory::matches(const QueryRequest& r, size_t n) const {
    return rows == n && clause == r.where_clause && xmin == r.xmin &&
           ymin == r.ymin && xmax == r.xmax && ymax == r.ymax;
}

AtxTrace QueryEngine::adaptive_atx(const QueryRequest& request, size_t rows,
                                   bool legacy_skip) const {
    AtxTrace t;
    t.input_rows = rows;
    t.decision = legacy_skip ? AtxDecision::LegacySkip : AtxDecision::LegacyProbe;
    if (request.where_clause.size() > 4096) return t;
    t.sampling = true;
    for (const auto& h : atx_history_) {
        if (!h.matches(request, rows)) continue;
        t.prior_samples = h.direct_count + h.indexed_count;
        t.estimated_candidate_ratio = h.ratio;
        // The first run can include index validation. Sample both paths twice.
        bool skip = h.direct_count < h.indexed_count;
        if (h.direct_count >= 2 && h.indexed_count >= 2) {
            t.decision = detail::compare_recheck_costs(t, h.direct_us, h.indexed_us);
            if (t.decision == AtxDecision::InvalidEstimate) return t;
            skip = t.decision == AtxDecision::CostSkip;
            t.sampling = t.prior_samples % 32 == 0;
            if (t.sampling) skip = !skip;
        }
        t.decision = skip ? AtxDecision::CostSkip : AtxDecision::CostProbe;
        break;
    }
    return t;
}

void QueryEngine::observe_atx(const QueryRequest& request, const QueryResult& result) {
    const auto& m = result.combined_metrics;
    const auto& t = m.atx_trace;
    if (!std::isfinite(t.observed_stage_us) || t.observed_stage_us < 0 ||
        !t.input_rows || request.where_clause.size() > 4096 ||
        (!m.used_attribute_index && !m.attribute_index_bypassed)) return;
    auto it = std::find_if(atx_history_.begin(), atx_history_.end(),
        [&](const AtxHistory& h) { return h.matches(request, t.input_rows); });
    if (it == atx_history_.end()) {
        if (atx_history_.size() >= 16) atx_history_.erase(atx_history_.begin());
        atx_history_.push_back({request.where_clause, request.xmin, request.ymin,
                                request.xmax, request.ymax, t.input_rows});
        it = atx_history_.end() - 1;
    }
    auto& h = *it;
    auto& count = m.used_attribute_index ? h.indexed_count : h.direct_count;
    auto& cost = m.used_attribute_index ? h.indexed_us : h.direct_us;
    // Replace the cold observation on the second visit, then smooth updates.
    ++count;
    cost = count <= 2 ? t.observed_stage_us : 0.75 * cost + 0.25 * t.observed_stage_us;
    // Candidates after intersection, before WHERE recheck and pagination.
    if (m.used_attribute_index)
        h.ratio = static_cast<double>(m.attribute_tested) / t.input_rows;
}

// Read bounded runs with the same parser as the warm fused path. No ATX
// or SPX entries participate, so neither directory is implicitly trusted.
std::optional<QueryResult> QueryEngine::cold_joint_scan(const QueryRequest& request,
    const CompiledWhere& expression, const FieldDescriptor& geometry,
    size_t field, size_t rows, double coverage, SpatialEstimate estimate) {
    static_assert(kRowsPerBlock == 64, "one predicate word per scan block");
    const auto start = CombinedClock::now();
    const auto type = parser_->header().geom_type_full;
    QueryResult result;
    result.execution_path = "spatial-where:cold-fused";
    auto& m = result.combined_metrics;
    auto& spatial = result.spatial_metrics;
    const size_t count = (rows + kRowsPerBlock - 1) / kRowsPerBlock;
    std::vector<uint64_t> masks(count);
    struct Partition {
        std::vector<GdbBbox> blocks;
        std::vector<RowSlot> fids;
        SpatialQueryMetrics metrics;
        size_t spatial_matches = 0;
    };
    // Bound concurrency and keep each mask word owned by one worker.
    // Only the const mapped reader can run concurrently. All decode state,
    // field buffers and output vectors are private to a partition.
    const size_t workers = std::clamp<size_t>(request.scan_workers, 1,
        std::max<size_t>(1, std::min<size_t>(8, rows / 65536)));
    std::vector<Partition> parts(workers);
    const auto run = [&](size_t i) {
        const size_t begin = count * i / workers * kRowsPerBlock;
        const size_t end = std::min(rows, count * (i + 1) / workers * kRowsPerBlock);
        auto& part = parts[i];
        part.blocks.reserve((end - begin + kRowsPerBlock - 1) / kRowsPerBlock);
        auto& spatial = part.metrics;
        GdbGeomDecoder decoder(geometry.xorig, geometry.yorig, geometry.xyscale,
            geometry.zorig, geometry.zscale, geometry.morig, geometry.mscale,
            (type & (1U << 31)) != 0, (type & (1U << 30)) != 0);
        size_t seen = begin;
        const auto visit = [&](RowSlot fid, const FieldRef* fields, int n) {
            if (fid != seen || seen >= end || !fields || n <= 0 ||
                field >= static_cast<size_t>(n)) return false;
            std::optional<GdbBbox> bounds;
            const auto decision = evaluate_spatial_ref(fields[field], decoder,
                request.xmin, request.ymin, request.xmax, request.ymax, spatial, &bounds);
            if (decision == SpatialRefDecision::Invalid ||
                !append_scan_bound(part.blocks, seen - begin, bounds)) return false;
            // Include attribute matches OUTSIDE the current window. A later
            // request may expand the window or change its pagination.
            const bool match = evaluate_where(expression, fields, n);
            if (match) masks[seen / kRowsPerBlock] |= uint64_t{1} << (seen % kRowsPerBlock);
            if (decision == SpatialRefDecision::Match) {
                ++part.spatial_matches;
                if (match) part.fids.push_back(fid);
            }
            ++seen;
            return true;
        };
        BlockRuns range;
        range.append(begin, end);
        const auto scanned = workers == 1 ? scan_rows(*parser_, range, visit)
            : parser_->try_scan_mapped_ranges(range.ranges, visit).value_or(0);
        return scanned == end - begin && seen == end;
    };
    const auto retry_serial = [&] {
        auto serial = request;
        serial.scan_workers = 1;
        return cold_joint_scan(serial, expression, geometry, field, rows, coverage, estimate);
    };
    if (workers == 1) {
        if (!run(0)) return std::nullopt;
    } else {
        bool complete = true;
        try {
            std::vector<std::future<bool>> jobs;
            for (size_t i = 1; i < workers; ++i)
                jobs.emplace_back(std::async(std::launch::async, run, i));
            complete = run(0);
            for (auto& job : jobs) if (!job.get()) complete = false;
        } catch (const std::system_error&) {
            complete = false;
        }
        if (!complete) {
            parts.clear();
            return retry_serial();
        }
    }
    if (!source_current()) return std::nullopt;
    m.scan_workers_used = static_cast<unsigned>(workers);
    // Contiguous partitions preserve logical FID order before pagination.
    auto blocks = std::move(parts.front().blocks);
    result.matched_fids = std::move(parts.front().fids);
    for (size_t i = 0; i < workers; ++i) {
        const auto& part = parts[i];
        if (i) {
            blocks.insert(blocks.end(), part.blocks.begin(), part.blocks.end());
            result.matched_fids.insert(result.matched_fids.end(), part.fids.begin(), part.fids.end());
        }
        m.spatial_match_count += part.spatial_matches;
        spatial.bbox_rejected += part.metrics.bbox_rejected;
        spatial.bbox_contained += part.metrics.bbox_contained;
        spatial.exact_tested += part.metrics.exact_tested;
        spatial.invalid_geometries += part.metrics.invalid_geometries;
    }
    scan_clause_ = request.where_clause;
    scan_masks_ = std::move(masks);
    scan_blocks_ = std::move(blocks);
    spatial.point_estimate = estimate;
    spatial.estimated_coverage = coverage;
    spatial.spx_bypassed = true;
    spatial.feature_count = spatial.candidate_count = rows;
    spatial.candidate_ratio = 1.0;
    m.fused_spatial_attribute_scan = m.attribute_index_bypassed = true;
    m.atx_trace.decision = AtxDecision::Fused;
    m.atx_trace.input_rows = m.attribute_tested = rows;
    m.spatial_candidate_count = m.fused_candidate_count = rows;
    m.final_match_count = result.matched_fids.size();
    m.fused_candidate_scan_ms = spatial.geometry_scan_ms = elapsed_ms(start);
    m.spatial_ms = spatial.total_ms = m.fused_candidate_scan_ms + estimate.build_ms;
    return result;
}

namespace {
void write_identity(std::ostream& out, const FileStamp& s) {
    out << s.device << ' ' << s.inode << ' ' << s.file_size << ' '
        << s.mtime << ' ' << s.mtime_nsec << ' ' << s.ctime << ' ' << s.ctime_nsec << ' ';
}

// FNV-1a detects accidental truncation or edits, not malicious changes.
uint32_t stats_checksum(const std::string& bytes, size_t length) {
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < length; ++i) {
        hash ^= static_cast<unsigned char>(bytes[i]);
        hash *= 16777619u;
    }
    return hash;
}

std::string stats_prefix(const FileStamp& table, const FileStamp& offsets) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "FGDB-STATS-2 ";
    write_identity(out, table);
    write_identity(out, offsets);
    return out.str();
}
} // namespace

std::string QueryEngine::export_attribute_stats() const {
    if (!attribute_stats_ || !source_current()) return {};
    const auto& s = *attribute_stats_;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << stats_prefix(parser_->source_identity(), *source_tablx_identity_)
        << s.field << ' ' << s.samples << ' ' << s.nonnull;
    for (const auto& f : s.frequent)
        for (size_t i = 0; i < f.count; ++i) out << ' ' << f.key;
    for (auto key : s.residual) out << ' ' << key;
    const auto body = out.str();
    return body + "#" + std::to_string(stats_checksum(body, body.size()));
}

bool QueryEngine::import_attribute_stats(const std::string& snapshot) {
    if (snapshot.size() > 192 * 1024 || !source_current() || feature_cursor_active()) return false;
    const auto prefix = stats_prefix(parser_->source_identity(), *source_tablx_identity_);
    if (snapshot.compare(0, prefix.size(), prefix) != 0) return false;
    const auto end = snapshot.rfind('#');
    if (end == std::string::npos || end < prefix.size() ||
        snapshot.substr(end + 1) != std::to_string(stats_checksum(snapshot, end))) return false;
    std::istringstream in(snapshot.substr(prefix.size(), end - prefix.size()));
    in.imbue(std::locale::classic());
    size_t field, samples, nonnull;
    const auto rows = parser_->active_feature_count();
    if (!(in >> field >> samples >> nonnull) || field >= parser_->fields().size() ||
        !rows || samples != std::min<size_t>(rows, detail::IntegerStats::sample_limit) ||
        nonnull > samples) return false;
    const auto type = parser_->fields()[field].type;
    if (type != FieldType::Int16 && type != FieldType::Int32 && type != FieldType::Int64)
        return false;
    std::vector<int64_t> values(nonnull);
    for (auto& value : values) {
        if (!(in >> value)) return false;
        if (type == FieldType::Int16 && (value < INT16_MIN || value > INT16_MAX)) return false;
        if (type == FieldType::Int32 && (value < INT32_MIN || value > INT32_MAX)) return false;
    }
    if (!(in >> std::ws).eof() || !source_current()) return false;
    attribute_stats_ = std::make_shared<detail::IntegerStats>(field, rows, samples, std::move(values));
    return true;
}

AttributeEstimate QueryEngine::estimate_attribute(const CompiledWhere& expression) {
    AttributeEstimate result;
    const auto predicate = expression.integer_predicate();
    if (!predicate || predicate->field >= parser_->fields().size()) return result;
    const size_t field = predicate->field;
    const auto type = parser_->fields()[field].type;
    if (type != FieldType::Int16 && type != FieldType::Int32 && type != FieldType::Int64)
        return result;
    const size_t rows = parser_->active_feature_count();
    if (!rows) return result;
    if (!attribute_stats_ || attribute_stats_->field != field) {
        const auto start = CombinedClock::now();
        const auto slots = detail::sample_active_slots(*parser_, rows);
        std::vector<int64_t> values;
        values.reserve(slots.size());
        const auto scanned = parser_->scan_projected_candidates(slots, {field},
            [&](RowSlot, const FieldRef* fields, int n) {
                if (!fields || field >= static_cast<size_t>(n)) return false;
                const auto& value = fields[field];
                if (value.is_null) return true;
                if (value.type != type || !value.data) return false;
                values.push_back(type == FieldType::Int16 ? value.as_i16() :
                                 type == FieldType::Int32 ? value.as_i32() : value.as_i64());
                return true;
            });
        if (scanned != slots.size() || !source_current()) return result;
        attribute_stats_ = std::make_shared<detail::IntegerStats>(
            field, rows, slots.size(), std::move(values));
        result.build_ms = elapsed_ms(start);
    } else result.cache_hit = true;

    const auto& stats = *attribute_stats_;
    size_t matches = 0;
    for (auto key : predicate->literals) matches += stats.matches(predicate->op, key);
    result.samples = stats.samples;
    result.null_ratio = double(stats.samples - stats.nonnull) / stats.samples;
    result.distinct_values = stats.ndv;
    result.estimated_rows = static_cast<double>(matches) * rows / stats.samples;
    return result;
}

// Only a serial, ascending active-slot scan may publish a partial page. Other
// plans retain the complete, sorted and deduplicated query path.
std::optional<QueryResult> QueryEngine::try_spatial_page(const QueryRequest& request) {
    const auto start = CombinedClock::now();
    const auto* geom = geometry_field();
    const bool auto_page = request.kind == QueryKind::SpatialWhere &&
                           request.atx_policy == AtxPolicy::AutoOrder;
    bool attribute_first = request.kind == QueryKind::SpatialWhere &&
                                 request.atx_policy == AtxPolicy::AttributeFirst;
    if (!geom || !request.limit || (!auto_page && !attribute_first && request.atx_policy != AtxPolicy::Legacy) ||
        request.scan_workers != 1 || request.sample_point_density ||
        request.profile_fused_scan || request.sample_attribute_density ||
        request.sample_joint_density || request.use_window_feedback || request.calibrate_order ||
        !std::isfinite(request.xmin) || !std::isfinite(request.ymin) ||
        !std::isfinite(request.xmax) || !std::isfinite(request.ymax) ||
        request.xmin > request.xmax || request.ymin > request.ymax)
        return std::nullopt;

    const double coverage = query_coverage_ratio(*geom, request.xmin, request.ymin,
                                                 request.xmax, request.ymax);
    if (!std::isfinite(coverage)) return std::nullopt;
    QueryResult page;
    const bool joint = request.kind == QueryKind::SpatialWhere;
    CompiledWhere expression;
    if (joint) {
        expression = prepare_where(request.where_clause, &page.query_preparation_cache_hit);
        if (!expression.valid()) return std::nullopt;
    }
    if (auto_page) {
        // Only price a validated historical cardinality. Limit the estimated
        // benefit of ATX by the cost of returning an early spatial page.
        std::optional<size_t> prior;
        for (const auto& item : atx_cardinalities_) {
            if (item.clause == request.where_clause) { prior = item.candidates; break; }
        }
        if (!prior) return std::nullopt;
        const auto rows = parser_->active_feature_count();
        auto& plan = page.combined_metrics.order_plan;
        plan = detail::plan_candidate_order(AtxPolicy::AutoOrder, rows, coverage, false, prior);
        const double page_work = static_cast<double>(request.offset) + request.limit;
        if (plan.attribute_first() && plan.attribute_work_rows >= page_work)
            plan.reason = OrderReason::SpatialCheaper;
        attribute_first = plan.attribute_first();
        if (plan.reason == OrderReason::InvalidEstimate) return std::nullopt;
    }
    page.execution_path = joint ? "spatial-where:ordered-page" : "bbox:ordered-page";
    auto& spatial = page.spatial_metrics;
    spatial.feature_count = parser_->active_feature_count();
    spatial.estimated_coverage = coverage;
    spatial.spx_bypassed = true;
    const auto index = static_cast<size_t>(geom - parser_->fields().data());
    auto decoder = joint_decoder(*parser_, geom);
    auto matches = [&](RowSlot, const FieldRef* fields, int count) {
            if (!fields || index >= static_cast<size_t>(count)) {
                page.status = QueryStatus::Unsupported;
                page.error = "missing geometry field in spatial scan";
                return false;
            }
            const auto decision = evaluate_spatial_ref(fields[index], decoder, request.xmin,
                request.ymin, request.xmax, request.ymax, spatial);
            if (decision == SpatialRefDecision::Invalid) {
                page.status = QueryStatus::Unsupported;
                page.error = "source geometry predicate could not be evaluated";
                return false;
            }
            if (decision != SpatialRefDecision::Match) return false;
            if (!joint) return true;
            ++page.combined_metrics.spatial_match_count;
            ++page.combined_metrics.attribute_tested;
            if (!evaluate_where(expression, fields, count)) return false;
            ++page.combined_metrics.final_match_count;
            return true;
        };
    size_t visited = 0;
    if (attribute_first || coverage < kDefaultDirectScanCoverage) {
        std::vector<RowSlot> ids;
        if (attribute_first) {
            const auto predicate = expression.indexable_predicate();
            if (!predicate) return std::nullopt;
            auto atx = resolve_attribute_index(catalog_, resolved_.id, parser_->fields(), *predicate);
            if (!atx.available || !query_attribute_candidates(atx, parser_->feature_count(), *predicate,
                    make_value_context(predicate->field_index, predicate->temporal_milliseconds.has_value())))
                return std::nullopt;
            ids = std::move(atx.fids);
            auto& metrics = page.combined_metrics;
            record_attribute_index_metrics(atx, metrics);
            metrics.used_attribute_index = true;
            metrics.attribute_candidate_count = ids.size();
            if (!auto_page) metrics.order_plan.reason = OrderReason::Forced;
            metrics.atx_trace.decision = AtxDecision::AttributeFirst;
            metrics.attribute_ms = atx.metadata_ms + atx.index_metrics.total_ms;
            page.execution_path = "spatial-where:atx-page";
        } else {
            std::string reason;
            const GdbBbox box{request.xmin, request.ymin, request.xmax, request.ymax};
            if (!spatial_candidates(box, ids, reason, spatial)) return std::nullopt;
            spatial.spx_bypassed = false;
            page.combined_metrics.used_spatial_index = true;
            page.execution_path = joint ? "spatial-where:spx-page" : "bbox:spx-page";
        }
        // Candidate order is not a public guarantee. Normalize before pagination,
        // and restore logical order after each physical scan.
        if (!std::is_sorted(ids.begin(), ids.end())) std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        std::vector<size_t> columns;
        if (joint) columns = expression.referenced_field_indexes();
        columns.push_back(index);
        detail::ProjectedScan scan(*parser_, columns);
        std::vector<RowSlot> block, hits;
        size_t skip = request.offset;
        for (size_t begin = 0; begin < ids.size();) {
            const auto end = begin + std::min<size_t>(128, ids.size() - begin);
            block.assign(ids.begin() + begin, ids.begin() + end);
            begin = end;
            hits.clear();
            const auto read = scan.scan(block, [&](RowSlot id, const FieldRef* fields, int n) {
                if (request.cancel_requested && request.cancel_requested()) {
                    page.status = QueryStatus::Cancelled;
                    page.error = "query cancelled";
                    return false;
                }
                if (matches(id, fields, n)) hits.push_back(id);
                return page.status == QueryStatus::Ok;
            });
            if (page.status != QueryStatus::Ok) {
                page.matched_fids.clear();
                return page;
            }
            if (read != block.size()) return std::nullopt;
            visited += read;
            std::sort(hits.begin(), hits.end());
            for (auto id : hits) {
                if (skip) { --skip; continue; }
                page.matched_fids.push_back(id);
                if (page.matched_fids.size() == request.limit ||
                    (request.max_result_features && page.matched_fids.size() > request.max_result_features))
                    break;
            }
            if (page.matched_fids.size() == request.limit ||
                (request.max_result_features && page.matched_fids.size() > request.max_result_features))
                break;
        }
    } else {
        visited = scan_result_rows_bounded(*parser_, request, page, matches);
    }
    spatial.candidate_count = visited;
    spatial.total_ms = elapsed_ms(start);
    if (joint) {
        page.combined_metrics.spatial_candidate_count = visited;
        page.combined_metrics.total_ms = spatial.total_ms;
    }
    return page;
}

QueryResult QueryEngine::query_spatial_where(const QueryRequest& request) {
    QueryResult result;
    const auto total_start = CombinedClock::now();
    result.execution_path = kPathSpatialWhereInvalid;

    if (!parser_) {
        result.fallback_reason = "table not open";
        result.combined_metrics.total_ms = elapsed_ms(total_start);
        return result;
    }
    if (!std::isfinite(request.xmin) || !std::isfinite(request.ymin) ||
        !std::isfinite(request.xmax) || !std::isfinite(request.ymax) ||
        request.xmin > request.xmax || request.ymin > request.ymax) {
        result.fallback_reason = "invalid query bbox";
        result.combined_metrics.total_ms = elapsed_ms(total_start);
        return result;
    }

    const CompiledWhere expression = prepare_where(
        request.where_clause, &result.query_preparation_cache_hit);
    if (!expression.valid()) {
        result.fallback_reason = expression.error();
        result.combined_metrics.total_ms = elapsed_ms(total_start);
        return result;
    }

    auto& stats = result.combined_metrics.attribute_estimate;
    bool sample_window = detail::window_may_benefit_from_sampling(geometry_field(), request);
    if (sample_window && request.use_window_feedback) {
        for (const auto& prior : window_counts_) {
            if (prior.matches(request)) {
                sample_window = prior.rows != 0;
                break;
            }
        }
    }
    if (sample_window && request.sample_attribute_density && !request.cancel_requested)
        stats = estimate_attribute(expression);
    // Pair spatial and attribute outcomes from the SAME active slots. A
    // spatially clustered value can be locally dense even when rare globally.
    if (sample_window && request.sample_joint_density && !request.cancel_requested && geometry_field() &&
        request.where_clause.size() <= 4096) {
        const auto start = CombinedClock::now();
        const auto rows = parser_->active_feature_count();
        const auto slots = detail::sample_active_slots(*parser_, rows);
        const auto& fields = parser_->fields();
        size_t geom = 0;
        while (geom < fields.size() && fields[geom].type != FieldType::Geometry) ++geom;
        if (!slots.empty() && geom < fields.size()) {
            QueryResult sample;
            auto measured = scan_joint_candidates(*parser_, request, expression,
                geometry_field(), geom, slots, std::move(sample), 0, start);
            if (measured && measured->status == QueryStatus::Ok && source_current()) {
                stats.joint_samples = slots.size();
                stats.window_samples = measured->combined_metrics.spatial_match_count;
                stats.joint_hits = measured->matched_fids.size();
                stats.joint_rows = double(stats.joint_hits) * rows / slots.size();
                stats.joint_ms = elapsed_ms(start);
            }
        }
    }
    const auto predicate = expression.indexable_predicate();
    const auto estimate = sample_window ? estimate_points(request) : SpatialEstimate{};
    std::optional<SpatialCandidatePlan> spatial_plan;

    const bool automatic = request.atx_policy == AtxPolicy::AutoOrder;
    const bool prefer_attribute = request.atx_policy == AtxPolicy::AttributeFirst;
    const auto policy = automatic || prefer_attribute ? AtxPolicy::Legacy : request.atx_policy;
    bool early_read_failed = false;
    // Selective SPX candidates can be spatially checked and WHERE-rechecked
    // from one parsed row. This removes the old geometry pass followed by a
    // second nullable/layout/field pass. All output remains local until the
    // complete candidate scan succeeds; any failure falls through unchanged.
    // Preserve fusion for adaptive queries. Forced policies exercise stage two.
    if (predicate.has_value() && (policy == AtxPolicy::Legacy || policy == AtxPolicy::Adaptive)) {
        const FieldDescriptor* geom_field = geometry_field();
        const size_t feature_count = parser_->active_feature_count();
        const RowSlot fid_slot_count = parser_->feature_count();
        size_t geometry_field_index = parser_->fields().size();
        for (size_t index = 0; index < parser_->fields().size(); ++index) {
            if (parser_->fields()[index].type == FieldType::Geometry) {
                geometry_field_index = index;
                break;
            }
        }

        const double estimated_coverage = geom_field == nullptr
            ? 1.0
            : query_coverage_ratio(
                  *geom_field,
                  request.xmin, request.ymin,
                  request.xmax, request.ymax);
        enum class CandidateSource { Spx, Blocks, Mask };
        const auto scan_fused = [&](const auto& slots,
                                    SpatialQueryMetrics metrics, CandidateSource source,
                                    double metadata_ms = 0.0) {
            const bool spx = source == CandidateSource::Spx;
            QueryResult fused;
            if (spx) fused.execution_path = kPathSpatialWhereSpatialCandidates;
            else if (source == CandidateSource::Mask) fused.execution_path = "spatial-where:source-mask";
            else fused.execution_path = "spatial-where:scan-blocks";
            auto& m = fused.combined_metrics;
            m.order_plan = result.combined_metrics.order_plan;
            m.attribute_estimate = stats;
            m.used_spatial_index = spx;
            m.attribute_index_bypassed = true;
            m.fused_spatial_attribute_scan = true;
            m.atx_trace.decision = AtxDecision::Fused;
            m.atx_trace.input_rows = slots.size();
            m.spatial_candidate_count = m.fused_candidate_count = slots.size();
            m.attribute_metadata_ms = m.attribute_ms = metadata_ms;
            metrics.feature_count = feature_count;
            metrics.candidate_count = slots.size();
            metrics.candidate_ratio = static_cast<double>(slots.size()) / feature_count;
            metrics.estimated_coverage = estimated_coverage;
            metrics.point_estimate = estimate;
            metrics.spx_bypassed = !spx;
            fused.spatial_metrics = metrics;
            return scan_joint_candidates(*parser_, request, expression, geom_field,
                geometry_field_index, slots, std::move(fused),
                metrics.candidate_lookup_ms, total_start);
        };
        const GdbBbox window{request.xmin, request.ymin, request.xmax, request.ymax};
        const bool certified = !scan_masks_.empty() && scan_masks_.size() == scan_blocks_.size();
        const bool matching_mask = certified && scan_clause_ == request.where_clause;
        const auto try_mask = [&](CombinedClock::time_point lookup, bool filter_blocks)
                -> std::optional<QueryResult> {
            if (!matching_mask) return std::nullopt;
            const size_t limit = std::min(2 * kAtxBypassMaxCandidates, feature_count / 50);
            BlockRuns runs;
            runs.certified_blocks = &scan_blocks_;
            const bool points = static_cast<GdbGeomType>(
                parser_->header().geom_type_full & 0xffU) == GdbGeomType::Point;
            size_t boundary_rows = 0, masked_rows = 0;
            const size_t boundary_limit = std::min(4 * kAtxBypassMaxCandidates, feature_count / 4);
            const auto append_mask = [&](size_t i) {
                const auto& block = scan_blocks_[i];
                // A previous, larger window may have accepted this geometry
                // from its bbox alone. WHERE must not hide an exact decode
                // failure in a partially covered line or polygon block.
                if (!points && !bbox_contained_by_query(block, request.xmin, request.ymin,
                                                        request.xmax, request.ymax)) {
                    if (bbox_disjoint(block, request.xmin, request.ymin,
                                      request.xmax, request.ymax)) return true;
                    const size_t begin = i * kRowsPerBlock;
                    const size_t end = std::min(begin + kRowsPerBlock, feature_count);
                    boundary_rows += end - begin;
                    if (boundary_rows > boundary_limit) return false;
                    runs.append(begin, end);
                    return true;
                }
                uint64_t bits = scan_masks_[i];
                for (size_t j = 0; bits; ++j, bits >>= 1) {
                    if (!(bits & 1U)) continue;
                    if (masked_rows == limit) return false;
                    ++masked_rows;
                    const auto fid = i * kRowsPerBlock + j;
                    runs.append(fid, fid + 1);
                }
                return true;
            };
            if (filter_blocks) {
                if (!detail::visit_blocks(scan_blocks_, window, append_mask)) return std::nullopt;
            } else {
                for (size_t i = 0; i < scan_masks_.size(); ++i)
                    if (!append_mask(i)) return std::nullopt;
            }
            SpatialQueryMetrics metrics;
            metrics.candidate_lookup_ms = elapsed_ms(lookup);
            return scan_fused(runs, metrics, CandidateSource::Mask);
        };
        double planned = estimate.planning_ratio(estimated_coverage);
        if (automatic && request.use_window_feedback && feature_count) {
            for (const auto& window : window_counts_) {
                if (!window.matches(request) || window.rows > feature_count) continue;
                stats.observed_spatial_rows = window.rows;
                planned = static_cast<double>(window.rows) / feature_count;
                break;
            }
        }
        const double weight = request.calibrate_order && scattered_.samples >= 2 &&
            contiguous_.samples >= 2 ? scattered_.ms_per_row / contiguous_.ms_per_row : 3.0;
        const auto try_attribute_first = [&](const AttributeCandidatePlan& atx,
                                             const CandidateOrderPlan& order) {
            QueryResult early;
            early.execution_path = "spatial-where:atx-first";
            auto& m = early.combined_metrics;
            m.order_plan = order;
            m.attribute_estimate = stats;
            record_attribute_index_metrics(atx, m);
            m.used_attribute_index = true;
            m.attribute_ms = atx.metadata_ms + atx.index_metrics.total_ms;
            m.attribute_candidate_count = atx.fids.size();
            m.atx_trace.decision = AtxDecision::AttributeFirst;
            m.atx_trace.input_rows = feature_count;
            m.fused_spatial_attribute_scan = true;
            m.spatial_candidate_count = m.fused_candidate_count = atx.fids.size();
            early.spatial_metrics.feature_count = feature_count;
            early.spatial_metrics.candidate_count = atx.fids.size();
            early.spatial_metrics.candidate_ratio = static_cast<double>(atx.fids.size()) / feature_count;
            early.spatial_metrics.estimated_coverage = estimated_coverage;
            early.spatial_metrics.point_estimate = estimate;
            early.spatial_metrics.spx_bypassed = true;
            early.query_preparation_cache_hit = result.query_preparation_cache_hit;
            return scan_joint_candidates(*parser_, request, expression, geom_field,
                geometry_field_index, atx.fids, std::move(early), 0.0, total_start);
        };
        if (automatic && geom_field && geometry_field_index < parser_->fields().size() &&
            feature_count == fid_slot_count && feature_count >= 65536 &&
            feature_count <= kMaxBlockBytes / sizeof(GdbBbox) * kRowsPerBlock &&
            predicate->field_type == FieldType::Int32 && parser_->fields().size() <= 8 &&
            request.where_clause.size() <= 4096 && spatial_proof_.expired()) {
            const auto shared_spx_ready = [&] {
                const auto cache = catalog_.spatial_source_cache();
                if (!cache || !source_tablx_identity_ || !cache->entries()) return false;
                const auto* spx = catalog_.find_spx(resolved_.id);
                TablxCacheKey stamp;
                if (!spx || !TablxCache::make_key(catalog_.path() + "/" + spx->filename, stamp))
                    return false;
                const auto key = detail::make_table_spatial_source_key(*parser_, *source_tablx_identity_, stamp);
                return key && cache->contains(*key);
            };
            if (scan_blocks_.empty() && atx_cardinalities_.empty() &&
                !request.cancel_requested && !request.max_result_features &&
                (planned >= 0.90 || (planned <= kFusedCoverageThreshold && !shared_spx_ready()))) {
                auto atx = resolve_attribute_index(catalog_, resolved_.id, parser_->fields(), *predicate);
                // A new Unified cursor has no engine-local cardinalities. On
                // repeated integer queries, price the validated candidates
                // before deciding whether another full fused pass is worthwhile.
                if (atx.available && result.query_preparation_cache_hit &&
                    !request.limit && !request.offset && predicate->op != AttrOp::Ne &&
                    predicate->numeric_is_integer && !predicate->numeric_integer_overflow &&
                    predicate->integer_value >= std::numeric_limits<int32_t>::min() &&
                    predicate->integer_value <= std::numeric_limits<int32_t>::max() &&
                    fid_slot_count <= detail::AttributeValueCache::kMaxBytes / sizeof(RowSlot) &&
                    (predicate->op == AttrOp::Eq || range_probe_worthwhile(*parser_, expression)) &&
                    query_attribute_candidates(atx, fid_slot_count, *predicate,
                        make_value_context(predicate->field_index, false, true))) {
                    const auto choice = detail::plan_candidate_order(request.atx_policy,
                        feature_count, planned, estimate.samples != 0, atx.fids.size(), stats, weight,
                        detail::SpatialAccess::FusedScan);
                    if (choice.attribute_first()) {
                        if (auto done = try_attribute_first(atx, choice)) return std::move(*done);
                    }
                }
                if (atx.available) {
                    if (auto cold = cold_joint_scan(request, expression, *geom_field,
                            geometry_field_index, feature_count, estimated_coverage, estimate)) {
                        cold->query_preparation_cache_hit = result.query_preparation_cache_hit;
                        cold->combined_metrics.attribute_estimate = stats;
                        cold->combined_metrics.total_ms = elapsed_ms(total_start);
                        return std::move(*cold);
                    }
                }
            } else if (planned >= 0.90) {
                if (auto done = try_mask(CombinedClock::now(), false))
                    return std::move(*done);
            }
        }
        // Global ATX cardinality is comparable across windows on this open table.
        // Re-read the index even for a prior zero: history never supplies FIDs.
        std::optional<size_t> prior;
        if (automatic) {
            for (const auto& item : atx_cardinalities_) {
                if (item.clause != request.where_clause) continue;
                prior = item.candidates;
                break;
            }
        }
        auto& order = result.combined_metrics.order_plan;
        order = detail::plan_candidate_order(request.atx_policy, feature_count,
                                             planned, estimate.samples != 0, prior, stats, weight);
        // The metadata lookup is worthwhile only if the cold cost changes
        // the decision. Missing ATX must leave the normal SPX path intact.
        // Table geometry code 4 is polygon; blob shape codes differ.
        constexpr uint32_t polygon_table = 4U;
        if (automatic && order.reason == OrderReason::SpatialCheaper &&
            !stats.observed_spatial_rows && scan_blocks_.empty() && spatial_proof_.expired() &&
            (parser_->header().geom_type_full & 0xffU) == polygon_table) {
            const auto cold = detail::plan_candidate_order(request.atx_policy, feature_count,
                planned, estimate.samples != 0, prior, stats, weight, detail::SpatialAccess::ColdPolygon);
            if (cold.attribute_first() &&
                resolve_attribute_index(catalog_, resolved_.id, parser_->fields(), *predicate).available)
                order = cold;
        }
        if (order.attribute_first() && geom_field && feature_count && fid_slot_count &&
            geometry_field_index < parser_->fields().size()) {
            auto atx = resolve_attribute_index(catalog_, resolved_.id, parser_->fields(), *predicate);
            if (atx.available && query_attribute_candidates(
                    atx, fid_slot_count, *predicate,
                    make_value_context(predicate->field_index, predicate->temporal_milliseconds.has_value()))) {
                if (auto completed = try_attribute_first(atx, order))
                    return std::move(*completed);
            }
            // An unavailable or incomplete early probe must not narrow the fallback.
            early_read_failed = true;
            append_reason(result.fallback_reason, atx.reason.empty()
                ? "ATX-first candidate read incomplete; spatial plan retried"
                : atx.reason);
        }
        const bool fused_shape_supported =
            !early_read_failed && geom_field != nullptr && feature_count != 0 &&
            fid_slot_count != 0 &&
            geometry_field_index < parser_->fields().size() &&
            planned <= kFusedCoverageThreshold &&
            resolved_.has_spatial_index != false;

        if (fused_shape_supported) {
            AttributeCandidatePlan attribute = resolve_attribute_index(
                catalog_, resolved_.id, parser_->fields(), *predicate);
            if (attribute.available) {
                const auto candidate_start = CombinedClock::now();
                // Disjoint block unions imply that every individual row would
                // fail the same bbox test. For poor locality, try the exact
                // predicate mask before paying for a cold SPX proof.
                if (automatic && !scan_blocks_.empty() && spatial_proof_.expired()) {
                    const size_t limit = feature_count / kAtxBypassRatioDenominator;
                    BlockRuns runs;
                    if (certified) runs.certified_blocks = &scan_blocks_;
                    size_t covered = 0;
                    size_t budget = kBlockBatchRows;
                    const bool complete = detail::visit_blocks(scan_blocks_, window, [&](size_t i) {
                        const size_t begin = i * kRowsPerBlock;
                        const size_t end = std::min(begin + kRowsPerBlock, feature_count);
                        // Keep the original spatial density limit independent of WHERE.
                        covered += end - begin;
                        if (covered > limit) return false;
                        if (matching_mask && detail::append_sparse_block(
                                scan_blocks_[i], window, scan_masks_[i], begin, end, budget,
                                [&](size_t a, size_t b) { runs.append(a, b); })) return true;
                        runs.append(begin, end);
                        return true;
                    });
                    if (complete) {
                        SpatialQueryMetrics metrics;
                        metrics.candidate_lookup_ms = elapsed_ms(candidate_start);
                        if (auto completed = scan_fused(runs, metrics, CandidateSource::Blocks,
                                                       attribute.metadata_ms))
                            return std::move(*completed);
                    } else {
                        // Start again at block zero: the run list stopped at
                        // the density limit and cannot prove complete coverage.
                        if (auto completed = try_mask(candidate_start, true))
                            return std::move(*completed);
                    }
                }
                auto& prepared = spatial_plan.emplace();
                prepared.succeeded = spatial_candidates(
                    {request.xmin, request.ymin, request.xmax, request.ymax},
                    prepared.fids, prepared.reason, prepared.metrics);
                prepared.metrics.candidate_lookup_ms = elapsed_ms(candidate_start);
                if (prepared.succeeded) {
                    const auto& candidates = prepared.fids;

                    if (!candidates.empty() &&
                        (detail::small_spatial_set(candidates.size(), feature_count) ||
                         (feature_count >= kAtxBypassRatioDenominator &&
                          candidates.size() <= kFusedSmallCandidateLimit))) {
                        if (auto completed = scan_fused(candidates, prepared.metrics,
                                CandidateSource::Spx, attribute.metadata_ms))
                            return std::move(*completed);
                    }
                }
            }
        }
    }

    const auto spatial_start = CombinedClock::now();
    QueryResult spatial = query_bbox_prepared(
        request.xmin, request.ymin, request.xmax, request.ymax,
        spatial_plan ? &*spatial_plan : nullptr, estimate, automatic);
    result.combined_metrics.spatial_ms = elapsed_ms(spatial_start) +
        (spatial_plan ? spatial_plan->metrics.candidate_lookup_ms : 0.0);
    result.spatial_metrics = spatial.spatial_metrics;
    result.combined_metrics.spatial_candidate_count =
        spatial.spatial_metrics.candidate_count;
    result.combined_metrics.spatial_match_count = spatial.matched_fids.size();
    result.combined_metrics.used_spatial_index =
        used_spx_path(spatial.execution_path);
    append_reason(result.fallback_reason, spatial.fallback_reason);

    if (spatial.status != QueryStatus::Ok) {
        result.status = spatial.status;
        result.error = spatial.error;
        result.execution_path = kPathSpatialWhereSequential;
        result.combined_metrics.total_ms = elapsed_ms(total_start);
        return result;
    }
    if (spatial.execution_path == "bbox:model:invalid") {
        result.fallback_reason = "invalid query bbox";
        result.combined_metrics.total_ms = elapsed_ms(total_start);
        return result;
    }
    if (spatial.execution_path == "bbox:model:unavailable") {
        result.fallback_reason = spatial.fallback_reason;
        result.combined_metrics.total_ms = elapsed_ms(total_start);
        return result;
    }

    std::vector<RowSlot> evaluation_candidates =
        std::move(spatial.matched_fids);
    if (!std::is_sorted(evaluation_candidates.begin(), evaluation_candidates.end()))
        std::sort(evaluation_candidates.begin(), evaluation_candidates.end());
    evaluation_candidates.erase(
        std::unique(evaluation_candidates.begin(), evaluation_candidates.end()),
        evaluation_candidates.end());

    bool attribute_index_used = false;
    CombinedClock::time_point stage_start;
    auto& trace = result.combined_metrics.atx_trace;
    const auto finish_stage = [&]() {
        if (request.atx_policy == AtxPolicy::Adaptive &&
            trace.input_rows && trace.decision != AtxDecision::Unavailable)
            trace.observed_stage_us = elapsed_ms(stage_start) * 1000.0;
    };
    if (!evaluation_candidates.empty() && predicate.has_value()) {
        AttributeCandidatePlan attribute = resolve_attribute_index(
            catalog_, resolved_.id, parser_->fields(), *predicate);
        result.combined_metrics.attribute_metadata_ms =
            attribute.metadata_ms;
        result.combined_metrics.attribute_ms += attribute.metadata_ms;

        const detail::RecheckContext input{
            evaluation_candidates.size(), parser_->active_feature_count(), attribute.available,
            result.combined_metrics.order_plan, early_read_failed,
            automatic && !scan_masks_.empty() && result.combined_metrics.used_spatial_index,
            automatic && stats.window_samples >= 64 && stats.joint_hits * 2 >= stats.window_samples};
        const auto recheck = detail::plan_recheck(policy, request.atx_estimate, input,
            [&](bool small_set) { return adaptive_atx(request, input.rows, small_set); });
        trace = recheck.trace;
        if (policy == AtxPolicy::Adaptive && attribute.available) stage_start = CombinedClock::now();
        if (!attribute.available) {
            if (!early_read_failed) append_reason(result.fallback_reason, attribute.reason);
        } else if (!recheck.probe) {
            result.combined_metrics.attribute_index_bypassed = true;
        } else {
            (void)query_attribute_candidates(
                attribute, parser_->feature_count(), *predicate,
                make_value_context(predicate->field_index, predicate->temporal_milliseconds.has_value()));
            record_attribute_index_metrics(
                attribute, result.combined_metrics);
            result.combined_metrics.attribute_ms +=
                attribute.index_metrics.total_ms;
            if (attribute.used) {
                attribute_index_used = true;
                result.combined_metrics.used_attribute_index = true;
                result.combined_metrics.attribute_candidate_count =
                    attribute.fids.size();
                const auto intersection_start = CombinedClock::now();
                // ATX readers publish sorted unique FIDs. Spatial hits were
                // normalized above. Both buffers are private to this query.
                result.combined_metrics.intersection_method =
                    detail::intersect_unique_fids(evaluation_candidates, attribute.fids);
                result.combined_metrics.intersection_ms =
                    elapsed_ms(intersection_start);
            } else {
                append_reason(result.fallback_reason, attribute.reason);
            }
        }
    }

    if (attribute_index_used &&
        result.combined_metrics.used_spatial_index) {
        result.execution_path = kPathSpatialWhereSpxAtx;
    } else if (result.combined_metrics.used_spatial_index) {
        result.execution_path = kPathSpatialWhereSpatialCandidates;
    } else {
        result.execution_path = kPathSpatialWhereSequential;
    }

    if (evaluation_candidates.empty()) {
        finish_stage();
        result.combined_metrics.final_match_count = 0;
        result.combined_metrics.total_ms = elapsed_ms(total_start);
        return result;
    }

    const auto attribute_eval_start = CombinedClock::now();
    // A joint estimate is a capacity hint, never a result limit.
    size_t reserve = evaluation_candidates.size();
    if (stats.window_samples >= 64) {
        const auto ratio = double(stats.joint_hits + 1) / (stats.window_samples + 1);
        if (ratio < 1.0) reserve = static_cast<size_t>(reserve * ratio);
    }
    result.matched_fids.reserve(reserve);
    const uint64_t scanned = parser_->scan_projected_candidates(
        evaluation_candidates, expression.referenced_field_indexes(),
        [&](RowSlot fid, const FieldRef* fields, int field_count) {
            ++result.combined_metrics.attribute_tested;
            if (evaluate_where(expression, fields, field_count))
                result.matched_fids.push_back(fid);
            return true;
        });

    if (scanned != evaluation_candidates.size()) {
        result.matched_fids.clear();
        result.combined_metrics.attribute_tested = 0;
        append_reason(result.fallback_reason,
                      "candidate field scan unavailable; canonical row reads used");
        for (RowSlot fid : evaluation_candidates) {
            FeatureRecord record;
            if (!parser_->read_record_by_fid(fid, record)) {
                result.status = QueryStatus::Unsupported;
                result.error = "attribute candidate could not be read completely";
                result.matched_fids.clear();
                result.combined_metrics.total_ms = elapsed_ms(total_start);
                return result;
            }
            ++result.combined_metrics.attribute_tested;
            if (evaluate_where(expression, record))
                result.matched_fids.push_back(fid);
        }
    }

    std::sort(result.matched_fids.begin(), result.matched_fids.end());
    result.matched_fids.erase(
        std::unique(result.matched_fids.begin(), result.matched_fids.end()),
        result.matched_fids.end());
    result.combined_metrics.attribute_recheck_ms =
        elapsed_ms(attribute_eval_start);
    result.combined_metrics.attribute_ms +=
        result.combined_metrics.attribute_recheck_ms;
    finish_stage();
    result.combined_metrics.final_match_count = result.matched_fids.size();
    result.combined_metrics.total_ms = elapsed_ms(total_start);
    return result;
}

} // namespace explorgdb

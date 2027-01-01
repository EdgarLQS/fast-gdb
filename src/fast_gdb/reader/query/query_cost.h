#pragma once

#include "explorgdb_constants.h"
#include "query_engine.h"
#include <algorithm>
#include <cmath>
#include <optional>

namespace explorgdb::detail {

// Extents are estimates. A disjoint extent may suppress speculative I/O,
// never execution: an edited table can have stale extent metadata.
inline bool window_may_benefit_from_sampling(const FieldDescriptor* f,
                                             const QueryRequest& r) {
    if (!f || !std::isfinite(f->xmin) || !std::isfinite(f->ymin) ||
        !std::isfinite(f->xmax) || !std::isfinite(f->ymax) ||
        f->xmin > f->xmax || f->ymin > f->ymax) return true;
    return r.xmax >= f->xmin && r.xmin <= f->xmax &&
           r.ymax >= f->ymin && r.ymin <= f->ymax;
}

enum class SpatialAccess { Candidates, ColdPolygon, FusedScan };

// No I/O or row filtering here. Compare equivalent row work for the first
// access path, then microseconds for a possible probe after spatial filtering.
inline CandidateOrderPlan plan_candidate_order(AtxPolicy policy, size_t active,
        double spatial_ratio, bool sampled, std::optional<size_t> prior,
        const AttributeEstimate& stats = {}, double read_weight = 3.0,
        SpatialAccess access = SpatialAccess::Candidates) {
    CandidateOrderPlan plan;
    if (policy == AtxPolicy::AttributeFirst) {
        plan.reason = OrderReason::Forced;
        return plan;
    }
    if (policy != AtxPolicy::AutoOrder) return plan;
    if (!active || !std::isfinite(spatial_ratio) || spatial_ratio < 0 ||
        spatial_ratio > 1 || (prior && *prior > active)) {
        plan.reason = OrderReason::InvalidEstimate;
        return plan;
    }
    plan.spatial_rows = spatial_ratio * active;
    if (!prior && stats.samples && stats.samples <= active &&
        std::isfinite(stats.estimated_rows) && stats.estimated_rows >= 0 &&
        stats.estimated_rows <= active) {
        // A sample miss cannot establish an empty set. Allow three unseen
        // hits when pricing a partial sample. Never use estimates as FIDs.
        const double margin = stats.samples == active ? 0 : 3.0 * active / stats.samples;
        const double upper = std::ceil(stats.estimated_rows + margin);
        prior = upper >= static_cast<double>(active) ? active : static_cast<size_t>(upper);
        plan.from_sample = true;
    }
    if (!prior) {
        plan.reason = OrderReason::NoHistory;
        return plan;
    }
    const double fraction = static_cast<double>(*prior) / active;
    const bool wide_points = sampled && spatial_ratio >= 0.90 && fraction <= 0.01;
    plan.candidate_cap = kAtxBypassMaxCandidates * (wide_points ? 2 : 1);
    plan.attribute_rows = *prior;
    // Keep the historical penalty until both access patterns are measured.
    const double scattered_read_weight = plan.read_weight =
        std::isfinite(read_weight) && read_weight > 0
            ? std::clamp(read_weight, 1.0, 16.0) : 3.0;
    plan.attribute_work_rows = scattered_read_weight * *prior;
    if (*prior > plan.candidate_cap) plan.reason = OrderReason::CandidateCap;
    // A cold fused pass visits every row even for a small window. Price
    // validated candidates against that work, not the estimated output.
    else if (access == SpatialAccess::FusedScan) {
        if (*prior > active / kAtxBypassRatioDenominator)
            plan.reason = OrderReason::AttributeDensity;
        else plan.reason = plan.attribute_work_rows < active
            ? OrderReason::AttributeCheaper : OrderReason::SpatialCheaper;
    } else if (fraction > 0.02) plan.reason = OrderReason::AttributeDensity;
    // Before a spatial proof exists even a tiny polygon window may pay
    // for a full source pass. Allow a conservative 1/64 scan-equivalent
    // budget only for sparse candidates. Never inflate estimated row counts.
    else if (fraction * scattered_read_weight < spatial_ratio ||
             (access == SpatialAccess::ColdPolygon && spatial_ratio > 0 && fraction <= 0.01 &&
              fraction * scattered_read_weight < 1.0 / 64.0))
        plan.reason = OrderReason::AttributeCheaper;
    else plan.reason = OrderReason::SpatialCheaper;
    return plan;
}

inline bool small_spatial_set(size_t rows, size_t active) {
    return rows && rows <= kAtxBypassMaxCandidates &&
           rows <= active / kAtxBypassRatioDenominator;
}

inline bool valid_cost(double value) {
    return std::isfinite(value) && value >= 0;
}

inline AtxDecision compare_recheck_costs(AtxTrace& trace, double direct, double indexed) {
    if (!valid_cost(direct) || !valid_cost(indexed)) return AtxDecision::InvalidEstimate;
    trace.direct_us = direct;
    trace.indexed_us = indexed;
    return direct <= indexed ? AtxDecision::CostSkip : AtxDecision::CostProbe;
}

struct RecheckContext {
    size_t rows;
    size_t active;
    bool available;
    const CandidateOrderPlan& order;
    bool early_read_failed;
    bool after_block_fallback;
    bool locally_dense = false;
};

struct RecheckPlan {
    AtxTrace trace;
    bool probe = false;
};

// Only invoke the history lookup for a viable adaptive plan.
template<class Adaptive>
inline RecheckPlan plan_recheck(AtxPolicy policy, const AtxEstimate& estimate,
                                const RecheckContext& input, Adaptive adaptive) {
    RecheckPlan plan;
    auto& t = plan.trace;
    t.input_rows = input.rows;
    const bool small_set = small_spatial_set(input.rows, input.active);
    if (!input.available) {
        t.decision = AtxDecision::Unavailable;
    } else if (input.locally_dense) {
        t.decision = AtxDecision::DenseSkip;
    } else if (!input.order.from_sample && input.order.attribute_work_rows >= 0 && input.active &&
               static_cast<double>(input.order.attribute_rows) / input.active >= 0.5) {
        t.decision = AtxDecision::DenseSkip;
    } else if (input.after_block_fallback && input.rows <= 2 * kAtxBypassMaxCandidates &&
               input.rows <= input.active / kAtxBypassRatioDenominator) {
        t.decision = AtxDecision::CostSkip;
    } else if (input.early_read_failed || policy == AtxPolicy::RecheckOnly) {
        t.decision = AtxDecision::RequestedSkip;
    } else if (policy == AtxPolicy::PreferIndex) {
        t.decision = AtxDecision::RequestedProbe;
    } else if (policy == AtxPolicy::Adaptive) {
        t = adaptive(small_set);
    } else if (policy == AtxPolicy::Cost) {
        t.decision = AtxDecision::InvalidEstimate;
        if (valid_cost(estimate.index_and_merge_us) && valid_cost(estimate.recheck_per_row_us) &&
            valid_cost(estimate.expected_survivors) && estimate.expected_survivors <= input.rows) {
            t.decision = compare_recheck_costs(t, input.rows * estimate.recheck_per_row_us,
                estimate.index_and_merge_us + estimate.expected_survivors * estimate.recheck_per_row_us);
        }
    } else {
        t.decision = small_set ? AtxDecision::LegacySkip : AtxDecision::LegacyProbe;
    }
    plan.probe = t.decision == AtxDecision::LegacyProbe ||
                 t.decision == AtxDecision::RequestedProbe ||
                 t.decision == AtxDecision::CostProbe ||
                 (t.decision == AtxDecision::InvalidEstimate && !small_set);
    return plan;
}

} // namespace explorgdb::detail

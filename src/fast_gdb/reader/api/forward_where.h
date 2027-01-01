#pragma once

#include "projected_scan.h"
#include "integer_block.h"
#include "query_engine.h"
#include "query_where_internal.h"

#include <algorithm>
#include <exception>
#include <functional>
#include <memory>
#include <numeric>
#include <string>
#include <optional>
#include <utility>
#include <vector>

namespace explorgdb::detail {

// First live position whose zero-based slot is at least key.
inline size_t live_lower_bound(const GdbTableParser& table, RowSlot key) {
    size_t lo = 0, hi = table.active_feature_count();
    if (table.active_feature_fids_are_dense()) return key < hi ? static_cast<size_t>(key) : hi;
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / 2;
        if (table.active_feature_fid_at(mid) < key) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}


// Own predicate state, never a row view. FieldRef storage expires at callback exit.
class ForwardWhere {
public:
    ForwardWhere(CompiledWhere expression, GdbTableParser& table, size_t offset, size_t limit, size_t resume = 0)
        : expression_(std::move(expression)), integers_(IntegerBlock::prepare(expression_, table)),
          projection_(table, expression_.referenced_field_indexes()), skip_(offset), limit_(limit), active_(resume) {
        const auto p = expression_.integer_predicate();
        if (!p || p->literals.size() != 1 || p->op == AttrOp::Ne ||
            table.fields().at(p->field).type != FieldType::ObjectId) return;
        const auto n = p->literals.front();
        const auto first = live_lower_bound(table, n > 0 ? static_cast<RowSlot>(n - 1) : 0);
        const auto past = live_lower_bound(table, n > 0 ? static_cast<RowSlot>(n) : 0);
        direct_ = true;
        end_ = table.active_feature_count();
        switch (p->op) {
            case AttrOp::Eq: active_ = first; end_ = past; break;
            case AttrOp::Lt: end_ = first; break;
            case AttrOp::Le: end_ = past; break;
            case AttrOp::Ge: active_ = first; break;
            case AttrOp::Gt: active_ = past; break;
            default: break;
        }
        active_ = std::min(end_, std::max(active_, resume));
        active_ += std::min(skip_, end_ - active_);
    }

    void set_index(const std::string& path, int64_t value, size_t slots,
                   std::shared_ptr<const AttributeValueQueryContext> context) {
        probe_ = [path, value, slots, context = std::move(context)](
                std::vector<RowSlot>& rows, AttributeIndexQueryMetrics& metrics) {
            try {
                GdbAttributeIndexParser index(path, FieldType::Int32);
                index.set_value_context(context);
                return index.query_double_direct(static_cast<double>(value), AttrOp::Eq,
                                                 slots, rows, &metrics);
            } catch (const std::exception&) {
                return false;
            }
        };
    }

    void reuse_numeric_projection(const std::vector<size_t>& fields, const GdbTableParser& table) {
        if (direct_ || fields.size() != 1 || fields != expression_.referenced_field_indexes()) return;
        const auto type = table.fields()[fields.front()].type;
        if (type != FieldType::Float64 && type != FieldType::Float32 &&
            type != FieldType::Int32 && type != FieldType::Int16 && type != FieldType::Int64) return;
        column_ = fields.front();
        projection_.capture_layout();
    }

    bool materialize(RowSlot id, size_t width, FeatureRecord& record) const {
        if (!column_ || cache_.empty()) return false;
        const auto it = std::lower_bound(cache_.begin(), cache_.end(), id,
            [](const Cached& row, RowSlot key) { return row.fid < key; });
        if (it == cache_.end() || it->fid != id) return false;
        record.fid = id;
        record.blob_len = it->layout.length;
        record.nullable_flags.assign(it->layout.flags, it->layout.flags + it->layout.count);
        record.materialized_fields.assign(width, 0);
        record.materialized_fields[*column_] = 1;
        record.field_values.resize(width, nullptr);
        record.field_values[*column_] = it->value;
        return true;
    }

    const char* path() const noexcept { return direct_ ? "where:oid-range" : integers_ ? "where:forward-int32" : "where:forward"; }

    // Probe once, on first demand. Only publish fully validated candidates,
    // then re-evaluate the original predicate in logical row order.
    void start_index(QueryResult& result) {
        if (!probe_) return;
        auto lookup = std::exchange(probe_, nullptr);
        std::vector<RowSlot> rows;
        if (lookup(rows, result.attribute_index_metrics)) {
            indexed_.emplace(std::move(rows));
            result.execution_path = "where:forward-atx-int32";
        }
    }

    bool finished(size_t active_count) const noexcept {
        if (indexed_) active_count = indexed_->size();
        return (direct_ && active_ >= end_) || (limit_ && emitted_ == limit_) ||
               (position_ == selected_.size() && active_ >= active_count);
    }

    enum class Step { Match, End, Cancelled, ReadError };

    Step next(GdbTableParser& table, const std::function<bool()>& cancel, RowSlot& output) {
        if (limit_ && emitted_ == limit_) return Step::End;
        if (direct_) {
            if (active_ >= end_) return Step::End;
            output = table.active_feature_fid_at(active_++);
            ++emitted_;
            return Step::Match;
        }
        for (;;) {
            while (position_ < selected_.size()) {
                const auto fid = selected_[position_++];
                if (skip_) { --skip_; continue; }
                output = fid;
                ++emitted_;
                return Step::Match;
            }
            const size_t total = indexed_ ? indexed_->size() : table.active_feature_count();
            if (active_ >= total) return Step::End;
            if (cancel && cancel()) return Step::Cancelled;

            // Keep the first read small, then amortize the projection plan.
            const size_t target = active_ || skip_ ? block_rows : 32;
            const size_t count = std::min(target, total - active_);
            if (indexed_) {
                const auto first = indexed_->begin() + active_;
                candidates_.assign(first, first + count);
            } else {
                candidates_.resize(count);
                if (table.active_feature_fids_are_dense()) {
                    std::iota(candidates_.begin(), candidates_.end(), static_cast<RowSlot>(active_));
                } else {
                    for (size_t i = 0; i < count; ++i)
                        candidates_[i] = table.active_feature_fid_at(active_ + i);
                }
            }
            auto status = filter(cancel);
            if (status == Step::ReadError && count > 1) {
                // A speculative read beyond the requested page may fail.
                // Discard the entire block and retry only its first logical row.
                candidates_.resize(1);
                status = filter(cancel);
            }
            if (status != Step::Match) return status;
            active_ += candidates_.size();
            position_ = 0;
        }
    }

private:
    static constexpr size_t block_rows = IntegerBlock::capacity;

    Step filter(const std::function<bool()>& cancel) {
        pending_.clear();
        cache_.clear();
        if (integers_) integers_->reset();
        bool cancelled = false;
        const auto scanned = projection_.scan(candidates_,
            [&](RowSlot fid, const FieldRef* fields, int count) {
                if (cancel && cancel()) {
                    cancelled = true;
                    return false;
                }
                if (column_ && projection_.layout().length) {
                    const auto& field = fields[*column_];
                    FieldValue value = nullptr;
                    if (!field.is_null) {
                        switch (field.type) {
                            case FieldType::Int16: value = field.as_i16(); break;
                            case FieldType::Int32: value = field.as_i32(); break;
                            case FieldType::Int64: value = field.as_i64(); break;
                            case FieldType::Float32: value = static_cast<double>(field.as_f32()); break;
                            case FieldType::Float64: value = field.as_f64(); break;
                            default: return false;
                        }
                    }
                    cache_.push_back({fid, projection_.layout(), std::move(value)});
                }
                if (integers_) return integers_->append(fid, fields, count);
                if (evaluate_where(expression_, fields, count)) pending_.push_back(fid);
                return true;
            });
        if (cancelled) return Step::Cancelled;
        if (scanned != candidates_.size()) return Step::ReadError;
        if (integers_) integers_->select(pending_);
        // The projected reader may emit in physical offset order.
        if (!std::is_sorted(pending_.begin(), pending_.end()))
            std::sort(pending_.begin(), pending_.end());
        if (column_) {
            const auto less = [](const Cached& a, const Cached& b) { return a.fid < b.fid; };
            if (!std::is_sorted(cache_.begin(), cache_.end(), less))
                std::sort(cache_.begin(), cache_.end(), less);
        }
        // Publish only after the complete logical block has succeeded.
        selected_.swap(pending_);
        return Step::Match;
    }

    struct Cached { RowSlot fid; ProjectedScan::RowLayout layout; FieldValue value; };
    std::function<bool(std::vector<RowSlot>&, AttributeIndexQueryMetrics&)> probe_;
    std::optional<std::vector<RowSlot>> indexed_;
    std::optional<size_t> column_;
    std::vector<Cached> cache_;
    std::vector<RowSlot> candidates_, selected_, pending_;
    size_t position_ = 0;
    CompiledWhere expression_;
    std::unique_ptr<IntegerBlock> integers_;
    ProjectedScan projection_;
    size_t skip_, limit_;
    bool direct_ = false;
    size_t end_ = 0;
    size_t active_ = 0, emitted_ = 0;
};

} // namespace explorgdb::detail

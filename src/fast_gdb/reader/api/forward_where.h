#pragma once

#include "gdb_table.h"
#include "query_where_internal.h"

#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

namespace explorgdb::detail {

// Own predicate state, never a row view. FieldRef storage expires at callback exit.
class ForwardWhere {
public:
    ForwardWhere(CompiledWhere expression, size_t offset, size_t limit)
        : expression_(std::move(expression)), skip_(offset), limit_(limit) {}

    enum class Step { Match, End, Cancelled, ReadError };

    Step next(GdbTableParser& table, const std::function<bool()>& cancel, RowSlot& output) {
        if (limit_ && emitted_ == limit_) return Step::End;
        for (;;) {
            while (position_ < selected_.size()) {
                const auto fid = selected_[position_++];
                if (skip_) { --skip_; continue; }
                output = fid;
                ++emitted_;
                return Step::Match;
            }
            const size_t total = table.active_feature_count();
            if (active_ >= total) return Step::End;
            if (cancel && cancel()) return Step::Cancelled;

            // Keep the first read small, then amortize the projection plan.
            const size_t target = active_ || skip_ ? block_rows : 32;
            const size_t count = std::min(target, total - active_);
            candidates_.clear();
            for (size_t i = 0; i < count; ++i)
                candidates_.push_back(table.active_feature_fid_at(active_ + i));
            auto status = filter(table, cancel);
            if (status == Step::ReadError && count > 1) {
                // A speculative read beyond the requested page may fail.
                // Discard the entire block and retry only its first logical row.
                candidates_.resize(1);
                status = filter(table, cancel);
            }
            if (status != Step::Match) return status;
            active_ += candidates_.size();
            position_ = 0;
        }
    }

private:
    static constexpr size_t block_rows = 256;

    Step filter(GdbTableParser& table, const std::function<bool()>& cancel) {
        selected_.clear();
        bool cancelled = false;
        const auto scanned = table.scan_projected_candidates(
            candidates_, expression_.referenced_field_indexes(),
            [&](RowSlot fid, const FieldRef* fields, int count) {
                if (cancel && cancel()) {
                    cancelled = true;
                    return false;
                }
                if (evaluate_where(expression_, fields, count)) selected_.push_back(fid);
                return true;
            });
        if (cancelled) return Step::Cancelled;
        if (scanned != candidates_.size()) return Step::ReadError;
        // The projected reader may emit in physical offset order.
        if (!std::is_sorted(selected_.begin(), selected_.end()))
            std::sort(selected_.begin(), selected_.end());
        return Step::Match;
    }

    std::vector<RowSlot> candidates_, selected_;
    size_t position_ = 0;
    CompiledWhere expression_;
    size_t skip_, limit_;
    size_t active_ = 0, emitted_ = 0;
};

} // namespace explorgdb::detail

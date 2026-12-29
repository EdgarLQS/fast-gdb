#pragma once

#include "gdb_table.h"
#include "query_where_internal.h"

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
        while (active_ < table.active_feature_count()) {
            if (cancel && cancel()) return Step::Cancelled;
            const auto fid = table.active_feature_fid_at(active_++);
            bool match = false;
            const auto scanned = table.scan_projected_candidates(
                {fid}, expression_.referenced_field_indexes(),
                [&](RowSlot, const FieldRef* fields, int count) {
                    match = evaluate_where(expression_, fields, count);
                    return true;
                });
            if (scanned != 1) return Step::ReadError;
            if (!match) continue;
            if (skip_) { --skip_; continue; }
            output = fid;
            ++emitted_;
            return Step::Match;
        }
        return Step::End;
    }

private:
    CompiledWhere expression_;
    size_t skip_, limit_;
    size_t active_ = 0, emitted_ = 0;
};

} // namespace explorgdb::detail

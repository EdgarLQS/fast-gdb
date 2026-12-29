#pragma once

#include "explorgdb_types.h"

#include <algorithm>
#include <unordered_set>
#include <vector>

namespace explorgdb::detail {

// Preserve first-occurrence order unless the caller requested sorting.
// Return whether move_to can use binary search on the resulting list.
inline bool normalize_cursor_fids(std::vector<RowSlot>& ids, bool sort_requested) {
    const bool ordered = std::is_sorted(ids.begin(), ids.end());
    if (ordered || sort_requested) {
        if (!ordered) std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        return true;
    }
    std::unordered_set<RowSlot> seen;
    ids.erase(std::remove_if(ids.begin(), ids.end(),
        [&seen](RowSlot fid) { return !seen.insert(fid).second; }), ids.end());
    return false;
}

} // namespace explorgdb::detail

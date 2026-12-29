#pragma once

#include "gdb_table.h"

namespace explorgdb::detail {

struct CandidateRow {
    RowSlot fid = 0;
    uint64_t offset = 0;
};

struct ColumnStep {
    FieldType type;
    uint8_t width;
    int null_bit;
    bool selected;
    size_t index;
    unsigned count;
    uint8_t null_mask;
};

// Bound to one open table and projection. Field views are callback-only.
// Never shared across cursors, tables or engine generations.
class ProjectedScan {
public:
    ProjectedScan(GdbTableParser& table, const std::vector<size_t>& selected);
    uint64_t scan(const std::vector<RowSlot>& candidates,
                  const GdbTableParser::ScanCallback& callback);

private:
    GdbTableParser& table_;
    int nullable_count_;
    bool valid_ = false;
    std::vector<ColumnStep> steps_;
    std::vector<FieldRef> refs_, scratch_;
    std::vector<CandidateRow> physical_;
    std::vector<uint8_t> bytes_;
};

} // namespace explorgdb::detail

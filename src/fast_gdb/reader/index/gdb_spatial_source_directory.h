#ifndef EXPLORGDB_SPATIAL_SOURCE_DIRECTORY_H
#define EXPLORGDB_SPATIAL_SOURCE_DIRECTORY_H

#include "gdb_geometry.h"
#include "explorgdb_types.h"
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace explorgdb::detail {

// Bounds must come from canonical source geometry in one stable snapshot,
// never from the SPX key. nullopt means a proven NULL/Empty geometry.
struct SpatialSourceEntry {
    RowSlot fid = 0;
    std::optional<GdbBbox> bounds;
};

class SpatialSourceDirectoryBuilder;
class SpatialSourceDirectory {
public:
    struct Leaf {
        ObjectId page = 0;
        size_t entries = 0;
        GdbBbox bounds{};
    };
    const std::vector<Leaf>& leaves() const { return leaves_; }
    std::vector<size_t> select(const GdbBbox& query) const;
    size_t bytes() const;
    size_t entries() const;
private:
    friend class SpatialSourceDirectoryBuilder;
    std::vector<Leaf> leaves_;
    std::vector<double> prefix_max_x_;
};

// This component proves FID coverage only under the source-bounds contract
// above. The future integration must validate identities before/after building.
class SpatialSourceDirectoryBuilder {
public:
    enum class State { Building, Ready, Invalid, BudgetExceeded };
    static constexpr size_t kMaxSlots = 16U * 1024U * 1024U;
    static constexpr size_t kMaxBytes = 16U * 1024U * 1024U;
    SpatialSourceDirectoryBuilder(size_t slots, size_t active_rows,
                                  size_t pages, uint64_t index_entries);
    bool add_leaf(ObjectId page, const std::vector<SpatialSourceEntry>& entries);
    // Dense, one-entry-per-slot alternative. Ownership is transient and never
    // replaces the complete canonical source scan. Do not mix with add_leaf.
    static constexpr size_t kMaxDenseSlots = (8U * 1024U * 1024U) / sizeof(uint32_t);
    bool add_dense_leaf(ObjectId page, const std::vector<RowSlot>& fids);
    // Transient reverse map, released before publishing a directory.
    static constexpr size_t kMapBytes = 32U * 1024U * 1024U;
    bool can_map_dense() const;
    bool can_map_shared() const;
    bool add_shared_leaf(ObjectId page, const std::vector<RowSlot>& fids);
    // Exactly one callback per active source row, after all leaves.
    bool observe_source(RowSlot fid, const std::optional<GdbBbox>& bounds);
    std::shared_ptr<const SpatialSourceDirectory> finish();
    State state() const { return state_; }
    // First failing invariant, for diagnostics; empty for an unfailed builder.
    const std::string& failure_reason() const { return failure_reason_; }
private:
    bool fail(State state = State::Invalid, const char* reason = nullptr);
    State state_ = State::Building;
    std::string failure_reason_;
    size_t slots_, active_rows_, pages_, source_rows_ = 0;
    uint64_t expected_entries_, entries_ = 0;
    size_t unique_indexed_ = 0, indexed_active_ = 0;
    bool source_started_ = false;
    bool generic_started_ = false;
    struct Link { uint32_t leaf, previous; };
    // One-based positions, zero means absent. Shared rows use owner_ as
    // the head of a chain of links, one per distinct (FID, leaf).
    std::vector<uint32_t> owner_;
    std::vector<uint16_t> compact_owner_;
    std::vector<Link> links_;
    bool shared_ = false;
    void release_map();
    bool add_mapped_leaf(ObjectId page, const std::vector<RowSlot>& fids, bool shared);
    std::vector<uint64_t> indexed_, covered_, source_seen_, pages_seen_;
    std::shared_ptr<SpatialSourceDirectory> directory_;
};
} // namespace explorgdb::detail

#endif

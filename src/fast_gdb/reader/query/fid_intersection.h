#ifndef EXPLORGDB_FID_INTERSECTION_H
#define EXPLORGDB_FID_INTERSECTION_H

#include "explorgdb_types.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace explorgdb::detail {

// Both inputs are owned, ascending and unique. Consume the smaller buffer,
// writing only behind the read cursor. No third FID vector is allocated.
using FidList = std::vector<RowSlot>;

inline void merge_fids(FidList& shorter, const FidList& longer) {
    size_t write = 0, j = 0;
    for (const auto fid : shorter) {
        while (j < longer.size() && longer[j] < fid) ++j;
        if (j == longer.size()) break;
        if (longer[j] == fid) {
            shorter[write++] = fid;
            ++j;
        }
    }
    shorter.resize(write);
}

inline void gallop_fids(FidList& shorter, const FidList& longer) {
    size_t write = 0;
    auto pos = longer.begin();
    for (const auto fid : shorter) {
        // Exponential search stays local for nearby hits and skips long gaps.
        FidList::difference_type step = 1;
        while (step < longer.end() - pos && pos[step] < fid) {
            pos += step;
            step += std::min(step, longer.end() - pos);
        }
        const auto bound = pos + std::min(step, longer.end() - pos);
        pos = std::lower_bound(pos, bound, fid);
        if (pos == longer.end()) break;
        if (*pos == fid) {
            shorter[write++] = fid;
            ++pos;
        }
    }
    shorter.resize(write);
}

// Absolute FIDs may span the full uint64_t range. Only allocate a 4 KiB tile
// and skip unoccupied tiles without iterating over the gaps between them.
inline void bitmap_fids(FidList& shorter, const FidList& longer) {
    constexpr unsigned shift = 15;
    constexpr size_t words = (1U << shift) / 64;
    std::array<uint64_t, words> bits;
    size_t i = 0, j = 0, write = 0;
    while (i < shorter.size() && j < longer.size()) {
        const auto a = shorter[i] >> shift;
        const auto b = longer[j] >> shift;
        if (a < b) {
            do { ++i; } while (i < shorter.size() && shorter[i] >> shift == a);
            continue;
        }
        if (b < a) {
            do { ++j; } while (j < longer.size() && longer[j] >> shift == b);
            continue;
        }
        bits.fill(0);
        do {
            const auto fid = longer[j++];
            bits[(fid >> 6) & (words - 1)] |= uint64_t{1} << (fid & 63);
        } while (j < longer.size() && longer[j] >> shift == a);
        do {
            const auto fid = shorter[i++];
            shorter[write] = fid;
            write += (bits[(fid >> 6) & (words - 1)] >> (fid & 63)) & 1U;
        } while (i < shorter.size() && shorter[i] >> shift == a);
    }
    shorter.resize(write);
}

// Long consecutive runs favor a predictable merge. Sample evenly across
// the sorted input, including tails, without scanning all IDs twice.
inline bool mostly_consecutive(const FidList& ids) {
    constexpr size_t probes = 64;
    if (ids.size() <= probes) return false;
    size_t adjacent = 0;
    const size_t stride = (ids.size() - 2) / (probes - 1);
    for (size_t k = 0; k < probes; ++k) {
        const size_t i = k * stride;
        adjacent += ids[i + 1] - ids[i] == 1;
    }
    return adjacent >= 56;
}

// Output in left. The right buffer is scratch and must not alias left.
inline const char* intersect_unique_fids(FidList& left, FidList& right) {
    if (left.size() > right.size()) left.swap(right);
    if (left.empty() || left.back() < right.front() || right.back() < left.front()) {
        left.clear();
        return "empty";
    }
    // Strict ordering proves contiguity without forming max_fid + 1.
    if (right.back() - right.front() == right.size() - 1) {
        const auto first = std::lower_bound(left.begin(), left.end(), right.front());
        const auto last = std::upper_bound(first, left.end(), right.back());
        const auto count = static_cast<size_t>(last - first);
        if (first != left.begin()) std::move(first, last, left.begin());
        left.resize(count);
        return "range";
    }
    if (left.back() - left.front() == left.size() - 1) {
        const auto first = std::lower_bound(right.begin(), right.end(), left.front());
        const auto last = std::upper_bound(first, right.end(), left.back());
        std::copy(first, last, left.begin());
        left.resize(static_cast<size_t>(last - first));
        return "range";
    }
    if (right.size() / left.size() >= 32) {
        gallop_fids(left, right);
        return "gallop";
    }
    if (left.size() >= 4096 && (left.back() - left.front()) / left.size() < 128 &&
        (right.back() - right.front()) / right.size() < 128 &&
        !mostly_consecutive(left) && !mostly_consecutive(right)) {
        bitmap_fids(left, right);
        return "bitmap";
    }
    merge_fids(left, right);
    return "merge";
}
} // namespace explorgdb::detail
#endif

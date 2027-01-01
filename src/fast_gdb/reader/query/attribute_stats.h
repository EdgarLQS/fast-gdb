#pragma once

#include "query_where_internal.h"
#include <algorithm>
#include <random>

namespace explorgdb::detail {

// One bounded column synopsis per open engine. Keep actual sample keys inside
// equal-depth buckets so a range cut never needs integer interpolation.
struct IntegerStats {
    static constexpr size_t sample_limit = 8192;
    static constexpr size_t bucket_depth = 128;
    size_t field = 0, samples = 0, nonnull = 0;
    double ndv = 0;
    struct Frequency { int64_t key; size_t count; };
    std::vector<Frequency> frequent;
    std::vector<int64_t> residual;
    std::vector<int64_t> maxima;

    IntegerStats(size_t index, size_t population, size_t sampled, std::vector<int64_t> values)
        : field(index), samples(sampled), nonnull(values.size()) {
        if (!nonnull) return;
        std::sort(values.begin(), values.end());
        size_t distinct = 0, singletons = 0;
        for (size_t i = 0; i < nonnull;) {
            size_t end = i + 1;
            while (end < nonnull && values[end] == values[i]) ++end;
            ++distinct;
            const auto count = end - i;
            if (count == 1) ++singletons;
            if (count > 1 && count * 100 >= nonnull)
                frequent.push_back({values[i], count});
            else
                residual.insert(residual.end(), count, values[i]);
            i = end;
        }
        // First-order jackknife. Population NDV cannot exceed non-null rows.
        const double fraction = static_cast<double>(samples) / population;
        const double denom = nonnull - singletons + singletons * fraction;
        ndv = std::min(nonnull / fraction, distinct * double(nonnull) / denom);
        for (size_t i = 0; i < residual.size(); i += bucket_depth)
            maxima.push_back(residual[std::min(i + bucket_depth, residual.size()) - 1]);
    }

    // Number of residual values < key, or <= key when inclusive. Ties may
    // cross bucket boundaries, so use the same bound for both searches.
    size_t rank(int64_t key, bool inclusive) const {
        const auto bound = [=](auto first, auto last) {
            return inclusive ? std::upper_bound(first, last, key)
                             : std::lower_bound(first, last, key);
        };
        const size_t bucket = bound(maxima.begin(), maxima.end()) - maxima.begin();
        if (bucket == maxima.size()) return residual.size();
        const size_t start = bucket * bucket_depth;
        return bound(residual.begin() + start,
                     residual.begin() + std::min(start + bucket_depth, residual.size())) - residual.begin();
    }

    size_t matches(AttrOp op, int64_t key) const {
        size_t lt = rank(key, false), le = rank(key, true);
        for (const auto& item : frequent) {
            if (item.key < key) lt += item.count;
            if (item.key <= key) le += item.count;
        }
        switch (op) {
            case AttrOp::Eq: return le - lt;
            case AttrOp::Ne: return nonnull - (le - lt);
            case AttrOp::Lt: return lt;
            case AttrOp::Le: return le;
            case AttrOp::Gt: return nonnull - le;
            case AttrOp::Ge: return nonnull - lt;
        }
        return 0;
    }
};

inline std::vector<RowSlot> sample_active_slots(const GdbTableParser& table, size_t rows,
        size_t limit = IntegerStats::sample_limit) {
    const size_t count = std::min(rows, limit);
    std::vector<RowSlot> slots;
    slots.reserve(count);
    std::mt19937_64 random(0x12a2);
    size_t begin = 0, carry = 0;
    for (size_t i = 0; i < count; ++i) {
        carry += rows % count;
        const size_t length = rows / count + (carry >= count);
        if (carry >= count) carry -= count;
        slots.push_back(table.active_feature_fid_at(begin + random() % length));
        begin += length;
    }
    return slots;
}

} // namespace explorgdb::detail

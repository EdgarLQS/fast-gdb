#pragma once

#include "gdb_geometry.h"
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && \
    !defined(_MSC_VER) && defined(FAST_GDB_ENABLE_BLOCK_AVX2)
#include <immintrin.h>
#define EXPLORGDB_BLOCK_AVX2
#endif

namespace explorgdb::detail {

// Only a fully enclosed block proves every row would take the bbox
// containment shortcut. Partial overlap may still require exact decoding,
// including error reporting for a row that would fail WHERE.
template<class Append>
inline bool append_sparse_block(const GdbBbox& block, const GdbBbox& window,
                                uint64_t bits, size_t begin, size_t end,
                                size_t& budget, Append append) {
    if (!(block.xmin >= window.xmin && block.ymin >= window.ymin &&
          block.xmax <= window.xmax && block.ymax <= window.ymax)) return false;
    const auto count = end - begin;
    if (!count || count > 64) return false;
    if (count < 64) bits &= (uint64_t{1} << count) - 1;
    const auto hits = std::bitset<64>(bits).count();
    // Favor contiguous reads for dense masks. Charge at most one new
    // range per hit and keep a query-wide cap on fragmentation.
    if (hits > count / 8 || hits > budget) return false;
    budget -= hits;
    while (bits) {
        while (!(bits & 1U)) {
            ++begin;
            bits >>= 1;
        }
        append(begin, begin + 1);
        ++begin;
        bits >>= 1;
    }
    return true;
}


#ifdef EXPLORGDB_BLOCK_AVX2
__attribute__((target("avx2")))
inline __m256d load_block(const GdbBbox& box) {
    static_assert(sizeof(GdbBbox) == sizeof(__m256d));
    __m256d row;
    std::memcpy(&row, &box, sizeof(row));
    return row;
}

// Each pair yields [x miss, y miss] for each of its two boxes.
__attribute__((target("avx2")))
inline __m256d pair_misses(__m256d a, __m256d b, __m256d lo, __m256d hi) {
    const auto mins = _mm256_permute2f128_pd(a, b, 0x20);
    const auto maxs = _mm256_permute2f128_pd(a, b, 0x31);
    return _mm256_or_pd(_mm256_cmp_pd(mins, hi, _CMP_GT_OQ),
                        _mm256_cmp_pd(maxs, lo, _CMP_LT_OQ));
}

template<class Visit>
__attribute__((target("avx2")))
inline bool visit_groups(const GdbBbox* boxes, size_t count, const GdbBbox& q, Visit& visit) {
    const auto lo = _mm256_setr_pd(q.xmin, q.ymin, q.xmin, q.ymin);
    const auto hi = _mm256_setr_pd(q.xmax, q.ymax, q.xmax, q.ymax);
    for (size_t i = 0; i < count; i += 4) {
        const auto ac = pair_misses(load_block(boxes[i]), load_block(boxes[i+2]), lo, hi);
        const auto bd = pair_misses(load_block(boxes[i+1]), load_block(boxes[i+3]), lo, hi);
        // Interleave even and odd blocks so low bits come first in source order.
        const auto misses = _mm256_or_pd(_mm256_unpacklo_pd(ac, bd),
                                         _mm256_unpackhi_pd(ac, bd));
        unsigned hits = 15u ^ _mm256_movemask_pd(misses);
        while (hits) {
            if (!visit(i + __builtin_ctz(hits))) return false;
            hits &= hits - 1;
        }
    }
    return true;
}
#endif

template<class Visit>
inline bool visit_blocks(const std::vector<GdbBbox>& boxes, const GdbBbox& q, Visit visit) {
    size_t i = 0;
#ifdef EXPLORGDB_BLOCK_AVX2
    if (boxes.size() >= 4 && __builtin_cpu_supports("avx2")) {
        i = boxes.size() - boxes.size() % 4;
        if (!visit_groups(boxes.data(), i, q, visit)) return false;
    }
#endif
    for (; i < boxes.size(); ++i) {
        const auto& b = boxes[i];
        if (b.xmax < q.xmin || b.xmin > q.xmax || b.ymax < q.ymin || b.ymin > q.ymax)
            continue;
        if (!visit(i)) return false;
    }
    return true;
}
} // namespace explorgdb::detail

#undef EXPLORGDB_BLOCK_AVX2

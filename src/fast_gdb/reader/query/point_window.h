#pragma once

#include <cstddef>
#include <cstdint>

namespace explorgdb::detail {
// Fast rejection for ordinary XY points whose two varints have equal
// widths. Check both terminators and nonzero high groups before using X.
// All other shapes, empty values and ambiguous layouts go to peek_bbox.
template<std::size_t N>
inline bool outside_point_x(const uint8_t* xy, double origin, double scale,
                            double xmin, double xmax) {
    static_assert(N >= 2 && N <= 9);
    unsigned continuation = 0xff;
    uint64_t raw = 0;
    for (std::size_t i = 0; i + 1 < N; ++i) {
        continuation &= xy[i] & xy[N + i];
        raw |= uint64_t(xy[i] & 127U) << (7 * i);
    }
    const unsigned xhigh = xy[N - 1], yhigh = xy[2 * N - 1];
    if (!(continuation & 128U) || xhigh - 1U >= 127U || yhigh - 1U >= 127U)
        return false;
    raw |= uint64_t(xhigh) << (7 * (N - 1));
    const double x = static_cast<double>(raw - 1) / scale + origin;
    return x < xmin || x > xmax;
}

inline bool reject_point_x(const uint8_t* blob, size_t size, double origin,
                           double scale, double xmin, double xmax) {
    if (!blob || !size || blob[0] != 1) return false;
    if (size == 15) return outside_point_x<7>(blob + 1, origin, scale, xmin, xmax);
    if (size == 13) return outside_point_x<6>(blob + 1, origin, scale, xmin, xmax);
    return false;
}
} // namespace explorgdb::detail

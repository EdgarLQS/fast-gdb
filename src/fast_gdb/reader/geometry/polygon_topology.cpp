// 文件说明：fast-gdb 源码实现。
// 实现职责：承载对应模块的内部逻辑，具体接口和边界以头文件及项目文档为准。

#include "polygon_topology.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace explorgdb {
namespace {

struct UInt128 {
    uint64_t high = 0;
    uint64_t low = 0;
};

struct SignedMagnitude {
    int sign = 0;
    uint64_t magnitude = 0;
};

struct SignedProduct {
    int sign = 0;
    UInt128 magnitude;
};

UInt128 multiply_u64(uint64_t lhs, uint64_t rhs) {
    constexpr uint64_t mask = 0xffffffffULL;
    const uint64_t lhs_low = lhs & mask;
    const uint64_t lhs_high = lhs >> 32;
    const uint64_t rhs_low = rhs & mask;
    const uint64_t rhs_high = rhs >> 32;

    const uint64_t product_low = lhs_low * rhs_low;
    const uint64_t product_mid1 = lhs_low * rhs_high;
    const uint64_t product_mid2 = lhs_high * rhs_low;
    const uint64_t product_high = lhs_high * rhs_high;

    const uint64_t middle = (product_low >> 32) +
                            (product_mid1 & mask) +
                            (product_mid2 & mask);
    UInt128 result;
    result.low = (middle << 32) | (product_low & mask);
    result.high = product_high + (product_mid1 >> 32) +
                  (product_mid2 >> 32) + (middle >> 32);
    return result;
}

int compare_u128(const UInt128& lhs, const UInt128& rhs) {
    if (lhs.high != rhs.high) return lhs.high < rhs.high ? -1 : 1;
    if (lhs.low != rhs.low) return lhs.low < rhs.low ? -1 : 1;
    return 0;
}

SignedMagnitude exact_difference(int64_t lhs, int64_t rhs) {
    if (lhs == rhs) return {};
    if (lhs > rhs) {
        return {1, static_cast<uint64_t>(lhs) - static_cast<uint64_t>(rhs)};
    }
    return {-1, static_cast<uint64_t>(rhs) - static_cast<uint64_t>(lhs)};
}

SignedProduct exact_product(const SignedMagnitude& lhs,
                            const SignedMagnitude& rhs) {
    if (lhs.sign == 0 || rhs.sign == 0) return {};
    return {lhs.sign * rhs.sign,
            multiply_u64(lhs.magnitude, rhs.magnitude)};
}

int cross_sign(const GridPoint& a, const GridPoint& b,
               const GridPoint& c) {
    const SignedProduct first = exact_product(
        exact_difference(b.x, a.x), exact_difference(c.y, a.y));
    const SignedProduct second = exact_product(
        exact_difference(b.y, a.y), exact_difference(c.x, a.x));

    if (first.sign == 0) return -second.sign;
    if (second.sign == 0) return first.sign;
    if (first.sign != second.sign) return first.sign;

    const int comparison = compare_u128(first.magnitude, second.magnitude);
    return comparison == 0 ? 0 : first.sign * comparison;
}

long double abs_area(const RingModel& ring) {
    return std::fabs(ring.signed_area2);
}

void compute_ring_metrics(RingModel& ring) {
    ring.bbox = {};
    ring.signed_area2 = 0.0L;
    for (const auto& point : ring.points) ring.bbox.expand(point);
    if (ring.points.size() < 3) return;

    // Translate the shoelace sum to the first vertex. This reduces
    // cancellation for large coordinate origins and keeps orientation stable.
    const auto& origin = ring.points.front();
    long double sum = 0.0L;
    long double correction = 0.0L;
    for (size_t i = 1; i + 1 < ring.points.size(); ++i) {
        const long double ax = static_cast<long double>(ring.points[i].x) -
                               static_cast<long double>(origin.x);
        const long double ay = static_cast<long double>(ring.points[i].y) -
                               static_cast<long double>(origin.y);
        const long double bx = static_cast<long double>(ring.points[i + 1].x) -
                               static_cast<long double>(origin.x);
        const long double by = static_cast<long double>(ring.points[i + 1].y) -
                               static_cast<long double>(origin.y);
        const long double term = ax * by - ay * bx;
        const long double adjusted = term - correction;
        const long double next = sum + adjusted;
        correction = (next - sum) - adjusted;
        sum = next;
    }
    ring.signed_area2 = sum;
}

void normalize_points(RingModel& ring) {
    auto& points = ring.points;
    points.erase(std::unique(points.begin(), points.end(), same_xy), points.end());
    while (points.size() > 1 && same_xy(points.front(), points.back()))
        points.pop_back();
    compute_ring_metrics(ring);
}

bool same_ring(const PointSequence& lhs, const PointSequence& rhs) {
    if (lhs.size() != rhs.size() || lhs.empty()) return false;
    const size_t count = lhs.size();
    for (size_t start = 0; start < count; ++start) {
        if (!same_xy(lhs.front(), rhs[start])) continue;
        bool forward = true;
        bool reverse = true;
        for (size_t index = 0; index < count; ++index) {
            if (!same_xy(lhs[index], rhs[(start + index) % count]))
                forward = false;
            if (!same_xy(lhs[index],
                         rhs[(start + count - index) % count]))
                reverse = false;
            if (!forward && !reverse) break;
        }
        if (forward || reverse) return true;
    }
    return false;
}

// Keep edges in source order so the first reported topology error is stable.
// The inclusive boxes only prune disjoint ranges; the original integer
// predicate still decides contacts, overlaps and crossings.
// Each incidence is visited four times. Test the two outgoing edges
// once and reject alternating rays (a crossing at a common vertex).
struct Contacts {
    const PointSequence& left;
    size_t count = 0;

    bool crosses(const GridPoint& a, const GridPoint& b,
                 const PointSequence& right, size_t j) const {
        const auto i = static_cast<size_t>(&a - left.data());
        const auto& prev = left[i ? i - 1 : left.size() - 1];
        const auto in_sector = [&](const GridPoint& ray) {
            const bool after = orientation(a, prev, ray) > 0;
            const bool before = orientation(a, ray, b) > 0;
            return orientation(a, prev, b) > 0 ? after && before : after || before;
        };
        return in_sector(right[j ? j - 1 : right.size() - 1]) !=
               in_sector(right[(j + 1) % right.size()]);
    }
};

class EdgeRanges {
    static constexpr size_t leaf_size = 12;
    struct Node {
        GridBbox bounds;
        size_t first = 0, last = 0, right = 0;
    };
    const PointSequence& points_;
    std::vector<Node> nodes_;

    size_t build(size_t first, size_t last) {
        const auto id = nodes_.size();
        nodes_.push_back({});
        Node n;
        n.first = first;
        n.last = last;
        if (last - first <= leaf_size) {
            for (size_t i = first; i < last; ++i) n.bounds.expand(points_[i]);
            n.bounds.expand(points_[last % points_.size()]);
        } else {
            const auto split = first + (last - first) / 2;
            const auto left = build(first, split);
            n.right = build(split, last);
            n.bounds = nodes_[left].bounds;
            const auto& b = nodes_[n.right].bounds;
            n.bounds.expand({b.xmin, b.ymin});
            n.bounds.expand({b.xmax, b.ymax});
        }
        nodes_[id] = n;
        return id;
    }

    template<class Visit>
    bool visit(size_t id, size_t start, const GridBbox& box, const Visit& fn) const {
        const auto& n = nodes_[id];
        if (n.last <= start || n.bounds.disjoint(box)) return true;
        if (n.right)
            return visit(id + 1, start, box, fn) && visit(n.right, start, box, fn);
        for (size_t i = std::max(start, n.first); i < n.last; ++i)
            if (!fn(i)) return false;
        return true;
    }
public:
    explicit EdgeRanges(const PointSequence& points) : points_(points) {
        if (points.size() >= 48) build(0, points.size());
    }

    SegmentRelation first_contact(const GridPoint& a, const GridPoint& b,
                                  size_t start, bool skip_closing,
                                  Contacts* contact = nullptr) const {
        SegmentRelation found = SegmentRelation::Disjoint;
        const auto check = [&](size_t j) {
            const auto next = (j + 1) % points_.size();
            if (skip_closing && next == 0) return true;
            const auto& c = points_[j];
            const auto& d = points_[next];
            if (std::max(a.x,b.x) < std::min(c.x,d.x) ||
                std::max(c.x,d.x) < std::min(a.x,b.x) ||
                std::max(a.y,b.y) < std::min(c.y,d.y) ||
                std::max(c.y,d.y) < std::min(a.y,b.y)) return true;
            found = segment_relation(a, b, c, d);
            if (contact && found == SegmentRelation::Touch &&
                (same_xy(a,c) || same_xy(a,d) || same_xy(b,c) || same_xy(b,d))) {
                if (same_xy(a,c)) {
                    if (contact->crosses(a, b, points_, j)) {
                        found = SegmentRelation::Cross;
                        return false;
                    }
                    ++contact->count;
                }
                found = SegmentRelation::Disjoint;
            }
            return found == SegmentRelation::Disjoint;
        };
        if (nodes_.empty()) {
            for (size_t j = start; j < points_.size(); ++j)
                if (!check(j)) break;
        } else {
            GridBbox box;
            box.expand(a);
            box.expand(b);
            visit(0, start, box, check);
        }
        return found;
    }
};

TopologyStatus validate_self(RingModel& ring) {
    const size_t count = ring.points.size();
    const EdgeRanges edges(ring.points);
    for (size_t i = 0; i < count; ++i) {
        const auto& a = ring.points[i];
        const auto& b = ring.points[(i + 1) % count];
        if (same_xy(a, b)) {
            ring.status = RingStatus::SelfTouching;
            return TopologyStatus::TouchingRings;
        }
        const auto relation = edges.first_contact(a, b, i + 2, i == 0);
        if (relation == SegmentRelation::Cross || relation == SegmentRelation::Overlap) {
            ring.status = RingStatus::SelfIntersecting;
            return TopologyStatus::SelfIntersection;
        }
        if (relation == SegmentRelation::Touch) {
            ring.status = RingStatus::SelfTouching;
            return TopologyStatus::TouchingRings;
        }
    }
    return TopologyStatus::Valid;
}

TopologyStatus validate_pair(const RingModel& lhs, const RingModel& rhs,
                             Contacts* contact) {
    if (lhs.bbox.disjoint(rhs.bbox)) return TopologyStatus::Valid;
    if (same_ring(lhs.points, rhs.points))
        return TopologyStatus::DuplicateRing;
    const EdgeRanges edges(rhs.points);
    for (size_t i = 0; i < lhs.points.size(); ++i) {
        const auto& a = lhs.points[i];
        const auto& b = lhs.points[(i + 1) % lhs.points.size()];
        const auto relation = edges.first_contact(a, b, 0, false, contact);
        if (relation == SegmentRelation::Cross)
            return TopologyStatus::SelfIntersection;
        if (relation != SegmentRelation::Disjoint)
            return TopologyStatus::TouchingRings;
    }
    return TopologyStatus::Valid;
}

const char* status_name(TopologyStatus status) {
    switch (status) {
        case TopologyStatus::Valid: return "valid";
        case TopologyStatus::Empty: return "empty";
        case TopologyStatus::DegenerateRing: return "degenerate ring";
        case TopologyStatus::SelfIntersection: return "ring intersection";
        case TopologyStatus::TouchingRings: return "touching rings";
        case TopologyStatus::DuplicateRing: return "duplicate ring";
        case TopologyStatus::ParentCycle: return "parent cycle";
    }
    return "invalid topology";
}

} // namespace

int orientation(const GridPoint& a, const GridPoint& b,
                const GridPoint& c) {
    return cross_sign(a, b, c);
}

bool point_on_segment(const GridPoint& point, const GridPoint& a,
                      const GridPoint& b) {
    return point.x >= std::min(a.x, b.x) &&
           point.x <= std::max(a.x, b.x) &&
           point.y >= std::min(a.y, b.y) &&
           point.y <= std::max(a.y, b.y) &&
           orientation(a, b, point) == 0;
}

SegmentRelation segment_relation(const GridPoint& a, const GridPoint& b,
                                 const GridPoint& c, const GridPoint& d) {
    // Strict separation only. Shared edges and endpoints still need
    // the exact integer orientation and overlap tests below.
    if (std::max(a.x, b.x) < std::min(c.x, d.x) ||
        std::max(c.x, d.x) < std::min(a.x, b.x) ||
        std::max(a.y, b.y) < std::min(c.y, d.y) ||
        std::max(c.y, d.y) < std::min(a.y, b.y))
        return SegmentRelation::Disjoint;

    const int o1 = orientation(a, b, c);
    const int o2 = orientation(a, b, d);
    const int o3 = orientation(c, d, a);
    const int o4 = orientation(c, d, b);
    if (o1 * o2 < 0 && o3 * o4 < 0)
        return SegmentRelation::Cross;

    const bool c_on = o1 == 0 && point_on_segment(c, a, b);
    const bool d_on = o2 == 0 && point_on_segment(d, a, b);
    const bool a_on = o3 == 0 && point_on_segment(a, c, d);
    const bool b_on = o4 == 0 && point_on_segment(b, c, d);
    if (!c_on && !d_on && !a_on && !b_on)
        return SegmentRelation::Disjoint;

    if (o1 == 0 && o2 == 0 && o3 == 0 && o4 == 0) {
        const bool overlap_x =
            std::max(std::min(a.x, b.x), std::min(c.x, d.x)) <
            std::min(std::max(a.x, b.x), std::max(c.x, d.x));
        const bool overlap_y =
            std::max(std::min(a.y, b.y), std::min(c.y, d.y)) <
            std::min(std::max(a.y, b.y), std::max(c.y, d.y));
        if (overlap_x || overlap_y) return SegmentRelation::Overlap;
    }
    return SegmentRelation::Touch;
}

PointRingLocation point_in_ring(const GridPoint& point,
                                const RingModel& ring) {
    if (!ring.bbox.initialized || ring.points.size() < 3 ||
        point.x < ring.bbox.xmin || point.x > ring.bbox.xmax ||
        point.y < ring.bbox.ymin || point.y > ring.bbox.ymax)
        return PointRingLocation::Outside;

    bool inside = false;
    const size_t count = ring.points.size();
    for (size_t i = 0, j = count - 1; i < count; j = i++) {
        const auto& a = ring.points[j];
        const auto& b = ring.points[i];
        if (point_on_segment(point, a, b))
            return PointRingLocation::Boundary;
        if ((a.y > point.y) == (b.y > point.y)) continue;
        const long double delta_x =
            static_cast<long double>(b.x) - static_cast<long double>(a.x);
        const long double delta_y =
            static_cast<long double>(b.y) - static_cast<long double>(a.y);
        const long double point_delta_y =
            static_cast<long double>(point.y) - static_cast<long double>(a.y);
        const long double x_at_y = delta_x * point_delta_y / delta_y +
                                   static_cast<long double>(a.x);
        if (static_cast<long double>(point.x) < x_at_y)
            inside = !inside;
    }
    return inside ? PointRingLocation::Inside
                  : PointRingLocation::Outside;
}

PolygonTopologyBuilder::PolygonTopologyBuilder(
    PolygonTopologyOptions options) : options_(options) {}

PolygonTopologyResult PolygonTopologyBuilder::build(
    std::vector<PointSequence> input) const {
    PolygonTopologyResult result;
    if (input.empty()) {
        result.status = TopologyStatus::Empty;
        result.diagnostic = "polygon contains no rings";
        return result;
    }

    result.model.rings.reserve(input.size());
    for (size_t index = 0; index < input.size(); ++index) {
        RingModel ring;
        ring.points = std::move(input[index]);
        normalize_points(ring);
        if (ring.points.size() < 3) {
            ring.status = RingStatus::TooFewVertices;
            result.model.rings.push_back(std::move(ring));
            result.status = TopologyStatus::DegenerateRing;
            result.diagnostic = "ring " + std::to_string(index) +
                                " has fewer than three distinct vertices";
            return result;
        }
        if (options_.validate_self_intersections) {
            const auto status = validate_self(ring);
            if (status != TopologyStatus::Valid) {
                result.model.rings.push_back(std::move(ring));
                result.status = status;
                result.diagnostic = "ring " + std::to_string(index) +
                                    " is " + status_name(status);
                return result;
            }
        }
        if (ring.signed_area2 == 0.0L) {
            ring.status = RingStatus::ZeroArea;
            result.model.rings.push_back(std::move(ring));
            result.status = TopologyStatus::DegenerateRing;
            result.diagnostic = "ring " + std::to_string(index) +
                                " has zero area";
            return result;
        }
        result.model.rings.push_back(std::move(ring));
    }

    struct Pair { size_t a, b, count; };
    std::vector<Pair> contacts;
    for (size_t i = 0; i < result.model.rings.size(); ++i) {
        for (size_t j = i + 1; j < result.model.rings.size(); ++j) {
            Contacts contact{result.model.rings[i].points};
            const bool allow = !options_.reject_touching_rings &&
                               options_.validate_self_intersections;
            const auto status = validate_pair(result.model.rings[i],
                                              result.model.rings[j],
                                              allow ? &contact : nullptr);
            if (contact.count && status == TopologyStatus::Valid)
                contacts.push_back({i, j, contact.count});
            if (status == TopologyStatus::Valid) continue;
            result.status = status;
            result.diagnostic = "rings " + std::to_string(i) + " and " +
                                std::to_string(j) + " are " +
                                status_name(status);
            return result;
        }
    }

    for (size_t i = 0; i < result.model.rings.size(); ++i) {
        int parent = -1;
        long double parent_area =
            std::numeric_limits<long double>::infinity();
        const auto& child = result.model.rings[i];
        for (size_t j = 0; j < result.model.rings.size(); ++j) {
            if (i == j) continue;
            const auto& candidate = result.model.rings[j];
            if (!candidate.bbox.contains(child.bbox) ||
                abs_area(candidate) <= abs_area(child))
                continue;
            const auto& p = child.points.front();
            auto location = point_in_ring(p, candidate);
            if (location == PointRingLocation::Boundary) {
                // Even every vertex of a separate shell can lie on the
                // boundary of a concavity. Classify its outgoing edge
                // locally, without rounding a midpoint to the grid.
                const auto& v = candidate.points;
                for (size_t k = 0; k < v.size(); ++k) {
                    if (!same_xy(v[k], p)) continue;
                    const auto& a = v[k ? k - 1 : v.size() - 1];
                    const auto& b = v[(k + 1) % v.size()];
                    const int sign = candidate.signed_area2 > 0 ? 1 : -1;
                    const bool left = sign * orientation(a, p, child.points[1]) > 0;
                    const bool right = sign * orientation(p, b, child.points[1]) > 0;
                    const bool inside = sign * orientation(a, p, b) > 0
                        ? left && right : left || right;
                    location = inside ? PointRingLocation::Inside : PointRingLocation::Outside;
                    break;
                }
            }
            if (location != PointRingLocation::Inside)
                continue;
            const long double area = abs_area(candidate);
            if (area < parent_area) {
                parent = static_cast<int>(j);
                parent_area = area;
            }
        }
        result.model.rings[i].parent = parent;
    }

    for (size_t i = 0; i < result.model.rings.size(); ++i) {
        int depth = 0;
        int cursor = result.model.rings[i].parent;
        size_t guard = 0;
        while (cursor >= 0) {
            if (++guard > result.model.rings.size()) {
                result.status = TopologyStatus::ParentCycle;
                result.diagnostic =
                    "ring containment parent cycle detected";
                return result;
            }
            ++depth;
            cursor = result.model.rings[
                static_cast<size_t>(cursor)].parent;
        }
        result.model.rings[i].depth = depth;
    }

    // Different polygon components may meet at several vertices. Within
    // one shell, conservatively reject contact cycles cutting off interior.
    if (!contacts.empty()) {
        std::vector<size_t> roots(result.model.rings.size());
        for (size_t i = 0; i < roots.size(); ++i) roots[i] = i;
        const auto root = [&](size_t i) {
            while (roots[i] != i) {
                roots[i] = roots[roots[i]];
                i = roots[i];
            }
            return i;
        };
        const auto owner = [&](size_t i) {
            const auto& ring = result.model.rings[i];
            return ring.depth % 2 ? static_cast<size_t>(ring.parent) : i;
        };
        for (const auto& pair : contacts) {
            if (owner(pair.a) != owner(pair.b)) continue;
            const auto a = root(pair.a), b = root(pair.b);
            if (a == b || pair.count > 1) {
                result.status = TopologyStatus::TouchingRings;
                result.diagnostic = "contact cycle within polygon";
                return result;
            }
            roots[a] = b;
        }
    }

    for (size_t i = 0; i < result.model.rings.size(); ++i) {
        if ((result.model.rings[i].depth % 2) != 0) continue;
        if (!result.model.polygons.empty()) {
            const auto first = result.model.polygons.front().exterior_ring;
            if ((result.model.rings[first].signed_area2 > 0) !=
                (result.model.rings[i].signed_area2 > 0))
                result.mixed_exterior_winding = true;
        }
        PolygonModel polygon;
        polygon.exterior_ring = i;
        for (size_t j = 0; j < result.model.rings.size(); ++j) {
            if (result.model.rings[j].parent == static_cast<int>(i) &&
                (result.model.rings[j].depth % 2) == 1)
                polygon.interior_rings.push_back(j);
        }
        result.model.polygons.push_back(std::move(polygon));
    }

    if (options_.normalize_orientation) {
        for (const auto& polygon : result.model.polygons) {
            auto& exterior =
                result.model.rings[polygon.exterior_ring];
            if (exterior.signed_area2 < 0.0L) {
                std::reverse(exterior.points.begin(),
                             exterior.points.end());
                exterior.signed_area2 = -exterior.signed_area2;
            }
            for (size_t hole_index : polygon.interior_rings) {
                auto& hole = result.model.rings[hole_index];
                if (hole.signed_area2 > 0.0L) {
                    std::reverse(hole.points.begin(), hole.points.end());
                    hole.signed_area2 = -hole.signed_area2;
                }
            }
        }
    }

    result.status = result.model.polygons.empty()
        ? TopologyStatus::Empty : TopologyStatus::Valid;
    if (result.status == TopologyStatus::Empty)
        result.diagnostic = "polygon contains no exterior rings";
    return result;
}

} // namespace explorgdb

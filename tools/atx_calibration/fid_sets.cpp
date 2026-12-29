#include "fid_intersection.h"
#include "query_where_internal.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <iterator>
#include <limits>
#include <random>
#include <string>

using namespace explorgdb;
using detail::FidList;

static bool check(const FidList& a, const FidList& b, const char* label = nullptr) {
    FidList expected;
    std::set_intersection(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(expected));
    std::array<std::vector<double>, 5> times;
    const char* chosen = "";
    for (int i = 0; i < (label ? 11 : 1); ++i) {
        for (int j = 0; j < 5; ++j) {
            const int mode = (i + j) % 5;
            FidList left = a, right = b;
            if (mode != 4 && left.size() > right.size()) left.swap(right);
            const auto start = std::chrono::steady_clock::now();
            switch (mode) {
                case 0: left = intersect_sorted_fids(left, right); break;
                case 1: detail::merge_fids(left, right); break;
                case 2: detail::gallop_fids(left, right); break;
                case 3: detail::bitmap_fids(left, right); break;
                case 4: chosen = detail::intersect_unique_fids(left, right); break;
            }
            const auto elapsed = std::chrono::steady_clock::now() - start;
            if (left != expected) {
                std::cerr << "Mismatch: mode=" << mode << " counts=" << a.size() << ',' << b.size() << '\n';
                return false;
            }
            if (label) times[mode].push_back(std::chrono::duration<double, std::micro>(elapsed).count());
        }
    }
    if (label) {
        std::cout << label << ',' << a.size() << ',' << b.size() << ',' << expected.size() << ',' << chosen;
        for (auto& v : times) {
            std::sort(v.begin(), v.end());
            std::cout << ',' << v[v.size() / 2];
        }
        std::cout << '\n';
    }
    return true;
}

int main() {
    const RowSlot top = std::numeric_limits<RowSlot>::max();
    if (!check({}, {}) || !check({0, 63, 64, 32767, 32768, top}, {0, 64, 32768, top - 1, top}) ||
        !check({top - 3, top}, {top - 2, top - 1, top})) return 1;
    std::mt19937 gen(1729);
    for (int trial = 0; trial < 3000; ++trial) {
        FidList a, b;
        const unsigned n = gen() % 2000;
        for (unsigned i = 0; i < n; ++i) {
            const RowSlot value = trial % 2 ? top - n + i : RowSlot(i) * (1ULL << 35);
            if (gen() % (trial % 3 ? 2 : 128) == 0) a.push_back(value);
            if (gen() % 3 != 0) b.push_back(value);
        }
        if (!check(a, b)) return 1;
    }
    std::cout << "scenario,left,right,hits,selected,old_us,merge_us,gallop_us,bitmap_us,auto_us\n";
    for (const std::string name : {"dense", "skew", "sparse", "range", "striped"}) {
        FidList a, b;
        for (RowSlot i = 0; i < 1000000; ++i) {
            if (name == "striped") {
                if (i % 1000 < 500) a.push_back(i);
                if ((i * 37 + i / 1000) % 1000 < 500) b.push_back(i);
            } else {
                if (name == "range" || gen() % (name == "sparse" ? 50 : 2) == 0) a.push_back(i);
                if (gen() % (name == "skew" ? 1000 : name == "sparse" ? 50 : 2) == 0) b.push_back(i);
            }
        }
        if (!check(a, b, name.c_str())) return 1;
    }
}

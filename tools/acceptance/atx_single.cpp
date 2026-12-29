// Verify a known one-row combined query through the installed Unified API.
#include "unified.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <exception>
#include <iostream>
#include <string>
#include <vector>

using namespace fast_gdb::unified;

int main(int argc, char** argv) try {
    if (argc != 9) {
        std::cerr << "usage: atx_single db layer xmin ymin xmax ymax where expected_fid\n";
        return 2;
    }
    OpenOptions options;
    options.backend = BackendPreference::FastOnly;
    auto db = Dataset::open(argv[1], options);
    if (!db) return 3;
    auto layer = db.value().open_layer(argv[2]);
    if (!layer) return 4;
    Query q;
    q.spatial_filter = Envelope{std::stod(argv[3]), std::stod(argv[4]),
                                std::stod(argv[5]), std::stod(argv[6])};
    q.attribute_filter = argv[7];
    q.include_geometry = false;
    const auto expected = std::stoll(argv[8]);
    const char* names[] = {"default", "auto", "auto+attributes"};
    std::array<std::vector<double>, 3> times;
    std::array<int, 3> atx_first{};
    for (int round = 0; round < 12; ++round) {
        for (int i = 0; i < 3; ++i) {
            const int mode = (round / 2 + (round % 2 ? 2 - i : i)) % 3;
            SpatialWhereOptionsV1 hints;
            hints.auto_order = mode != 0;
            hints.sample_attributes = mode == 2;
            const auto start = std::chrono::steady_clock::now();
            auto cursor = layer.value().open_cursor_with_options(q, hints);
            if (!cursor) return 5;
            auto row = cursor.value().next();
            if (!row || !row.value() || row.value()->fid != expected) return 6;
            auto end = cursor.value().next();
            if (!end || end.value()) return 7;
            const auto elapsed = std::chrono::steady_clock::now() - start;
            times[mode].push_back(std::chrono::duration<double, std::milli>(elapsed).count());
            if (cursor.value().query_report().execution_path == "spatial-where:atx-first")
                ++atx_first[mode];
        }
    }
    for (int i = 0; i < 3; ++i) {
        auto& v = times[i];
        std::sort(v.begin(), v.end());
        std::cout << names[i] << " atx_first=" << atx_first[i]
                  << " median_ms=" << (v[5] + v[6]) / 2 << '\n';
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 2;
}

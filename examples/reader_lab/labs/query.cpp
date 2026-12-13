#include "../reader_lab.h"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <set>
#include <vector>

using namespace fast_gdb::unified;
using Clock = std::chrono::steady_clock;

void trace(const Layer& layer, const Query& query, const std::set<Fid>& expected) {
    auto plan = lab::checked(layer.explain(query));
    auto cursor = lab::checked(layer.open_cursor(query));
    std::set<Fid> ids;
    std::cout << plan.execution_path;
    while (auto row = lab::checked(cursor.next())) {
        if (!ids.insert(row->fid).second) throw std::runtime_error("duplicate FID");
        std::cout << ' ' << row->fid;
    }
    const auto& report = cursor.query_report();
    std::cout << " rows=" << report.feature_count << " path=" << report.execution_path << '\n';
    if (ids != expected || ids.size() != report.feature_count)
        throw std::runtime_error("unexpected result");
}

void points(const Dataset& dataset) {
    auto layer = lab::open(dataset, "root_points");
    Query query;
    query.projected_fields = {"point_name"};
    query.include_geometry = false;
    trace(layer, query, {1, 2, 3, 4});
    query.attribute_filter = "point_id >= 2";
    trace(layer, query, {2, 3, 4});
    query.spatial_filter = Envelope{116, 39, 117, 40};
    trace(layer, query, {2, 3});
    query.attribute_filter.clear();
    trace(layer, query, {1, 2, 3});
}

void million(const Dataset& dataset) {
    auto layer = lab::open(dataset, "points");
    Query attributes;
    attributes.attribute_filter = "item > 500000";
    Query window;
    window.spatial_filter = Envelope{116.0995, 39.3995, 116.1995, 39.5995};
    Query both = window;
    both.attribute_filter = attributes.attribute_filter;
    Query light = both;
    light.include_geometry = false;
    struct Case { const char* label; Query query; std::size_t count; };
    const std::vector<Case> cases = {
        {"scan", {}, 1000000}, {"attribute", attributes, 500000},
        {"bbox", window, 20000}, {"both", both, 10000}, {"no_wkb", light, 10000}};
    std::vector<std::vector<double>> timings(cases.size());
    for (int round = 0; round <= 5; ++round) {
        for (std::size_t j = 0; j < cases.size(); ++j) {
            const auto i = (j + round) % cases.size();
            const auto& test = cases[i];
            std::vector<bool> seen(1000000);
            const auto start = Clock::now();
            auto cursor = lab::checked(layer.open_cursor(test.query));
            std::size_t count = 0;
            while (auto row = lab::checked(cursor.next())) {
                const auto id = row->fid;
                if (id < 1 || id > 1000000) throw std::runtime_error("bad FID");
                const auto pos = static_cast<std::size_t>(id - 1);
                const auto x = pos % 1000, y = pos / 1000;
                const auto& value = row->fields.at(0).value;
                if (seen[pos] || !value || std::get<std::int32_t>(*value) != id ||
                    (!test.query.attribute_filter.empty() && id <= 500000) ||
                    (test.query.spatial_filter && (x < 100 || x >= 200 || y < 400 || y >= 600)) ||
                    row->geometry.wkb.size() != (test.query.include_geometry ? 21U : 0U))
                    throw std::runtime_error("incorrect row in generated grid");
                seen[pos] = true;
                ++count;
            }
            const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start);
            if (count != test.count || count != cursor.query_report().feature_count)
                throw std::runtime_error(std::string("wrong count: ") + test.label);
            if (round) timings[i].push_back(elapsed.count());
            if (round == 5) {
                std::sort(timings[i].begin(), timings[i].end());
                std::cout << test.label << " rows=" << count << " median_ms=" << timings[i][2]
                          << " path=" << cursor.query_report().execution_path << '\n';
            }
        }
    }
}

int main(int argc, char** argv) try {
    if (argc != 3) throw std::runtime_error("usage: query_lab trace|million <dataset.gdb>");
    OpenOptions options;
    options.backend = BackendPreference::FastOnly;
    auto dataset = lab::checked(Dataset::open(argv[2], options));
    if (std::string(argv[1]) == "trace") points(dataset);
    else if (std::string(argv[1]) == "million") million(dataset);
    else throw std::runtime_error("expected trace or million");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}

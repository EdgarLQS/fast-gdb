// Private fixtures stay outside the repository. Read reference FIDs from stdin.
#include "catalog_resolver.h"
#include "gdb_catalog.h"
#include "query_engine.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

using namespace explorgdb;

int main(int argc, char** argv) try {
    if (argc != 11 && argc != 12) return 2;
    const std::string kind = argv[3];
    QueryRequest q;
    if (kind == "A") q.kind = QueryKind::SequentialScan;
    else if (kind == "S") q.kind = QueryKind::SpatialBbox;
    else if (kind == "W") q.kind = QueryKind::WhereClause;
    else if (kind == "C") q.kind = QueryKind::SpatialWhere;
    else return 2;
    q.sort_fids = true;
    q.xmin = std::stod(argv[4]);
    q.ymin = std::stod(argv[5]);
    q.xmax = std::stod(argv[6]);
    q.ymax = std::stod(argv[7]);
    q.where_clause = argv[8];
    const int workers = std::stoi(argv[9]), rounds = std::stoi(argv[10]);
    if (rounds < 1 || rounds > 500000 || workers < 0 || workers > 64) return 2;
    const int seconds = argc == 12 ? std::stoi(argv[11]) : 0;
    if (seconds < 0 || seconds > 86400) return 2;
#ifdef FAST_GDB_BASELINE
    if (workers) return 2;
#else
    if (workers) {
        q.atx_policy = AtxPolicy::AutoOrder;
        q.scan_workers = workers;
        q.sample_attribute_density = q.sample_point_density = true;
        q.sample_joint_density = q.use_window_feedback = q.calibrate_order = true;
    }
#endif
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    std::vector<RowSlot> ids;
    size_t count;
    if (!(std::cin >> count)) return 2;
    for (size_t i = 0; i < count; ++i) {
        RowSlot fid;
        if (!(std::cin >> fid) || !fid || (!ids.empty() && fid - 1 <= ids.back())) return 2;
        ids.push_back(fid - 1);
    }
    std::cin >> std::ws;
    if (!std::cin.eof()) return 2;
    GdbCatalog catalog;
    if (!catalog.scan(argv[1])) return 3;
    CatalogResolver resolver(catalog);
    if (!resolver.load()) return 3;
    const auto layer = resolver.resolve(argv[2]);
    if (!layer) return 3;
    QueryEngine engine(catalog, *layer);
    if (!engine.open()) return 3;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    for (int pass = 0; ; ++pass) {
        // In timed mode, rounds is a safety cap on buffered measurements.
        const bool page = seconds ? pass >= 2 && std::chrono::steady_clock::now() >= deadline
                                  : pass == rounds;
        if (!page && pass == rounds) {
            std::cerr << "duration not reached before round cap\n";
            return 6;
        }
        if (page) {
            q.offset = count / 2;
            q.limit = 31;
        }
        const auto begin = std::chrono::steady_clock::now();
        const auto result = engine.query(q);
        const double ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - begin).count();
        const auto& actual = result.matched_fids;
        const size_t expected = q.limit ? std::min(q.limit, count - q.offset) : count;
        if (result.status != QueryStatus::Ok || actual.size() != expected ||
            !std::equal(actual.begin(), actual.end(), ids.begin() + q.offset)) {
            std::cerr << "pass=" << pass << " expected=" << expected
                      << " actual=" << actual.size() << " " << result.error << '\n';
            return 4;
        }
#ifdef FAST_GDB_BASELINE
        const int used = 0;
#else
        const auto used = result.combined_metrics.scan_workers_used;
#endif
        std::cout << ms << ' ' << actual.size() << ' ' << result.execution_path
                  << ' ' << used << std::endl;
        if (page) break;
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 5;
}

// Compare full native results, pagination and warm execution on a local layer.
// Usage: fast_gdb_release_check directory.gdb layer xmin ymin xmax ymax "WHERE expression"
#include "catalog_resolver.h"
#include "gdb_catalog.h"
#include "query_engine.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

using namespace explorgdb;

static bool coordinate(const char* text, double& value) {
    char* end = nullptr;
    value = std::strtod(text, &end);
    return end != text && !*end && std::isfinite(value);
}

int main(int argc, char** argv) {
    QueryRequest q;
    if ((argc != 8 && argc != 9) || !coordinate(argv[3], q.xmin) || !coordinate(argv[4], q.ymin) ||
        !coordinate(argv[5], q.xmax) || !coordinate(argv[6], q.ymax) ||
        q.xmin > q.xmax || q.ymin > q.ymax || !*argv[7]) {
        std::cerr << "expected directory.gdb layer xmin ymin xmax ymax expression [expected_rows]\n";
        return 2;
    }
    GdbCatalog catalog;
    if (!catalog.scan(argv[1])) return 2;
    CatalogResolver resolver(catalog);
    if (!resolver.load()) return 2;
    auto layer = resolver.resolve(argv[2]);
    if (!layer) return 2;
    q.kind = QueryKind::SpatialWhere;
    q.sort_fids = true;
    q.where_clause = argv[7];
    std::vector<RowSlot> reference;
    for (unsigned workers : {0u, 1u, 4u}) {
        QueryEngine engine(catalog, *layer);
        if (!engine.open()) return 2;
        auto request = q;
        if (workers) {
            request.atx_policy = AtxPolicy::AutoOrder;
            request.sample_point_density = request.sample_attribute_density = true;
            request.sample_joint_density = request.use_window_feedback = true;
            request.calibrate_order = true;
            request.scan_workers = workers;
        }
        for (unsigned pass = 0; pass < 3; ++pass) {
            if (pass == 2) {
                request.offset = reference.size() / 2;
                request.limit = 31;
            }
            auto result = engine.query(request);
            if (result.status != QueryStatus::Ok) {
                std::cerr << result.error << '\n';
                return 3;
            }
            const auto& ids = result.matched_fids;
            if (!workers && !pass) {
                if (!std::is_sorted(ids.begin(), ids.end()) ||
                    std::adjacent_find(ids.begin(), ids.end()) != ids.end()) return 4;
                if (argc == 9 && std::to_string(ids.size()) != argv[8]) return 4;
                reference = ids;
                // Keep a deterministic structural gate on every build. Clock and
                // RSS budgets are exercised separately on controlled hosts.
                auto page_request = request;
                page_request.limit = 2;
                page_request.include_geometry = false;
                auto page = engine.open_forward_cursor(page_request);
                if (page.query_result().status != QueryStatus::Ok ||
                    page.query_result().matched_fids.size() > page_request.limit) return 7;
                QueryFeature row;
                for (size_t i = 0; i < std::min<size_t>(2, ids.size()); ++i) {
                    if (!page.next(row) || row.fid != ids[i]) return 7;
                }
                if (page.next(row) || !page.error().empty()) return 7;
            }
            const size_t remaining = reference.size() - request.offset;
            const size_t expected = request.limit ? std::min(remaining, request.limit) : remaining;
            if (ids.size() != expected ||
                !std::equal(ids.begin(), ids.end(), reference.begin() + request.offset)) {
                std::cerr << "FID mismatch workers=" << workers << " pass=" << pass << '\n';
                return 4;
            }
            std::cout << (workers ? "auto" : "legacy") << " pass=" << pass
                      << " requested=" << workers << " used="
                      << result.combined_metrics.scan_workers_used << " rows=" << ids.size()
                      << " path=" << result.execution_path << '\n';
        }
        if (workers) {
            const auto snapshot = engine.export_attribute_stats();
            if (!engine.open() || (!snapshot.empty() && !engine.import_attribute_stats(snapshot)))
                return 5;
            request.offset = request.limit = 0;
            const auto reopened = engine.query(request);
            if (reopened.status != QueryStatus::Ok || reopened.matched_fids != reference ||
                (!snapshot.empty() && !reopened.combined_metrics.attribute_estimate.cache_hit))
                return 6;
        }
    }
}

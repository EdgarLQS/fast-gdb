#include "catalog_resolver.h"
#include "gdb_catalog.h"
#include "query_engine.h"
#include <chrono>
#include <iostream>
#include <string>
#include <vector>

using namespace explorgdb;

struct Window { double left, bottom, right, top; };

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    const bool clustered = std::string(argv[2]) == "clustered";
    const bool sample = std::string(argv[3]) == "sample";
    if ((!clustered && std::string(argv[2]) != "uniform") ||
        (!sample && std::string(argv[3]) != "area")) return 2;
    GdbCatalog catalog;
    if (!catalog.scan(argv[1])) return 2;
    CatalogResolver resolver(catalog);
    if (!resolver.load()) return 2;
    const auto layer = resolver.resolve("grid");
    if (!layer) return 2;
    QueryEngine engine(catalog, *layer);
    if (!engine.open()) return 2;
    const Window windows[] = {
        {0,0,99.9,999}, {20,0,119.9,999}, {50,0,149.9,999},
        {100,0,199.9,999}, {200,0,299.9,999}, {300,0,399.9,999},
        {300,0,699.9,999}, {200,0,899.9,999}, {0,0,999,999},
        {10,100,90,899}, {20,200,80,799}, {40,400,60,599},
        {-50,-50,20,20}, {1100,0,1200,999}};
    std::cout << "kind,window,actual,area,estimate,ms,build_ms,bypass,rows,planning,samples,proof_ms\n";
    for (bool combined : {false, true}) {
        size_t id = 0;
        for (auto w : windows) {
            QueryRequest q;
            q.kind = combined ? QueryKind::SpatialWhere : QueryKind::SpatialBbox;
            q.where_clause = "score < 900";
            q.sample_point_density = sample;
            q.xmin = w.left; q.xmax = w.right;
            q.ymin = w.bottom; q.ymax = w.top;
            std::vector<RowSlot> expected;
            size_t spatial = 0;
            for (int i = 0; i < 1000000; ++i) {
                double x = i % 1000;
                if (clustered) x = x < 800 ? x / 8 : 100 + (x - 800) * 4.5;
                const int y = i / 1000;
                if (x < w.left || x > w.right || y < w.bottom || y > w.top) continue;
                ++spatial;
                if (!combined || (i * 37 + y) % 1000 < 900) expected.push_back(i);
            }
            const auto start = std::chrono::steady_clock::now();
            auto r = engine.query(q);
            const double ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - start).count();
            const auto& m = r.spatial_metrics;
            const auto& e = m.point_estimate;
            if (r.status != QueryStatus::Ok || r.matched_fids != expected ||
                e.samples != (sample ? (clustered ? 4096u : 1024u) : 0u) ||
                ((combined || id != 0) && e.build_ms != 0)) {
                std::cerr << "window=" << id << " expected=" << expected.size()
                          << " got=" << r.matched_fids.size() << " samples=" << e.samples
                          << " " << r.error << '\n';
                return 1;
            }
            std::cout << (combined ? "where" : "bbox") << ',' << id++ << ','
                      << spatial / 1e6 << ',' << m.estimated_coverage << ',' << e.ratio
                      << ',' << ms << ',' << e.build_ms << ',' << m.spx_bypassed
                      << ',' << expected.size() << ',' << e.planning_ratio(m.estimated_coverage)
                      << ',' << e.samples << ',' << m.source_directory_build_ms << '\n';
        }
    }
}

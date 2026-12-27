#include "catalog_resolver.h"
#include "gdb_catalog.h"
#include "query_engine.h"
#include <chrono>
#include <iostream>
#include <vector>

using namespace explorgdb;

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    GdbCatalog catalog;
    if (!catalog.scan(argv[1])) return 2;
    CatalogResolver resolver(catalog);
    if (!resolver.load()) return 2;
    const auto layer = resolver.resolve("grid");
    if (!layer) return 2;
    QueryEngine engine(catalog, *layer);
    if (!engine.open()) return 2;

    std::cout << "width,cutoff,iteration,policy,ms,rows,atx,prior_samples,ratio,sampling,fused\n";
    for (int width : {50, 500, 1000}) {
        for (int cutoff : {1, 900}) {
            std::vector<RowSlot> expected;
            for (int i = 0; i < 1000000; ++i)
                if (i % 1000 < width && (i * 37 + i / 1000) % 1000 < cutoff)
                    expected.push_back(i);
            QueryRequest q;
            q.kind = QueryKind::SpatialWhere;
            q.xmax = width - 1;
            q.ymax = 999;
            q.where_clause = "score < " + std::to_string(cutoff);
            for (int i = 0; i < 15; ++i) {
                for (int j = 0; j < 2; ++j) {
                    const bool adaptive = (i + j) % 2 == 1;
                    q.atx_policy = adaptive ? AtxPolicy::Adaptive : AtxPolicy::Legacy;
                    const auto start = std::chrono::steady_clock::now();
                    const auto r = engine.query(q);
                    const double ms = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - start).count();
                    if (r.status != QueryStatus::Ok || r.matched_fids != expected) {
                        std::cerr << r.error << ' ' << explain_spatial_where(r)
                                  << " expected=" << expected.size() << '\n';
                        return 1;
                    }
                    const auto& m = r.combined_metrics;
                    const auto& t = m.atx_trace;
                    std::cout << width << ',' << cutoff << ',' << i << ','
                              << (adaptive ? "adaptive" : "legacy") << ',' << ms << ','
                              << expected.size() << ',' << m.used_attribute_index << ','
                              << t.prior_samples << ',' << t.estimated_candidate_ratio << ','
                              << t.sampling << ',' << m.fused_spatial_attribute_scan << '\n';
                }
            }
            std::cout.flush();
        }
    }
}

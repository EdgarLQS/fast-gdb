#include "catalog_resolver.h"
#include "gdb_catalog.h"
#include "query_engine.h"
#include <chrono>
#include <iostream>
#include <string>
#include <vector>

using namespace explorgdb;

// Run on generate.py's uniform grid. An initial full-width query trains
// AutoOrder. The following narrower windows share only the WHERE expression.
int main(int argc, char** argv) {
    if (argc != 2 && argc != 3) return 2;
    const std::string single = argc == 3 ? argv[2] : "";
    if (argc == 3 && single != "auto" && single != "legacy" && single != "attribute") return 2;
    GdbCatalog catalog;
    if (!catalog.scan(argv[1])) return 2;
    CatalogResolver resolver(catalog);
    if (!resolver.load()) return 2;
    const auto layer = resolver.resolve("grid");
    if (!layer) return 2;
    QueryEngine engine(catalog, *layer);
    if (!engine.open()) return 2;

    const AtxPolicy policies[] = {AtxPolicy::Legacy, AtxPolicy::AutoOrder,
                                  AtxPolicy::AttributeFirst};
    const char* names[] = {"legacy", "auto", "attribute"};
    std::cout << "cutoff,width,iteration,policy,ms,rows,atx_candidates,spatial_candidates,first,used_atx\n";
    for (int cutoff : {1, 900}) {
        for (int width : {1000, 500, 50, 5, 2}) {
            const int left = (1000 - width) / 2;
            std::vector<RowSlot> expected;
            for (int i = 0; i < 1000000; ++i) {
                const int x = i % 1000;
                if (x >= left && x < left + width && (i * 37 + i / 1000) % 1000 < cutoff)
                    expected.push_back(i);
            }
            QueryRequest q;
            q.kind = QueryKind::SpatialWhere;
            q.xmin = left;
            q.xmax = left + width - 1;
            q.ymax = 999;
            q.where_clause = "score < " + std::to_string(cutoff);
            for (int i = 0; i < 9; ++i) {
                for (int j = 0; j < 3; ++j) {
                    const int k = (i + j) % 3;
                    if (argc == 3 && single != names[k]) continue;
                    q.atx_policy = policies[k];
                    const auto start = std::chrono::steady_clock::now();
                    const auto r = engine.query(q);
                    const double ms = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - start).count();
                    const auto& m = r.combined_metrics;
                    const bool first = m.atx_trace.decision == AtxDecision::AttributeFirst;
                    const bool expected_first = k == 2 || (k == 1 && cutoff == 1 &&
                        width >= 5 && !(width == 1000 && i == 0));
                    if (r.status != QueryStatus::Ok || r.matched_fids != expected ||
                        first != expected_first || (first && !m.used_attribute_index)) {
                        std::cerr << names[k] << " width=" << width << " cutoff=" << cutoff
                                  << " expected=" << expected.size() << " " << r.error
                                  << " " << explain_spatial_where(r) << '\n';
                        return 1;
                    }
                    std::cout << cutoff << ',' << width << ',' << i << ',' << names[k] << ','
                              << ms << ',' << expected.size() << ',' << m.attribute_candidate_count
                              << ',' << m.spatial_candidate_count << ',' << first << ','
                              << m.used_attribute_index << '\n';
                    if (argc == 3) return 0; // First full-window sparse query in a fresh engine.
                }
            }
            std::cout.flush();
        }
    }
}

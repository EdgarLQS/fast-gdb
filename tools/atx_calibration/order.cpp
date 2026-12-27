#include "catalog_resolver.h"
#include "gdb_catalog.h"
#include "query_engine.h"
#include <chrono>
#include <iostream>
#include <string>
#include <vector>

using namespace explorgdb;

// The sparse full-width query builds a source mask. The first half-width
// query supplies the validated ATX cardinality for subsequent windows.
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
    std::cout << "cutoff,width,iteration,policy,ms,rows,atx_candidates,spatial_candidates,first,used_atx,path,estimated_spatial_rows,weighted_atx_rows\n";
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
                    const bool sparse_auto = k == 1 && cutoff == 1;
                    const bool expected_first = k == 2 || (sparse_auto &&
                        width >= 5 && width <= 500 && !(width == 500 && i == 0));
                    const auto& order = m.order_plan;
                    const bool mask_run = sparse_auto && width == 1000;
                    const bool wrong_mask = mask_run && r.execution_path !=
                        (i == 0 ? "spatial-where:cold-fused" : "spatial-where:source-mask");
                    if (r.status != QueryStatus::Ok || r.matched_fids != expected ||
                        wrong_mask || first != expected_first || (first && !m.used_attribute_index) ||
                        order.attribute_first() != expected_first ||
                        (sparse_auto && width == 500 && i == 0 && !m.used_attribute_index)) {
                        std::cerr << names[k] << " width=" << width << " cutoff=" << cutoff
                                  << " expected=" << expected.size() << " " << r.error
                                  << " " << explain_spatial_where(r) << '\n';
                        return 1;
                    }
                    std::cout << cutoff << ',' << width << ',' << i << ',' << names[k] << ','
                              << ms << ',' << expected.size() << ',' << m.attribute_candidate_count
                              << ',' << m.spatial_candidate_count << ',' << first << ','
                              << m.used_attribute_index << ',' << r.execution_path << ','
                              << order.spatial_rows << ',' << order.attribute_work_rows << '\n';
                    if (argc == 3) return 0; // First full-window sparse query in a fresh engine.
                }
            }
            std::cout.flush();
        }
    }
}

#include "catalog_resolver.h"
#include "gdb_catalog.h"
#include "query_engine.h"
#include <chrono>
#include <iostream>
#include <string>
#include <vector>

using namespace explorgdb;

int main(int argc, char** argv) {
    if (argc != 2 && (argc != 3 || std::string(argv[2]) != "--permuted")) return 2;
    const bool permuted = argc == 3;
    GdbCatalog catalog;
    if (!catalog.scan(argv[1])) return 2;
    CatalogResolver resolver(catalog);
    if (!resolver.load()) return 2;
    const auto layer = resolver.resolve("grid");
    if (!layer) return 2;
    QueryEngine engine(catalog, *layer);
    if (!engine.open()) return 2;
    std::cout << "width,cutoff,iteration,rows,total_ms,intersection_ms,method\n";
    for (int width : {500, 1000}) {
        for (int cutoff : {1, 100, 500, 900}) {
            QueryRequest q;
            q.kind = QueryKind::SpatialWhere;
            q.atx_policy = AtxPolicy::PreferIndex;
            q.xmax = width - 1;
            q.ymax = 999;
            q.where_clause = "score < " + std::to_string(cutoff);
            std::vector<RowSlot> expected;
            for (int i = 0; i < 1000000; ++i)
                if ((permuted ? (i * 317) % 1000 : i % 1000) < width && (i * 37 + i / 1000) % 1000 < cutoff)
                    expected.push_back(i);
            for (int i = 0; i < 7; ++i) {
                const auto start = std::chrono::steady_clock::now();
                const auto result = engine.query(q);
                const double ms = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - start).count();
                const auto& m = result.combined_metrics;
                if (result.status != QueryStatus::Ok || result.matched_fids != expected ||
                    !m.used_attribute_index) return 1;
#ifdef FAST_GDB_FID_P4_BASELINE
                const char* method = "linear";
#else
                const auto& method = m.intersection_method;
                if (permuted && width == 500 && cutoff == 100 &&
                    m.intersection_method != "bitmap") {
                    std::cerr << "Expected bitmap, got " << m.intersection_method << "\n";
                    return 1;
                }
#endif
                std::cout << width << ',' << cutoff << ',' << i << ',' << expected.size()
                          << ',' << ms << ',' << m.intersection_ms << ',' << method << '\n';
            }
        }
    }
}

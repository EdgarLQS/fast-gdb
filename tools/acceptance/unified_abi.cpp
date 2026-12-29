// Compile once with 1.0 headers and relink the same object against each runtime.
#include "unified.h"
#include <iostream>

int main(int argc, char** argv) {
    using namespace fast_gdb::unified;
    if (argc != 2) return 1;
    OpenOptions options;
    options.backend = BackendPreference::FastOnly;
    auto db = Dataset::open(argv[1], options);
    if (!db) return 2;
    auto layer = db.value().open_layer("roads");
    if (!layer) return 3;
    Query q;
    q.spatial_filter = Envelope{-180, -90, 180, 90};
    q.attribute_filter = "road_id >= 2";
    auto plan = layer.value().explain(q);
    if (!plan || plan.value().backend != Backend::FastGdb) return 4;
    auto cursor = layer.value().open_cursor(q);
    if (!cursor) return 5;
    if (cursor.value().query_report().execution_path.empty()) return 6;
    std::size_t rows = 0;
    while (true) {
        auto feature = cursor.value().next();
        if (!feature) return 7;
        if (!feature.value()) break;
        ++rows;
    }
    cursor.value().close();
    auto all = layer.value().read_all(q);
    if (!all || rows != 4 || all.value().features.size() != rows) return 8;
    std::cout << sizeof(Query) << ' ' << sizeof(QueryReport) << ' '
              << sizeof(QueryPlan) << ' ' << rows << '\n';
}

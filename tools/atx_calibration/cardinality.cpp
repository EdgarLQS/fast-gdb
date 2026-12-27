// Validate global WHERE estimates against generate.py's two million-row fixtures.
#include "catalog_resolver.h"
#include "gdb_catalog.h"
#include "query_engine.h"
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

using namespace explorgdb;

int main(int argc, char** argv) {
    const bool skew = argc == 3 && std::string(argv[2]) == "--skew-null";
    if (argc != 2 && !skew) return 2;
    GdbCatalog catalog;
    if (!catalog.scan(argv[1])) return 2;
    CatalogResolver resolver(catalog);
    if (!resolver.load()) return 2;
    const auto layer = resolver.resolve("grid");
    if (!layer) return 2;
    QueryEngine engine(catalog, *layer);
    if (!engine.open()) return 2;
    QueryRequest q;
    q.kind = QueryKind::SpatialWhere;
    q.atx_policy = AtxPolicy::AutoOrder;
    q.xmin = q.ymin = -1;
    q.xmax = q.ymax = 1000;
    q.sample_attribute_density = true;
    q.use_window_feedback = true;
    q.scan_workers = 4;
    struct Case { const char* clause; bool (*match)(int); };
    const Case cases[] = {
        {"score = 7", [](int x) { return x == 7; }},
        {"score = 7", [](int x) { return x == 7; }},
        {"score = 0", [](int x) { return x == 0; }},
        {"score = 0", [](int x) { return x == 0; }},
        {"score < 10", [](int x) { return x < 10; }},
        {"score <= 499", [](int x) { return x <= 499; }},
        {"score > 899", [](int x) { return x > 899; }},
        {"score >= 1000", [](int x) { return x >= 1000; }},
        {"score != 0", [](int x) { return x != 0; }},
        {"score IN (0,7,7,91)", [](int x) { return x == 0 || x == 7 || x == 91; }}
    };
    std::cout << "clause,actual,estimate,abs_error_pp,ndv,null_ratio,samples,cache_hit,build_ms,path\n";
    size_t iteration = 0;
    for (const auto& test : cases) {
        q.where_clause = test.clause;
        std::vector<RowSlot> expected;
        for (int i = skew ? 100000 : 0; i < 1000000; ++i) {
            const int value = skew && i < 700000 ? 0 : (i * 37 + i / 1000) % 1000;
            if (test.match(value)) expected.push_back(i);
        }
        const auto r = engine.query(q);
        const auto& stats = r.combined_metrics.attribute_estimate;
        const auto& plan = r.combined_metrics.order_plan;
        if (!iteration && r.combined_metrics.scan_workers_used != 4) return 11;
        if ((iteration == 0 && stats.observed_spatial_rows) ||
            (iteration == 1 && stats.observed_spatial_rows != 1000000u)) return 7;
        if (r.status != QueryStatus::Ok || r.matched_fids != expected ||
            stats.samples != 8192 || stats.cache_hit != (iteration != 0) ||
            !std::isfinite(stats.estimated_rows) || stats.estimated_rows < 0 ||
            stats.estimated_rows > 1000000 ||
            (iteration == 0 && r.execution_path != "spatial-where:cold-fused") ||
            (iteration == 1 && r.execution_path != "spatial-where:source-mask") ||
            (iteration == 2 && (!plan.from_sample || plan.attribute_first() == skew)) ||
            (iteration == 3 && (plan.from_sample || plan.attribute_rows != expected.size()))) {
            std::cerr << test.clause << " expected " << expected.size() << " got "
                      << r.matched_fids.size() << " " << r.error << " "
                      << explain_spatial_where(r) << '\n';
            return 1;
        }
        ++iteration;
        std::cout << '"' << test.clause << "\"," << expected.size() << ',' << stats.estimated_rows
                  << ',' << std::abs(stats.estimated_rows - expected.size()) / 10000.0
                  << ',' << stats.distinct_values << ',' << stats.null_ratio << ',' << stats.samples
                  << ',' << stats.cache_hit << ',' << stats.build_ms << ',' << r.execution_path << '\n';
    }
    {
        auto compound = q;
        compound.sample_joint_density = true;
        compound.where_clause = "(score BeTwEeN 7 AND 9 AND score != 8) OR score IN (7,91)";
        const auto result = engine.query(compound);
        std::vector<RowSlot> expected;
        for (int i = skew ? 700000 : 0; i < 1000000; ++i) {
            const int v = (i * 37 + i / 1000) % 1000;
            if (v == 7 || v == 9 || v == 91) expected.push_back(i);
        }
        if (result.status != QueryStatus::Ok || result.matched_fids != expected ||
            result.combined_metrics.attribute_estimate.window_samples != 8192) return 5;
        compound.where_clause = "score BETWEEN 7 AND";
        if (engine.query(compound).status == QueryStatus::Ok) return 6;
    }
    if (skew) {
        QueryRequest local = q;
        local.sample_joint_density = true;
        local.where_clause = "score = 0";
        local.ymin = 99.5;
        local.ymax = 299.5;
        const auto hot = engine.query(local);
        const auto& j = hot.combined_metrics.attribute_estimate;
        if (hot.status != QueryStatus::Ok || hot.matched_fids.size() != 200000 ||
            j.window_samples < 64 || j.joint_hits != j.window_samples ||
            std::abs(j.joint_rows - 200000) > 2000) return 3;
        local.ymin = -1;
        local.ymax = 99.5;
        const auto empty = engine.query(local);
        const auto& z = empty.combined_metrics.attribute_estimate;
        if (empty.status != QueryStatus::Ok || !empty.matched_fids.empty() ||
            z.window_samples < 64 || z.joint_hits) return 4;
    }
    const auto saved = engine.export_attribute_stats();
    if (saved.empty() || !engine.open()) return 2;
    auto stale = saved;
    stale[13] = stale[13] == '0' ? '1' : '0';
    auto modified = saved;
    const auto footer = modified.rfind('#');
    if (footer == std::string::npos || footer == 0) return 12;
    modified[footer - 1] = modified[footer - 1] == '1' ? '2' : '1';
    if (engine.import_attribute_stats(modified) ||
        engine.import_attribute_stats(saved.substr(0, saved.size() - 1)) ||
        engine.import_attribute_stats(stale) || engine.import_attribute_stats(saved + " junk") ||
        engine.import_attribute_stats(saved.substr(0, saved.size()/2)) ||
        !engine.import_attribute_stats(saved)) return 9;
    const auto restored = engine.query(q);
    if (restored.status != QueryStatus::Ok ||
        !restored.combined_metrics.attribute_estimate.cache_hit ||
        engine.export_attribute_stats() != saved) return 10;
    engine.clear_attribute_stats();
    if (!engine.open()) return 2;
    const auto reopened = engine.query(q);
    if (reopened.combined_metrics.attribute_estimate.observed_spatial_rows) return 8;
    return reopened.status == QueryStatus::Ok && reopened.combined_metrics.attribute_estimate.samples &&
        !reopened.combined_metrics.attribute_estimate.cache_hit ? 0 : 1;
}

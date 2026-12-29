// Build twice, once per reader, so peak resident memory is attributable.
#ifdef SCALE_OGR
#include <gdal.h>
#include <ogr_api.h>
#include <cpl_error.h>
#else
#include "catalog_resolver.h"
#include "gdb_catalog.h"
#include "query_engine.h"
#endif
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
#include <vector>
#ifdef __linux__
#include <sys/resource.h>
#endif

using Clock = std::chrono::steady_clock;
static double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
struct Window { const char* name; double x, y, right, top; int cutoff; };

int main(int argc, char** argv) {
    bool parallel = false;
    bool compare_atx = false;
    bool check_blocks = false;
    bool pan_loop = false;
    bool profile = false;
    int selectivity = 0;
    bool cold_window = false;
#ifndef SCALE_OGR
    if (argc == 5 && std::string(argv[3]) == "--selectivity") {
        const std::string value = argv[4];
        if (value != "1" && value != "10" && value != "90") return 2;
        selectivity = std::stoi(value);
    }
    parallel = argc == 4 && std::string(argv[3]) == "--parallel";
    profile = argc == 4 && std::string(argv[3]) == "--profile-pan";
    pan_loop = profile || (argc == 4 && std::string(argv[3]) == "--pan-loop");
    compare_atx = argc == 4 && std::string(argv[3]) == "--compare-atx";
    cold_window = argc == 4 && std::string(argv[3]) == "--cold-window";
    check_blocks = argc == 4 && std::string(argv[3]) == "--check-blocks";
#endif
    const bool check_wide = argc == 4 && std::string(argv[3]) == "--check-wide";
    if (argc != 3 && !parallel && !selectivity && !check_wide && !compare_atx && !check_blocks && !cold_window && !pan_loop) return 2;
    const std::string kind = argv[1];
    const bool wide = kind == "wide50" || kind == "wide100";
    if ((wide && argc != 3 && !check_wide) || (check_wide && !wide)) return 2;
    if (!wide && kind != "points" && kind != "lines" && kind != "parcels") return 2;
    const int height = kind == "points" ? 10000 : 1000;
    const double top = height * 10.0 - 0.5;
    std::vector<Window> windows = {
        {"first", -0.5,-0.5,9999.5,top,10},
        {"repeat", -0.5,-0.5,9999.5,top,10},
        {"pan1", 999.5,999.5,1999.5,1999.5,10},
        {"pan2", 1499.5,999.5,2499.5,1999.5,10},
        {"pan3", 1999.5,999.5,2999.5,1999.5,10},
        {"dense", 999.5,999.5,1999.5,1999.5,900},
        {"gap", 2,2,3,3,900},
        {"part", 7.25,0.10,7.50,0.25,900},
        {"vertex", 3.9,7.9,4.1,8.1,900},
        {"outside", -20,-20,-10,-10,900}
    };
    if (compare_atx) {
        windows.resize(2);
        windows.push_back({"forced", -0.5,-0.5,9999.5,top,10});
        windows.push_back({"control", -0.5,-0.5,9999.5,top,10});
    }
    if (check_blocks) {
        windows.resize(3);
        windows.push_back({"overflow", -0.5,999.5,7999.5,1999.5,900});
        // Two columns straddle block boundaries. The block unions select
        // 12.8% of slots even though only 0.2% are actual spatial matches.
        windows.push_back({"masked", 1589.5,-0.5,1609.5,top,10});
        windows.push_back({"fragmented", 1589.5,-0.5,1609.5,top,900});
        windows.push_back({"reopen", 999.5,999.5,1999.5,1999.5,10});
    }
    if (cold_window) {
        windows.erase(windows.begin(), windows.begin() + 2);
        windows.resize(3);
        windows.push_back({"expanded", -0.5,-0.5,9999.5,top,10});
        windows.push_back({"changed", 999.5,999.5,1999.5,1999.5,900});
    }
    if (pan_loop) {
        windows.resize(1);
        for (int i = 0; i < 180; ++i) {
            const double x = 50.0 * i - 0.5;
            windows.push_back({"pan", x, 999.5, x + 1000, 1999.5, 10});
        }
    }
    if (selectivity) {
        windows.resize(1);
        windows.front().cutoff = selectivity * 10;
        for (int i = 0; i < 41; ++i) {
            const double x = 50.0 * i - 0.5;
            windows.push_back({"slide", x, 999.5, x + 8000, 1999.5, selectivity * 10});
        }
        windows.push_back({"changed", -0.5, 999.5, 7999.5, 1999.5,
                           selectivity == 90 ? 10 : 900});
    }
    if (wide) {
        windows.clear();
        for (int i = 0; i <= 45; ++i) {
            const double x = 200.0 * i - 0.5;
            windows.push_back({i ? "wide" : "warmup", x, -0.5, x + 1000, 999.5, 100});
        }
    }
    if (check_wide) {
        windows.push_back({"compound", -0.5, -0.5, 999.5, 999.5, 100});
        windows.push_back({"forced", -0.5, -0.5, 999.5, 999.5, 100});
    }
    const auto start = Clock::now();
#ifdef SCALE_OGR
    GDALAllRegister();
    const char* drivers[] = {"OpenFileGDB", nullptr};
    auto ds = GDALOpenEx(argv[2], GDAL_OF_VECTOR, drivers, nullptr, nullptr);
    if (!ds) return 2;
    auto layer = GDALDatasetGetLayerByName(ds, "grid");
    if (!layer) return 2;
#else
    using namespace explorgdb;
    GdbCatalog catalog;
    if (!catalog.scan(argv[2])) return 2;
    CatalogResolver resolver(catalog);
    if (!resolver.load()) return 2;
    auto table = resolver.resolve("grid");
    if (!table) return 2;
    QueryEngine engine(catalog, *table);
    if (!engine.open()) return 2;
#endif
    const double open_ms = elapsed(start);
    std::cout << "layer,scenario,rows,open_ms,query_ms,peak_kib,path"
              << (selectivity ? ",scanned_candidates" : "")
              << (pan_loop ? ",candidate_lookup_ms" : "")
              << (profile ? ",profiled,candidates,where_tests,scan_ms,spatial_predicate_ms,where_ms,row_overhead_ms,sort_unique_ms" : "") << '\n';
    for (const auto& w : windows) {
        const bool compound = std::string(w.name) == "compound";
        std::string clause = "score < " + std::to_string(w.cutoff);
        if (compound) clause += " AND (col0 = 'sample' OR col8 >= 50008)";
        std::vector<uint64_t> ids;
        std::string path = "OpenFileGDB";
        const auto t = Clock::now();
#ifdef SCALE_OGR
        CPLErrorReset();
        OGR_L_SetSpatialFilterRect(layer, w.x, w.y, w.right, w.top);
        if (OGR_L_SetAttributeFilter(layer, clause.c_str()) != OGRERR_NONE) return 3;
        OGR_L_ResetReading(layer);
        while (auto item = OGR_L_GetNextFeature(layer)) {
            const auto fid = OGR_F_GetFID(item);
            OGR_F_Destroy(item);
            if (fid <= 0) return 3;
            ids.push_back(static_cast<uint64_t>(fid - 1));
        }
        if (CPLGetLastErrorType() >= CE_Failure) return 3;
#else
        const std::string scenario = w.name;
        if (scenario == "reopen" && !engine.open()) return 2;
        QueryRequest q;
        q.kind = QueryKind::SpatialWhere;
        q.xmin = w.x; q.ymin = w.y; q.xmax = w.right; q.ymax = w.top;
        q.where_clause = clause;
        q.atx_policy = std::string(w.name) == "forced"
            ? AtxPolicy::AttributeFirst : AtxPolicy::AutoOrder;
        q.sample_point_density = true;
        if (parallel) q.scan_workers = 4;
        q.profile_fused_scan = profile && scenario == "pan";
        auto result = engine.query(q);
        if (result.status != QueryStatus::Ok) {
            std::cerr << result.error << '\n';
            return 3;
        }
        ids = std::move(result.matched_fids);
        path = result.execution_path;
        if (pan_loop && scenario == "pan" && path != "spatial-where:scan-blocks") return 5;
        const auto& m = result.combined_metrics;
        if (parallel && scenario == "first" && m.scan_workers_used != 4) return 8;
        if (selectivity && path != (scenario == "first" ?
                "spatial-where:cold-fused" : "spatial-where:scan-blocks")) return 5;
        if (wide && !compound && (!m.fused_spatial_attribute_scan ||
                path != (scenario == "forced" ? "spatial-where:atx-first" :
                                                "spatial-where:spatial-candidates"))) return 5;
        if (m.fused_scan_profiled != q.profile_fused_scan) return 7;
        if (m.fused_scan_profiled) {
            const double sum = m.fused_spatial_predicate_ms + m.fused_where_ms + m.fused_row_overhead_ms;
            if (!std::isfinite(sum) || std::abs(sum - m.fused_candidate_scan_ms) > 1e-6 ||
                m.fused_row_overhead_ms < 0 || m.fused_sort_unique_ms < 0 ||
                m.attribute_tested > m.fused_candidate_count || m.attribute_tested < ids.size()) return 7;
        } else if (m.fused_spatial_predicate_ms || m.fused_where_ms ||
                   m.fused_row_overhead_ms || m.fused_sort_unique_ms) return 7;
        if (cold_window) {
            const std::string expected = scenario == "pan1" ? "spatial-where:cold-fused" :
                scenario == "expanded" ? "spatial-where:source-mask" : "spatial-where:scan-blocks";
            if (path != expected || result.combined_metrics.used_attribute_index ||
                result.combined_metrics.used_spatial_index) {
                std::cerr << scenario << " unexpected path " << path << '\n';
                return 5;
            }
        }
        if (check_blocks) {
            const bool blocks = path == "spatial-where:scan-blocks";
            if (blocks != (scenario == "pan1" || scenario == "overflow") ||
                (scenario == "masked" && path != "spatial-where:source-mask") ||
                // Partial line/polygon blocks must retain even WHERE misses
                // for spatial error reporting in this two-column window.
                (scenario == "masked" && kind != "points" && m.fused_candidate_count < 125000) ||
                ((blocks || scenario == "masked") && (!result.spatial_metrics.spx_bypassed ||
                            result.spatial_metrics.source_index_pages_read != 0 ||
                            result.combined_metrics.used_spatial_index ||
                            result.combined_metrics.used_attribute_index)) ||
                (scenario == "overflow" && result.spatial_metrics.candidate_count <= 65536) ||
                (scenario == "fragmented" && (!result.combined_metrics.used_spatial_index ||
                                             result.combined_metrics.used_attribute_index)) ||
                (scenario == "reopen" && !result.spatial_metrics.source_directory_hit)) {
                std::cerr << scenario << " unexpected path " << path << '\n';
                return 5;
            }
        }
#endif
        const double ms = elapsed(t);
#ifndef SCALE_OGR
        if (check_blocks && scenario == "overflow") {
            // Global pagination must not restart at each input batch.
            q.offset = 65530;
            q.limit = 32;
            const auto page = engine.query(q);
            if (ids.size() < q.offset + q.limit || page.status != QueryStatus::Ok ||
                page.execution_path != path || page.matched_fids.size() != q.limit ||
                !std::equal(page.matched_fids.begin(), page.matched_fids.end(),
                            ids.begin() + q.offset)) return 6;
        }
#endif
        long rss = -1;
#ifdef __linux__
        rusage usage{};
        if (!getrusage(RUSAGE_SELF, &usage)) rss = usage.ru_maxrss;
#endif
        std::sort(ids.begin(), ids.end());
        size_t n = 0;
        // Large windows lie between cells. Tiny probes touch only cell zero.
        if (w.right > 100) {
            for (int y = int((w.y + 0.5) / 10); y < int((w.top + 0.5) / 10); ++y)
                for (int x = int((w.x + 0.5) / 10); x < int((w.right + 0.5) / 10); ++x) {
                    const int i = y * 1000 + x;
                    if ((i * 37 + y) % 1000 >= w.cutoff) continue;
                    // col0 is absent on multiples of 11. col8 is always present there.
                    if (compound && i % 11 == 0 && i < 50000) continue;
                    if (n >= ids.size() || ids[n++] != static_cast<uint64_t>(i)) {
                        std::cerr << kind << ' ' << w.name << " expected slot " << i << '\n';
                        return 4;
                    }
                }
        } else {
            const std::string test = w.name;
            if ((test == "part" && kind == "parcels") ||
                (test == "vertex" && kind != "points")) {
                if (ids.empty() || ids[0] != 0) return 4;
                n = 1;
            }
        }
        if (n != ids.size()) {
            std::cerr << kind << ' ' << w.name << " expected " << n << " actual " << ids.size() << '\n';
            return 4;
        }
        std::cout << kind << ',' << w.name << ',' << n << ',' << open_ms << ','
                  << ms << ',' << rss << ',' << path;
#ifndef SCALE_OGR
        if (selectivity) std::cout << ',' << m.fused_candidate_count;
        if (pan_loop) std::cout << ',' << result.spatial_metrics.candidate_lookup_ms;
        if (profile) {
            std::cout << ',' << m.fused_scan_profiled << ',' << m.fused_candidate_count
                      << ',' << m.attribute_tested << ',' << m.fused_candidate_scan_ms
                      << ',' << m.fused_spatial_predicate_ms << ',' << m.fused_where_ms
                      << ',' << m.fused_row_overhead_ms << ',' << m.fused_sort_unique_ms;
        }
#endif
        std::cout << std::endl;
    }
#ifdef SCALE_OGR
    GDALClose(ds);
#endif
}

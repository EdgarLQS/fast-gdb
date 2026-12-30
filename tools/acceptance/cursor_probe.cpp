// One native cursor per process. The Python driver verifies returned FIDs.
#include "catalog_resolver.h"
#include "gdb_catalog.h"
#include "query_engine.h"
#include "stream_probe.h"
#include <chrono>
#include <iostream>
#include <string>
#include <vector>

using namespace explorgdb;
using Clock = std::chrono::steady_clock;

int main(int argc, char** argv) try {
    if (argc != 13 && argc != 14) return 2;
    const auto repeats = argc == 14 ? std::stoull(argv[13]) : 1ULL;
    if (!repeats || repeats > 10000) return 2;
    QueryRequest q;
    const std::string kind = argv[3];
    if (kind == "A") q.kind = QueryKind::SequentialScan;
    else if (kind == "W") q.kind = QueryKind::WhereClause;
    else if (kind == "S") q.kind = QueryKind::SpatialBbox;
    else if (kind == "C") q.kind = QueryKind::SpatialWhere;
    else return 2;
    q.xmin = std::stod(argv[4]);
    q.ymin = std::stod(argv[5]);
    q.xmax = std::stod(argv[6]);
    q.ymax = std::stod(argv[7]);
    q.where_clause = argv[8];
    q.offset = std::stoull(argv[9]);
    q.limit = std::stoull(argv[10]);
    const size_t page = std::stoull(argv[11]);
    const std::string mode = argv[12];
    if (argc == 14 && mode != "page" && mode != "atx-page") return 2;
    const bool audit = mode == "geometry-audit";
    if (audit) {
        if (kind != "A" || page || q.limit || q.offset) return 2;
        q.geometry_read_options.curve_policy = CurveReadPolicy::Linearize;
    }
    const bool stream = mode == "stream" || audit;
    if (stream) {
        if (q.offset || q.limit || (kind != "A" && kind != "W")) return 2;
        if (!page) q.field_projection = std::vector<size_t>{};
    } else if (!page || page > 10000 || (q.limit && q.limit != page)) return 2;
    else if (mode == "auto") q.atx_policy = AtxPolicy::AutoOrder;
    else if (mode == "atx-page" && kind == "C" && q.limit) q.atx_policy = AtxPolicy::AttributeFirst;
    else if (mode == "sorted") q.sort_fids = true;
    else if (mode == "projection" || mode == "forward") q.field_projection = std::vector<size_t>{};
    else if (mode != "native" && mode != "page") return 2;
    q.include_geometry = audit || (stream && page != 0);
    GdbCatalog catalog;
    if (!catalog.scan(argv[1])) return 3;
    CatalogResolver resolver(catalog);
    if (!resolver.load()) return 3;
    auto layer = resolver.resolve(argv[2]);
    if (!layer) return 3;
    QueryEngine engine(catalog, *layer);
    if (!engine.open()) return 3;

    if (audit) {
        auto cursor = engine.open_forward_cursor(q);
        if (cursor.query_result().status != QueryStatus::Ok) return 4;
        QueryFeature feature;
        size_t rows = 0;
        while (cursor.next(feature)) {
            ++rows;
            const auto& geometry = feature.geometry;
            if (geometry.status == GeometryStatus::Valid) {
                if (geometry.wkb.empty()) return 5;
            } else {
                std::cout << feature.fid + 1 << ' '
                          << static_cast<int>(geometry.status) << '\n';
            }
        }
        if (!cursor.error().empty()) return 6;
        std::cout << "rows " << rows << '\n';
        return std::cout ? 0 : 7;
    }
    if (stream) return stream_probe::run(engine, q, page);

    const auto run = [&]() -> int {
        std::vector<RowSlot> ids;
        ids.reserve(page);
        QueryFeature row;
        const auto start = Clock::now();
        auto cursor = (mode == "forward" || mode == "page" || mode == "atx-page") ? engine.open_forward_cursor(q) : engine.open_cursor(q);
        const auto opened = Clock::now();
        const auto& result = cursor.query_result();
        if (result.status != QueryStatus::Ok) {
            std::cerr << result.error;
            return 4;
        }
        const auto capacity = result.matched_fids.capacity();
        const auto size = result.matched_fids.size();
        bool found = cursor.next(row);
        const auto first = Clock::now();
        if (found) ids.push_back(row.fid);
        while (ids.size() < page && cursor.next(row)) ids.push_back(row.fid);
        const auto end = Clock::now();
        if ((q.limit && cursor.next(row)) || !cursor.error().empty()) return 5;
        auto ms = [start](Clock::time_point t) {
            return std::chrono::duration<double, std::milli>(t - start).count();
        };
        std::cout << result.execution_path << ' ' << ms(opened) << ' ' << ms(first)
                  << ' ' << ms(end) << ' ' << size << ' ' << capacity * sizeof(RowSlot)
                  << ' ' << result.combined_metrics.final_match_count << '\n';
        for (auto id : ids) std::cout << id + 1 << '\n';
        return 0;
    };
    for (unsigned long long i = 0; i < repeats; ++i) {
        const int status = run();
        if (status) return status;
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 2;
}

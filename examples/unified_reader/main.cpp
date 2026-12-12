#include <unified.h>

#include <iostream>
#include <utility>

int main(int argc, char** argv) {
    using namespace fast_gdb::unified;
    if (argc < 3 || argc > 4) {
        std::cerr << "Usage: read_features <dataset.gdb> <layer> [filter]\n";
        return 2;
    }
    const auto fail = [](const Error& error) {
        std::cerr << error.message << '\n';
        return 1;
    };

    auto dataset = Dataset::open(argv[1]);
    if (!dataset) return fail(dataset.error());
    auto layer = dataset.value().open_layer(argv[2]);
    if (!layer) return fail(layer.error());

    Query query;
    if (argc == 4) query.attribute_filter = argv[3];
    auto opened = layer.value().open_cursor(query);
    if (!opened) return fail(opened.error());
    auto cursor = std::move(opened).value();
    while (true) {
        auto next = cursor.next();
        if (!next) return fail(next.error());
        if (!next.value()) break;
        const auto& feature = *next.value();
        std::cout << "fid=" << feature.fid
                  << " wkb_bytes=" << feature.geometry.wkb.size() << '\n';
    }
    std::cout << "rows=" << cursor.query_report().feature_count << '\n';
    return 0;
}

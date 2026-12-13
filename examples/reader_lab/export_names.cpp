#include "reader_lab.h"

#include <cmath>
#include <iostream>
#include <sstream>
#include <variant>

using namespace fast_gdb::unified;

double coordinate(const char* text) {
    std::istringstream input(text);
    double value;
    if (!(input >> value) || !input.eof() || !std::isfinite(value)) {
        throw std::runtime_error(std::string("Invalid coordinate: ") + text);
    }
    return value;
}

// Projected features retain the column positions of the original schema.
std::size_t text_column(const LayerSchema& schema, const std::string& name) {
    for (std::size_t i = 0; i < schema.fields.size(); ++i) {
        const auto& field = schema.fields[i];
        if (field.name == name && field.type == FieldType::String) return i;
    }
    throw std::runtime_error("Expected a String field: " + name);
}

void write_row(Fid fid, const Field& field) {
    if (field.state == ValueState::Null) {
        std::cout << fid << ",1,\n";
        return;
    }
    if (field.state != ValueState::Value || !field.value) {
        throw std::runtime_error("Requested field is unset");
    }
    const auto& text = std::get<std::string>(*field.value);
    std::cout << fid << ",0,\"";
    for (char c : text) {
        if (c == '"') std::cout << '"';
        std::cout << c;
    }
    std::cout << "\"\n";
}

int main(int argc, char** argv) try {
    if (argc != 4 && argc != 5 && argc != 9) {
        std::cerr << "Usage: export_names <dataset.gdb> <layer-or-path> <text-field>"
                     " [filter [xmin ymin xmax ymax]]\n";
        return 2;
    }
    auto dataset = lab::checked(Dataset::open(argv[1]));
    auto layer = lab::open(dataset, argv[2]);
    const auto index = text_column(layer.schema(), argv[3]);

    Query query;
    query.projected_fields = {argv[3]};
    query.include_geometry = false;
    if (argc >= 5) query.attribute_filter = argv[4];
    if (argc == 9) {
        query.spatial_filter = Envelope{coordinate(argv[5]), coordinate(argv[6]),
                                        coordinate(argv[7]), coordinate(argv[8])};
    }

    auto plan = lab::checked(layer.explain(query));
    std::cerr << "plan=" << plan.execution_path << '\n';
    auto cursor = lab::checked(layer.open_cursor(query));
    std::cout.exceptions(std::ios::badbit | std::ios::failbit);
    std::cout << "fid,is_null,value\n";
    while (auto row = lab::checked(cursor.next())) {
        write_row(row->fid, row->fields.at(index));
    }
    std::cout.flush();
    const auto& report = cursor.query_report();
    std::cerr << "path=" << report.execution_path
              << " rows=" << report.feature_count << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

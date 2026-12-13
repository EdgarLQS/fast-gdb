#include "reader_lab.h"

#include <iostream>

using namespace fast_gdb::unified;

void list_paths(const Group& group) {
    for (const auto& layer : lab::checked(group.layers())) {
        std::cout << layer.path << '\n';
    }
    for (const auto& child : lab::checked(group.groups())) {
        list_paths(lab::checked(group.open_group(child.name)));
    }
}

const char* type_name(FieldType type) {
    switch (type) {
        case FieldType::Integer: return "Integer";
        case FieldType::Integer64: return "Integer64";
        case FieldType::Real: return "Real";
        case FieldType::String: return "String";
        case FieldType::Binary: return "Binary";
        case FieldType::Date: return "Date";
        case FieldType::Time: return "Time";
        case FieldType::DateTime: return "DateTime";
    }
    return "Unknown";
}

int main(int argc, char** argv) try {
    if (argc != 2 && argc != 3) {
        std::cerr << "Usage: inspect_gdb <dataset.gdb> [layer-or-path]\n";
        return 2;
    }
    auto dataset = lab::checked(Dataset::open(argv[1]));
    if (argc == 2) {
        list_paths(lab::checked(dataset.root_group()));
    } else {
        auto layer = lab::open(dataset, argv[2]);
        for (const auto& field : layer.schema().fields) {
            std::cout << field.name << ' ' << type_name(field.type) << '\n';
        }
        std::cout << "srs=" << layer.schema().srs_wkt << '\n';
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

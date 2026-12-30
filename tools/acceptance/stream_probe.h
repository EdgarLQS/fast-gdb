#pragma once

#include "query_engine.h"
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace stream_probe {
using namespace explorgdb;

template<class Bytes>
void hex_bytes(const Bytes& bytes) {
    constexpr char digits[] = "0123456789abcdef";
    for (unsigned char c : bytes) std::cout << digits[c >> 4] << digits[c & 15];
}

inline void field(FieldType type, const FieldValue& v) {
    if (std::holds_alternative<std::nullptr_t>(v)) {
        std::cout << 'n';
    } else if (type == FieldType::Int16 || type == FieldType::Int32 || type == FieldType::Int64) {
        std::cout << 'i';
        if (auto p = std::get_if<int32_t>(&v)) std::cout << *p;
        else std::cout << std::get<int64_t>(v);
    } else if (type == FieldType::Float32 || type == FieldType::Float64) {
        uint64_t bits;
        static_assert(sizeof(bits) == sizeof(double));
        std::memcpy(&bits, &std::get<double>(v), sizeof(bits));
        std::cout << 'd' << bits;
    } else if (type == FieldType::String || type == FieldType::XML) {
        std::cout << 's';
        hex_bytes(std::get<std::string>(v));
    } else if (type == FieldType::Binary) {
        std::cout << 'b';
        hex_bytes(std::get<std::vector<uint8_t>>(v));
    } else {
        throw std::runtime_error("unsupported sample field type");
    }
}

inline void sample(const GdbTableParser& table, const QueryFeature& row) {
    bool spatial = false;
    size_t index = 0;
    for (const auto& f : table.fields()) {
        const auto& value = row.record.field_values.at(index++);
        if (f.type == FieldType::ObjectId) continue;
        if (f.type == FieldType::Geometry) {
            spatial = true;
            continue;
        }
        std::cout << '\t';
        hex_bytes(f.name);
        std::cout << '=';
        field(f.type, value);
    }
    std::cout << '\t';
    if (!spatial || row.geometry.status == GeometryStatus::Null) std::cout << 'n';
    else if (!row.geometry.wkb.empty()) hex_bytes(row.geometry.wkb);
    else throw std::runtime_error("missing sample WKB");
}

inline long long peak_kib() {
#ifdef __linux__
    std::ifstream status("/proc/self/status");
    std::string key;
    while (status >> key) {
        long long peak;
        if (key == "VmHWM:" && status >> peak) return peak;
        std::getline(status, key);
    }
#endif
    return -1;
}

inline int run(QueryEngine& engine, const QueryRequest& q, size_t stride) {
    std::ios::sync_with_stdio(false);
    auto cursor = engine.open_forward_cursor(q);
    QueryFeature row;
    uint64_t count = 0;
    while (cursor.next(row)) {
        std::cout << row.fid + 1;
        if (stride && count % stride == 0) sample(*engine.table(), row);
        std::cout << '\n';
        if (!std::cout) return 5;
        ++count;
    }
    const auto& result = cursor.query_result();
    if (result.status != QueryStatus::Ok || !cursor.error().empty() || !result.matched_fids.empty()) {
        std::cerr << "forward stream failed: " << cursor.error() << '\n';
        return 5;
    }
    std::cout << "END\t" << count << '\t' << peak_kib() << std::endl;
    return std::cout ? 0 : 5;
}
} // namespace stream_probe

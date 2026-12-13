#pragma once

#include <unified.h>

#include <stdexcept>
#include <string>
#include <utility>

namespace lab {
namespace gdb = fast_gdb::unified;

// The examples stop on the first error. Applications that retry should inspect
// result.error().code before converting an error to an exception.
template<class T>
T checked(gdb::Result<T> result) {
    if (!result) throw std::runtime_error(result.error().message);
    return std::move(result).value();
}

inline gdb::Layer open(const gdb::Dataset& dataset, const std::string& name) {
    if (!name.empty() && name.front() == '/') {
        return checked(dataset.open_layer_by_path(name));
    }
    return checked(dataset.open_layer(name));
}
}  // namespace lab

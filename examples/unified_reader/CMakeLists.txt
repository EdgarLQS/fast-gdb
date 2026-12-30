cmake_minimum_required(VERSION 3.15)
project(unified_reader_example LANGUAGES CXX)

find_package(fast_gdb 1.1.0 CONFIG REQUIRED)
add_executable(read_features main.cpp)
target_link_libraries(read_features PRIVATE fast_gdb::unified)

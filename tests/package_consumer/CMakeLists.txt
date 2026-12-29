cmake_minimum_required(VERSION 3.15)
project(fast_gdb_package_consumer LANGUAGES CXX)

include(CTest)

set(FAST_GDB_CONSUMER_TARGET "linear" CACHE STRING
    "Installed fast-gdb Reader target to test: linear, hybrid, adaptive, or unified")
set_property(CACHE FAST_GDB_CONSUMER_TARGET PROPERTY STRINGS
             linear hybrid adaptive unified)

if(NOT FAST_GDB_CONSUMER_TARGET MATCHES "^(linear|hybrid|adaptive|unified)$")
    message(FATAL_ERROR
        "FAST_GDB_CONSUMER_TARGET must be linear, hybrid, adaptive, or unified; fast-gdb exports no Writer target")
endif()

find_package(fast_gdb 1.0.1 CONFIG REQUIRED)

add_executable(fast_gdb_package_consumer main.cpp)
target_link_libraries(fast_gdb_package_consumer PRIVATE
    fast_gdb::${FAST_GDB_CONSUMER_TARGET})
if(FAST_GDB_CONSUMER_TARGET STREQUAL "hybrid")
    target_compile_definitions(fast_gdb_package_consumer PRIVATE
        FAST_GDB_CONSUMER_HYBRID=1)
endif()
if(FAST_GDB_CONSUMER_TARGET STREQUAL "adaptive")
    target_compile_definitions(fast_gdb_package_consumer PRIVATE
        FAST_GDB_CONSUMER_ADAPTIVE=1)
endif()
if(FAST_GDB_CONSUMER_TARGET STREQUAL "unified")
    target_compile_definitions(fast_gdb_package_consumer PRIVATE
        FAST_GDB_CONSUMER_UNIFIED=1)
    # Exercise the documented example against the installed public headers.
    add_subdirectory(../../examples/unified_reader unified_reader)
    add_subdirectory(../../examples/reader_lab reader_lab)
    add_test(NAME unified_reader_example
        COMMAND read_features
            "${CMAKE_CURRENT_SOURCE_DIR}/../../test_data/gdb/acceptance_metadata.gdb"
            root_points "point_id >= 2")
    set_tests_properties(unified_reader_example PROPERTIES
        PASS_REGULAR_EXPRESSION "rows=3")
endif()

add_test(NAME fast_gdb_package_consumer
         COMMAND fast_gdb_package_consumer)

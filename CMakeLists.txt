cmake_minimum_required(VERSION 3.15)
project(fast_gdb VERSION 1.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CTest)

option(ENABLE_COVERAGE "Enable code coverage with gcov/lcov" OFF)
option(FAST_GDB_WITH_GDAL
       "Build GDAL-backed Reader components and compatibility tests" ON)
option(FAST_GDB_BUILD_TOOLS "Build command-line validation tools" ON)
option(FAST_GDB_ENABLE_BLOCK_AVX2 "Try experimental AVX2 spatial block filtering on supported CPUs" OFF)
option(FAST_GDB_BUILD_FULL_TESTS
       "Build the complete FileGDB Reader test suite" ON)
option(FAST_GDB_BUILD_ADAPTIVE_READER
       "Build the coordinated Adaptive Reader" OFF)
option(FAST_GDB_BUILD_UNIFIED
       "Build the source-neutral unified Reader facade" ON)
option(FAST_GDB_BUILD_GDAL_DRIVER
       "Build the read-only FastFileGDB GDAL plugin" ${FAST_GDB_WITH_GDAL})
option(FAST_GDB_SINGLE_SHARED
       "Install only the shared runtime (single fast_gdb library) instead of also exporting internal static libraries" OFF)

set(FAST_GDB_CURVE_BACKEND "BUILTIN" CACHE STRING
    "Default curve backend: REJECT, BUILTIN, or GDAL")
set_property(CACHE FAST_GDB_CURVE_BACKEND PROPERTY STRINGS
             REJECT BUILTIN GDAL)
set(FAST_GDB_GEOMETRY_OUTPUT "STANDARD_WKB" CACHE STRING
    "Default geometry output: STANDARD_WKB, NATIVE_CURVE_WKB, or DEBUG_WKT")
set_property(CACHE FAST_GDB_GEOMETRY_OUTPUT PROPERTY STRINGS
             STANDARD_WKB NATIVE_CURVE_WKB DEBUG_WKT)

string(TOUPPER "${FAST_GDB_CURVE_BACKEND}" FAST_GDB_CURVE_BACKEND)
string(TOUPPER "${FAST_GDB_GEOMETRY_OUTPUT}" FAST_GDB_GEOMETRY_OUTPUT)
if(NOT FAST_GDB_CURVE_BACKEND MATCHES "^(REJECT|BUILTIN|GDAL)$")
    message(FATAL_ERROR
        "FAST_GDB_CURVE_BACKEND must be REJECT, BUILTIN, or GDAL")
endif()
if(NOT FAST_GDB_GEOMETRY_OUTPUT MATCHES
       "^(STANDARD_WKB|NATIVE_CURVE_WKB|DEBUG_WKT)$")
    message(FATAL_ERROR
        "FAST_GDB_GEOMETRY_OUTPUT must be STANDARD_WKB, NATIVE_CURVE_WKB, or DEBUG_WKT")
endif()
if(FAST_GDB_CURVE_BACKEND STREQUAL "GDAL" AND NOT FAST_GDB_WITH_GDAL)
    message(FATAL_ERROR
        "FAST_GDB_CURVE_BACKEND=GDAL requires FAST_GDB_WITH_GDAL=ON")
endif()
if(FAST_GDB_GEOMETRY_OUTPUT STREQUAL "NATIVE_CURVE_WKB" AND
   NOT FAST_GDB_WITH_GDAL)
    message(FATAL_ERROR
        "NATIVE_CURVE_WKB requires FAST_GDB_WITH_GDAL=ON")
endif()
if(FAST_GDB_BUILD_ADAPTIVE_READER AND NOT FAST_GDB_WITH_GDAL)
    message(FATAL_ERROR
        "FAST_GDB_BUILD_ADAPTIVE_READER=ON requires FAST_GDB_WITH_GDAL=ON")
endif()
if(FAST_GDB_BUILD_GDAL_DRIVER AND NOT FAST_GDB_WITH_GDAL)
    message(FATAL_ERROR
        "FAST_GDB_BUILD_GDAL_DRIVER=ON requires FAST_GDB_WITH_GDAL=ON")
endif()
if(FAST_GDB_BUILD_GDAL_DRIVER AND NOT FAST_GDB_BUILD_UNIFIED)
    message(FATAL_ERROR
        "FAST_GDB_BUILD_GDAL_DRIVER=ON requires FAST_GDB_BUILD_UNIFIED=ON")
endif()

if(ENABLE_COVERAGE)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        add_compile_options(--coverage -fprofile-arcs -ftest-coverage)
        add_link_options(--coverage)
    else()
        message(WARNING "Coverage flags are only configured for GCC/Clang")
    endif()
endif()

function(fast_gdb_enable_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /wd4100 /wd4244)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra
                               -Wpedantic -Wno-unused-result)
    endif()
endfunction()

function(fast_gdb_apply_geometry_configuration target)
    if(FAST_GDB_CURVE_BACKEND STREQUAL "REJECT")
        target_compile_definitions(${target} PUBLIC
            FAST_GDB_CURVE_BACKEND_REJECT=1)
    elseif(FAST_GDB_CURVE_BACKEND STREQUAL "GDAL")
        target_compile_definitions(${target} PUBLIC
            FAST_GDB_CURVE_BACKEND_GDAL=1)
    else()
        target_compile_definitions(${target} PUBLIC
            FAST_GDB_CURVE_BACKEND_BUILTIN=1)
    endif()

    if(FAST_GDB_GEOMETRY_OUTPUT STREQUAL "DEBUG_WKT")
        target_compile_definitions(${target} PUBLIC
            FAST_GDB_GEOMETRY_OUTPUT_DEBUG_WKT=1)
    elseif(FAST_GDB_GEOMETRY_OUTPUT STREQUAL "NATIVE_CURVE_WKB")
        target_compile_definitions(${target} PUBLIC
            FAST_GDB_GEOMETRY_OUTPUT_NATIVE_CURVE_WKB=1)
    else()
        target_compile_definitions(${target} PUBLIC
            FAST_GDB_GEOMETRY_OUTPUT_STANDARD_WKB=1)
    endif()
endfunction()

set(FAST_GDB_GDAL_TARGET "")
if(FAST_GDB_WITH_GDAL)
    find_package(GDAL REQUIRED)
    if(TARGET GDAL::GDAL)
        set(FAST_GDB_GDAL_TARGET GDAL::GDAL)
    else()
        add_library(fast_gdb_gdal_dependency INTERFACE)
        target_include_directories(fast_gdb_gdal_dependency INTERFACE
                                   ${GDAL_INCLUDE_DIRS} ${GDAL_INCLUDE_DIR})
        target_link_libraries(fast_gdb_gdal_dependency INTERFACE
                              ${GDAL_LIBRARIES} ${GDAL_LIBRARY})
        set(FAST_GDB_GDAL_TARGET fast_gdb_gdal_dependency)
    endif()
endif()

set(_fast_gdb_default_build_id
    "${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}-${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}")
if(FAST_GDB_WITH_GDAL)
    string(APPEND _fast_gdb_default_build_id "-gdal-${GDAL_VERSION}")
endif()
set(FAST_GDB_BUILD_ID "${_fast_gdb_default_build_id}" CACHE STRING
    "Runtime/plugin compatibility build identifier")
unset(_fast_gdb_default_build_id)

# ===== Optional read-only GDAL plugin =====
if(FAST_GDB_BUILD_GDAL_DRIVER)
    add_library(gdal_FastFileGDB MODULE
        src/fast_gdb/gdal_driver/fastfilegdb_driver.cpp)
    target_include_directories(gdal_FastFileGDB PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/unified)
    target_link_libraries(gdal_FastFileGDB PRIVATE
        fast_gdb_runtime ${FAST_GDB_GDAL_TARGET})
    target_compile_features(gdal_FastFileGDB PRIVATE cxx_std_17)
    target_compile_definitions(gdal_FastFileGDB PRIVATE
        FAST_GDB_RUNTIME_VERSION="${PROJECT_VERSION}"
        FAST_GDB_PLUGIN_BUILD_ID="${FAST_GDB_BUILD_ID}")
    set_target_properties(gdal_FastFileGDB PROPERTIES
        PREFIX ""
        OUTPUT_NAME "gdal_FastFileGDB")
    if(APPLE)
        # @loader_path/../.. finds libfast_gdb_runtime in ../lib. GDAL is
        # resolved through @rpath (rewritten at install time) and the search
        # entries below; keep the plugin's own directory too.
        set_target_properties(gdal_FastFileGDB PROPERTIES
            INSTALL_RPATH "@loader_path/../..;@loader_path")
    elseif(UNIX)
        set_target_properties(gdal_FastFileGDB PROPERTIES
            INSTALL_RPATH "$ORIGIN/../..")
    endif()
    fast_gdb_enable_warnings(gdal_FastFileGDB)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# ===== Portable geometry core =====
set(FAST_GDB_GEOMETRY_SOURCES
    src/fast_gdb/reader/geometry/curve_geometry.cpp
    src/fast_gdb/reader/geometry/curve_sampling.cpp
    src/fast_gdb/reader/geometry/gdb_geometry.cpp
    src/fast_gdb/reader/geometry/gdb_geometry_model.cpp
    src/fast_gdb/reader/geometry/gdb_geometry_cursor.cpp
    src/fast_gdb/reader/geometry/polygon_topology.cpp
    src/fast_gdb/reader/geometry/spatial_predicate.cpp
    src/fast_gdb/reader/geometry/wkb_reader.cpp
    src/fast_gdb/reader/geometry/wkb_writer.cpp
    src/fast_gdb/reader/geometry/wkt_writer.cpp)
add_library(fast_gdb_geometry STATIC ${FAST_GDB_GEOMETRY_SOURCES})
target_include_directories(fast_gdb_geometry PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/geometry
    ${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/common)
target_compile_features(fast_gdb_geometry PUBLIC cxx_std_17)
fast_gdb_apply_geometry_configuration(fast_gdb_geometry)
fast_gdb_enable_warnings(fast_gdb_geometry)

# ===== Shared FileGDB Reader infrastructure =====
set(FAST_GDB_COMMON_SOURCES
    src/fast_gdb/common/binary_reader.cpp
    src/fast_gdb/common/explorgdb_types.cpp
    src/fast_gdb/common/ole_date.cpp
    src/fast_gdb/common/utf16.cpp
    src/fast_gdb/common/varint.cpp)
set(FAST_GDB_READER_API_SOURCES
    src/fast_gdb/reader/api/capability_report.cpp
    src/fast_gdb/reader/api/feature_cursor.cpp
    src/fast_gdb/reader/api/reader.cpp)
set(FAST_GDB_READER_FORMAT_SOURCES
    third_party/pugixml/src/pugixml.cpp
    src/fast_gdb/reader/format/catalog_resolver.cpp
    src/fast_gdb/reader/format/gdb_catalog.cpp
    src/fast_gdb/reader/format/gdb_table.cpp
    src/fast_gdb/reader/format/gdb_table_feature.cpp
    src/fast_gdb/reader/format/gdb_table_feature_contract.cpp
    src/fast_gdb/reader/format/gdb_table_field_scan.cpp
    src/fast_gdb/reader/format/gdb_table_geometry.cpp
    src/fast_gdb/reader/format/gdb_table_geometry_scan.cpp
    src/fast_gdb/reader/format/gdb_table_geometry_scan_io.cpp
    src/fast_gdb/reader/format/gdb_table_peek.cpp
    src/fast_gdb/reader/format/gdb_table_record.cpp
    src/fast_gdb/reader/format/gdb_table_records.cpp
    src/fast_gdb/reader/format/gdb_tablx.cpp
    src/fast_gdb/reader/format/gdb_tablx_cache.cpp
    src/fast_gdb/reader/format/metadata_reader.cpp
    src/fast_gdb/reader/format/metadata_reader_xml_helpers.cpp
    src/fast_gdb/reader/format/metadata_reader_spatial_layer.cpp
    src/fast_gdb/reader/format/metadata_reader_inspection.cpp
    src/fast_gdb/reader/format/metadata_reader_relationships.cpp
    src/fast_gdb/reader/format/metadata_reader_catalog.cpp
    src/fast_gdb/reader/format/file_stamp.cpp)
set(FAST_GDB_READER_INDEX_SOURCES
    src/fast_gdb/reader/index/gdb_attribute_index.cpp
    src/fast_gdb/reader/index/gdb_attribute_index_query.cpp
    src/fast_gdb/reader/index/gdb_attribute_value_cache.cpp
    src/fast_gdb/reader/index/gdb_indexes.cpp
    src/fast_gdb/reader/index/gdb_spatial_index.cpp
    src/fast_gdb/reader/index/gdb_spatial_source_directory.cpp
    src/fast_gdb/reader/index/gdb_spatial_source_index.cpp
    src/fast_gdb/reader/index/gdb_spatial_source_cache.cpp
    src/fast_gdb/reader/index/gdb_spatial_source_table.cpp)
set(FAST_GDB_READER_QUERY_SOURCES
    src/fast_gdb/reader/query/query_engine.cpp
    src/fast_gdb/reader/query/query_engine_combined.cpp
    src/fast_gdb/reader/query/query_engine_attributes.cpp
    src/fast_gdb/reader/query/query_engine_scan.cpp
    src/fast_gdb/reader/query/query_engine_geometry.cpp
    src/fast_gdb/reader/query/query_where_internal.cpp
    src/fast_gdb/reader/query/query_where_compile.cpp
    src/fast_gdb/reader/query/query_where_eval.cpp)
set(FAST_GDB_READER_IO_SOURCES
    src/fast_gdb/reader/io/mapped_byte_source.cpp
    src/fast_gdb/reader/io/windows_posix_compat.cpp)
set(FAST_GDB_READER_SOURCES
    ${FAST_GDB_STORAGE_SOURCES}
    ${FAST_GDB_READER_API_SOURCES}
    ${FAST_GDB_READER_FORMAT_SOURCES}
    ${FAST_GDB_READER_INDEX_SOURCES}
    ${FAST_GDB_READER_QUERY_SOURCES}
    ${FAST_GDB_READER_IO_SOURCES})
set(FAST_GDB_READER_INCLUDE_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/api
    ${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/format
    ${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/geometry
    ${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/index
    ${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/query
    ${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/io)
add_library(fast_gdb_common STATIC ${FAST_GDB_COMMON_SOURCES})
target_include_directories(fast_gdb_common PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/common)
target_compile_features(fast_gdb_common PUBLIC cxx_std_17)
fast_gdb_enable_warnings(fast_gdb_common)

add_library(fast_gdb_internal STATIC ${FAST_GDB_READER_SOURCES})
target_include_directories(fast_gdb_internal PUBLIC
    ${FAST_GDB_READER_INCLUDE_DIRS})
target_include_directories(fast_gdb_internal PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pugixml/src)
find_package(Threads REQUIRED)
target_link_libraries(fast_gdb_internal PUBLIC
    fast_gdb_common fast_gdb_geometry Threads::Threads)
target_compile_features(fast_gdb_internal PUBLIC cxx_std_17)
if(FAST_GDB_ENABLE_BLOCK_AVX2)
    target_compile_definitions(fast_gdb_internal PUBLIC FAST_GDB_ENABLE_BLOCK_AVX2)
endif()
fast_gdb_enable_warnings(fast_gdb_internal)

if(FAST_GDB_BUILD_TOOLS)
    add_executable(fast_gdb_atx_benchmark EXCLUDE_FROM_ALL
        tools/atx_calibration/benchmark.cpp)
    target_link_libraries(fast_gdb_atx_benchmark PRIVATE fast_gdb_internal)
    add_executable(fast_gdb_window_benchmark EXCLUDE_FROM_ALL
        tools/atx_calibration/windows.cpp)
    target_link_libraries(fast_gdb_window_benchmark PRIVATE fast_gdb_internal)
    add_executable(fast_gdb_order_benchmark EXCLUDE_FROM_ALL
        tools/atx_calibration/order.cpp)
    target_link_libraries(fast_gdb_order_benchmark PRIVATE fast_gdb_internal)

    add_executable(fast_gdb_cardinality EXCLUDE_FROM_ALL tools/atx_calibration/cardinality.cpp)
    target_link_libraries(fast_gdb_cardinality PRIVATE fast_gdb_internal)

    add_executable(fast_gdb_parity EXCLUDE_FROM_ALL tools/acceptance/parity.cpp)
    target_link_libraries(fast_gdb_parity PRIVATE fast_gdb_internal)
    add_executable(fast_gdb_cursor_probe EXCLUDE_FROM_ALL tools/acceptance/cursor_probe.cpp)
    target_link_libraries(fast_gdb_cursor_probe PRIVATE fast_gdb_internal)

    add_executable(fast_gdb_release_check tools/atx_calibration/release_check.cpp)
    target_link_libraries(fast_gdb_release_check PRIVATE fast_gdb_internal)
    if(BUILD_TESTING)
        add_test(NAME unified.optimizer-release-check
            COMMAND fast_gdb_release_check
                "${CMAKE_CURRENT_SOURCE_DIR}/test_data/gdb/acceptance_metadata.gdb"
                roads -180 -90 180 90 "road_id >= 2" 4)
    endif()

    add_executable(fast_gdb_scale EXCLUDE_FROM_ALL tools/scale/scale.cpp)
    target_link_libraries(fast_gdb_scale PRIVATE fast_gdb_internal)
    if(FAST_GDB_WITH_GDAL)
        add_executable(fast_gdb_scale_ogr EXCLUDE_FROM_ALL tools/scale/scale.cpp)
        target_compile_definitions(fast_gdb_scale_ogr PRIVATE SCALE_OGR)
        target_link_libraries(fast_gdb_scale_ogr PRIVATE ${FAST_GDB_GDAL_TARGET})
    endif()
    foreach(tool IN ITEMS fid_sets fid_query)
        add_executable(fast_gdb_${tool} EXCLUDE_FROM_ALL tools/atx_calibration/${tool}.cpp)
        target_link_libraries(fast_gdb_${tool} PRIVATE fast_gdb_internal)
    endforeach()
endif()

# These static libraries are linked into the shared runtime and GDAL module.
set_target_properties(
    fast_gdb_geometry fast_gdb_common fast_gdb_internal
    PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(fast_gdb_linear INTERFACE)
if(FAST_GDB_SINGLE_SHARED AND FAST_GDB_BUILD_UNIFIED)
    # Single shared library form: symbols live in the runtime, while reader
    # headers remain installed so the linear surface still type-checks.
    target_link_libraries(fast_gdb_linear INTERFACE fast_gdb_runtime)
else()
    target_link_libraries(fast_gdb_linear INTERFACE fast_gdb_internal)
endif()

# ===== Source-neutral unified Reader runtime =====
if(FAST_GDB_BUILD_UNIFIED)
    find_package(Threads REQUIRED)
    add_library(fast_gdb_runtime SHARED
        src/fast_gdb/adaptive/adaptive_coordination.cpp
        src/fast_gdb/unified/routing.cpp
        src/fast_gdb/unified/unified_helpers.cpp
        src/fast_gdb/unified/unified_groups.cpp
        src/fast_gdb/unified/unified_layer_cache.cpp
        src/fast_gdb/unified/unified_mapping.cpp
        src/fast_gdb/unified/unified_mapping_feature.cpp
        src/fast_gdb/unified/unified_mapping_schema.cpp
        src/fast_gdb/unified/unified_fast.cpp
        src/fast_gdb/unified/unified_backend.cpp
        src/fast_gdb/unified/unified_dataset.cpp
        src/fast_gdb/unified/unified_facade.cpp)
    target_include_directories(fast_gdb_runtime PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/unified)
    target_include_directories(fast_gdb_runtime PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/adaptive)
    target_link_libraries(fast_gdb_runtime PRIVATE fast_gdb_internal)
    target_link_libraries(fast_gdb_runtime PRIVATE Threads::Threads)
    if(MSVC)
        target_compile_definitions(fast_gdb_internal PRIVATE FAST_GDB_EXPORT_READER)
        target_compile_definitions(fast_gdb_geometry PRIVATE FAST_GDB_EXPORT_READER)
        # Load the annotated objects even when only external Reader consumers
        # reference their functions.
        target_link_options(fast_gdb_runtime PRIVATE
            "/WHOLEARCHIVE:$<TARGET_FILE:fast_gdb_internal>"
            "/WHOLEARCHIVE:$<TARGET_FILE:fast_gdb_geometry>")
    endif()
    target_compile_features(fast_gdb_runtime PUBLIC cxx_std_17)
    target_compile_definitions(fast_gdb_runtime PRIVATE
        FAST_GDB_RUNTIME_BUILD=1
        FAST_GDB_BUILD_ID="${FAST_GDB_BUILD_ID}")
    if(FAST_GDB_WITH_GDAL)
        target_sources(fast_gdb_runtime PRIVATE
            src/fast_gdb/unified/unified_gdal.cpp
            src/fast_gdb/unified/unified_gdal_schema.cpp)
        target_compile_definitions(fast_gdb_runtime PUBLIC
            FAST_GDB_UNIFIED_WITH_GDAL=1)
        target_link_libraries(fast_gdb_runtime PRIVATE
            ${FAST_GDB_GDAL_TARGET})
    endif()
    if(APPLE)
        set_target_properties(fast_gdb_runtime PROPERTIES
            INSTALL_RPATH "@loader_path;@loader_path/../lib")
    endif()
    # Design §9.3: only FAST_GDB_RUNTIME_API declarations are exported. POSIX
    # defaults to default visibility; Windows exports via dllexport already.
    # Applies to the runtime target only. fast_gdb_internal must keep its
    # default visibility: on Darwin the static archive members it supplies to
    # the shared library (the Reader API) remain undefined elsewhere in the
    # link unit and are resolved from the archive at image load time, which a
    # hidden-visibility archive cannot do without breaking consumers.
    if(NOT WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        set_target_properties(fast_gdb_runtime PROPERTIES
            CXX_VISIBILITY_PRESET hidden
            VISIBILITY_INLINES_HIDDEN ON)
    endif()
    fast_gdb_enable_warnings(fast_gdb_runtime)

    add_library(fast_gdb_unified INTERFACE)
    target_link_libraries(fast_gdb_unified INTERFACE fast_gdb_runtime)
endif()

# ===== Optional GDAL-backed Reader fallback =====
if(FAST_GDB_WITH_GDAL)
    add_library(fast_gdb_curve_gdal STATIC
        src/fast_gdb/curve_gdal/gdal_curve_backend.cpp)
    target_include_directories(fast_gdb_curve_gdal PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/curve_gdal
        ${FAST_GDB_READER_INCLUDE_DIRS})
    target_link_libraries(fast_gdb_curve_gdal PUBLIC
        fast_gdb_internal ${FAST_GDB_GDAL_TARGET})
    target_compile_features(fast_gdb_curve_gdal PUBLIC cxx_std_17)
    fast_gdb_enable_warnings(fast_gdb_curve_gdal)

    add_library(fast_gdb_hybrid INTERFACE)
    if(FAST_GDB_SINGLE_SHARED AND FAST_GDB_BUILD_UNIFIED)
        target_link_libraries(fast_gdb_hybrid INTERFACE fast_gdb_runtime)
        # Fold the curve backend into the runtime.
        target_sources(fast_gdb_runtime PRIVATE
            src/fast_gdb/curve_gdal/gdal_curve_backend.cpp)
        target_include_directories(fast_gdb_runtime PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/curve_gdal)
    else()
        target_link_libraries(fast_gdb_hybrid INTERFACE fast_gdb_curve_gdal)
    endif()
endif()

# ===== Optional coordinated Adaptive Reader =====
if(FAST_GDB_BUILD_ADAPTIVE_READER)
    find_package(Threads REQUIRED)
    set(FAST_GDB_ADAPTIVE_SOURCES
        src/fast_gdb/adaptive/adaptive_backends.cpp
        src/fast_gdb/adaptive/adaptive_fast_backend.cpp
        src/fast_gdb/adaptive/adaptive_gdal_backend.cpp
        src/fast_gdb/adaptive/adaptive_session.cpp)
    if(NOT FAST_GDB_BUILD_UNIFIED)
        list(APPEND FAST_GDB_ADAPTIVE_SOURCES
            src/fast_gdb/adaptive/adaptive_coordination.cpp)
    endif()
    add_library(fast_gdb_adaptive STATIC ${FAST_GDB_ADAPTIVE_SOURCES})
    target_include_directories(fast_gdb_adaptive PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/adaptive
        ${FAST_GDB_READER_INCLUDE_DIRS})
    target_link_libraries(fast_gdb_adaptive PUBLIC
        fast_gdb_internal ${FAST_GDB_GDAL_TARGET} Threads::Threads)
    if(FAST_GDB_BUILD_UNIFIED AND NOT FAST_GDB_SINGLE_SHARED)
        # O5 contract: fold the adaptive implementation into the shared runtime
        # so the package ships one runtime library. Static libraries are not
        # PIC by default, so the objects must be position independent before
        # they are linked into the shared runtime. The static library stays
        # installed for source compatibility and is left out of the export set.
        set_target_properties(fast_gdb_adaptive PROPERTIES
            POSITION_INDEPENDENT_CODE ON)
        target_sources(fast_gdb_runtime PRIVATE
            $<TARGET_OBJECTS:fast_gdb_adaptive>)
        set(FAST_GDB_ADAPTIVE_EXPORTED FALSE)
    endif()
    target_compile_features(fast_gdb_adaptive PUBLIC cxx_std_17)
    fast_gdb_enable_warnings(fast_gdb_adaptive)
endif()

if(FAST_GDB_BUILD_TOOLS)
    add_executable(explorgdb_cli
        src/fast_gdb/reader/cli/explorgdb_cli.cpp)
    target_link_libraries(explorgdb_cli PRIVATE fast_gdb_internal)
    fast_gdb_enable_warnings(explorgdb_cli)
endif()

# ===== Tests =====
if(BUILD_TESTING)
    set(FAST_GDB_TEST_INCLUDE_DIRS
        tests
        tests/fast_gdb
        tests/fast_gdb/fixtures
        tests/fast_gdb/integration/gdal_parity/support)
    set(FAST_GDB_COMMON_TEST_SOURCES
        tests/fast_gdb/common/test_binary_reader.cpp
        tests/fast_gdb/common/test_ole_date.cpp
        tests/fast_gdb/common/test_utf16.cpp
        tests/fast_gdb/common/test_varint.cpp)
    set(FAST_GDB_READER_API_TEST_SOURCES
        tests/fast_gdb/reader/api/test_capability_report.cpp
        tests/fast_gdb/reader/api/test_feature_cursor.cpp
        tests/fast_gdb/reader/api/test_reader.cpp)
    set(FAST_GDB_READER_FORMAT_TEST_SOURCES
        tests/fast_gdb/reader/format/test_catalog.cpp
        tests/fast_gdb/reader/format/test_catalog_index_metadata_cache.cpp
        tests/fast_gdb/reader/format/test_catalog_resolver.cpp
        tests/fast_gdb/reader/format/test_corrupt_input_conformance.cpp
        tests/fast_gdb/reader/format/test_datetime_offset_before_geometry.cpp
        tests/fast_gdb/reader/format/test_field_layout.cpp
        tests/fast_gdb/reader/format/test_file_stamp.cpp
        tests/fast_gdb/reader/format/test_full_audit.cpp
        tests/fast_gdb/reader/format/test_gdb_tablx_cache.cpp
        tests/fast_gdb/reader/format/test_gdbtable.cpp
        tests/fast_gdb/reader/format/test_gdbtablx.cpp
        tests/fast_gdb/reader/format/test_metadata_contracts.cpp
        tests/fast_gdb/reader/format/test_metadata_reader.cpp
        tests/fast_gdb/reader/format/test_nullable_bitmap_compat.cpp
        tests/fast_gdb/reader/format/test_synthetic.cpp)
    set(FAST_GDB_READER_GEOMETRY_TEST_SOURCES
        tests/fast_gdb/reader/geometry/test_curve_geometry.cpp
        tests/fast_gdb/reader/geometry/test_geometry.cpp
        tests/fast_gdb/reader/geometry/test_geometry_contracts.cpp
        tests/fast_gdb/reader/geometry/test_geometry_model.cpp
        tests/fast_gdb/reader/geometry/test_geometry_writer_exact.cpp
        tests/fast_gdb/reader/geometry/test_wkb_to_wkt.cpp)
    set(FAST_GDB_READER_INDEX_TEST_SOURCES
        tests/fast_gdb/reader/index/test_gdb_attribute_index.cpp
        tests/fast_gdb/reader/index/test_gdb_attribute_index_safety.cpp
        tests/fast_gdb/reader/index/test_gdb_attribute_value_cache.cpp
        tests/fast_gdb/reader/index/test_gdb_spatial_index.cpp
        tests/fast_gdb/reader/index/test_gdb_spatial_source_directory.cpp
        tests/fast_gdb/reader/index/test_gdb_spatial_source_index.cpp
        tests/fast_gdb/reader/index/test_gdb_spatial_index_merge.cpp
        tests/fast_gdb/reader/index/test_gdbindexes.cpp
        tests/fast_gdb/reader/index/test_gdbindexes_expression.cpp)
    set(FAST_GDB_READER_QUERY_TEST_SOURCES
        tests/fast_gdb/reader/query/test_query_engine.cpp
        tests/fast_gdb/reader/query/test_query_engine_integration.cpp
        tests/fast_gdb/reader/query/test_query_where_internal.cpp)
    set(FAST_GDB_READER_IO_TEST_SOURCES
        tests/fast_gdb/reader/io/test_windows_mmap_io.cpp)
    set(FAST_GDB_FULL_READER_TEST_SOURCES
        ${FAST_GDB_READER_API_TEST_SOURCES}
        ${FAST_GDB_READER_FORMAT_TEST_SOURCES}
        ${FAST_GDB_READER_INDEX_TEST_SOURCES}
        ${FAST_GDB_READER_QUERY_TEST_SOURCES}
        ${FAST_GDB_READER_IO_TEST_SOURCES})
    if(NOT FAST_GDB_WITH_GDAL)
        list(REMOVE_ITEM FAST_GDB_FULL_READER_TEST_SOURCES
            tests/fast_gdb/reader/format/test_metadata_reader.cpp
            tests/fast_gdb/reader/query/test_query_engine_integration.cpp)
    endif()
    set(FAST_GDB_GDAL_PARITY_TEST_SOURCES
        tests/fast_gdb/integration/gdal_parity/benchmark/test_feature_cursor_benchmark.cpp
        tests/fast_gdb/integration/gdal_parity/benchmark/test_spatial_benchmark.cpp
        tests/fast_gdb/integration/gdal_parity/benchmark/test_spatial_where_benchmark.cpp
        tests/fast_gdb/integration/gdal_parity/benchmark/test_spatial_source_proof_benchmark.cpp
        tests/fast_gdb/integration/gdal_parity/benchmark/test_attribute_plan_benchmark.cpp
        tests/fast_gdb/integration/gdal_parity/benchmark/test_runtime_benchmark.cpp
        tests/fast_gdb/integration/gdal_parity/feature_cursor/test_feature_cursor_empty_geometry.cpp
        tests/fast_gdb/integration/gdal_parity/feature_cursor/test_feature_cursor_gdal.cpp
        tests/fast_gdb/integration/gdal_parity/feature_cursor/test_feature_cursor_one_pass.cpp
        tests/fast_gdb/integration/gdal_parity/feature_cursor/test_feature_cursor_one_pass_geometry.cpp
        tests/fast_gdb/integration/gdal_parity/feature_cursor/test_feature_cursor_reopen.cpp
        tests/fast_gdb/integration/gdal_parity/feature_cursor/test_nullable_schema_evolution.cpp
        tests/fast_gdb/integration/gdal_parity/feature_cursor/test_feature_cursor_zero_length.cpp
        tests/fast_gdb/integration/gdal_parity/spatial_where/test_spatial_where_adaptive.cpp
        tests/fast_gdb/integration/gdal_parity/spatial_where/test_spatial_where_dimensions.cpp
        tests/fast_gdb/integration/gdal_parity/spatial_where/test_spatial_where_functional_index.cpp
        tests/fast_gdb/integration/gdal_parity/spatial_where/test_spatial_where_fused_geometry.cpp
        tests/fast_gdb/integration/gdal_parity/spatial_where/test_spatial_where_geometry.cpp
        tests/fast_gdb/integration/gdal_parity/spatial_where/test_spatial_where_index_fallback.cpp
        tests/fast_gdb/integration/gdal_parity/spatial_where/test_spatial_source_budget.cpp
        tests/fast_gdb/integration/gdal_parity/spatial_where/test_spatial_where_integration.cpp
        tests/fast_gdb/integration/gdal_parity/spatial_where/test_spatial_where_null.cpp
        tests/fast_gdb/integration/gdal_parity/spatial_where/test_spatial_where_uuid.cpp
        tests/fast_gdb/integration/gdal_parity/spatial_where/test_spatial_where_unicode.cpp)
    # O5 contract: the adaptive public surface is fast_gdb::adaptive, which
    # links the shared runtime and installs only adaptive_reader.h. Adaptive
    # backend/session headers are internal and no longer installed.
    set(FAST_GDB_ADAPTIVE_READER_TEST_SOURCES
        tests/fast_gdb/adaptive/test_adaptive_gdal_open_failure.cpp
        tests/fast_gdb/adaptive/test_adaptive_official_backends.cpp
        tests/fast_gdb/adaptive/test_adaptive_reader.cpp
        tests/fast_gdb/adaptive/test_adaptive_reader_gdal_integration.cpp
        tests/fast_gdb/adaptive/test_adaptive_reader_recovery.cpp
        tests/fast_gdb/adaptive/test_adaptive_review_regressions.cpp)
    set(FAST_GDB_REAL_DATA_TEST_SOURCES
        tests/fast_gdb/integration/real_data/test_real_data_release_contract.cpp)

    find_package(GTest CONFIG QUIET)
    if(NOT TARGET GTest::gtest)
        include(FetchContent)
        set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
        FetchContent_Declare(
            googletest
            URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.zip
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
        FetchContent_MakeAvailable(googletest)
    endif()
    include(GoogleTest)

    if(FAST_GDB_BUILD_UNIFIED)
        add_executable(fast_gdb_unified_test_runner
            tests/test_runner.cpp
            src/fast_gdb/unified/unified_layer_cache.cpp
            tests/fast_gdb/unified/test_layer_cache.cpp
            tests/fast_gdb/unified/test_backend_contract.cpp
            tests/fast_gdb/unified/test_routing.cpp
            tests/fast_gdb/unified/test_unified_fast.cpp)
        target_include_directories(fast_gdb_unified_test_runner PRIVATE
            ${FAST_GDB_TEST_INCLUDE_DIRS}
            tests/fast_gdb
            src/fast_gdb/adaptive
            src/fast_gdb/common
            ${FAST_GDB_READER_INCLUDE_DIRS}
            src/fast_gdb/unified)
        target_compile_definitions(fast_gdb_unified_test_runner PRIVATE
            FAST_GDB_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        # This in-tree test calls private Reader code through the static
        # libraries. Resolve Reader references before the DLL import library.
        target_link_libraries(fast_gdb_unified_test_runner PRIVATE
            GTest::gtest fast_gdb_internal fast_gdb_geometry fast_gdb_common
            fast_gdb_runtime)
        if(FAST_GDB_WITH_GDAL)
            target_link_libraries(fast_gdb_unified_test_runner PRIVATE
                ${FAST_GDB_GDAL_TARGET})
        endif()
        fast_gdb_enable_warnings(fast_gdb_unified_test_runner)
        gtest_discover_tests(fast_gdb_unified_test_runner
                             TEST_PREFIX "unified.")
    endif()

    if(FAST_GDB_BUILD_GDAL_DRIVER)
        add_executable(fast_gdb_driver_test_runner
            tests/test_runner.cpp
            tests/fast_gdb/gdal_driver/test_fastfilegdb_driver.cpp
            src/fast_gdb/gdal_driver/fastfilegdb_driver.cpp)
        target_include_directories(fast_gdb_driver_test_runner PRIVATE
            ${FAST_GDB_TEST_INCLUDE_DIRS}
            tests/fast_gdb
            src/fast_gdb/unified)
        target_compile_definitions(fast_gdb_driver_test_runner PRIVATE
            FAST_GDB_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
            FAST_GDB_RUNTIME_VERSION="${PROJECT_VERSION}"
            FAST_GDB_PLUGIN_BUILD_ID="${FAST_GDB_BUILD_ID}")
        target_link_libraries(fast_gdb_driver_test_runner PRIVATE
            GTest::gtest fast_gdb_runtime ${FAST_GDB_GDAL_TARGET})
        fast_gdb_enable_warnings(fast_gdb_driver_test_runner)
        # Loading the GDAL runtime on cold Windows runners can exceed 5 s.
        # This only changes discovery, not the execution timeout of a test.
        gtest_discover_tests(fast_gdb_driver_test_runner
                             DISCOVERY_TIMEOUT 30
                             TEST_PREFIX "fastfilegdb.")

        add_executable(fast_gdb_driver_mismatch_test_runner
            tests/test_runner.cpp
            tests/fast_gdb/gdal_driver/test_build_id_mismatch.cpp
            src/fast_gdb/gdal_driver/fastfilegdb_driver.cpp)
        target_include_directories(
            fast_gdb_driver_mismatch_test_runner PRIVATE
            ${FAST_GDB_TEST_INCLUDE_DIRS}
            tests/fast_gdb
            src/fast_gdb/unified)
        target_compile_definitions(
            fast_gdb_driver_mismatch_test_runner PRIVATE
            FAST_GDB_RUNTIME_VERSION="${PROJECT_VERSION}"
            FAST_GDB_PLUGIN_BUILD_ID="intentional-mismatch")
        target_link_libraries(
            fast_gdb_driver_mismatch_test_runner PRIVATE
            GTest::gtest fast_gdb_runtime ${FAST_GDB_GDAL_TARGET})
        fast_gdb_enable_warnings(
            fast_gdb_driver_mismatch_test_runner)
        gtest_discover_tests(
            fast_gdb_driver_mismatch_test_runner
            DISCOVERY_TIMEOUT 30
            TEST_PREFIX "fastfilegdb-mismatch.")
    endif()

    set(GEOMETRY_TEST_SOURCES
        tests/test_runner.cpp
        ${FAST_GDB_READER_GEOMETRY_TEST_SOURCES})
    add_executable(fast_gdb_geometry_test_runner ${GEOMETRY_TEST_SOURCES})
    target_include_directories(fast_gdb_geometry_test_runner PRIVATE
        ${FAST_GDB_TEST_INCLUDE_DIRS}
        tests/fast_gdb
        tests/fast_gdb/common
        tests/fast_gdb/reader)
    target_link_libraries(fast_gdb_geometry_test_runner PRIVATE
        GTest::gtest fast_gdb_geometry)
    fast_gdb_enable_warnings(fast_gdb_geometry_test_runner)
    gtest_discover_tests(fast_gdb_geometry_test_runner
                         TEST_PREFIX "geometry.")

    if(FAST_GDB_WITH_GDAL)
        add_executable(fast_gdb_hybrid_test_runner
            tests/test_runner.cpp
            tests/fast_gdb/curve_gdal/test_gdal_curve_backend.cpp
            ${FAST_GDB_REAL_DATA_TEST_SOURCES})
        target_include_directories(fast_gdb_hybrid_test_runner PRIVATE
            ${FAST_GDB_TEST_INCLUDE_DIRS}
            tests/fast_gdb
            tests/fast_gdb/common
            ${FAST_GDB_READER_INCLUDE_DIRS}
            tests/fast_gdb/curve_gdal
            src/fast_gdb/curve_gdal)
        target_compile_definitions(fast_gdb_hybrid_test_runner PRIVATE
            FAST_GDB_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        target_link_libraries(fast_gdb_hybrid_test_runner PRIVATE
            GTest::gtest fast_gdb_curve_gdal ${FAST_GDB_GDAL_TARGET})
        fast_gdb_enable_warnings(fast_gdb_hybrid_test_runner)
        gtest_discover_tests(fast_gdb_hybrid_test_runner
                             TEST_PREFIX "hybrid.")

        find_package(Threads REQUIRED)
        add_executable(fast_gdb_gdal_read_write_boundary_test_runner
            tests/test_runner.cpp
            tests/fast_gdb/boundary/gdal_reader_lifecycle/test_gdal_write_fast_reader_visibility.cpp)
        target_include_directories(
            fast_gdb_gdal_read_write_boundary_test_runner PRIVATE
            ${FAST_GDB_TEST_INCLUDE_DIRS}
            tests/fast_gdb/boundary/gdal_reader_lifecycle
            tests/fast_gdb
            tests/fast_gdb/common
            tests/fast_gdb/reader)
        target_link_libraries(
            fast_gdb_gdal_read_write_boundary_test_runner PRIVATE
            GTest::gtest fast_gdb_internal ${FAST_GDB_GDAL_TARGET}
            Threads::Threads)
        fast_gdb_enable_warnings(
            fast_gdb_gdal_read_write_boundary_test_runner)
        gtest_discover_tests(
            fast_gdb_gdal_read_write_boundary_test_runner
            TEST_PREFIX "gdal-reader-boundary."
            PROPERTIES RESOURCE_LOCK fast_gdb_gdal_reader_boundary_fixture)
    endif()

    if(FAST_GDB_BUILD_ADAPTIVE_READER)
        add_executable(fast_gdb_adaptive_reader_test_runner
            tests/test_runner.cpp
            ${FAST_GDB_ADAPTIVE_READER_TEST_SOURCES})
        target_include_directories(fast_gdb_adaptive_reader_test_runner PRIVATE
            ${FAST_GDB_TEST_INCLUDE_DIRS}
            tests/fast_gdb
            tests/fast_gdb/adaptive
            tests/fast_gdb/common
            ${FAST_GDB_READER_INCLUDE_DIRS}
            src/fast_gdb/adaptive)
        target_link_libraries(fast_gdb_adaptive_reader_test_runner PRIVATE
            GTest::gtest fast_gdb_adaptive fast_gdb_internal fast_gdb_geometry
            fast_gdb_common fast_gdb_runtime Threads::Threads)
        fast_gdb_enable_warnings(fast_gdb_adaptive_reader_test_runner)
        gtest_discover_tests(fast_gdb_adaptive_reader_test_runner
                             TEST_PREFIX "adaptive-reader.")
    endif()

    if(FAST_GDB_BUILD_FULL_TESTS)
        set(FULL_TEST_SOURCES
            tests/test_runner.cpp
            ${FAST_GDB_COMMON_TEST_SOURCES}
            ${FAST_GDB_FULL_READER_TEST_SOURCES})
        if(FAST_GDB_WITH_GDAL)
            list(APPEND FULL_TEST_SOURCES
                 ${FAST_GDB_GDAL_PARITY_TEST_SOURCES}
                 tests/fast_gdb/curve_gdal/test_gdal_curve_backend.cpp
                 ${FAST_GDB_REAL_DATA_TEST_SOURCES})
        endif()

        add_executable(gdb_tutorial_test_runner ${FULL_TEST_SOURCES})
        target_include_directories(gdb_tutorial_test_runner PRIVATE
            ${FAST_GDB_TEST_INCLUDE_DIRS}
            tests/fast_gdb/integration/gdal_parity
            tests/fast_gdb
            tests/fast_gdb/common
            tests/fast_gdb/reader)
        target_compile_definitions(gdb_tutorial_test_runner PRIVATE
            FAST_GDB_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        if(FAST_GDB_WITH_GDAL)
            target_include_directories(gdb_tutorial_test_runner PRIVATE
                tests/fast_gdb/curve_gdal
                src/fast_gdb/curve_gdal)
        endif()
        target_link_libraries(gdb_tutorial_test_runner PRIVATE
            GTest::gtest fast_gdb_internal)
        if(FAST_GDB_WITH_GDAL)
            target_link_libraries(gdb_tutorial_test_runner PRIVATE
                ${FAST_GDB_GDAL_TARGET} fast_gdb_curve_gdal)
        endif()
        fast_gdb_enable_warnings(gdb_tutorial_test_runner)
        gtest_discover_tests(
            gdb_tutorial_test_runner
            TEST_PREFIX "full."
            PROPERTIES RESOURCE_LOCK fast_gdb_full_test_fixture
                       FIXTURES_REQUIRED fast_gdb_fixture_manifest)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        add_test(NAME full.spx-level-inventory
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tools/ci/test_inventory_spx_levels.py)
        add_test(
            NAME full.fixture-manifest.acceptance-metadata
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tools/ci/verify_gdb_fixture_manifest.py
        )
        set_tests_properties(
            full.fixture-manifest.acceptance-metadata
            PROPERTIES FIXTURES_SETUP fast_gdb_fixture_manifest)
        if(FAST_GDB_BUILD_TOOLS)
            add_test(NAME full.cli.typed-atx
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tools/ci/verify_typed_atx_cli.py
                    --cli $<TARGET_FILE:explorgdb_cli>
                    --gdb ${CMAKE_CURRENT_SOURCE_DIR}/test_data/gdb/acceptance_metadata.gdb)
            set_tests_properties(full.cli.typed-atx PROPERTIES
                FIXTURES_REQUIRED fast_gdb_fixture_manifest)
        endif()
    endif()
endif()

# ===== Optional Reader validation tools =====
if(FAST_GDB_BUILD_TOOLS)
    add_executable(verify_arcgis_indexes
        tests/tools/verify_arcgis_indexes.cpp)
    target_link_libraries(verify_arcgis_indexes PRIVATE
                          fast_gdb_internal)
    fast_gdb_enable_warnings(verify_arcgis_indexes)

    add_executable(verify_gdal_indexes
        tests/tools/verify_gdal_indexes.cpp)
    target_include_directories(verify_gdal_indexes PRIVATE src)
    target_link_libraries(verify_gdal_indexes PRIVATE
                          fast_gdb_internal)
    fast_gdb_enable_warnings(verify_gdal_indexes)

    if(FAST_GDB_WITH_GDAL)
        add_executable(generate_large_gdb
            tests/createdata/cpp/generate_large_gdb.cpp)
        target_link_libraries(generate_large_gdb PRIVATE
                              ${FAST_GDB_GDAL_TARGET})
        fast_gdb_enable_warnings(generate_large_gdb)
    endif()
endif()

include(cmake/FastGdbInstall.cmake)

message(STATUS "")
message(STATUS "=== fast-gdb Reader build ===")
message(STATUS "Product scope: Reader only; FileGDB edits belong to GDAL/OpenFileGDB")
message(STATUS "Curve backend: ${FAST_GDB_CURVE_BACKEND}")
message(STATUS "Geometry output: ${FAST_GDB_GEOMETRY_OUTPUT}")
message(STATUS "GDAL components: ${FAST_GDB_WITH_GDAL}")
message(STATUS "Pure C++ product: fast_gdb_linear")
if(FAST_GDB_BUILD_UNIFIED)
    message(STATUS "Unified product: fast_gdb_unified")
endif()
if(FAST_GDB_WITH_GDAL)
    message(STATUS "Hybrid product: fast_gdb_hybrid")
endif()
if(FAST_GDB_BUILD_ADAPTIVE_READER)
    message(STATUS "Coordinated product: fast_gdb_adaptive")
endif()
message(STATUS "")

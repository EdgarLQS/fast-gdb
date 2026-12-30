include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(${CMAKE_CURRENT_LIST_DIR}/FastGdbPlatform.cmake)

set(FAST_GDB_PACKAGE_VARIANT "" CACHE STRING
    "Release package variant name; defaults to linear, hybrid, or adaptive")
if(NOT FAST_GDB_PACKAGE_VARIANT)
    if(FAST_GDB_BUILD_ADAPTIVE_READER)
        set(FAST_GDB_PACKAGE_VARIANT "adaptive")
    elseif(FAST_GDB_WITH_GDAL)
        set(FAST_GDB_PACKAGE_VARIANT "hybrid")
    else()
        set(FAST_GDB_PACKAGE_VARIANT "linear")
    endif()
endif()

set_target_properties(fast_gdb_geometry PROPERTIES
    EXPORT_NAME geometry_core
    INTERFACE_INCLUDE_DIRECTORIES
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/geometry>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/common>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/reader>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/common>")
set_target_properties(fast_gdb_common PROPERTIES
    EXPORT_NAME common
    INTERFACE_INCLUDE_DIRECTORIES
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/common>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/common>")
set_target_properties(fast_gdb_internal PROPERTIES
    EXPORT_NAME reader
    INTERFACE_INCLUDE_DIRECTORIES
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/api>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/format>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/geometry>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/index>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/query>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/io>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/reader>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/common>")
set_target_properties(fast_gdb_linear PROPERTIES EXPORT_NAME linear)
if(TARGET fast_gdb_runtime)
    # Unified consumer contract: every exported surface links the shared
    # runtime, which already contains the fast Reader implementation.
    set_target_properties(fast_gdb_linear PROPERTIES
        INTERFACE_LINK_LIBRARIES fast_gdb_runtime
        INTERFACE_INCLUDE_DIRECTORIES
            "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/api>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/format>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/geometry>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/index>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/query>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/io>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/reader>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/common>")
endif()
if(FAST_GDB_SINGLE_SHARED AND TARGET fast_gdb_runtime)
    # Reader headers remain installed; the linear surface resolves to the runtime.
    target_include_directories(fast_gdb_linear INTERFACE
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/api>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/format>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/geometry>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/index>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/query>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/io>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/reader>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/common>")
endif()

if(FAST_GDB_SINGLE_SHARED AND TARGET fast_gdb_runtime)
    # Single shared library form: internal static libraries are linked into the
    # runtime privately and are not installed or exported to consumers.
    set(FAST_GDB_INSTALL_TARGETS fast_gdb_linear)
elseif(TARGET fast_gdb_runtime)
    # O5 contract: internal static libraries are private implementation
    # details linked into the runtime; they are never installed or exported.
    set(FAST_GDB_INSTALL_TARGETS fast_gdb_linear)
else()
    # Standalone linear package (FAST_GDB_BUILD_UNIFIED=OFF): no runtime
    # exists, so the static Reader libraries are the linear surface.
    set(FAST_GDB_INSTALL_TARGETS
        fast_gdb_geometry
        fast_gdb_common
        fast_gdb_internal
        fast_gdb_linear)
endif()

if(TARGET fast_gdb_runtime)
    # Release 1.1.0 changes QueryRequest and curve options. Keep the binary major independent
    # of the distribution version, including Mach-O compatibility/current versions.
    set(_fast_gdb_abi 3)
    # Windows loaders ignore SOVERSION. Keep the DLL and import library distinct.
    if(WIN32)
        set_target_properties(fast_gdb_runtime PROPERTIES OUTPUT_NAME "fast_gdb_runtime-${_fast_gdb_abi}")
    endif()
    set_target_properties(fast_gdb_runtime PROPERTIES
        EXPORT_NAME runtime
        VERSION "${_fast_gdb_abi}.${PROJECT_VERSION_MINOR}.${PROJECT_VERSION_PATCH}"
        SOVERSION ${_fast_gdb_abi}
        INTERFACE_INCLUDE_DIRECTORIES
            "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/unified>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/unified>")
    set_target_properties(fast_gdb_unified PROPERTIES EXPORT_NAME unified)
    list(APPEND FAST_GDB_INSTALL_TARGETS
         fast_gdb_runtime fast_gdb_unified)
endif()

if(TARGET gdal_FastFileGDB)
    string(REGEX MATCH "^[0-9]+\\.[0-9]+" FAST_GDB_GDAL_ABI
           "${GDAL_VERSION}")
    if(NOT FAST_GDB_GDAL_ABI)
        set(FAST_GDB_GDAL_ABI "unknown")
    endif()
    install(TARGETS gdal_FastFileGDB
        LIBRARY DESTINATION
            ${CMAKE_INSTALL_LIBDIR}/gdalplugins/${FAST_GDB_GDAL_ABI}
        RUNTIME DESTINATION
            ${CMAKE_INSTALL_LIBDIR}/gdalplugins/${FAST_GDB_GDAL_ABI})
endif()

if(FAST_GDB_WITH_GDAL)
    set_target_properties(fast_gdb_curve_gdal PROPERTIES
        EXPORT_NAME curve_gdal
        INTERFACE_INCLUDE_DIRECTORIES
            "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/curve_gdal>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/api>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/format>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/geometry>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/index>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/query>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/io>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/curve_gdal>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/reader>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/common>")
    set_target_properties(fast_gdb_hybrid PROPERTIES EXPORT_NAME hybrid)
    if(FAST_GDB_SINGLE_SHARED AND TARGET fast_gdb_runtime)
        target_include_directories(fast_gdb_hybrid INTERFACE
            "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/curve_gdal>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/api>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/format>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/geometry>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/index>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/query>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/io>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/reader>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/curve_gdal>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/common>")
    endif()
    if(TARGET fast_gdb_runtime)
        # O5 contract: the hybrid surface links the shared runtime; the curve
        # implementation is folded into it and the static library is not
        # exported.
        if(NOT (FAST_GDB_SINGLE_SHARED AND TARGET fast_gdb_runtime))
            target_sources(fast_gdb_runtime PRIVATE
                src/fast_gdb/curve_gdal/gdal_curve_backend.cpp)
            target_include_directories(fast_gdb_runtime PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/curve_gdal)
        endif()
        set(FAST_GDB_HYBRID_LINK fast_gdb_runtime)
    else()
        # GDAL-only package (FAST_GDB_BUILD_UNIFIED=OFF): no runtime is built,
        # so the hybrid surface is the static curve backend on top of the
        # installed Reader libraries.
        set(FAST_GDB_INSTALL_TARGETS
            fast_gdb_geometry
            fast_gdb_common
            fast_gdb_internal
            fast_gdb_linear
            fast_gdb_curve_gdal)
        # Readers include each other by bare name, which the flattened
        # install layout keeps resolvable from the reader/common roots.
        target_include_directories(fast_gdb_curve_gdal INTERFACE
            "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/reader>"
            "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/common>")
        set(FAST_GDB_HYBRID_LINK fast_gdb_curve_gdal)
    endif()
    set_target_properties(fast_gdb_hybrid PROPERTIES
        INTERFACE_LINK_LIBRARIES ${FAST_GDB_HYBRID_LINK}
        INTERFACE_INCLUDE_DIRECTORIES
            "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/curve_gdal>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/api>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/format>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/geometry>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/index>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/query>;$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/fast_gdb/reader/io>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/curve_gdal>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/reader>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/common>")
    list(APPEND FAST_GDB_INSTALL_TARGETS fast_gdb_hybrid)
endif()

if(TARGET fast_gdb_adaptive)
    # Exported surface: headers (installed under include/fast_gdb/adaptive)
    # plus the shared runtime, which contains the adaptive implementation.
    add_library(fast_gdb_adaptive_export INTERFACE)
    # The adaptive implementation lives in the shared runtime; this interface
    # target exports the headers and the runtime's link/include requirements.
    set_target_properties(fast_gdb_adaptive_export PROPERTIES
        EXPORT_NAME adaptive)
    target_link_libraries(fast_gdb_adaptive_export INTERFACE fast_gdb_runtime)
    # The reader headers under include/fast_gdb/reader include each other by
    # bare name, so exported targets also carry the reader/common roots.
    target_include_directories(fast_gdb_adaptive_export INTERFACE
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/adaptive>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/reader>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/common>")
    list(APPEND FAST_GDB_INSTALL_TARGETS fast_gdb_adaptive_export)
endif()

if(TARGET fast_gdb_runtime)
    # Keep implementation headers and optional adapters out of the public API.
    install(FILES
        src/fast_gdb/unified/unified.h
        src/fast_gdb/unified/types.h
        src/fast_gdb/unified/open_options.h
        src/fast_gdb/unified/routing.h
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/unified)
endif()

install(TARGETS ${FAST_GDB_INSTALL_TARGETS}
    EXPORT fast_gdbTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

install(DIRECTORY src/fast_gdb/common/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/common
    FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp"
    PATTERN "explorgdb_constants.h" EXCLUDE)
install(FILES
    src/fast_gdb/reader/api/capability_report.h
    src/fast_gdb/reader/api/reader.h
    src/fast_gdb/reader/format/catalog_resolver.h
    src/fast_gdb/reader/format/field_layout.h
    src/fast_gdb/reader/format/gdb_catalog.h
    src/fast_gdb/reader/format/gdb_table.h
    src/fast_gdb/reader/format/gdb_tablx.h
    src/fast_gdb/reader/format/gdb_tablx_cache.h
    src/fast_gdb/reader/format/file_stamp.h
    src/fast_gdb/reader/io/mapped_byte_source.h
    src/fast_gdb/reader/format/metadata_reader.h
    src/fast_gdb/reader/geometry/curve_geometry.h
    src/fast_gdb/reader/geometry/gdb_geometry.h
    src/fast_gdb/reader/geometry/geometry_model.h
    src/fast_gdb/reader/geometry/polygon_topology.h
    src/fast_gdb/reader/geometry/spatial_predicate.h
    src/fast_gdb/reader/geometry/wkb_writer.h
    src/fast_gdb/reader/geometry/wkt_writer.h
    src/fast_gdb/reader/index/gdb_attribute_index.h
    src/fast_gdb/reader/index/gdb_indexes.h
    src/fast_gdb/reader/index/gdb_spatial_index.h
    src/fast_gdb/reader/io/unistd.h
    src/fast_gdb/reader/io/windows_posix_compat.h
    src/fast_gdb/reader/io/windows_sliding_map.h
    src/fast_gdb/reader/query/query_engine.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/reader)
install(FILES
    src/fast_gdb/reader/io/sys/mman.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/reader/sys)
install(FILES
    src/fast_gdb/reader/geometry/geometry_model.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/reader/geometry)

if(FAST_GDB_WITH_GDAL)
    install(DIRECTORY src/fast_gdb/curve_gdal/
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/curve_gdal
        FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp")
endif()

if(TARGET fast_gdb_adaptive)
    install(FILES
        src/fast_gdb/adaptive/adaptive_reader.h
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/fast_gdb/adaptive)
endif()

set(FAST_GDB_CONFIG_WITH_GDAL ${FAST_GDB_WITH_GDAL})
# The native static Reader exports Threads::Threads for parallel scans.
set(FAST_GDB_CONFIG_WITH_THREADS ON)
configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/fast_gdbConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/fast_gdbConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/fast_gdb)
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/fast_gdbConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY ExactVersion)

install(EXPORT fast_gdbTargets
    FILE fast_gdbTargets.cmake
    NAMESPACE fast_gdb::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/fast_gdb)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/fast_gdbConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/fast_gdbConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/fast_gdb)

# macOS: packages must not record the build machine's GDAL location. The
# runtime keeps its normal (absolute) GDAL link so the build tree, tests and
# the adaptive package contract keep working; copies produced by CPack rewrite
# the link to the loader-relative @rpath/libgdal.dylib via
# CPACK_PRE_BUILD_SCRIPTS below.
if(APPLE AND FAST_GDB_WITH_GDAL)
    find_program(FAST_GDB_OTOOL otool REQUIRED)
    find_program(FAST_GDB_INSTALL_NAME_TOOL install_name_tool REQUIRED)
    if(FAST_GDB_OTOOL AND FAST_GDB_INSTALL_NAME_TOOL)
        configure_file(
            ${CMAKE_CURRENT_LIST_DIR}/FastGdbRelinkGdal.cmake.in
            ${CMAKE_CURRENT_BINARY_DIR}/FastGdbRelinkGdal.cmake
            @ONLY)
        if(NOT CPACK_PRE_BUILD_SCRIPTS)
            set(CPACK_PRE_BUILD_SCRIPTS
                ${CMAKE_CURRENT_BINARY_DIR}/FastGdbRelinkGdal.cmake)
        endif()
    endif()
endif()

install(FILES README.md README.en.md CHANGELOG.md LICENSE THIRD_PARTY_NOTICES.md
    DESTINATION ${CMAKE_INSTALL_DATADIR}/fast_gdb)
install(FILES
    docs/governance/releases/v${PROJECT_VERSION}.md
    DESTINATION ${CMAKE_INSTALL_DATADIR}/fast_gdb
    RENAME release-notes.md)

set(CPACK_PACKAGE_NAME "fast-gdb")
set(CPACK_PACKAGE_VENDOR "EdgarLQS")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "C++17 FileGDB Reader with optional GDAL-backed compatibility and coordination")
set(CPACK_RESOURCE_FILE_LICENSE
    "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_FILE_NAME
    "fast-gdb-${PROJECT_VERSION}-${FAST_GDB_PACKAGE_VARIANT}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
include(CPack)

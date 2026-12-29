cmake_minimum_required(VERSION 3.15)
project(reader_lab LANGUAGES CXX)

find_package(fast_gdb 1.0.1 CONFIG REQUIRED)
foreach(tool IN ITEMS inspect_gdb export_names)
    add_executable(${tool} ${tool}.cpp)
    target_link_libraries(${tool} PRIVATE fast_gdb::unified)
endforeach()

add_executable(query_lab labs/query.cpp)
target_link_libraries(query_lab PRIVATE fast_gdb::unified)

option(READER_LAB_OGR "Build the GDAL comparison and geometry lessons" OFF)
if(READER_LAB_OGR)
    find_package(GDAL 3.9 CONFIG REQUIRED)
    add_executable(ogr_lab labs/ogr.cpp)
    target_link_libraries(ogr_lab PRIVATE fast_gdb::unified GDAL::GDAL)
endif()

include(CTest)
set(sample "${CMAKE_CURRENT_SOURCE_DIR}/../../test_data/gdb/acceptance_metadata.gdb")
if(BUILD_TESTING AND IS_DIRECTORY "${sample}")
    add_test(NAME lab_trace COMMAND query_lab trace "${sample}")
    if(TARGET ogr_lab)
        add_test(NAME lab_compare COMMAND ogr_lab "${sample}")
    endif()
    add_test(NAME lab_layers COMMAND inspect_gdb "${sample}")
    set_tests_properties(lab_layers PROPERTIES PASS_REGULAR_EXPRESSION "/TransportFD/roads")
    add_test(NAME lab_schema COMMAND inspect_gdb "${sample}" /root_points)
    set_tests_properties(lab_schema PROPERTIES PASS_REGULAR_EXPRESSION "point_name String")
    add_test(NAME lab_export COMMAND ${CMAKE_COMMAND}
        "-DPROGRAM=$<TARGET_FILE:export_names>" "-DSAMPLE=${sample}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/verify.cmake")
endif()

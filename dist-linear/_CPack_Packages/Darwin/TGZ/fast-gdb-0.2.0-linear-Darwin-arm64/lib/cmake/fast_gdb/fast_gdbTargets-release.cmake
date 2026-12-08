#----------------------------------------------------------------
# Generated CMake target import file for configuration "Release".
#----------------------------------------------------------------

# Commands may need to know the format version.
set(CMAKE_IMPORT_FILE_VERSION 1)

# Import target "fast_gdb::geometry_core" for configuration "Release"
set_property(TARGET fast_gdb::geometry_core APPEND PROPERTY IMPORTED_CONFIGURATIONS RELEASE)
set_target_properties(fast_gdb::geometry_core PROPERTIES
  IMPORTED_LINK_INTERFACE_LANGUAGES_RELEASE "CXX"
  IMPORTED_LOCATION_RELEASE "${_IMPORT_PREFIX}/lib/libfast_gdb_geometry.a"
  )

list(APPEND _cmake_import_check_targets fast_gdb::geometry_core )
list(APPEND _cmake_import_check_files_for_fast_gdb::geometry_core "${_IMPORT_PREFIX}/lib/libfast_gdb_geometry.a" )

# Import target "fast_gdb::common" for configuration "Release"
set_property(TARGET fast_gdb::common APPEND PROPERTY IMPORTED_CONFIGURATIONS RELEASE)
set_target_properties(fast_gdb::common PROPERTIES
  IMPORTED_LINK_INTERFACE_LANGUAGES_RELEASE "CXX"
  IMPORTED_LOCATION_RELEASE "${_IMPORT_PREFIX}/lib/libfast_gdb_common.a"
  )

list(APPEND _cmake_import_check_targets fast_gdb::common )
list(APPEND _cmake_import_check_files_for_fast_gdb::common "${_IMPORT_PREFIX}/lib/libfast_gdb_common.a" )

# Import target "fast_gdb::reader" for configuration "Release"
set_property(TARGET fast_gdb::reader APPEND PROPERTY IMPORTED_CONFIGURATIONS RELEASE)
set_target_properties(fast_gdb::reader PROPERTIES
  IMPORTED_LINK_INTERFACE_LANGUAGES_RELEASE "CXX"
  IMPORTED_LOCATION_RELEASE "${_IMPORT_PREFIX}/lib/libfast_gdb_internal.a"
  )

list(APPEND _cmake_import_check_targets fast_gdb::reader )
list(APPEND _cmake_import_check_files_for_fast_gdb::reader "${_IMPORT_PREFIX}/lib/libfast_gdb_internal.a" )

# Commands beyond this point should not need to know the version.
set(CMAKE_IMPORT_FILE_VERSION)

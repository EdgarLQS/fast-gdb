#----------------------------------------------------------------
# Generated CMake target import file for configuration "Release".
#----------------------------------------------------------------

# Commands may need to know the format version.
set(CMAKE_IMPORT_FILE_VERSION 1)

# Import target "fast_gdb::runtime" for configuration "Release"
set_property(TARGET fast_gdb::runtime APPEND PROPERTY IMPORTED_CONFIGURATIONS RELEASE)
set_target_properties(fast_gdb::runtime PROPERTIES
  IMPORTED_LOCATION_RELEASE "${_IMPORT_PREFIX}/lib/libfast_gdb_runtime.0.2.0.dylib"
  IMPORTED_SONAME_RELEASE "@rpath/libfast_gdb_runtime.0.dylib"
  )

list(APPEND _cmake_import_check_targets fast_gdb::runtime )
list(APPEND _cmake_import_check_files_for_fast_gdb::runtime "${_IMPORT_PREFIX}/lib/libfast_gdb_runtime.0.2.0.dylib" )

# Commands beyond this point should not need to know the version.
set(CMAKE_IMPORT_FILE_VERSION)

#pragma once

// The Windows runtime folds in Reader object files from static libraries.
#if defined(_MSC_VER) && defined(FAST_GDB_EXPORT_READER)
#  define FAST_GDB_READER_API __declspec(dllexport)
#else
#  define FAST_GDB_READER_API
#endif

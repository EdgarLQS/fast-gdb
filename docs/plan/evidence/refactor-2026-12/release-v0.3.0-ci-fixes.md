# v0.3.0 release: post-squash CI failures and fixes

The v0.3.0 changes were squashed onto `main` as `8a96782` (tree identical to
`Refactoring_v1`). `build-matrix` stayed green on every follow-up commit, but
several workflows that only run on `main` (or only when `cmake/`,
`CMakeLists.txt` or `tests/package_consumer/` change) went red. This file
records each failure, its cause and the fix.

## 1. GDAL-only hybrid package failed to configure

- Job: `release` / `package-linux-x64-hybrid` (`Configure POSIX`).
- Cause: the package matrix builds the hybrid package with
  `FAST_GDB_BUILD_UNIFIED=OFF`, so no `fast_gdb_runtime` exists.
  `cmake/FastGdbInstall.cmake` rejected that combination with a
  `FATAL_ERROR`, a rule added for the runtime-based hybrid contract.
- Fix (`faf9826`): without a runtime the hybrid surface is the static
  `fast_gdb_curve_gdal` library plus the installed Reader libraries. The
  export set gains `fast_gdb_geometry/common/internal/linear/curve_gdal`, the
  same shape the standalone linear package already uses.
- Verified locally with the CI configure arguments: configure, build,
  install, and a `FAST_GDB_CONSUMER_TARGET=hybrid` consumer build and run.

## 2. Windows unified package and Windows unified consumer failed to compile

- Jobs: `release` / `package-windows-x64-unified` (`Configure Windows`) and
  `reader-only-surface-and-gdal-boundary` → `reader-only-surface-windows-latest`
  (`Build installed consumer`), both compiling `tests/package_consumer` with
  `FAST_GDB_CONSUMER_UNIFIED` / `linear`.
- Cause: `src/fast_gdb/unified/routing.h` maps `FAST_GDB_EXPORT` to
  `__declspec(dllimport)` for every Windows translation unit that is not the
  runtime. After the O5 work the runtime is the only shared surface and the
  unified headers are annotated with that macro, so a Windows consumer saw
  `struct __declspec(dllimport) Dataset` and every inline template that mixes
  the API with `std::string`/`std::optional` (`Result<Dataset>`, `Result<Layer>`
  in the headers; the in-class definitions of the facade) failed with
  "definition of dllimport function not allowed".
- Fix: on Windows the macro is `dllexport` only inside the runtime build and
  empty elsewhere. Consumers link the runtime import library, so the
  declarations still resolve through the DLL; only the annotation is dropped.
  POSIX is unchanged (`visibility("default")` for the runtime, empty
  elsewhere). The unified consumer now also instantiates
  `Result<Dataset>` in `tests/package_consumer/main.cpp`, so this contract is
  compiled on every platform, not only on Windows.

## 3. ASan/UBSan/LSan job failed while every local run passed

- Job: `geometry-correctness` / `reader-geometry-asan-ubsan` (`Test`), red
  starting on `8a96782`, i.e. on the very first squashed commit.
- What was ruled out locally (same configure arguments, AppleClang,
  `-fsanitize=address,undefined`, Debug):
  - with `detect_leaks=0`: 451 selected, 0 failed (UBSan `halt_on_error=1`), so
    there is no ASan memory error or UB in the suite;
  - with `detect_leaks=1` every test exits before running (`AddressSanitizer:
    detect_leaks is not supported on this platform`), so LeakSanitizer cannot
    be exercised on macOS;
  - every test run in its own `ctest` process (which excludes "leak only
    shows because another test left state behind") also passes;
  - a deterministic build (`SOURCE_DATE_EPOCH`, path remapping) succeeds.
- Working hypothesis: a real leak that only LeakSanitizer reports. The Linux
  job remains the only place it is checked; it will be confirmed or disproved
  by the next `main` run.
- Note: the job's artifacts and logs need an authenticated token. The
  anonymous API returns `401 Requires authentication` for artifact archives
  and `403 Must have admin rights` for job logs, so the sanitizer report could
  not be read without `gh auth login` or a pasted log.
- Status: unresolved; this entry is updated once the `main` run reports.

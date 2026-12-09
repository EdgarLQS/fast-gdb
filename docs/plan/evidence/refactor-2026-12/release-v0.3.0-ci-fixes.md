# v0.3.0 release: post-squash CI failures and fixes

The v0.3.0 changes were squashed onto `main` as `8a96782`. Eleven follow-up
commits led to the published `57769d5` tag target. The early build matrix
passed while separate package, sanitizer and installed-consumer jobs failed.
Later follow-ups also exposed failures in the build matrix itself. The
[release checklist](../../../governance/releases/checklist.md) carries the
checks forward to the next release.

## Before the first package and sanitizer fixes

| Commit | Confirmed failure and fix |
|---|---|
| `e6c1032` | The macOS install-time GDAL rewrite broke loading for the adaptive consumer. Moving the rewrite to CPack staging preserved ordinary installs and allowed the archive to carry a relocatable GDAL reference. |
| `a9c36a6` | Hiding Reader implementation symbols broke links for installed linear/adaptive consumers. Restored the visibility used by those consumers. |
| `f0e01a3` | The backend contract test expected `Unsupported` in a GDAL-disabled configuration that returned `BackendUnavailable`. Updated the expectation to cover both configurations. |
| `d2c2c9e` | The Adaptive job installed a runtime and plugin it had not built. Changed the job to build the complete configuration before install. |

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

## 2. Windows package configure and installed Reader link failures

The Windows unified package installed GDAL successfully, then configured
from a PowerShell step where the Conda prefix was unavailable. CMake found
the version but reported missing `GDAL_LIBRARY` and `GDAL_INCLUDE_DIR`.
Configure and installed-consumer steps now use the activated Conda shell
and pass both the environment root and its `Library` prefix to CMake.

The Windows Linear consumer reached MSVC's linker and failed with LNK2019
for `GeometryValue::to_wkt`, the `GdbTableParser` destructor, and two
`QueryEngine` methods. Commit `6fe3686` changed unified API annotations
but the DLL did not export these Reader functions. The runtime now loads
the relevant Reader archives in full on MSVC so the explicitly annotated
Reader entry points are included in its import library. The installed
consumer also calls Reader and unified runtime entry points so linking and
DLL loading are exercised on both surfaces.

## 3. Linux sanitizer failures in a clean checkout

ASan/UBSan completed 451 tests in the `6fe3686` run. The 59 failures came
from tests reading two Git-ignored local FileGDB fixtures
(`test_spatial_gdb.gdb` and `large_test.gdb`). The job log contains no
LeakSanitizer or UBSan report. The tests now report missing optional
datasets as skipped. The compressed-block-map test uses a tracked table
fixture so its synthetic coverage still runs. The workflow keeps
`detect_leaks=1` on Linux. The release publishing job checks the build and
geometry workflows for the same commit before creating the version tag.

## 4. Windows unified-routing dependency setup

In the same run, conda-forge returned HTTP 403 for Windows repository
metadata during environment creation. The separate Windows release
version-matrix job successfully installed GDAL and passed. The final
unified-routing run passed all seven jobs.

## 5. Linux installed Unified consumer with Conda GDAL

The stronger consumer links and calls the installed runtime. In the
`24def56` run, GNU ld found that runtime but could not find its
`libgdal.so.37` dependency, even though CMake had found GDAL in the
Conda environment. The Linux Conda consumer steps now add the active
environment's lib directory to `LD_LIBRARY_PATH` for linking and testing.
The package keeps the runtime search path independent of the build host.

## 6. MSVC test links and Windows CMake prefix lists

The Windows install boundary passed on `24def56`. The GDAL-enabled build
subsequently reported LNK2005 in two in-tree test executables. They link
private Reader code from static libraries and also need the runtime
import library. The tests now resolve Reader symbols from the static
libraries first, before the runtime import library.

The Windows unified release package built and installed
`fast_gdbConfig.cmake` on `24def56`, but its consumer could not find that
file. The CMake prefix lists now use native Windows paths produced with
`cygpath -m`, with MSYS argument conversion disabled for the
`-DCMAKE_PREFIX_PATH` option so the semicolon-separated list reaches CMake.

## 7. POSIX notice check failed after successful packaging

The Linux hybrid package built, installed, ran its consumer and created
a TGZ on `9f490cd`. The following notice check failed with
`tar: stdout: write error`. Under Bash pipefail, `grep -q` can close the
pipe after the first match while tar is still writing. The check now
reads the full archive listing once, then checks both entries. The
plugin format check likewise reads the complete output before matching.

The final publish step uses a GitHub Actions tagger identity for the
annotated tag. If an earlier attempt pushed the tag and stopped before
creating the Release, a retry can reuse it when it points to the same
commit.

## Lessons for the next release

- Run the release matrix on the candidate PR. A passing build matrix
  missed faults in package variants, Windows linking, clean-checkout
  tests and the release shell steps.
- Read the first concrete error in the runner log before assigning a
  cause. CTest exit 8 was initially treated as a possible leak. The Linux
  log showed absent fixtures. The Windows package failed to find GDAL at
  configure time, while the Windows Linear consumer failed at link time
  with LNK2019. These failures needed separate reproductions and fixes.
- Make real runtime calls in the package consumer from the first
  candidate. The strengthened Unified consumer exposed the missing
  Conda GDAL library path. Run it again from the archive produced by CPack,
  since ordinary installs and packaged copies use different macOS GDAL
  linkage.
- Read the full result for the current candidate before replacing it. The
  `d142dae` release run completed packaging, but the next push had
  cancelled its build matrix. The same-commit publishing gate correctly
  rejected that run.

The final [build matrix](https://github.com/EdgarLQS/fast-gdb/actions/runs/48215763240)
passed 4/4 jobs, [geometry correctness](https://github.com/EdgarLQS/fast-gdb/actions/runs/48215762811)
passed 6/6, and [release](https://github.com/EdgarLQS/fast-gdb/actions/runs/48215763068)
passed 17/17. The [published v0.3.0 release](https://github.com/EdgarLQS/fast-gdb/releases/tag/v0.3.0)
contains seven archives and `SHA256SUMS.txt`.

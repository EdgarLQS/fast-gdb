# Changelog

All notable changes to fast-gdb are documented in this file.

## [Unreleased]

## [1.1.0] - 2026-12-30

- Rebuild all clients for ABI 3. See [candidate migration notes](docs/governance/releases/v1.1.0.md).
- Add forward cursors and bounded pages, validate dense numeric ATX keys by row slot,
  and reject inconsistent SPX root capacity.
- Align curve window tests with decoded geometry and enforce curve budgets.

### Documentation

- Add a [release guide](docs/governance/releases/release-guide.md), runner troubleshooting and read-only checks for version consistency and local documentation links.

## [1.0.1] - 2026-12-29

### Query optimizer and Reader

- Add opt-in AutoOrder for spatial and attribute filters, cardinality and joint
  sampling, bounded statistics snapshots, window feedback and plan diagnostics.
- Fuse eligible scans, prune spatial blocks and masks, reuse candidate buffers,
  and support ordered parallel reads, optional AVX2 and inclusive BETWEEN.
- Improve polygon window tests and handle legacy nullable layouts and managed
  v3 row tails. Strengthen source validation, cancellation and index fallback.

### Query tuning

- Documented the opt-in AutoOrder and attribute sampling combination for
  selective indexed queries. The default plan remains unchanged.

### Linux validation

- Added [P27 sustained read, heap and cold-cache checks](docs/quality/acceptance/P27-linux-2026-12-29.md)
  and a [P28 paired baseline comparison](docs/quality/acceptance/P28-linux-2026-12-29.md).
- Exclude null and empty shapes from spatial reference queries even when
  OpenFileGDB skips a full-extent filter. Attribute-only references retain them.

### Upgrade

- Version 1.0.1 targets ABI 2. Rebuild all consumers and
  plugins with matching headers. The linear Reader query types have changed.
  Unified restores the 1.0 Query, QueryPlan and QueryReport layouts and
  exposes optional hints separately. See the [upgrade guide](docs/governance/releases/v1.0.1.md).

### Fixed

- Preserve exact upper grid vertices during bounding box filtering.
- Use the MinGW SDK header casing for Windows cross-builds on Linux.

## [1.0.0] - 2026-12-13

### Upgrade

- Request fast_gdb 1.0 in CMake and rebuild downstream applications against
  runtime SOVERSION 1. See the [upgrade guide](docs/governance/releases/v1.0.0.md).

### Added

- Hands-on layer inspection, CSV export and [six runnable labs](docs/tutorial/labs/README.md).

### Fixed

- Unified query plans now reflect known OpenFileGDB routing and unavailable
  backends. Failed refresh diagnostics describe how to reopen expired handles.
- Batch accounting includes source geometry payloads and MultiPatch buffers.
  Layer lookup uses a folded path index and a byte-weighted snapshot cache.
- A Unified cursor that falls back from a native query to OpenFileGDB now
  holds the coordinated read lease until close. Schema validation and streaming
  use the same read-only dataset. Explicit unverified reads retain their
  separate consistency report.
- A stale layer now reports `SourceChanged` if reopening the changed source
  fails during schema comparison. A confirmed field change still reports
  `SchemaMismatch`.

### Changed

- Unified lookups by name and path share immutable layer snapshots per dataset.
  Native and GDAL cursors share prefetch, registration and result accounting.
  The installed Unified headers and public API are unchanged.
- The [standalone C++ example](examples/unified_reader/main.cpp) runs against
  the installed package in the Unified consumer tests.

## [0.3.0] - 2026-12-09

### Fixed

- The macOS **package** no longer embeds the build machine's GDAL path: CPack
  rewrites the runtime and plugin GDAL link to `@rpath/libgdal.dylib` when
  staging the archive. Direct `cmake --install` trees (build tree, tests, the
  adaptive package contract) keep their normal link. Place the host
  `libgdal.dylib` in the packaged `lib/` (or a standard loader path) to load
  the package.

### Changed

- Reader cache/index implementation symbols are no longer exported from the
  shared runtime; only the documented `fast_gdb::unified`/`fast_gdb::adaptive`
  surface remains in the dynamic symbol table.

### Fixed

- The standalone `linear` package (`FAST_GDB_BUILD_UNIFIED=OFF`) configures and
  installs again; the O5 runtime-only install narrowing had left
  `fast_gdb::linear` depending on an unexported `fast_gdb_internal`, which
  broke the macOS/Windows release packages. `build-matrix` now builds, installs
  and consumes this form on every commit.
- `FileStamp` now captures identical units on every platform: seconds since the
  Unix epoch plus nanoseconds. Windows previously stored raw 1601-epoch 100ns
  ticks with zero nanoseconds, so main/ctime fields were inconsistent with the
  POSIX path and with values returned by `std::filesystem`.

### Changed

- The fast Reader implementation is organized into focused translation units
  (`metadata_reader_*.cpp`, `query_where_{compile,eval}.cpp`,
  `gdb_geometry_cursor.cpp`, `gdb_table_geometry_scan_io.cpp`,
  `curve_sampling.cpp`); no public header or symbol changes.
- `metadata_reader.h` and `query_engine.h` now document which parts are the
  supported linear surface (`Reader`/`Layer` metadata and `FeatureCursor`,
  `QueryRequest`) and that new code should prefer `fast_gdb::unified`.

### Changed (breaking)

- Installed package exports only unified consumer surfaces: `fast_gdb::unified`,
  `fast_gdb::linear`, `fast_gdb::hybrid` and `fast_gdb::adaptive`. The internal
  static libraries are no longer installed or exported, so
  `fast_gdb::geometry_core`, `fast_gdb::common`, `fast_gdb::reader` and
  `fast_gdb::curve_gdal` targets no longer exist for consumers.
- Every exported surface links the shared `fast_gdb_runtime`; the default build
  now installs a single dynamic library, matching `FAST_GDB_SINGLE_SHARED=ON`.

### Changed

- Staleness detection for the Reader, unified `Dataset`, table/tablx parsers,
  spatial index and query engine is unified on `FileStamp` in `file_stamp.h`;
  directory snapshots now also include `ctime`, so a same-size rewrite within
  one timestamp tick is detected more reliably.
- Backend selection is converged: `unified_backend.cpp` is the single dispatch
  point for FID reads and ambiguous-path layer selection.

- Installed adaptive headers narrowed to the public `adaptive_reader.h`;
  backend/session headers are internal. The adaptive implementation is folded
  into `fast_gdb_runtime` in the default build as well.
- `README`-facing docs, learning lessons and `tests/package_consumer` point at
  the post-P1.5 `src/fast_gdb` paths and installed header layout.

### Added

- `unified/test_backend_contract.cpp` locks the four dispatch paths (FastOnly
  rejection, Auto capability-gap fallback, SourceBusy, GdalUnverified fallback).
- `build-matrix` runs the `adaptive-reader` subset and a Linux single-shared job
  that installs and consumes the unified package.

## [0.2.0] - 2026-07-31

### Changed

- fast-gdb is now explicitly a **Reader-only** FileGDB product.
- FileGDB creation and editing are delegated to GDAL/OpenFileGDB or ArcGIS.
- The installed package exports only Reader products: `fast_gdb::linear`,
  optional `fast_gdb::hybrid`, optional `fast_gdb::adaptive`, and optional
  `fast_gdb::unified`.
- The supported edit workflow is now: close all fast-gdb Reader objects, edit exclusively with GDAL, close all GDAL objects, then construct a fresh Reader.
- Reader objects, mmap regions, table parsers, catalogs, query engines, cursors, FID mappings and index caches must not survive an external GDAL edit.
- Same-directory GDAL update plus fast-gdb reading is explicitly classified as unsupported and may expose old, new, mixed or error states.
- Online copy/edit/switch publication is an application responsibility outside fast-gdb.
- `src/reference/usegdal` is retained as reference-only historical GDAL/OGR wrapper code. It is not built, installed, exported, release-gated, or covered by API/ABI compatibility promises.
- The optional Adaptive Reader is implemented as a Reader-only orchestration layer. Writer-active requests fail closed; source changes expire old Reader state; recovery uses a fresh GDAL read-only Dataset only after the source is quiescent.
- Coordinated `writer_active/generation` detection is the accepted deterministic contract. Uncoordinated external Writer detection is explicitly best-effort and cannot guarantee discovery of every Writer lifecycle.

### Added

- `fast_gdb::unified` source-neutral C++17 facade with owned
  `Dataset/Group/Layer/Feature/FeatureCursor` values.
- `Auto`, `FastOnly` and `GdalOnly` backend selection for local FileGDB and
  `s3://`/`/vsis3/` source classification.
- Shared `fast_gdb_runtime` dynamic library for routing, OpenFileGDB access and
  the process-wide Reader/Writer coordinator.
- Read-only `gdal_FastFileGDB` plugin with explicit registration, runtime build
  ID validation and update-open rejection.
- Frozen schemas, field Unset/Null/Value states, positive signed 64-bit FIDs,
  complete Feature Dataset groups, bounded `read_all()`, query reports and
  FastOnly native record extensions.
- Installed `fast_gdb::unified` package-consumer mode and GDAL-versioned plugin
  directory.

### Fixed

- `BinaryReader` bounds checks now use overflow-safe subtraction and reject
  cursor-plus-length `size_t` wraparound.
- VarUInt/VarInt decoding now rejects inputs longer than ten bytes or outside
  the 64-bit value range; signed encoding supports `INT64_MIN` without signed
  negation overflow.
- Unified query validation now rejects invalid filters, projections and
  envelopes before backend selection.
- `FidAscending` and native raw reads enforce allocation budgets before
  materialization.
- Feature Dataset paths use exact GDAL Group traversal; unique layer/group
  lookup is ASCII case-insensitive.
- Fast/GDAL schema parity now includes aliases, defaults, generated
  Shape_Area/Shape_Length fields and normalized ISO Z/M geometry types.
- GDAL-only opens honor `include_system_tables`, and FastFileGDB Layer metadata
  follows the actual backend and route after query fallback.
- NULL and Empty geometry states remain distinct through Reader, facade and
  `FastFileGDB`; plugin schemas preserve field domain names.
- Runtime DLL public classes are exported on Windows, and release packages
  build every installed target before installation.
- Release publishing now waits for Linux GDAL 3.9–3.13 plus macOS/Windows
  unified matrices, including installed-plugin auto-load verification.

- Focused real OpenFileGDB boundary target: `fast_gdb_gdal_read_write_boundary_test_runner`.
- A release-gate test proving that a fully closed Reader followed by GDAL edit and complete Reader reopen observes new data.
- A characterization test that records old/new/mixed/error while GDAL holds an update Dataset against the same GDB as an open fast-gdb Reader.
- ADR-007 for the Reader-only product decision and GDAL edit boundary.
- Architecture, usage and evidence documents defining Reader quiescence, GDAL lifecycle and result interpretation.
- CI checks that verify no Writer target or installed Writer headers remain.
- `src/reference/usegdal/README.md` documenting the non-product reference boundary.
- Accepted ADR-008 defining Adaptive Reader write-activity detection, source-change validation, Reader invalidation and fresh GDAL read-only recovery.
- Active design-first implementation plan `docs/gdal/02_AdaptiveReader写入检测与GDAL回退计划.md`, including phased implementation, test names, stress gates and performance budgets.

### Removed

- `fast_gdb::writer`.
- `VersionedGdbStore`, `GdbReaderSnapshot`, `GdbWriteTransaction` and generation publication APIs.
- Installed Writer headers and the `include/fast_gdb/writer` tree.
- The self-developed FileGDB binary Writer implementation under `src/edgar/explorgdb/writer`.
- Append, Update, Delete, Transaction, Recovery, table/index Writer and atomic publication code from the supported product surface.
- Writer tests, Writer performance tools, Writer-specific workflows, ADRs, roadmaps, design documents and evidence reports.
- Writer package-consumer mode.
- The `usegdal` wrapper library from root CMake targets, installation, package exports and formal test gates; its source remains available as reference material.

### Validation status

- Linux ASan/UBSan CI covers geometry and the complete GDAL-free Reader;
  CodeQL and Dependency Review add static analysis and dependency checks,
  while Dependabot monitors pinned GitHub Actions weekly.
- The Reader-only build graph, install surface and boundary tests are implemented on the development branch.
- Formal acceptance requires usable CMake/CTest logs and artifacts for the pure Reader surface and the GDAL boundary target.
- Characterization observations are diagnostic only and never constitute a concurrent read/write support statement.
- Reference-only `usegdal` code is intentionally not claimed as build-validated or production-ready.
- ADR-008 is Accepted for the optional Adaptive target. Its local runtime, coordination tests, GDAL write/reopen matrix and install consumer are implemented; cross-platform, sanitizer, multi-GDAL and performance evidence remain separate gates. ADR-007 remains the external-edit contract for uncoordinated Writer workflows.
- ADR-009 is Accepted for the local facade and plugin. S3 routing remains
  Experimental / Unverified until real AWS fixtures, failure injection and
  performance characterization pass.
- Current local evidence: GDAL 3.13 has 461 PASS, 21 SKIPPED and 0 FAIL;
  GDAL OFF has 120 PASS; GDAL 3.9.3, ASan/UBSan and TSan focused gates each
  have 31 PASS plus one real-AWS SKIPPED; all three package consumers pass.

## [0.1.0] - 2026-07-13

### Added

- C++17 FileGDB reader products: dependency-free `fast_gdb_linear` and optional GDAL-backed `fast_gdb_hybrid`.
- Unified `GeometryModel` / `GeometryValue` and ISO WKB-first output.
- Point, MultiPoint, Polyline and Polygon support, including multipart, holes, islands, Z, M and ZM.
- Built-in linearization for CircularArc, CubicBezier and EllipticArc descriptors.
- Exact bbox predicates and `.spx` candidate filtering through the shared geometry model.
- Explicit Hybrid GDAL fallback with configurable fast-gdb/GDAL FID offset mapping.
- CMake install targets, relocatable package configuration and CPack archives.
- Windows, Linux and macOS pure C++ CI; Linux Hybrid and sanitizer release gates.

### Fixed

- ArcGIS M-enabled 2D curves that encode the entire missing M array as a single FileGDB `0x42` marker.
- Transactional curve-tail parsing so canonical M arrays remain preferred and malformed descriptors fail closed.
- Missing M values preserve measured dimensionality and surface as `NaN` instead of consuming descriptor bytes.

### Validation

- Real `testcurve.gdb` acceptance: 2/2 `Curve_Polyline_M_FC` features use `BuiltinCurve`, with zero GDAL fallback.
- FID mapping, WKB type, bbox, length and whole-layer spatial query agree with GDAL within the published tolerance.
- Release and ASan/UBSan/LSan real-data runs report zero failures.

### Known boundaries

- Pure C++ output is linearized standard WKB; native ArcGIS curve objects are not preserved.
- MultiPatch is available only through Hybrid degraded support and does not preserve complete surface semantics.
- Unknown or future FileGDB geometry encodings are not claimed as supported.
- FileGDB editing is outside the fast-gdb product scope.

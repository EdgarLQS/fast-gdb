# Test Index

文档说明与验收规则见 [`docs/quality/07_测试索引.md`](../docs/quality/07_测试索引.md)。

元数据、Domain、Relationship Class 和 Feature Dataset 的真实数据生成要求见
[`docs/quality/12_元数据完整解析验收数据清单.md`](../docs/quality/12_元数据完整解析验收数据清单.md)。

## Learning lab tests

`tests/learning/` 使用 Python 标准库验证 18 个课程模块、标准答案视图和查看记录、掌握状态、间隔复习、实验/证据产物、口试会话、并发与崩溃锁、CLI、核心数据 SHA-256，以及本地服务的 Origin 和路径边界。

```bash
python3 -m unittest discover -s tests/learning -v
```

课程测试证明学习工具合同，不替代 Reader 产品测试和真实 ArcGIS/GDAL 验收。

## Reader release gates

| Target | Scope |
|---|---|
| `fast_gdb_geometry_test_runner` | Portable geometry, topology and WKB contracts |
| `fast_gdb_hybrid_test_runner` | GDAL-backed curve fallback and real-data release contracts |
| `gdb_tutorial_test_runner` | Full Reader, query, index and direct-GDAL parity suite |
| `fast_gdb_gdal_read_write_boundary_test_runner` | GDAL edit / fast-gdb Reader lifecycle boundary |
| `fast_gdb_adaptive_reader_test_runner` | Adaptive coordinator, independent Reader concurrency and GDAL matrix |
| `fast_gdb_unified_test_runner` | Dataset/Group/Layer/Cursor unified facade, routing, GDAL fallback, shared coordinator |
| `fast_gdb_driver_test_runner` | FastFileGDB GDAL driver registration, Group/filter/reset, read-only contract |
| `fast_gdb_driver_mismatch_test_runner` | runtime/plugin build ID mismatch rejects registration |

## Unified facade tests

File:

```text
tests/fast_gdb/unified/test_backend_contract.cpp
tests/fast_gdb/unified/test_unified_fast.cpp
tests/fast_gdb/unified/test_routing.cpp
```

Tests:

- `UnifiedFastFacadeTest.*` (20 tests)
  - Dataset open, schema freeze, streaming, cursor, read_all, backend report, etc.
- `UnifiedGdalFacadeTest.*` (6 tests)
  - GDAL fallback, concurrent policy, S3 routing (1 skip)
- `UnifiedRoutingTest.*` (1 test)
  - Source URI parsing

Run:

```bash
cmake -S . -B build-unified \
  -DFAST_GDB_WITH_GDAL=ON \
  -DFAST_GDB_BUILD_UNIFIED=ON \
  -DFAST_GDB_BUILD_GDAL_DRIVER=ON
cmake --build build-unified \
  --target fast_gdb_unified_test_runner --parallel
ctest --test-dir build-unified --output-on-failure \
  -R '^unified\.'
```

## FastFileGDB GDAL driver tests

File:

```text
tests/fast_gdb/gdal_driver/test_fastfilegdb_driver.cpp
tests/fast_gdb/gdal_driver/test_build_id_mismatch.cpp
```

Tests:

- `FastFileGdbDriverTest.*` (4 tests)
  - Registration, read-only, filter/reset, Feature Dataset hierarchy
- `FastFileGdbDriverMismatchTest.*` (1 test)
  - Build ID mismatch rejects registration

## GDAL boundary tests

File:

```text
tests/fast_gdb/boundary/gdal_reader_lifecycle/test_gdal_write_fast_reader_visibility.cpp
```

Tests:

- `SupportedQuiescedReaderWorkflowReopensWithNewData`
  - formal supported contract;
  - Reader closes before GDAL update;
  - GDAL closes before Reader reopen;
  - reopened Reader must see new data.

- `SameDirectoryReadWhileGdalWriterIsOpenIsCharacterizationOnly`
  - unsupported overlap characterization;
  - records old/new/mixed/error;
  - no overlap observation is treated as a product guarantee;
  - full close and reopen must still see new data.

Run:

```bash
cmake -S . -B build-boundary \
  -DFAST_GDB_WITH_GDAL=ON \
  -DFAST_GDB_BUILD_FULL_TESTS=OFF \
  -DFAST_GDB_BUILD_TOOLS=OFF \
  -DBUILD_TESTING=ON
cmake --build build-boundary \
  --target fast_gdb_gdal_read_write_boundary_test_runner --parallel
ctest --test-dir build-boundary --output-on-failure \
  -R '^gdal-reader-boundary\.'
```

## Adaptive Reader tests

ADR-008 and planning document 22 define the implemented Adaptive Reader target:

```text
fast_gdb_adaptive_reader_test_runner
adaptive-reader.unit.*
adaptive-reader.coordinated.*
adaptive-reader.gdal-unverified.*
adaptive-reader.parity.*
adaptive-reader.lifecycle.*
adaptive-reader.stress.*
```

Contract tests:

- `StableSourceUsesFastVerified`;
- `WriterPendingStopsNewFastReads`;
- `DeterministicPendingDrainKeepsLeaseUntilMaterialized`;
- `PendingCancellationIsRecordedByFastRead`;
- `FastCursorExpiresAtNextSafePoint`;
- `PendingTimeoutClearsPendingAndRecovers`;
- `UpdatePermitRequiresFastReadersDrained`;
- `UpdateOpenFailureCancelsPending`;
- `AbandonedActiveTokenRemainsFailClosed`;
- `DefaultPolicyReturnsBusyWithoutCallingBackends`;
- `ExplicitPolicyUsesFreshGdalUnverified`;
- `UnverifiedResultIsNeverReportedVerified`;
- `GdalFailureKeepsDiagnosticAndConsistency`;
- `ClosedUpdateNotificationIncrementsGeneration`;
- `OldReaderExpiresAfterClosedUpdateNotification`;
- `PostWriteRebuildReturnsFastVerified`;
- `AllQueryKindsMatchOnStableSource`;
- `RepackNeverOverlapsFastMmap`;
- `MultipleReadersSingleWriterStress`.

The full Reader runner also includes:

- `ReaderConcurrencyTest.IndependentReadersReturnIdenticalFeatureDigests`;
- `CorruptInputConformance.*`.

## Optional historical geometry parity

`RealDataReleaseContractTest.HistoricalGdbEveryNonCurveGeometryMatchesGdal`
uses `FAST_GDB_HISTORICAL_DATASET` to compare every spatial row's NULL/EMPTY
state and normalized output coordinates, geometry type, and Z/M dimensions
with GDAL. Nonspatial rows must have no geometry field in either implementation.
The test skips when no dataset is configured. The original testcurve contract
retains its separate curve-count and fail-closed topology expectations.
This comparison does not establish ArcGIS provenance or raw curve preservation.

`HistoricalSpatialQueriesMatchIndependentGeometryScan` uses the same historical
dataset variable. It compares public Reader Bbox and SpatialWhere results with
complete GDAL geometry scans, including quadrant, whole-extent and disjoint
windows. The oracle does not use GDAL spatial-filter/index candidate selection;
SPX candidate-path counts are reported separately.

`HistoricalAttributeIndexesMatchIndependentRecordScan` compares six operators on
ordinary numeric/string ATX keys with independent GDAL record scans. It also
requires actual ATX use for INT16/FLOAT32 SpatialWhere queries. Date/GUID indexes
are reported separately and excluded from its native pass count. Legacy v9 index
metadata makes this test skip; `HistoricalUnknownIndexMetadataReturnsUnsupported`
then verifies that existing ATX files with unparsed metadata return explicit
`Unsupported`. The modern fixture skips the latter test when no such files exist.
See [typed ATX evidence](../docs/plan/evidence/2026-11-07-typed-atx.md).

`HistoricalUuidPredicatesMatchIndependentRecordScan` uses the same environment
variable and independently scans GDAL UUID fields. It compares six WHERE
operators with lowercase and uppercase/braced literals. Recognized GUID ATX
requests and SpatialWhere comparisons now require native index use, with full
FID parity. Legacy v9 metadata remains unsupported. Historical scope and
synthetic supplements are distinguished in [GUID native evidence](../docs/plan/evidence/2026-11-07-guid-native.md).
`AttributeIndexSafetyTest.UuidAsciiKeysUseTypedCanonicalOrderAcrossPages`
checks v1/v2 layouts and high 64-bit FIDs. `SpatialWhereUuidTest.*` uses GDAL-written
GUID rows with explicitly synthetic multileaf ATX to verify normal and damaged
index paths; these are not ArcGIS-authored index acceptance.

`HistoricalDatePredicatesMatchIndependentRecordScan` independently converts GDAL
DateTime calendar components with CPL date functions, then checks six WHERE and
SpatialWhere operators at each value and adjacent milliseconds. Recognized date
ATX use is asserted separately; v9 metadata fallback is not counted as native.
`AttributeIndexSafetyTest.TemporalMillisecondsKeepEqualKeysAcrossLeafBoundaries`
covers submillisecond key groups spanning two leaves, negative epochs, wide dates
and invalid keys. See [date-index evidence](../docs/plan/evidence/2026-11-07-date-index.md).

## String index semantics

`SpatialWhereUnicodeTest.*` checks complete field comparisons after ATX candidate
selection, including spaces, NULL, Unicode folding collisions and truncated keys.
`StringKeysPreserveSpacesSurrogatesAndPhysicalOrder` separately verifies physical
UTF-16 keys; those raw keys are not full field values. QueryEngine validates index completeness and actual field values before caching
bounded per-leaf ranges within a catalog snapshot; warm queries select overlapping
ranges and recheck fields. Raw ATX queries retain physical-key semantics.
`AttributeStringCacheTest.*` covers proof failures, conservative interval bounds,
concurrency, budgets and invalidation. The multi-page Unicode suite supports
`FAST_GDB_STRING_BENCHMARK_ROWS` and an explicit short-value scale variant.
Numeric/GUID navigation remains unchanged. See [semantics](../docs/plan/evidence/2026-11-07-string-index-semantics.md)
and [directory performance and remaining gates](../docs/plan/evidence/2026-11-08-string-directory.md).

## CLI typed ATX regression

With full tests and tools enabled, `full.cli.typed-atx` runs the actual CLI through
`tools/ci/verify_typed_atx_cli.py`. It verifies automatic schema binding, explicit
standalone types, exact INT64 boundaries, FLOAT32 overlapping flags, GUIDs,
Unicode paths, nonzero error exits and unchanged input hashes. The fixed GDB
manifest is a prerequisite. Modern historical Float32 commands run only when that
fixture is configured; [evidence](../docs/plan/evidence/2026-11-07-cli-typed-atx.md)
distinguishes those optional commands.

## Opt-in Reader contention benchmarks

- `TablxCacheBenchmarkTest.SharedHitContentionProfile` measures concurrent cache
  hit throughput and sampled latency using real `.gdbtablx` file identities and
  synthetic immutable offset values. Enable it with
  `FAST_GDB_TABLX_CACHE_BENCHMARK=1`; provide the dataset, CSV output path, and
  optional iteration count through the matching `FAST_GDB_TABLX_CACHE_BENCHMARK_*`
  variables.
- `ReaderConcurrencyBenchmarkTest.SharedLayerOpenAndFidReadProfile` measures
  concurrent Reader open plus first active FID reads on the three testcurve CRS
  point layers and checks each field digest against a sequential baseline.
  Enable it with `FAST_GDB_READER_CONTENTION_BENCHMARK=1`; set
  `FAST_GDB_CURVE_DATASET`, `FAST_GDB_READER_CONTENTION_OUTPUT`, and optionally
  `FAST_GDB_READER_CONTENTION_ITERATIONS`.

These benchmarks are opt-in and are skipped by ordinary CTest runs. They do not
clear the OS file cache or establish cold-start disk I/O performance.

The coordinated gate distinguishes two contracts:

- stable fast reads and post-write rebuilds are correctness gates and must be
  `Verified`;
- GDAL reads during `WriterPending` or `WriterActive` are routing and ownership
  gates only. A successful result must be `UnverifiedConcurrentRead`, and its
  old/new/mixed value is characterization rather than a correctness assertion.

The Writer may open its update Dataset only after all fast Reader leases are
released. External-process Writer detection is outside the first implementation
scope and cannot be inferred from these planned tests.

The local GDAL reopen matrix additionally covers Create/DeleteFeature,
Create/DeleteField, index creation and extent refresh; index deletion is recorded
as `SKIPPED` when the selected OpenFileGDB driver does not implement that edit.

## ArcGIS attachment conformance

`ReaderContractTest.ReadsArcGisAttachmentFixtureWhenConfigured` and
`UnifiedFastFacadeTest.ReadsArcGisAttachmentPayloadsWhenConfigured` read a
dedicated ArcGIS-authored attachment GDB and compare each `DATA` BLOB byte for
byte with the source payload listed in the ArcPy oracle TSV. The Reader test
checks the `GlobalID`/`REL_GLOBALID` relationship, attachment metadata and
row fields; the Unified test checks reads by public ObjectID. Together they
cover multiple files on one parent, a parent with no attachments, Unicode
names, and bounded reads.
Generate the fixture with
`tests/createdata/python/generate_attachment_fixture.py` in ArcGIS Pro Python,
then set `FAST_GDB_ATTACHMENT_DATASET` and
`FAST_GDB_ATTACHMENT_EXPECTED_TSV`. Without both variables the test is skipped;
that skip does not satisfy S2.5 acceptance.

## Product-surface tests

`tests/package_consumer` supports:

- `linear`;
- `hybrid`;
- `adaptive`;
- `unified`.

There is no Writer consumer mode or `usegdal` consumer mode. `adaptive` and
`unified` are optional GDAL/threaded package variants; the `linear` consumer is
separately verified with GDAL disabled.

统一 facade 和 `FastFileGDB` 是 v0.2.0 本地 release gate。真实 `/vsis3/`
characterization 尚未执行，因此 S3 仍是 Experimental / Unverified。

## Reference-only `usegdal`

`src/reference/usegdal` is retained as historical GDAL/OGR wrapper source. It is not linked into any release-gate target. Its old wrapper-specific tests are not part of the active test suite.

Formal Reader parity and lifecycle tests call the official GDAL API directly so the supported boundary is not coupled to reference wrappers.

## Removed active test scope

The repository no longer builds or maintains as release gates:

- self-developed FileGDB Writer tests;
- Append/Update/Delete/Transaction/Recovery product tests;
- VersionedGdbStore tests;
- Writer performance tests;
- GDAL BatchWriter/Transaction wrapper tests.

The corresponding `usegdal` source may remain for reference, but it is not considered tested or production-supported.

## Result policy

- `PASS` requires executed test steps and assertions;
- `SKIPPED` is not acceptance;
- runner failures without steps/logs are infrastructure failures;
- characterization output is diagnostic and cannot establish concurrent read/write support;
- `UnverifiedConcurrentRead` must never be counted as a verified data-correctness result;
- Adaptive Reader test discovery is a release-gate requirement;
- reference-only source presence is not release evidence.

## Windows acceptance (2026-07-31)





Full acceptance report: [`ACCEPTANCE_REPORT.md`](../docs/quality/acceptance/ACCEPTANCE_REPORT.md)
Evidence archive: `release-evidence/2026-07-31-win-acceptance/`

| Test runner | Total | Pass | Skip | Fail | Notes |
|---|---|---|---|---|---|
| `gdb_tutorial_test_runner` | 303 | 291 | 11 | 1 | 1 env-limit (GDAL data lacks XML metadata) |
| `fast_gdb_geometry_test_runner` | 101 | 101 | 0 | 0 |  |
| `fast_gdb_adaptive_reader_test_runner` | 41 | 40 | 1 | 0 | 1 skip (OpenFileGDB 不支持删除索引) |
| `fast_gdb_unified_test_runner` | 27 | 26 | 1 | 0 | 1 skip (S3 fixture) |
| `fast_gdb_driver_test_runner` | 4 | 4 | 0 | 0 |  |
| `fast_gdb_driver_mismatch_test_runner` | 1 | 1 | 0 | 0 |  |
| `fast_gdb_gdal_read_write_boundary_test_runner` | 2 | 2 | 0 | 0 |  |
| `fast_gdb_hybrid_test_runner` | 11 | 4 | 7 | 0 | All overlap with tutorial runner |
| **Unique total** | **479** | **465** | **13** | **1** | **0 product code defects** |

## Numeric NaN and infinity boundaries

`AttributeIndexSafetyTest.NaN*` rejects unordered NaN leaf/separator keys and
NaN probes without publishing candidates. `InfinitiesAndSignedZeroRetainOrderedIeeeComparisons`
compares both FLOAT32/FLOAT64 layouts with IEEE expectations. The NaN tests in
`SpatialWhereIndexFallbackTest` verify real-field scan fallback and explicit
non-finite public-request errors. See [evidence and remaining integrity checks](../docs/plan/evidence/2026-11-08-numeric-special-values.md).

## Bound attribute integrity and incomplete source rows

`SourceProofRecoversWrongKeysAndFullyScansMissingOrInvalidFids` exercises native
SPX mutations across cold/warm ordinary and fused queries with independent
source-row truth. The six native geometry types also compare interior windows
against GDAL read-back geometries; file replacement and the Unified synthetic
index-declaration refresh test cover stale proofs. See [query proof evidence](../docs/plan/evidence/2026-11-08-spx-query-source-proof.md).

`AttributeIndexBindingTest` pins deterministic `.gdbindexes` binding: index
names match exactly, column names match case-insensitively, duplicate names for
different fields are `Ambiguous` (the query fails closed as `Unsupported`), and
the combined planner tries all direct index names for a field before reporting a
missing file. See [binding evidence](../docs/plan/evidence/2026-11-10-index-name-binding.md).

`SpatialWhereIndexFallbackTest.MissingIndexEntryReportsCoverageProofFailure`
removes one native SPX entry while keeping page/total counts self-consistent;
the builder must report `source coverage missing for active geometry`, publish
no directory cache and fall back to a complete scan. The real-data CRS test
prints `[crs-proof]` reason/metrics for each CRS layer and window. See
[CRS diagnosis entry](../docs/plan/evidence/2026-11-10-crs-proof-diagnosis.md).

`SpatialSourceCacheTest` covers positive-proof snapshot identity, retryable
failures, concurrent cold builds, byte/count LRU limits, and catalog rescan
invalidation without metadata changes. Real GDAL layers also exercise cached
proofs. QueryEngine now consumes the same cache; the linked record describes
the earlier component stage. See [cache evidence](../docs/plan/evidence/2026-11-08-spx-source-cache.md).

`CanonicalTableBoundsMatchNativeEnvelopesAndPreserveNullEmpty` compares actual
GDAL-written point/multipoint/line/polygon and ZM layers with read-back envelopes
and builds source directories from persisted SPX files. `SpatialSourceTableTest`
also exercises the table callback without a GDAL runtime. Entry-point coverage
is listed above. See [table source evidence](../docs/plan/evidence/2026-11-08-spx-table-source.md).

`SpatialSourceIndexTest` verifies pinned-handle v1/v2 leaf I/O, wrong physical
keys, missing/duplicate FIDs, callback failure, snapshot changes and candidate
budget rejection without publishing partial output. Source bounds are synthetic
callbacks; actual-table and QueryEngine coverage is listed above.
See [I/O adapter scope](../docs/plan/evidence/2026-11-08-spx-source-index-io.md).

## Source-proof scale and candidate budget

`SpatialSourceProofBenchmark.ColdBuildMatrix` and `WarmQueryMatrix` report
source-directory build time, retained bytes/leaves/entries, SPX page reads,
candidate counts and warm-query latency while asserting the Fast FID set equals
an independent GDAL full geometry scan. The GDAL spatial filter is printed as a
timing reference only and its divergence from geometry truth is reported, since
it disagrees with a scan on some real indexes. They are gated by
`FAST_GDB_RUN_SPATIAL_BENCHMARKS=1` plus
`FAST_GDB_BENCHMARK_PATH`; optional variables are `FAST_GDB_BENCHMARK_CASE`,
`FAST_GDB_BENCHMARK_TRIALS`, `FAST_GDB_BENCHMARK_LAYER`,
`FAST_GDB_BENCHMARK_BACKEND` (`fast`/`gdal`/`both`) and the strict-cold pair
`FAST_GDB_BENCHMARK_STRICT_COLD=1` +
`FAST_GDB_BENCHMARK_CACHE_CLEAR_COMMAND`. See
[scale and budget evidence](../docs/plan/evidence/2026-11-09-spx-source-proof-scale-budget.md)
and [real multi-level SPX evidence](../docs/plan/evidence/2026-11-11-real-multilevel-spx-matrix.md).

## Attribute-index plan benchmark

`AttributePlanBenchmark.ConfiguredPredicate` compares one bound attribute
predicate against a full field scan. It measures a cold path (fresh catalog and
first query per trial) and a warm path (warm-up query, then repeated trials),
prints the execution path, candidate count, pages visited, directory hit and
whether the nonselective plan switched to a full scan, verifies the matched FIDs
against an independent GDAL full scan, and times the same predicate through the
`WHERE` entry point. It is gated by `FAST_GDB_RUN_ATTRIBUTE_BENCHMARKS=1` plus
`FAST_GDB_ATTR_BENCHMARK_PATH`, `_LAYER`, `_FIELD` and `_VALUE`; optional
variables are `_OP` (`=`, `!=`, `<`, `<=`, `>`, `>=`) and `_TRIALS`. Numeric and
string fields are supported; Int64 uses the exact integer entry point. The
benchmark does not clear the OS file cache, so "cold" means a fresh Reader graph,
not physical cold I/O.

`SpatialSourceBudgetTest` requires `FAST_GDB_RUN_BUDGET_TESTS=1` and a
`FAST_GDB_BENCHMARK_PATH` fixture with at least ~8.4M uniform rows. It verifies
that a 25% window exceeds the 2,097,152-candidate budget, falls back to a full
scan with no partial candidates, keeps the same behavior on a warm cached
proof, and that a 0.1% window still uses proven candidates. Both paths compare
FIDs with GDAL. The directory 16M-slot/16MB budget remains unit-tested rather
than end-to-end generated.

## Curve source bounds

`CurveGeometryContract.ConservativeBoundsContainAllLinearizedSamples` verifies
that the conservative bounds computed from the original curve payload contain
every linearized sample for three-point/full/circle-center arcs, Bezier,
axis-aligned/complete/rotated ellipses, line-form descriptors and mixed
linear+curve parts. `ConservativeBoundsRejectInvalidOrUnsupportedDescriptors`
covers empty/point descriptors, endpoint-vector ellipses, zero radius, duplicate
or cross-part curve starts and non-finite control points.
`GeometryModelDecoder` checks the decoder attaches the bounds to the builtin
curve model, and `SpatialSourceTableTest.CurvePayloadUsesConservativeSourceBounds`
checks the actual table callback consumes them. See
[curve bounds evidence](../docs/plan/evidence/2026-11-10-curve-source-bounds.md).

`SpatialSourceDirectoryTest` exercises the bounded source-bounds directory core:
random-window candidate coverage, sparse/deleted slots, duplicate versus missing
FIDs, NULL/Empty, resource rejection and immutable publication. It remains a component test;
QueryEngine integration coverage is listed above. See [component scope](../docs/plan/evidence/2026-11-08-spx-source-directory-core.md).

`full.spx-level-inventory` runs the standalone v1/v2 inventory boundary tests;
the inventory of five actual GDBs found 125 SPX files containing only level-0
entries. This is corpus characterization, not source coverage acceptance.
See [inventory evidence](../docs/plan/evidence/2026-11-08-spx-corpus-levels.md).

`SpatialIndexTest.CoarseGridOffsetAndSignedLevelsKeepPointCandidates` checks
scaled grid shifts and signed mixed-level keys across v1/v2 leaves and branches,
integer/noninteger ratios and merged ranges. The CLI suite includes the coarse
origin probe. See [coarse-grid evidence](../docs/plan/evidence/2026-11-08-coarse-spx-grid.md).

`verify_typed_atx_cli.py` also checks SPX traversal failures, missing files,
invalid bounds/grids and legitimate empty results in real CLI processes, including
a damaged copy of the fixed GDB. See [SPX CLI coverage](../docs/plan/evidence/2026-11-08-spx-cli-status.md).

`SpatialWhereIndexFallbackTest.ParsedSpxWithUnreadableLeafCannotReturnSuccessfulEmptyResult`
checks a GDAL-written SPX whose trailer parses but visited page count is invalid;
bbox and combined queries must scan the full source. The v2 SPX test also checks
the optional traversal-status output. See [SPX failure evidence](../docs/plan/evidence/2026-11-08-spx-traversal-errors.md).

The native numeric scale test now checks six wide predicates against independent
GDAL field-scan FIDs and the public WHERE scan, three rounds per operator.
See [wide query evidence](../docs/plan/evidence/2026-11-08-wide-attribute-queries.md).
For warmed numeric tables with at least 4096 rows it also asserts broad predicates
select the full field scan, report the choice and read no index leaves; selective
equality probes retain the index path. See [adaptive scan evidence](../docs/plan/evidence/2026-11-08-adaptive-attribute-scan.md).

`GdbIndexesExpressionTest.FailedReadCannotExposeStaleOrPartialMetadata` covers
reusing a successful parser after file removal, a later negative name length,
and a truncated later string. See [metadata publication evidence](../docs/plan/evidence/2026-11-08-index-metadata-state.md).

Current GDAL-free ASan/UBSan/LSan verification through `becba74`: 436 PASS,
5 SKIP, no failures. The native GDAL fixture tests are outside this configuration.
See [current sanitizer evidence](../docs/plan/evidence/2026-11-08-current-sanitizers.md).

`SpatialWhereIndexFallbackTest.UnsupportedGeometryCannotBecomeSuccessfulPartialResult`
checks Unsupported/empty partial results when exact geometry evaluation fails,
including a native GDAL grid fixture that asserts the fused scan path.
See [semantic failure propagation](../docs/plan/evidence/2026-11-08-spatial-evaluation-errors.md).

The native GDAL numeric directory scale fixture checks maximum-key raw ATX
queries (`=`, `>=`, `>`) visit at most one page per tree level, including the final
child beyond all separators. See [last-child layout evidence](../docs/plan/evidence/2026-11-08-atx-last-child.md).

`GeometryLengthConformance.OverflowingVaruintCannotWrapIntoEmptyGeometry` rejects
tenth-byte overflow in mapped field and geometry scans, consistent with canonical
record reads. See [scan length boundaries](../docs/plan/evidence/2026-11-08-scan-varuint.md).

Raw ATX explicit schema/width mismatches are rejected by
`AttributeIndexSafetyTest.ExplicitSchemaCannotReinterpretIncompatibleKeyWidth`;
`AttributeIndexTest.DecodeNumericUnknownSize` rejects invented zero values.
See [key-layout validation](../docs/plan/evidence/2026-11-08-atx-key-layout.md).

`AttributeValueKeyTest` covers exact integer/IEEE keys, isolated temporal domains,
and v1/v2 unordered-leaf directories. `SpatialWhereIndexFallbackTest` covers finite
wrong keys, duplicate/missing FIDs, native Int64 values, numeric scale, and unreadable
source rows. UUID corruption tests exercise full source fallback.
`CorruptInputConformance.RejectedRowsNeverBecomePartialOrSyntheticNullCells` checks
scan failure, intentional limits, and consumed cancellation without GDAL.
See [validation and outstanding gates](../docs/plan/evidence/2026-11-08-attribute-integrity.md).

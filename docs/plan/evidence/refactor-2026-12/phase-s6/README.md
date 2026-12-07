# Phase S6 — performance confirmation after the TU splits

Baseline: `c39515b`; measured on the same machine with
`FAST_GDB_RUN_FEATURE_CURSOR_BENCHMARKS=1` after S1–S5.

`feature-cursor-100k-schema-v3.json` shows the 100k-feature WKB-first
spatial-where cursor at `cursor_median_ms = 0.883` and
`record_geometry_median_ms = 0.853`, with GDAL at `1.06`. The TU splits do not
introduce measurable overhead on this path, so no optimization change was made;
only the measurement is recorded.

Note: the measured numbers are hardware dependent. Re-run with
`FAST_GDB_RUN_FEATURE_CURSOR_BENCHMARKS=1 FAST_GDB_BENCHMARK_OUTPUT_DIR=<dir>`
to compare on another machine.

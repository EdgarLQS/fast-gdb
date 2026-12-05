#!/usr/bin/env bash
# Refactor phase gate (design doc §8).
#
# Runs the full suite on the release build, verifies the CLI oracle against the
# P0 baseline, checks the installed header set, and checks that every baseline
# exported unified symbol is still exported.
#
# Usage:
#   tools/ci/refactor_gate.sh <build-dir> [config]
#
# Exit: 0 = gate passed, non-zero = regression.

set -euo pipefail

BUILD_DIR="${1:?usage: refactor_gate.sh <build-dir> [config]}"
CONFIG="${2:-Release}"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BASE="$ROOT/docs/plan/evidence/refactor-2026-12/baseline"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

echo "== collect =="
python3 -I "$ROOT/tools/ci/collect_refactor_baseline.py" \
    --build-dir "$BUILD_DIR" \
    --install-dir "$WORK/install" \
    --output "$WORK/current" \
    --config "$CONFIG"

echo "== oracle + header + symbol check =="
python3 -I "$ROOT/tools/ci/compare_oracle.py" \
    --baseline "$BASE" \
    --current "$WORK/current" \
    --allow-added-tests \
    --headers-expect "$BASE/installed-headers.txt" \
    --symbols-expect "$BASE/exported-symbols-baseline.txt"

echo "GATE OK"

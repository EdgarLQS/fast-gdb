#!/usr/bin/env python3
"""Compare a refactor oracle run against the P0 baseline.

Inputs are baseline directories produced by `collect_refactor_baseline.py`.
The gate is strict by default: `result-oracle.json` must be identical,
`test-inventory.txt` must not lose any test, and `installed-headers.txt` /
`exported-symbols.txt` are compared against explicit expectation files.

Usage:
  compare_oracle.py --baseline <dir> --current <dir> [--headers-expect <file>]
                    [--symbols-expect <file>] [--allow-added-tests]

Exit codes: 0 = pass, 1 = regression, 2 = usage/IO error.
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path


def load_json(path: Path) -> dict:
    return json.loads(path.read_text())


def lines(path: Path) -> list[str]:
    if not path.exists():
        return []
    return [l for l in path.read_text().splitlines() if l.strip()]


def diff_removed(expected: list[str], actual: list[str]) -> list[str]:
    return sorted(set(expected) - set(actual))


def diff_added(expected: list[str], actual: list[str]) -> list[str]:
    return sorted(set(actual) - set(expected))


def compare_json(left: dict, right: dict) -> list[str]:
    problems: list[str] = []
    for fixture in sorted(set(left) | set(right)):
        if fixture not in left:
            problems.append(f"new fixture in current: {fixture}")
            continue
        if fixture not in right:
            problems.append(f"fixture missing in current: {fixture}")
            continue
        lentry, rentry = left[fixture], right[fixture]
        for cmd in sorted(set(lentry) | set(rentry)):
            if cmd not in lentry:
                problems.append(f"{fixture}/{cmd}: new command output")
            elif cmd not in rentry:
                problems.append(f"{fixture}/{cmd}: command output missing")
            elif lentry[cmd] != rentry[cmd]:
                problems.append(f"{fixture}/{cmd}: output differs")
    return problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", required=True, type=Path)
    parser.add_argument("--current", required=True, type=Path)
    parser.add_argument("--headers-expect", type=Path)
    parser.add_argument("--symbols-expect", type=Path)
    parser.add_argument("--allow-added-tests", action="store_true")
    parser.add_argument("--oracle", default="result-oracle.json")
    args = parser.parse_args()

    try:
        baseline = load_json(args.baseline / args.oracle)
        current = load_json(args.current / args.oracle)
    except (OSError, json.JSONDecodeError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    problems: list[str] = []
    problems += compare_json(baseline, current)

    base_tests = lines(args.baseline / "test-inventory.txt")
    cur_tests = lines(args.current / "test-inventory.txt")
    missing = diff_removed(base_tests, cur_tests)
    added = diff_added(base_tests, cur_tests)
    if missing:
        problems.append(f"lost {len(missing)} test(s): " + ", ".join(missing[:10]))
    if added and not args.allow_added_tests:
        problems.append(f"added {len(added)} test(s) (pass --allow-added-tests): "
                        + ", ".join(added[:10]))

    rc_file = args.current / "ctest-returncode.txt"
    if rc_file.exists() and rc_file.read_text().strip() != "0":
        summary = lines(args.current / "ctest-summary.txt")
        problems.append("ctest failed: " + ("; ".join(summary) or "no summary"))

    if args.headers_expect:
        expect = lines(args.headers_expect)
        actual = lines(args.current / "installed-headers.txt")
        missing = diff_removed(expect, actual)
        added_h = diff_added(expect, actual)
        if missing:
            problems.append("installed headers missing: " + ", ".join(missing))
        if added_h:
            problems.append("unexpected installed headers: " + ", ".join(added_h))

    if args.symbols_expect:
        expect = lines(args.symbols_expect)
        actual = lines(args.current / "unified-exports.txt")
        missing = diff_removed(expect, actual)
        if missing:
            problems.append("exported symbols missing: " + ", ".join(missing))

    if problems:
        print("ORACLE MISMATCH")
        for problem in problems:
            print(f"  - {problem}")
        return 1

    print("ORACLE OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())

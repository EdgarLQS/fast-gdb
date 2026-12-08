#!/usr/bin/env python3
"""Collect the refactor baseline oracle (P0).

Produces deterministic artifacts under the output directory:

  test-inventory.txt      CTest test names and labels
  ctest-<config>.log      Full ctest output (pass/fail summary)
  result-oracle.json      CLI explore/query results for the fixture set
  installed-headers.txt   Headers installed by `cmake --install`
  exported-symbols.txt    Dynamic symbols exported by the runtime library
  backend-behavior.json   (placeholder written by the C++ probe, if available)
  meta.json               Environment and command provenance

Every artifact must be byte-stable across reruns on the same tree. The
oracle comparator (`compare_oracle.py`) diffs a later run against this set.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
import sys
from pathlib import Path


def repo_root() -> Path:
    return Path(__file__).resolve().parents[2]


def run(cmd: list[str], *, cwd: Path, timeout: int = 600,
        check: bool = False) -> subprocess.CompletedProcess[str]:
    result = subprocess.run(
        cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout)
    if check and result.returncode != 0:
        raise SystemExit(
            f"command failed ({result.returncode}): {' '.join(cmd)}\n"
            f"{result.stdout}\n{result.stderr}")
    return result


def find_fixtures(root: Path) -> list[Path]:
    """Deterministic fixture set: real data plus committed generated GDBs."""
    candidates = [
        root / "test_data/gdb/acceptance_metadata.gdb",
        root / "test_data/gdb/dltb_999999.gdb/dltb_999999.gdb",
        root / "test_data/gdb/testcurve.gdb",
        root / "test_data/gdb/synthetic_v4_dense_gdal_reference.gdb",
        root / "test_data/benchmark/wide_50_gdal.gdb",
    ]
    return [p for p in candidates if p.is_dir()]


def normalize(text: str, root: Path) -> str:
    """Strip volatile parts so reruns are byte-stable."""
    text = text.replace(str(root), "<ROOT>")
    text = re.sub(r"\b(0x[0-9a-fA-F]+)\b", r"<HEX>", text)
    # 0.123 ms / 4.5 s timings
    text = re.sub(r"\b\d+\.\d+\s*(ms|us|µs|s)\b", "<TIME>", text)
    return text


def cli_oracle(build_dir: Path, fixtures: list[Path], root: Path) -> dict:
    cli = build_dir / "bin" / "explorgdb_cli"
    if os.name == "nt":
        cli = cli.with_suffix(".exe")
    if not cli.exists():
        raise SystemExit(f"CLI not found: {cli}")

    oracle: dict[str, dict[str, str]] = {}
    for fixture in fixtures:
        key = fixture.relative_to(root).as_posix()
        entries: dict[str, str] = {}
        explore = run([str(cli), "explore", str(fixture)], cwd=root)
        entries["explore"] = normalize(explore.stdout, root)
        # Dump the first data table's records for a compact, high-signal oracle.
        for table_id in (4, 11):
            table = fixture / f"a{table_id:08d}.gdbtable"
            if table.exists():
                dump = run([str(cli), "dump-records", str(table)], cwd=root)
                entries[f"dump-records-{table_id}"] = normalize(
                    dump.stdout, root)
        oracle[key] = entries
    return oracle


def ctest_inventory(build_dir: Path, root: Path) -> tuple[str, str]:
    listing = run(["ctest", "--test-dir", str(build_dir), "-N"], cwd=root)
    lines = []
    for line in listing.stdout.splitlines():
        match = re.match(r"\s*Test\s+#\d+:\s*(.+)$", line)
        if match:
            lines.append(match.group(1).strip())
    return "\n".join(lines) + "\n", listing.stdout


def run_ctest(build_dir: Path, root: Path, config: str) -> tuple[str, int]:
    result = run(
        ["ctest", "--test-dir", str(build_dir), "-C", config,
         "--output-on-failure"],
        cwd=root, timeout=3600)
    return normalize(result.stdout + result.stderr, root), result.returncode


def installed_headers(install_dir: Path) -> str:
    include = install_dir / "include"
    if not include.exists():
        return ""
    headers = sorted(
        p.relative_to(include).as_posix()
        for p in include.rglob("*") if p.is_file())
    return "\n".join(headers) + ("\n" if headers else "")


def exported_symbols(install_dir: Path) -> str:
    libs = sorted(
        p for p in install_dir.rglob("*")
        if p.is_file() and (".dylib" in p.name or
                            re.fullmatch(r"libfast_gdb_runtime\.so(\..*)?",
                                         p.name) or
                            p.suffix == ".dll" and "fast_gdb" in p.name))
    # Prefer the versioned concrete file over symlinks.
    libs = [p for p in libs if not p.is_symlink() and p.suffix != ".a"]
    if not libs:
        return ""
    lib = libs[0]
    if sys.platform == "darwin":
        cmd = ["nm", "-gU", "--defined-only", str(lib)]
    elif os.name == "nt":
        cmd = ["dumpbin", "/exports", str(lib)]
    else:
        cmd = ["nm", "-D", "--defined-only", "-C", str(lib)]
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode != 0:
        return f"# nm failed: {result.stderr.strip()}\n"
    symbols = sorted(
        line for line in result.stdout.splitlines()
        if line.strip() and not line.startswith((" ", "\t")))
    return "\n".join(symbols) + "\n"


def unified_exports(install_dir: Path) -> str:
    """Demangled unified exports, normalized for cross-run comparison."""
    libs = sorted(
        p for p in install_dir.rglob("*")
        if p.is_file() and not p.is_symlink()
        and (".dylib" in p.name or
             re.fullmatch(r"libfast_gdb_runtime\.so(\..*)?", p.name) or
             (p.suffix == ".dll" and "fast_gdb" in p.name)))
    if not libs:
        return ""
    lib = libs[0]
    if sys.platform == "darwin":
        cmd = ["nm", "-gU", "--defined-only", str(lib)]
    elif os.name == "nt":
        cmd = ["dumpbin", "/exports", str(lib)]
    else:
        cmd = ["nm", "-D", "--defined-only", "-C", str(lib)]
    nm = subprocess.run(cmd, capture_output=True, text=True)
    if nm.returncode != 0:
        return ""
    mangled = [ln.split()[-1] for ln in nm.stdout.splitlines()
               if len(ln.split()) >= 2 and ln.split()[-2] in ("T", "W")]
    if not mangled:
        return ""
    raw = "\n".join(mangled)
    if os.name == "nt":
        demangled = raw
    else:
        dem = subprocess.run(["c++filt"], input=raw, capture_output=True,
                             text=True)
        demangled = dem.stdout
    out = set()
    for line in demangled.splitlines():
        if "fast_gdb::unified::" not in line:
            continue
        line = re.sub(
            r"std::__1::basic_string_view<char, std::__1::char_traits<char>>",
            "string_view", line)
        line = re.sub(
            r"std::__1::basic_string<char, std::__1::char_traits<char>, "
            r"std::__1::allocator<char>\s*>", "string", line)
        line = line.replace("std::__1::unique_ptr<", "unique_ptr<")
        line = line.replace("std::__1::shared_ptr<", "shared_ptr<")
        line = re.sub(r"const\s*&\)", "const&)", line)
        out.add(line)
    return "\n".join(sorted(out)) + ("\n" if out else "")


def normalize_install_tree(install_dir: Path) -> None:
    """Remove files that are not byte-stable (cmake config uses paths)."""
    for name in ("fast_gdbTargets-*.cmake",):
        pass


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--install-dir", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--config", default="Release")
    parser.add_argument("--skip-ctest", action="store_true")
    parser.add_argument("--skip-install", action="store_true")
    args = parser.parse_args()

    root = repo_root()
    out = args.output
    out.mkdir(parents=True, exist_ok=True)

    fixtures = find_fixtures(root)
    oracle = cli_oracle(args.build_dir, fixtures, root)
    (out / "result-oracle.json").write_text(
        json.dumps(oracle, indent=2, sort_keys=True) + "\n")

    inventory, raw = ctest_inventory(args.build_dir, root)
    (out / "test-inventory.txt").write_text(inventory)
    (out / "test-count.txt").write_text(
        f"{len(inventory.splitlines())}\n")

    if not args.skip_ctest:
        log, rc = run_ctest(args.build_dir, root, args.config)
        (out / f"ctest-{args.config.lower()}.log").write_text(log)
        (out / "ctest-returncode.txt").write_text(f"{rc}\n")
        summary = [
            line for line in log.splitlines()
            if "tests passed" in line or "tests failed" in line
        ]
        (out / "ctest-summary.txt").write_text("\n".join(summary) + "\n")

    if not args.skip_install:
        if args.install_dir.exists():
            shutil.rmtree(args.install_dir)
        install = run(
            ["cmake", "--install", str(args.build_dir), "--config",
             args.config, "--prefix", str(args.install_dir)],
            cwd=root, check=True)
        (out / "install-log.txt").write_text(normalize(install.stdout, root))
        (out / "installed-headers.txt").write_text(
            installed_headers(args.install_dir))
        (out / "exported-symbols.txt").write_text(
            exported_symbols(args.install_dir))
        (out / "unified-exports.txt").write_text(
            unified_exports(args.install_dir))

    digest = hashlib.sha256(
        json.dumps(oracle, sort_keys=True).encode()).hexdigest()
    meta = {
        "generated_by": "tools/ci/collect_refactor_baseline.py",
        "platform": platform.platform(),
        "python": platform.python_version(),
        "build_dir": args.build_dir.name,
        "config": args.config,
        "fixtures": [f.relative_to(root).as_posix() for f in fixtures],
        "oracle_sha256": digest,
        "test_count": len(inventory.splitlines()),
    }
    (out / "meta.json").write_text(json.dumps(meta, indent=2) + "\n")
    print(json.dumps(meta, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())

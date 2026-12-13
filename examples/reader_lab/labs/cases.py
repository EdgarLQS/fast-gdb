"""Exercise successful, empty and failed reads without modifying repository data."""
from pathlib import Path
import subprocess
import sys
import tempfile


def check(label, args, expected, marker):
    run = subprocess.run(args, capture_output=True, text=True)
    output = run.stdout if expected == 0 else run.stderr
    if run.returncode != expected or marker not in output:
        raise RuntimeError(f"{label}: exit {run.returncode}\n{run.stdout}\n{run.stderr}")
    print(f"{label}: exit={run.returncode}, {marker}")


def main(cli, export):
    root = Path(__file__).resolve().parents[3] / "test_data" / "gdb"
    gdb = root / "acceptance_metadata.gdb"
    atx = gdb / "a0000000d.idx_status.atx"
    check("match", [cli, "query-atx", atx, "=", "OPEN"], 0, "Matched FIDs: 4")
    check("empty", [cli, "query-atx", atx, "=", "MISSING"], 0, "Matched FIDs: 0")
    with tempfile.TemporaryDirectory() as scratch:
        truncated = Path(scratch) / "sample.atx"
        truncated.write_bytes(atx.read_bytes()[:22])
        check("truncated", [cli, "query-atx", truncated, "=", "OPEN", "string"],
              2, "ATX query failed")
    check("wrong field", [export, gdb, "root_points", "elevation"],
          1, "Expected a String field")
    check("bad extent", [export, gdb, "root_points", "point_name", "point_id > 1",
                         "117", "40", "116", "39"], 1, "spatial filter envelope is invalid")
    v4 = root / "synthetic_v4_dense_gdal_reference.gdb"
    check("dense v4", [export, v4, "v4probe", "name"],
          0, '1,0,"row-0"\n2,0,"row-1"\n3,0,"row-2"\n4,0,"row-3"\n')


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit("usage: cases.py <explorgdb_cli> <export_names>")
    main(*sys.argv[1:])

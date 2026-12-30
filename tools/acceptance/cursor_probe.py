"""Compare opening a native cursor, fetching one row and reading a page."""
import argparse
import json
from pathlib import Path
import statistics
import subprocess

from parity import command, gdal, ogr, reference_rows


def reference_pages(db, name, where, box, page):
    first, middle = [], []
    count = last = 0
    for feature in reference_rows(db, name, where, box):
        fid = feature.GetFID()
        if fid <= last:
            raise ValueError("expected increasing OpenFileGDB FIDs, use parity.py for unordered layers")
        last = fid
        if count < page:
            first.append(fid)
        count += 1
    offset = count // 2
    if not offset:
        return count, {0: first}
    for i, feature in enumerate(reference_rows(db, name, where, box)):
        if i >= offset:
            middle.append(feature.GetFID())
            if len(middle) == page:
                break
    return count, {0: first, offset: middle}


def probe(cmd, expected):
    proc = subprocess.run(cmd, capture_output=True, text=True, timeout=300)
    if proc.returncode:
        raise RuntimeError(f"cursor probe exit {proc.returncode}: {proc.stderr[:200]}")
    header, *rows = proc.stdout.splitlines()
    if list(map(int, rows)) != expected:
        raise RuntimeError("ordered FID page mismatch against OpenFileGDB")
    path, opened, first, page, size, capacity, total = header.split()
    return dict(path=path, open_ms=float(opened), first_or_eof_ms=float(first),
                page_ms=float(page), fid_count=int(size), fid_bytes=int(capacity),
                combined_matches=int(total))


def main():
    p = argparse.ArgumentParser()
    p.add_argument("binary", type=Path)
    p.add_argument("root", type=Path)
    p.add_argument("manifest", type=Path)
    p.add_argument("--page", type=int, default=100)
    p.add_argument("--runs", type=int, default=5)
    a = p.parse_args()
    jobs = json.loads(a.manifest.read_text(encoding="utf-8"))
    if not jobs or not 1 <= a.page <= 10000 or a.runs < 1:
        p.error("need queries, 1..10000 rows per page and at least one run")
    gdal.UseExceptions()
    ogr.UseExceptions()
    for i, item in enumerate(jobs):
        path = a.root / item["db"]
        name, where, box = item["layer"], item.get("where", ""), item.get("box")
        db = gdal.OpenEx(str(path), gdal.OF_VECTOR, allowed_drivers=["OpenFileGDB"])
        count, pages = reference_pages(db, name, where, box, a.page)
        db = None
        # Share the query arguments with parity.py, replacing workers and rounds.
        prefix = command(a.binary.resolve(), path, name, where, box, 0, 1)[:-2]
        cases = [("prefix", "native", 0, 0), ("limit", "native", 0, a.page),
                 ("middle", "native", count // 2, a.page),
                 ("sorted", "sorted", 0, a.page)]
        if prefix[3] == "A":
            cases.append(("projected-prefix", "projection", 0, 0))
            cases.append(("forward-prefix", "forward", 0, 0))
            cases.append(("forward-middle", "forward", count // 2, a.page))
        if prefix[3] == "W":
            cases.append(("where-prefix", "page", 0, 0))
            cases.append(("where-middle", "page", count // 2, a.page))
        if prefix[3] in ("S", "C"):
            cases.append(("spatial-page", "page", 0, a.page))
            cases.append(("spatial-middle", "page", count // 2, a.page))
        if prefix[3] == "C":
            cases.append(("auto", "auto", 0, a.page))
            cases.append(("attribute-page", "atx-page", 0, a.page))
        samples = {case: [] for case in cases}
        for run in range(a.runs):
            for case in cases[run % len(cases):] + cases[:run % len(cases)]:
                label, mode, offset, limit = case
                cmd = prefix + [str(offset), str(limit), str(a.page), mode]
                samples[case].append(probe(cmd, pages[offset]))
        for case, group in samples.items():
            summary = {key: statistics.median(row[key] for row in group)
                       for key in group[0] if key != "path"}
            print(json.dumps(dict(query=i, case=case[0], matches=count, runs=a.runs,
                                  paths=sorted({row["path"] for row in group}), **summary)),
                  flush=True)


if __name__ == "__main__":
    main()

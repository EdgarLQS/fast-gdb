"""Concurrent Linux smoke/soak tests with private manifests from parity.py."""
import argparse
import concurrent.futures
import json
import math
from pathlib import Path
import statistics
import subprocess
import threading
import time

from parity import command, reference, gdal, ogr


def resident_kib(pid):
    try:
        for line in Path(f"/proc/{pid}/status").read_text().splitlines():
            if line.startswith("VmRSS:"):
                return int(line.split()[1])
    except (OSError, ValueError, IndexError):
        pass
    return None


def exercise(cmd, payload, timeout, barrier, seconds):
    barrier.wait(timeout=30)
    start = time.monotonic()
    with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE) as child:
        samples = []
        stop = threading.Event()

        def monitor():
            while not stop.wait(0.1):
                rss = resident_kib(child.pid)
                if rss is not None:
                    samples.append(rss)

        watcher = threading.Thread(target=monitor, daemon=True)
        watcher.start()
        try:
            out, err = child.communicate(payload, timeout=timeout)
        except subprocess.TimeoutExpired:
            child.kill()
            child.communicate()
            raise
        finally:
            stop.set()
            watcher.join()
        end = time.monotonic()
        lines = out.splitlines()
        valid = (3 <= len(lines) <= int(cmd[-2]) + 1 and end - start >= seconds
                 if seconds else len(lines) == int(cmd[-1]) + 1)
        if child.returncode or not valid:
            raise RuntimeError(f"parity failure {child.returncode}: {err[:240]!r}")
        passes = [float(line.split()[0]) for line in lines[:-1]]
        return start, end, passes, samples


def summarize(group):
    elapsed = max(x[1] for x in group) - min(x[0] for x in group)
    warm = sorted(ms for _, _, times, _ in group for ms in times[1:])
    def percentile(p):
        return warm[math.ceil(len(warm) * p) - 1]
    return dict(processes=len(group), full_queries=sum(len(x[2]) for x in group),
                wall_seconds=elapsed, full_queries_per_wall_second=sum(len(x[2]) for x in group)/elapsed,
                first_ms=[x[2][0] for x in group], warm_median_ms=statistics.median(warm),
                warm_p95_ms=percentile(.95), warm_p99_ms=percentile(.99),
                rss_kib=[dict(samples=len(s), peak=max(s, default=None),
                              middle=statistics.median(s[len(s)//3:2*len(s)//3]) if len(s)>=6 else None,
                              last=statistics.median(s[2*len(s)//3:]) if len(s)>=6 else None)
                         for _, _, _, s in group])


def main():
    p = argparse.ArgumentParser()
    p.add_argument("binary", type=Path)
    p.add_argument("root", type=Path)
    p.add_argument("manifest", type=Path)
    p.add_argument("--clients", type=int, nargs="+", default=[1, 4])
    p.add_argument("--rounds", type=int, default=20)
    p.add_argument("--workers", type=int, default=0)
    p.add_argument("--seconds", type=int, default=0,
                   help="minimum run per client, with --rounds as a hard cap")
    p.add_argument("--timeout", type=float, default=600)
    a = p.parse_args()
    if not 0 <= a.seconds <= 86400 or not math.isfinite(a.timeout) or a.timeout <= a.seconds:
        p.error("require 0..86400 seconds and a longer timeout")
    if not 2 <= a.rounds <= 500000 or not all(1 <= n <= 128 for n in a.clients):
        p.error("require 2..500000 rounds and 1..128 clients")
    gdal.UseExceptions()
    ogr.UseExceptions()
    jobs = json.loads(a.manifest.read_text(encoding="utf-8"))
    if not jobs:
        p.error("empty manifest")
    for index, item in enumerate(jobs):
        path = a.root / item["db"] if a.root.suffix != ".gdb" else a.root
        if a.root.suffix == ".gdb" and item["db"] != path.name:
            p.error("manifest does not match root")
        name, where, box = item["layer"], item.get("where", ""), item.get("box")
        db = gdal.OpenEx(str(path), gdal.OF_VECTOR, allowed_drivers=["OpenFileGDB"])
        count, payload = reference(db, name, where, box)
        db = None
        cmd = command(a.binary.resolve(), path, name, where, box, a.workers, a.rounds)
        if a.seconds:
            cmd.append(str(a.seconds))
        for n in a.clients:
            barrier = threading.Barrier(n)
            with concurrent.futures.ThreadPoolExecutor(n) as pool:
                futures = [pool.submit(exercise, cmd, payload, a.timeout, barrier, a.seconds) for _ in range(n)]
                report = summarize([future.result() for future in futures])
            print(json.dumps(dict(query=index, rows=count, workers=a.workers, minimum_seconds=a.seconds, **report)), flush=True)


if __name__ == "__main__":
    main()

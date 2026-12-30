"""Linux peak RSS comparison. Keep reference construction out of this process."""
import argparse
import json
import os
from pathlib import Path
import statistics
import subprocess
import sys


def measure(binary, root, job):
    where = job.get("where", "")
    mode = "native" if where else "projection"
    cmd = [str(binary.resolve()), str(root / job["db"]), job["layer"],
           "W" if where else "A", "0", "0", "0", "0", where, "0", "0", "100", mode]
    with subprocess.Popen(cmd, stdout=subprocess.PIPE) as proc:
        data = proc.stdout.read()
        _, status, usage = os.wait4(proc.pid, 0)
        proc.returncode = os.waitstatus_to_exitcode(status)
        if proc.returncode:
            raise RuntimeError(f"cursor probe exited with {proc.returncode}")
    header, *ids = data.splitlines()
    return ids, usage.ru_maxrss, float(header.split()[2])


def main():
    p = argparse.ArgumentParser()
    p.add_argument("before", type=Path)
    p.add_argument("after", type=Path)
    p.add_argument("root", type=Path)
    p.add_argument("manifest", type=Path)
    a = p.parse_args()
    if sys.platform != "linux":
        p.error("requires Linux wait4 peak RSS in KiB")
    jobs = json.loads(a.manifest.read_text(encoding="utf-8"))
    if not jobs or any(job.get("box") is not None for job in jobs):
        p.error("use sequential or WHERE-only cases")
    for index, job in enumerate(jobs):
        expected = None
        samples = {"before": [], "after": []}
        for name in ("before", "after", "after", "before", "before", "after"):
            ids, peak, first = measure(getattr(a, name), a.root, job)
            if expected is None:
                expected = ids
            if ids != expected:
                raise RuntimeError(f"page mismatch for case {index}")
            samples[name].append((peak, first))
        for name, runs in samples.items():
            rss, first = map(statistics.median, zip(*runs))
            print(json.dumps(dict(query=index, version=name, peak_kib=rss,
                                  first_or_eof_ms=first, rows=len(expected))))


if __name__ == "__main__":
    main()

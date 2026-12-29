"""Compare jemalloc exit profiles against the same binary before database open."""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import subprocess
import tempfile

from parity import command, reference, gdal, ogr


def stacks(profile):
    # Normalize ASLR by mapping instruction addresses to file offsets.
    data, maps = profile.split("MAPPED_LIBRARIES:")
    if not data.startswith("heap_v2/1\n"):
        raise ValueError("require jemalloc heap_v2 with lg_prof_sample:0")
    regions = []
    for line in maps.splitlines():
        parts = line.split(maxsplit=5)
        if len(parts) == 6 and "x" in parts[1]:
            start, end = (int(x, 16) for x in parts[0].split("-"))
            regions.append((start, end, int(parts[2], 16), parts[5]))

    def location(pc):
        for start, end, offset, name in regions:
            if start <= pc < end:
                return name, pc - start + offset
        raise ValueError("unmapped frame in heap profile")

    result = Counter()
    lines = data.splitlines()
    for i, line in enumerate(lines):
        if line.startswith("@ "):
            frames = tuple(location(int(a, 16)) for a in line.split()[1:])
            tag, count, size = lines[i+1].split()[:3]
            if tag != "t*:":
                raise ValueError("missing aggregate allocation counts")
            result[(frames, int(size))] += int(count.rstrip(":"))
    if not result:
        raise ValueError("no allocation stacks found in profile")
    return result


def profile(cmd, payload, rounds):
    with tempfile.TemporaryDirectory() as tmp:
        env = dict(os.environ, LD_PRELOAD="libjemalloc.so.2",
                   MALLOC_CONF="prof:true,prof_final:true,lg_prof_sample:0,prof_prefix:" + tmp + "/query")
        proc = subprocess.run(cmd, input=payload, capture_output=True, env=env, timeout=600)
        # Empty stdin exits after iostream setup but before opening any files.
        if proc.returncode != (0 if rounds else 2) or (rounds and
                len(proc.stdout.splitlines()) != rounds + 1):
            raise RuntimeError(f"unexpected probe exit {proc.returncode}: {proc.stderr[:200]!r}")
        files = list(Path(tmp).glob("query.*.f.heap"))
        if len(files) != 1:
            raise RuntimeError("require one exit profile from profiling-enabled jemalloc")
        return stacks(files[0].read_text())


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("root", type=Path)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--workers", type=int, default=4)
    args = parser.parse_args()
    gdal.UseExceptions()
    ogr.UseExceptions()
    jobs = json.loads(args.manifest.read_text(encoding="utf-8"))
    if not jobs:
        parser.error("empty manifest")
    failed = False
    for index, item in enumerate(jobs):
        path = args.root / item["db"]
        name, where, box = item["layer"], item.get("where", ""), item.get("box")
        db = gdal.OpenEx(str(path), gdal.OF_VECTOR, allowed_drivers=["OpenFileGDB"])
        count, payload = reference(db, name, where, box)
        db = None
        cmd = command(args.binary.resolve(), path, name, where, box, args.workers, 2)
        baseline = profile(cmd, b"", 0)
        for rounds in (2, 50):
            actual = profile(cmd[:-1] + [str(rounds)], payload, rounds)
            print(json.dumps(dict(query=index, rows=count, rounds=rounds,
                                  objects=sum(actual.values()), contexts=len(actual),
                                  matches_baseline=baseline == actual)), flush=True)
            failed |= baseline != actual
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())

"""Compare two installed read_features examples, including process startup and output."""

import argparse
import hashlib
import statistics
import subprocess
import tempfile
import time


def measure(command):
    with tempfile.TemporaryFile() as output:
        start = time.perf_counter()
        subprocess.run(command, stdout=output, check=True)
        elapsed = (time.perf_counter() - start) * 1000
        output.seek(0)
        digest = hashlib.sha256()
        for block in iter(lambda: output.read(65536), b""):
            digest.update(block)
        return elapsed, digest.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before")
    parser.add_argument("after")
    parser.add_argument("dataset")
    parser.add_argument("layer")
    parser.add_argument("predicate", nargs="?")
    parser.add_argument("--runs", type=int, default=10)
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be positive")
    query = [args.dataset, args.layer]
    if args.predicate:
        query.append(args.predicate)
    samples = {"before": [], "after": []}
    expected = None
    for iteration in range(args.runs + 1):
        for label in sorted(samples, reverse=bool(iteration % 2)):
            elapsed, digest = measure([getattr(args, label), *query])
            if expected is None:
                expected = digest
            if digest != expected:
                raise SystemExit(f"{label} output changed at iteration {iteration}")
            if iteration:
                samples[label].append(elapsed)
    print(f"output sha256={expected}")
    for label, values in samples.items():
        print(f"{label} n={len(values)} median_ms={statistics.median(values):.3f}")


if __name__ == "__main__":
    main()

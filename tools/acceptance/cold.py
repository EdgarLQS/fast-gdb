"""Linux cold-read probe. Eviction hints only affect fresh, private copies."""
import argparse
import ctypes
import mmap
import json
import os
from pathlib import Path
import resource
import shutil
import subprocess
import tempfile
import time

from parity import command, reference, gdal, ogr


def pages(directory):
    """Observe residency without touching the pages. None means unverified."""
    libc = ctypes.CDLL(None)
    if not hasattr(libc, "mincore"):
        return None
    total = resident = 0
    for entry in directory.iterdir():
        if not entry.stat().st_size:
            continue
        with entry.open("rb") as src, mmap.mmap(src.fileno(), 0, access=mmap.ACCESS_COPY) as view:
            n = (len(view) + mmap.PAGESIZE - 1) // mmap.PAGESIZE
            flags = (ctypes.c_ubyte * n)()
            addr = ctypes.c_void_p(ctypes.addressof(ctypes.c_char.from_buffer(view)))
            if libc.mincore(addr, ctypes.c_size_t(len(view)), flags):
                return None
            total += n
            resident += sum(flag & 1 for flag in flags)
    return [resident, total]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("root", type=Path)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--workers", type=int, default=0)
    parser.add_argument("--trials", type=int, default=3)
    parser.add_argument("--scratch", type=Path,
                        help="parent on test volume (default: working directory for "
                             "--require-cold, otherwise system temp)")
    parser.add_argument("--require-cold", action="store_true",
                        help="fail unless every fresh copy starts nonresident and triggers input")
    args = parser.parse_args()
    # System temp is often tmpfs. A fresh copy there cannot demonstrate
    # block input, even after successful fsync and eviction hints.
    if args.require_cold and args.scratch is None:
        args.scratch = Path.cwd()
    if args.scratch is not None:
        scratch = args.scratch.resolve()
        if any(p.suffix.lower() == ".gdb" for p in (scratch, *scratch.parents)):
            parser.error("choose a scratch volume outside FileGDB directories")
    jobs = json.loads(args.manifest.read_text(encoding="utf-8"))
    if not jobs or args.trials < 1:
        parser.error("need queries and at least one trial")
    gdal.UseExceptions()
    ogr.UseExceptions()
    for index, item in enumerate(jobs):
        src = args.root / item["db"]
        name, where, box = item["layer"], item.get("where", ""), item.get("box")
        db = gdal.OpenEx(str(src), gdal.OF_VECTOR, allowed_drivers=["OpenFileGDB"])
        count, payload = reference(db, name, where, box)
        db = None
        for trial in range(args.trials):
            with tempfile.TemporaryDirectory(dir=args.scratch) as tmp:
                # Copy only regular files. Never link to the original database.
                dst = Path(tmp) / src.name
                dst.mkdir()
                for entry in src.iterdir():
                    if entry.is_symlink() or not entry.is_file():
                        raise ValueError("expected a flat FileGDB directory")
                    with entry.open("rb") as reader, (dst / entry.name).open("xb") as writer:
                        shutil.copyfileobj(reader, writer, 1024 * 1024)
                        writer.flush()
                        os.fsync(writer.fileno())
                        os.posix_fadvise(writer.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
                cmd = command(args.binary.resolve(), dst, name, where, box, args.workers, 2)
                for phase in ("eviction_hint", "reopen"):
                    residency = pages(dst)
                    before = resource.getrusage(resource.RUSAGE_CHILDREN)
                    start = time.monotonic()
                    result = subprocess.run(cmd, input=payload, capture_output=True,
                                            check=True, timeout=180)
                    elapsed = time.monotonic() - start
                    after = resource.getrusage(resource.RUSAGE_CHILDREN)
                    blocks = after.ru_inblock - before.ru_inblock
                    cold = bool(phase == "eviction_hint" and residency and
                                residency[0] == 0 and residency[1] > 0 and blocks > 0)
                    passes = result.stdout.splitlines()
                    if len(passes) != 3:
                        raise RuntimeError("incomplete parity run")
                    print(json.dumps(dict(query=index, trial=trial, phase=phase, rows=count,
                        resident_total=residency, input_blocks=blocks,
                        cold_verified=cold,
                        major_faults=after.ru_majflt-before.ru_majflt,
                        wall_seconds=elapsed, first_ms=float(passes[0].split()[0]),
                        repeat_ms=float(passes[1].split()[0]))), flush=True)
                    if args.require_cold and phase == "eviction_hint" and not cold:
                        raise RuntimeError(
                            f"cold read unverified on {dst.parent.parent}: "
                            f"resident/total={residency}, input_blocks={blocks}. "
                            "Use --scratch on a disk-backed volume outside the database.")


if __name__ == "__main__":
    main()

"""Compare ordered A/W forward streams with OpenFileGDB, one block at a time."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess

from parity import command, gdal, ogr, reference_rows


def field_token(feature, i):
    if not feature.IsFieldSetAndNotNull(i):
        return "n"
    kind = feature.GetFieldDefnRef(i).GetType()
    if kind == ogr.OFTBinary:
        return "b" + bytes(feature.GetFieldAsBinary(i)).hex()
    value = feature.GetField(i)
    if kind in (ogr.OFTInteger, ogr.OFTInteger64):
        return "i" + str(value)
    if kind == ogr.OFTReal:
        return "d" + str(struct.unpack("<Q", struct.pack("<d", value))[0])
    if kind == ogr.OFTString:
        return "s" + value.encode("utf8").hex()
    raise ValueError(f"unsupported sample field type {kind} at column {i}")


def sample(feature):
    values = []
    for i in range(feature.GetFieldCount()):
        name = feature.GetFieldDefnRef(i).GetName()
        values.append(name.encode("utf8").hex() + "=" + field_token(feature, i))
    shape = feature.GetGeometryRef()
    values.append("n" if shape is None else bytes(shape.ExportToIsoWkb(ogr.wkbNDR)).hex())
    return values


def compare(rows, pipe, block, stride):
    hashes = [hashlib.sha256(), hashlib.sha256()]
    buffers = [bytearray(), bytearray()]
    count = samples = last = 0

    def flush():
        if buffers[0] != buffers[1]:
            raise ValueError(f"FID mismatch in block ending at row {count}")
        for digest, data in zip(hashes, buffers):
            digest.update(data)
            data.clear()

    for feature in rows:
        expected = feature.GetFID()
        if expected <= last:
            raise ValueError(f"unordered reference FID at row {count + 1}")
        last = expected
        fid, *fields = pipe.readline().decode("ascii").rstrip("\r\n").split("\t")
        if not fid.isdecimal():
            raise ValueError(f"missing native FID at row {count + 1}")
        buffers[0].extend(struct.pack("<Q", expected))
        buffers[1].extend(struct.pack("<Q", int(fid)))
        if stride and count % stride == 0:
            if fields != sample(feature):
                raise ValueError(f"sample mismatch at row {count + 1}")
            samples += 1
        elif fields:
            raise ValueError(f"unexpected sample at row {count + 1}")
        count += 1
        if count % block == 0:
            flush()
    flush()
    trailer = pipe.readline().split()
    if len(trailer) != 3 or trailer[:2] != [b"END", str(count).encode()] or pipe.read(1):
        raise ValueError(f"extra rows or invalid stream trailer after {count} rows")
    if hashes[0].digest() != hashes[1].digest():
        raise ValueError("FID digest mismatch")
    peak = int(trailer[2])
    return dict(rows=count, samples=samples, fid_sha256=hashes[0].hexdigest(),
                reader_peak_kib=peak if peak >= 0 else None)


def check(args, item):
    path = args.root / item["db"]
    name, where = item["layer"], item.get("where", "")
    if item.get("box") is not None:
        raise ValueError("spatial queries require a bounded page, use cursor_probe.py")
    db = gdal.OpenEx(str(path), gdal.OF_VECTOR, allowed_drivers=["OpenFileGDB"])
    cmd = command(args.binary.resolve(), path, name, where, None, 0, 1)[:-2]
    cmd += ["0", "0", str(args.sample_every), "stream"]
    with subprocess.Popen(cmd, stdout=subprocess.PIPE, stdin=subprocess.DEVNULL) as proc:
        try:
            result = compare(reference_rows(db, name, where, None), proc.stdout,
                             args.block, args.sample_every)
            if proc.wait():
                raise subprocess.CalledProcessError(proc.returncode, cmd)
            return result
        finally:
            if proc.poll() is None:
                proc.kill()


def main():
    p = argparse.ArgumentParser()
    p.add_argument("binary", type=Path)
    p.add_argument("root", type=Path)
    p.add_argument("manifest", type=Path)
    p.add_argument("--block", type=int, default=65536)
    p.add_argument("--sample-every", type=int, default=0)
    args = p.parse_args()
    jobs = json.loads(args.manifest.read_text(encoding="utf8"))
    if not jobs or args.block < 1 or args.sample_every < 0:
        p.error("need queries, positive block size and nonnegative sample stride")
    gdal.UseExceptions()
    ogr.UseExceptions()
    for i, item in enumerate(jobs):
        print(json.dumps(dict(query=i, **check(args, item))), flush=True)


if __name__ == "__main__":
    main()

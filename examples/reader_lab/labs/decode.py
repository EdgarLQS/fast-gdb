"""Read the four root_points slots of acceptance_metadata.gdb, not arbitrary schemas."""
import io
from pathlib import Path
import struct
import sys


def take(stream, count):
    data = stream.read(count)
    if len(data) != count:
        raise ValueError("truncated field")
    return data


def uint(stream):
    value = 0
    for shift in range(0, 64, 7):
        b = take(stream, 1)[0]
        value |= (b & 127) << shift
        if b < 128:
            return value
    raise ValueError("invalid variable-length integer")


def blob(stream):
    size = uint(stream)
    if size > 4096:
        raise ValueError("field exceeds sample size limit")
    return take(stream, size)


def decode(body):
    row = io.BytesIO(body)
    mask = take(row, 1)[0]
    xy = None
    if not mask & 1:
        shape = io.BytesIO(blob(row))
        if uint(shape) != 1:
            raise ValueError("expected a 2D point")
        x, y = uint(shape), uint(shape)
        if not x or not y or shape.read(1):
            raise ValueError("unexpected point encoding")
        xy = tuple(round(-400 + (v - 1) / 1e9, 9) for v in (x, y))
    item = None if mask & 2 else struct.unpack("<i", take(row, 4))[0]
    name = None if mask & 4 else blob(row).decode("utf-8")
    category = None if mask & 8 else blob(row).decode("utf-8")
    height = None if mask & 16 else struct.unpack("<d", take(row, 8))[0]
    if row.read(1):
        raise ValueError("unconsumed record bytes")
    return item, name, category, xy, height


def main(directory):
    base = directory / "a00000012"
    with base.with_suffix(".gdbtablx").open("rb") as index, \
            base.with_suffix(".gdbtable").open("rb") as table:
        header = struct.unpack("<4I", take(index, 16))
        if header != (3, 1, 4, 5):
            raise ValueError("expected the bundled dense v3 sample")
        for slot in range(4):
            offset = int.from_bytes(take(index, 5), "little")
            if not offset:
                continue
            table.seek(offset)
            size, = struct.unpack("<i", take(table, 4))
            if not 0 < size <= 4096:
                raise ValueError("unexpected sample record length")
            print(slot + 1, offset, *decode(take(table, size)))


if __name__ == "__main__":
    main(Path(sys.argv[1]))

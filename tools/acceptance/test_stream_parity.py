"""Protocol tests and an optional sparse OpenFileGDB integration check."""
import hashlib
import io
import json
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

from stream_parity import compare, gdal, ogr
from where_blocks import create_table


def features(ids):
    definition = ogr.FeatureDefn()
    for fid in ids:
        row = ogr.Feature(definition)
        row.SetFID(fid)
        yield row


class StreamTests(unittest.TestCase):
    def test_empty(self):
        result = compare([], io.BytesIO(b"END\t0\t-1\n"), 2, 0)
        self.assertEqual(result["rows"], 0)
        self.assertIsNone(result["reader_peak_kib"])

    def test_partial_block_and_samples(self):
        data = b"1\tn\n4\n4294967297\tn\nEND\t3\t42\n"
        ids = [1, 4, 4294967297]
        result = compare(features(ids), io.BytesIO(data), 2, 2)
        self.assertEqual(result["fid_sha256"], hashlib.sha256(struct.pack("<3Q", *ids)).hexdigest())
        self.assertEqual((result["samples"], result["reader_peak_kib"]), (2, 42))

    def test_bad_streams(self):
        for data in (b"1\n", b"2\n1\n", b"1\n1\n", b"1\n2\n3\n",
                     b"1\n2\nEND 2 0\nextra", b"1\n2\nEND 1 0\n", b"1\n2\n"):
            with self.subTest(data=data), self.assertRaises(ValueError):
                compare(features([1, 2]), io.BytesIO(data), 2, 0)
        with self.assertRaisesRegex(ValueError, "sample mismatch"):
            compare(features([1]), io.BytesIO(b"1\tff\nEND 1 0\n"), 1, 1)
        with self.assertRaisesRegex(ValueError, "unordered"):
            compare(features([2, 1]), io.BytesIO(b"2\n1\nEND 2 0\n"), 2, 0)


def sparse_check(binary):
    with TemporaryDirectory() as temp:
        path = Path(temp) / "sparse.gdb"
        create_table(path)
        manifest = Path(temp) / "queries.json"
        manifest.write_text(json.dumps([dict(db=path.name, layer="entries", where=w)
                                        for w in ("", "val > 0", "val > 1000")]), encoding="utf8")
        output = subprocess.check_output([sys.executable, "-B", Path(__file__).with_name("stream_parity.py"),
                                          binary, temp, manifest, "--block", "31", "--sample-every", "1"])
        results = [json.loads(line) for line in output.splitlines()]
        counts = [r["rows"] for r in results]
        if (len(counts) != 3 or not counts[0] > counts[1] > counts[2] == 0
                or any(r["samples"] != r["rows"] for r in results)):
            raise AssertionError(results)
        print("sparse rows checked:", counts)


if __name__ == "__main__":
    gdal.UseExceptions()
    ogr.UseExceptions()
    if len(sys.argv) == 2:
        sparse_check(sys.argv.pop())
    unittest.main()

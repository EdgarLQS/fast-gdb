"""Regression for full-extent filters on the bundled roads layer."""
from pathlib import Path
import unittest

from parity import reference, gdal, ogr


class ReferenceTest(unittest.TestCase):
    def test_null_geometry_is_only_excluded_by_spatial_queries(self):
        gdal.UseExceptions()
        ogr.UseExceptions()
        path = Path(__file__).resolve().parents[2] / "test_data/gdb/acceptance_metadata.gdb"
        db = gdal.OpenEx(str(path), gdal.OF_VECTOR, allowed_drivers=["OpenFileGDB"])
        for box, expected in ((None, [2, 3, 4, 5, 6]),
                              ([-180, -90, 180, 90], [2, 3, 5, 6]),
                              (None, [2, 3, 4, 5, 6])):
            count, payload = reference(db, "roads", "road_id >= 2", box)
            self.assertEqual(count, len(expected))
            self.assertEqual(list(map(int, payload.split())), [count, *expected])


if __name__ == "__main__":
    unittest.main()

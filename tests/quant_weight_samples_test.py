"""Independent scalar q4s packing oracle and bounded sample-reader controls."""
import io
import struct
import sys
import unittest
from pathlib import Path
import numpy as np
ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from pc import quant_weight_samples as samples


def fixture(rows=256, cols=64):
    words, scales = bytearray(), bytearray()
    expected = np.empty((rows, cols), dtype=np.float32)
    for row in range(rows):
        for col in range(cols):
            expected[row, col] = ((row*3+col*5) % 16 - 8) * ((row % 5 + 1) / 16)
    for tile in range(rows//128):
        for block in range(cols//32):
            for run in range(2):
                for lane in range(64):
                    for word in range(4):
                        packed = 0
                        for half in range(2):
                            row = tile*128 + half*64 + lane
                            for nibble in range(4):
                                col = block*32 + run*16 + word*4 + nibble
                                packed |= ((row*3+col*5) % 16) << (half*16 + nibble*4)
                        words.extend(struct.pack("<I", packed))
            for lane in range(64):
                for half in range(2):
                    row = tile*128 + half*64 + lane
                    scales.extend(struct.pack("<e", (row % 5 + 1) / 16))
    return bytes(words), bytes(scales), expected


class WeightSampleTests(unittest.TestCase):
    def test_independent_scalar_layout_and_selected_tile(self):
        w, s, reference = fixture()
        actual = samples.decode_q4s(w, s, 256, 64)
        np.testing.assert_array_equal(actual, reference)
        matrix = dict(offset=13, scales_offset=len(w), rows=256, cols=64, format=6)
        decoded, digest = samples.read_tile(io.BytesIO(b"x"*13+w+s), matrix, 1)
        np.testing.assert_array_equal(decoded, reference[128:])
        self.assertEqual(len(digest), 64)

    def test_corruption_geometry_and_budget_refused(self):
        w, s, _ = fixture()
        for args in ((w[:-1], s, 256, 64), (w, s[:-1], 256, 64),
                     (w, s, 255, 64), (w, s, 256, 63), (w, s, True, 64),
                     (w, b"\x00\x7e"+s[2:], 256, 64)):
            with self.subTest(shape=args[2:]), self.assertRaises(ValueError):
                samples.decode_q4s(*args)
        for patch in (dict(format=8), dict(cols=32768), dict(rows=0)):
            matrix = dict(offset=0, scales_offset=len(w), rows=256, cols=64, format=6)
            matrix.update(patch)
            with self.subTest(patch=patch), self.assertRaises(ValueError):
                samples.read_tile(io.BytesIO(w+s), matrix, 0)
        for layers, tiles in (([], 1), ([0, 0], 1), ([32], 1), ([True], 1), ([0], 9)):
            with self.subTest(layers=layers), self.assertRaises(ValueError):
                samples.evaluate(Path("missing.idx"), Path("missing.bin"), layers=layers, tiles_per_matrix=tiles)


if __name__ == "__main__":
    unittest.main(verbosity=2)

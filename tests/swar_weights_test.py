"""Independent wire oracles, frozen legacy hashes and signed SWAR arithmetic."""
import hashlib
import struct
import ast
import contextlib
import io
import json
import tempfile
import sys
from pathlib import Path
import unittest
import numpy as np
ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from pc import swar_weights as sw


def scalar_pack(q, d, bits):
    rows, cols = q.shape
    words, scales = bytearray(), bytearray()
    for tile in range(rows//128):
        for block in range(cols//32):
            runs = ((0, 4), (4, 8)) if bits == 4 else ((0, 4), (4, 6))
            for first, last in runs:
                for lane in range(64):
                    for k in range(first, last):
                        packed = 0
                        for half in range(2):
                            row = tile*128 + half*64 + lane
                            width = 4 if bits == 4 else 5
                            for field in range(width):
                                col = block*32 + width*k + field
                                packed |= int(q[row, col]) << (16*half+bits*field)
                            if bits == 3:
                                col = block*32 + (30 if k < 3 else 31)
                                packed |= ((int(q[row, col]) >> (k % 3)) & 1) << (16*half+15)
                        words.extend(struct.pack("<I", packed))
            for lane in range(64):
                for half in range(2):
                    scales.extend(struct.pack("<e", float(d[tile*128+half*64+lane, block])))
    return bytes(words), bytes(scales)


class SwarWeightTests(unittest.TestCase):
    def arrays(self, bits, rows=256, cols=64):
        q = ((np.arange(rows*cols).reshape(rows, cols)*13+np.arange(rows)[:, None]*3) % 2**bits).astype(np.uint8)
        d = ((np.arange(rows*(cols//32)).reshape(rows, cols//32)%7+1)/32).astype(np.float16)
        return q, d
    def test_byte_layout_against_scalar_oracle_and_legacy_hashes(self):
        hashes = {4: "ecb54dc27c7f48fa70ba6a2a65401b197baa6422c4b697f7e2fad6d1711676fa",
                  3: "56c96dd8750d6ddfca07b9b383e2cc7f3620286231617691fee079071ac85699"}
        for bits, encode, decode in ((4, sw.to_q4s, sw.from_q4s), (3, sw.to_q3s, sw.from_q3s)):
            with self.subTest(bits=bits):
                q, d = self.arrays(bits)
                words, scales = encode(q, d)
                self.assertEqual((words, scales), scalar_pack(q, d, bits))
                self.assertEqual(hashlib.sha256(words+scales).hexdigest(), hashes[bits])
                qq, dd = decode(words, scales, *q.shape)
                np.testing.assert_array_equal(q, qq)
                np.testing.assert_array_equal(d, dd)
                # Break the legacy fixture's periodic symmetry across row halves,
                # column blocks and word runs so their permutations are observable.
                perturb = np.arange(256)[:, None]//64*5 + np.arange(64)[None, :]//16*3 + np.arange(64)[None, :]//32*7
                mixed = ((q.astype(int)+perturb) % 2**bits).astype(np.uint8)
                w2, s2 = encode(mixed, d)
                self.assertEqual((w2, s2), scalar_pack(mixed, d, bits))
                qq, dd = decode(w2, s2, *mixed.shape)
                np.testing.assert_array_equal(mixed, qq)
                signed_scales = d.copy(); signed_scales[::2] *= -1
                w3, s3 = encode(mixed.astype(">u2"), signed_scales.astype(">f2"))
                self.assertEqual((w3, s3), scalar_pack(mixed, signed_scales, bits))
                _, dd = decode(w3, s3, *mixed.shape)
                np.testing.assert_array_equal(dd, signed_scales)
    def test_q3s_signed_halfword_products_extremes_and_negative_control(self):
        q, d = self.arrays(3, cols=96)
        words, scales = sw.to_q3s(q, d)
        vectors = [np.full(96, 127, dtype=np.int64), np.full(96, -127, dtype=np.int64),
                   np.tile(np.array([-127, 127], dtype=np.int64), 48),
                   (np.arange(96, dtype=np.int64)*71 % 255)-127, np.zeros(96, dtype=np.int64)]
        for x in vectors:
            init = -8*x.reshape(-1, 32).sum(1)*65537
            lo, hi = sw.q3s_emulate(words, scales, *q.shape, x, init)
            got = np.empty((256, 3), dtype=np.int64)
            for tile in range(2):
                got[tile*128:tile*128+64] = lo[tile].T
                got[tile*128+64:tile*128+128] = hi[tile].T
            reference = ((q.astype(np.int64)-4).reshape(256, 3, 32)*x.reshape(3, 32)).sum(2)
            np.testing.assert_array_equal(got, reference)
        bad_lo, _ = sw.q3s_emulate(words, scales, *q.shape, vectors[0], np.zeros(3, dtype=np.int64))
        same_input_reference = ((q.astype(np.int64)-4).reshape(256, 3, 32)*vectors[0].reshape(3, 32)).sum(2)
        self.assertFalse(np.array_equal(bad_lo[0].T, same_input_reference[:64]))
    def test_top_bit_corruption_is_visible(self):
        q, d = self.arrays(3)
        words, scales = sw.to_q3s(q, d)
        corrupt = bytearray(words); corrupt[1] ^= 128  # column 30, low-half bit 0
        changed, _ = sw.from_q3s(corrupt, scales, *q.shape)
        self.assertNotEqual(int(changed[0, 30]), int(q[0, 30]))
        self.assertEqual(np.count_nonzero(changed != q), 1)
    def test_invalid_geometry_range_scales_and_vectors_refused(self):
        q, d = self.arrays(3)
        for qq, dd in ((q[:127], d[:127]), (q.astype(float), d), (q+8, d), (q, d[:, :1]),
                       (q, np.full(d.shape, np.nan)), (q, np.full(d.shape, 1e20)),
                       (q, np.full(d.shape, 1j))):
            with self.assertRaises(ValueError): sw.to_q3s(qq, dd)
        words, scales = sw.to_q3s(q, d)
        for w, s in ((words[:-1], scales), (words, scales[:-1]), (words, b"\x00\x7e"+scales[2:])):
            with self.assertRaises(ValueError): sw.from_q3s(w, s, *q.shape)
        with self.assertRaises(ValueError):
            sw.q3s_emulate(words, scales, *q.shape, np.full(64, 128), np.zeros(2, dtype=int))
    def test_converter_check_uses_q3_decoder_for_default_gate_up(self):
        # Execute the actual check function with offline metadata/weight fixtures;
        # importing the conversion driver would require its external source model.
        tree = ast.parse((ROOT / "pc/convert_9b_q4s.py").read_text(encoding="utf-8"))
        node = next(n for n in tree.body if isinstance(n, ast.FunctionDef) and n.name == "check")
        q4, d = self.arrays(4, rows=128)
        q3 = (q4 % 8).astype(np.uint8)
        keys = ("0.w_in", "3.wqkv", "31.wdown", "lm_head")
        blob, tensors = bytearray(), {}
        for key, q, encode, fmt in [*( (k, q4, sw.to_q4s, "q4s") for k in keys),
                                    ("0.wgu", q3, sw.to_q3s, "q3s")]:
            words, scales = encode(q, d)
            tensors[key] = dict(offset=len(blob), scales=len(words), size=len(words)+len(scales),
                                rows=128, cols=64, fmt=fmt)
            blob.extend(words+scales)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory); (root / "models").mkdir()
            (root / "models/fixture.json").write_text(json.dumps({"tensors": tensors}), encoding="utf-8")
            weights = root / "fixture.bin"; weights.write_bytes(blob)
            source = root / "source.bin"; source.write_bytes(b"")
            keep = root / "keep.npy"; np.save(keep, np.arange(128))
            opened = []
            def tracked_open(*args):
                handle = open(*args)
                opened.append(handle)
                return handle
            scope = {"np": np, "json": json, "ROOT": root, "NAME": "fixture", "KEEP": keep,
                     "open": tracked_open,
                     "SRC": source, "OUT": weights, "META": {"tensors": {k: {} for k in keys}},
                     "read_q4i": lambda *_: (q4, d), "from_q4s": sw.from_q4s, "from_q3s": sw.from_q3s,
                     "hf_tensor": lambda _: (q3.astype(np.float32)-4)*d.astype(np.float32).repeat(32, axis=1)}
            exec(compile(ast.Module(body=[node], type_ignores=[]), "<converter-check>", "exec"), scope)
            output = io.StringIO()
            with contextlib.redirect_stdout(output): scope["check"]()
            self.assertIn("relative error of q3s vs bf16 0.0", output.getvalue())
            self.assertEqual(output.getvalue().count("nibbles equal: True scales equal: True"), 4)
            self.assertTrue(all(handle.closed for handle in opened))
            tensors["0.wgu"]["fmt"] = "q3i"
            (root / "models/fixture.json").write_text(json.dumps({"tensors": tensors}), encoding="utf-8")
            with contextlib.redirect_stdout(output), self.assertRaisesRegex(ValueError, "q3i check is not implemented"):
                scope["check"]()
            self.assertTrue(all(handle.closed for handle in opened))


if __name__ == "__main__":
    unittest.main(verbosity=2)

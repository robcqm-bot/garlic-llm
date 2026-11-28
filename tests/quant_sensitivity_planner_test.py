"""Unit tests for pc/quant_sensitivity_planner.py."""

from __future__ import annotations

import json
import sys
import tempfile
import struct
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

import pc.quant_sensitivity_planner as planner  # noqa: E402


class QuantSensitivityPlannerTests(unittest.TestCase):
    def test_9b_baseline_and_mixed_precision_matrix(self) -> None:
        base = planner.compute_matrix("9b", lora_mib=16)
        self.assertEqual(base["direct_limit_mib"], 4512)
        s0 = base["scenarios"][0]
        self.assertEqual(s0["q3_mlp_deltanet_layers"], 0)
        self.assertAlmostEqual(s0["direct_used_mib"], 4510.0, places=1)
        self.assertTrue(s0["fits_2mib_reserve"])

        big_lora = planner.compute_matrix("9b", lora_mib=64)
        self.assertFalse(big_lora["scenarios"][0]["fits_2mib_reserve"])
        # wgu is already q3s in the packaged 9B index. Only wdown saves 6 MiB/layer.
        self.assertEqual(base["per_layer_mlp_q3_savings_mib"], 6.0)
        self.assertTrue(all(x["matrices"]["wgu"]["format"] == 8 for x in base["geometry"]["layers"]))
        s4 = [s for s in big_lora["scenarios"] if s["q3_mlp_deltanet_layers"] == 4][0]
        self.assertEqual(s4["saved_mib"], 24)
        self.assertFalse(s4["fits_2mib_reserve"])
        s8 = [s for s in big_lora["scenarios"] if s["q3_mlp_deltanet_layers"] == 8][0]
        self.assertEqual(s8["saved_mib"], 48)
        self.assertTrue(s8["fits_2mib_reserve"])
        self.assertEqual(s4["status"], "Calculated_Hardware_Perf_Pending")

        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "matrix.json"
            self.assertEqual(planner.main(["--model", "4b", "--lora-mib", "64", "--out", str(out)]), 0)
            rep = json.loads(out.read_text(encoding="utf-8"))
            self.assertTrue(rep["scenarios"][0]["fits_2mib_reserve"])
            self.assertEqual(rep["per_layer_mlp_q3_savings_mib"], 8.4375)
            self.assertTrue(all(s["status"].startswith("Calculated") for s in rep["scenarios"]))

    def test_invalid_inputs_and_index_geometry_fail_closed(self):
        for kwargs in (dict(console="mystery"), dict(kv_tokens=0), dict(kv_tokens=True),
                       dict(lora_mib=-1), dict(lora_mib=True), dict(with_t3=1),
                       dict(with_mtp=1), dict(full_mask=0)):
            with self.subTest(kwargs=kwargs), self.assertRaises(ValueError):
                planner.compute_matrix(**kwargs)
        raw = (ROOT / "chat/assets_9b/model.idx").read_bytes()
        with tempfile.TemporaryDirectory() as directory:
            index = Path(directory) / "model.idx"
            # Layer 0 DeltaNet wgu is record 10, and wdown is record 11.
            for offset, value in ((0, b"FAIL"), (4, struct.pack("<I", 33)),
                                  (224+36*10+32, struct.pack("<I", 99)),
                                  (224+36*11+24, struct.pack("<Q", 0)),
                                  (224+36*11, struct.pack("<Q", 0)),
                                  (224+36*11+8, struct.pack("<Q", 1))):
                changed = bytearray(raw); changed[offset:offset+len(value)] = value
                index.write_bytes(changed)
                with self.subTest(offset=offset), self.assertRaises(ValueError):
                    planner.compute_matrix(model_index=index)
            index.write_bytes(raw[:-1])
            with self.assertRaises(ValueError):
                planner.compute_matrix(model_index=index)
            changed = bytearray(raw)
            original_gpu = struct.unpack_from("<Q", raw, 180)[0]
            struct.pack_into("<Q", changed, 180, original_gpu + (1 << 20))
            index.write_bytes(changed)
            result = planner.compute_matrix(model_index=index)
            self.assertEqual(result["scenarios"][0]["direct_used_mib"], 4511.0)


if __name__ == "__main__":
    unittest.main(verbosity=2)

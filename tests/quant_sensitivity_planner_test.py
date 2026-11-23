"""Unit tests for pc/quant_sensitivity_planner.py."""

from __future__ import annotations

import json
import sys
import tempfile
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
        self.assertEqual(s0["q3s_deltanet_layers"], 0)
        self.assertAlmostEqual(s0["direct_used_mib"], 4510.0, places=1)
        self.assertTrue(s0["fits_2mib_reserve"])

        big_lora = planner.compute_matrix("9b", lora_mib=64)
        self.assertFalse(big_lora["scenarios"][0]["fits_2mib_reserve"])
        # Downgrading >= 4 DeltaNet layers saves 72 MiB and makes 64 MiB LoRA fit.
        s4 = [s for s in big_lora["scenarios"] if s["q3s_deltanet_layers"] == 4][0]
        self.assertTrue(s4["fits_2mib_reserve"])
        self.assertEqual(s4["status"], "Calculated_Hardware_Perf_Pending")

        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "matrix.json"
            self.assertEqual(planner.main(["--model", "4b", "--lora-mib", "64", "--out", str(out)]), 0)
            rep = json.loads(out.read_text(encoding="utf-8"))
            self.assertTrue(rep["scenarios"][0]["fits_2mib_reserve"])


if __name__ == "__main__":
    unittest.main(verbosity=2)

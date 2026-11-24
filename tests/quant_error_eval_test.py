"""Unit tests for pc/quant_error_eval.py."""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

import pc.quant_error_eval as qeval  # noqa: E402


class QuantErrorEvalTests(unittest.TestCase):
    def test_q4_mse_beats_q4_and_q3i_saves_22_percent(self) -> None:
        with tempfile.TemporaryDirectory(prefix="quant-eval-test-") as td:
            out = Path(td) / "quant.json"
            rc = qeval.main(["--rows", "128", "--cols", "256", "--seed", "7", "--out", str(out)])
            self.assertEqual(rc, 0)
            data = json.loads(out.read_text(encoding="utf-8"))
            self.assertEqual(data["evidence_status"], "Medido_Host_Sintetico_Con_Calculado_VRAM_PS4")
            self.assertEqual(data["gpu_gcn_throughput_status"], "PENDING_HARDWARE")
            self.assertEqual(data["ps4_9b_vram_matrix_summary"]["per_layer_mlp_q3_savings_mib"], 6.0)

            gauss = data["distributions"]["gaussian_deltanet_mlp"]
            heavy = data["distributions"]["heavy_tail_outliers"]

            # Exact packed sizes: 128*256*(4.5/8)=18432 vs 128*256*(3.5/8)=14336 -> 22.22% reduction
            self.assertEqual(gauss["q4"]["interleaved_bytes"], 18432)
            self.assertEqual(gauss["q3i"]["interleaved_bytes"], 14336)
            self.assertEqual(gauss["comparison"]["q3i_byte_reduction_pct"], 22.22)

            # Quality ordering invariants
            self.assertGreater(gauss["q4_mse"]["snr_db"], gauss["q4"]["snr_db"])
            self.assertGreater(gauss["q4"]["snr_db"], gauss["q3i"]["snr_db"])
            self.assertGreater(gauss["q3i"]["matvec_cosine_mean"], 0.98)
            self.assertGreater(gauss["q4_mse"]["snr_db"], heavy["q3i"]["snr_db"])

    def test_invalid_tile_dimensions_refused(self) -> None:
        with self.assertRaises(ValueError):
            qeval.evaluate_quantizers(rows=100, cols=256)


if __name__ == "__main__":
    unittest.main()

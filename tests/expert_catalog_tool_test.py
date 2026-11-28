"""Unit tests for pc/expert_catalog_tool.py."""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

import pc.expert_catalog_tool as tool  # noqa: E402


class ExpertCatalogToolTests(unittest.TestCase):
    def test_build_catalog_filters_and_ranks(self) -> None:
        fp9 = {"arch": "PMQ5", "layers": 32, "hidden": 4096, "inter": 12288, "heads": 16, "kv_heads": 4, "head_dim": 256, "vocab": 248070, "rope_dim": 64}
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp)
            m1 = p / "a.lora.json"
            m2 = p / "b.lora.json"
            m3 = p / "bad.lora.json"
            m1.write_text(json.dumps({"name": "chart-qa-real", "base": "Qwen/Qwen3.5-9B", "fingerprint": fp9, "size_bytes": 13107360, "sha256": "a" * 64}), encoding="utf-8")
            m2.write_text(json.dumps({"name": "big-24m", "base": "Qwen/Qwen3.5-9B", "fingerprint": fp9, "size_bytes": 24 << 20, "sha256": "b" * 64}), encoding="utf-8")
            m3.write_text(json.dumps({"name": "wrong-arch", "base": "Qwen/Qwen3.5-4B", "fingerprint": {**fp9, "hidden": 2560}, "size_bytes": 4 << 20, "sha256": "c" * 64}), encoding="utf-8")
            cat = tool.build_catalog(
                [m1, m2, m3],
                expected_fingerprint=fp9,
                arena_budget_bytes=16 << 20,
                eval_receipts={"chart-qa-real": {"hw_validated": True, "accuracy_delta": 0.0}},
            )
            self.assertEqual(len(cat["experts"]), 2)
            self.assertEqual(len(cat["rejected"]), 1)
            self.assertTrue(cat["experts"][0]["fits_active_arena"])
            self.assertFalse(cat["experts"][1]["fits_active_arena"])

            rec_chart = p / "chart-receipt.json"
            rec_terse = p / "terse-receipt.json"
            rec_chart.write_text(json.dumps({"summary": {"accuracy_delta": 0.0, "post_deactivate_used": 0}, "postflight": {"health": {"status": "ok"}}}), encoding="utf-8")
            rec_terse.write_text(json.dumps({"summary": {"accuracy_delta": 0.1667, "post_deactivate_used": 0}, "postflight": {"health": {"status": "ok"}}}), encoding="utf-8")
            m2_ok = p / "terse.lora.json"
            m2_ok.write_text(json.dumps({"name": "qwen35-9b-terse", "base": "Qwen/Qwen3.5-9B", "fingerprint": fp9, "size_bytes": 163916, "sha256": "d" * 64}), encoding="utf-8")
            fp_file = p / "fp.json"
            fp_file.write_text(json.dumps(fp9), encoding="utf-8")
            raw_out = p / "cat.json"
            san_out = p / "cat-san.json"
            rc = tool.main([
                "--manifest", str(m1),
                "--manifest", str(m2_ok),
                "--manifest", str(m3),
                "--fingerprint", str(fp_file),
                "--eval-receipt", f"chart-qa-real={rec_chart}",
                "--eval-receipt", f"qwen35-9b-terse={rec_terse}",
                "--out", str(raw_out),
                "--sanitized-out", str(san_out),
            ])
            self.assertEqual(rc, 0)
            san = json.loads(san_out.read_text(encoding="utf-8"))
            self.assertEqual(san["experts"][0]["name"], "qwen35-9b-terse")
            self.assertEqual(san["experts"][0]["quality_delta_bps"], 1667)
            self.assertTrue(san["experts"][0]["hw_validated"])
            self.assertEqual(len(san["rejected"]), 1)
            self.assertEqual(san["rejected"][0]["path"], "bad.lora.json")


if __name__ == "__main__":
    unittest.main(verbosity=2)

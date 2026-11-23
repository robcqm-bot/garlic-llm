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


if __name__ == "__main__":
    unittest.main(verbosity=2)

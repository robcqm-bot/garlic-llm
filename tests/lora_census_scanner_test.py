"""Unit tests for pc/lora_census_scanner.py."""

from __future__ import annotations

import json
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

import pc.lora_census_scanner as scanner  # noqa: E402


class LoraCensusScannerTests(unittest.TestCase):
    def test_peft_selected_layers_size_and_rejections(self) -> None:
        fp = scanner.load_profiles()["4b"]
        cfg = {"base_model_name_or_path": fp["base"], "r": 8,
               "target_modules": ["down_proj"], "layers_pattern": "layers",
               "layers_to_transform": list(range(16,32))}
        ev = scanner.evaluate_config(cfg,fp)
        self.assertEqual(ev["verdict"],"COMPATIBLE_ARENA")
        self.assertEqual(ev["targets"][0]["blocks"],16)
        self.assertEqual(ev["estimated_bin_bytes"],3014776)
        cfg["layers_to_transform"] = 18
        self.assertEqual(scanner.evaluate_config(cfg,fp)["targets"][0]["blocks"],1)
        for bad in ([], [1,1], [True], [-1], [32], "16", True):
            cfg["layers_to_transform"] = bad
            self.assertNotEqual(scanner.evaluate_config(cfg,fp)["verdict"],"COMPATIBLE_ARENA")
        cfg["layers_to_transform"]=[18];cfg["layers_pattern"]="unknown"
        self.assertNotEqual(scanner.evaluate_config(cfg,fp)["verdict"],"COMPATIBLE_ARENA")

    def test_index_profiles_match_real_binaries(self) -> None:
        profiles = scanner.load_profiles()
        p9 = profiles["9b"]
        p4 = profiles["4b"]
        self.assertEqual((p9["layers"], p9["hidden"], p9["inter"], p9["qkv"], p9["delta_in"]), (32, 4096, 12288, 10240, 12416))
        self.assertEqual((p4["layers"], p4["hidden"], p4["inter"], p4["qkv"], p4["delta_in"]), (32, 2560, 9216, 10240, 12352))
        self.assertEqual(p9["arena_budget_bytes"], 16 << 20)
        self.assertEqual(p4["arena_budget_bytes"], 64 << 20)

    def test_exact_chart_qa_real_byte_footprint(self) -> None:
        profiles = scanner.load_profiles()
        cfg = {
            "base_model_name_or_path": "Qwen/Qwen3.5-9B",
            "r": 16,
            "target_modules": ["q_proj", "k_proj", "v_proj", "o_proj"],
        }
        ev = scanner.evaluate_config(cfg, profiles["9b"])
        self.assertEqual(ev["verdict"], "COMPATIBLE_ARENA")
        self.assertEqual(ev["estimated_bin_bytes"], 13107360)
        self.assertEqual(ev["estimated_aligned_arena_bytes"], 13107456)
        self.assertEqual(ev["max_concurrent_in_arena"], 1)

    def test_rejections_and_over_arena_classification(self) -> None:
        profiles = scanner.load_profiles()
        p9 = profiles["9b"]
        p4 = profiles["4b"]

        # Split in_proj_* at r=16 now maps cleanly (`w_in` fused rank = 64 <= 64); 8 attention+in_proj modules < 64 MiB cap but > 16 MiB 9B arena.
        split_in_proj = scanner.evaluate_config(
            {
                "base_model_name_or_path": "Qwen/Qwen3.5-9B",
                "r": 16,
                "target_modules": ["q_proj", "k_proj", "v_proj", "o_proj", "in_proj_qkv", "in_proj_z", "in_proj_a", "in_proj_b"],
            },
            p9,
        )
        self.assertEqual(split_in_proj["verdict"], "OVER_ARENA_IMPORTABLE")
        self.assertLess(split_in_proj["estimated_bin_bytes"], 64 << 20)

        # Partial split in_proj_* at low rank fits within the 16 MiB 9B arena cleanly.
        split_small = scanner.evaluate_config(
            {"base_model_name_or_path": "Qwen/Qwen3.5-9B", "r": 4, "target_modules": ["in_proj_qkv"]},
            p9,
        )
        self.assertEqual(split_small["verdict"], "COMPATIBLE_ARENA")

        # Split in_proj_* fused rank overflow at r=32 (4 * 32 = 128 > 64) -> REFUSED_RANK.
        split_rank_err = scanner.evaluate_config(
            {"base_model_name_or_path": "Qwen/Qwen3.5-9B", "r": 32, "target_modules": ["in_proj_qkv", "in_proj_z", "in_proj_b", "in_proj_a"]},
            p9,
        )
        self.assertEqual(split_rank_err["verdict"], "REFUSED_RANK")

        # Legacy incomplete in_proj_qkvz or unsupported names still REFUSED_TARGETS.
        bad_targets = scanner.evaluate_config(
            {"base_model_name_or_path": "Qwen/Qwen3.5-9B", "r": 8, "target_modules": ["in_proj_qkvz"]},
            p9,
        )
        self.assertEqual(bad_targets["verdict"], "REFUSED_TARGETS")

        # Layer-qualified target_modules (like Heretic r=3 across out_proj/o_proj/down_proj) computes exact arena fit.
        qual_tm = (
            [f"model.language_model.layers.{l}.{'self_attn.o_proj' if (p9['full_mask'] >> l & 1) else 'linear_attn.out_proj'}" for l in range(32)]
            + [f"model.language_model.layers.{l}.mlp.down_proj" for l in range(32)]
        )
        qual_ev = scanner.evaluate_config(
            {"base_model_name_or_path": "Qwen/Qwen3.5-9B", "r": 3, "target_modules": qual_tm},
            p9,
        )
        self.assertEqual(qual_ev["verdict"], "COMPATIBLE_ARENA")
        self.assertLessEqual(qual_ev["estimated_aligned_arena_bytes"], p9["arena_budget_bytes"])

        # Wrong layer kind inside qualified target_modules -> REFUSED_TARGETS.
        wrong_kind = scanner.evaluate_config(
            {"base_model_name_or_path": "Qwen/Qwen3.5-9B", "r": 4, "target_modules": ["model.language_model.layers.0.self_attn.o_proj"]},
            p9,
        )
        self.assertEqual(wrong_kind["verdict"], "REFUSED_TARGETS")

        regex_cfg = scanner.evaluate_config(
            {"base_model_name_or_path": "Qwen/Qwen3.5-9B", "r": 16, "target_modules": ".*linear.*"},
            p9,
        )
        self.assertEqual(regex_cfg["verdict"], "UNCOMPUTABLE")

        wrong_base = scanner.evaluate_config(
            {"base_model_name_or_path": "Qwen/Qwen3.5-27B", "r": 16, "target_modules": ["o_proj"]},
            p9,
        )
        self.assertEqual(wrong_base["verdict"], "REFUSED_BASE")

        over_import = scanner.evaluate_config(
            {
                "base_model_name_or_path": "Qwen/Qwen3.5-9B",
                "r": 16,
                "target_modules": ["q_proj", "k_proj", "v_proj", "o_proj", "gate_proj", "up_proj", "down_proj"],
            },
            p9,
        )
        self.assertEqual(over_import["verdict"], "OVER_IMPORT_CAP")
        self.assertEqual(over_import["estimated_bin_bytes"], 88605168)

        # On 4B (64 MiB arena), full attention + gate/up/down at r=8 fits inside 64 MiB.
        fit_4b = scanner.evaluate_config(
            {
                "base_model_name_or_path": "Qwen/Qwen3.5-4B",
                "r": 8,
                "target_modules": ["q_proj", "k_proj", "v_proj", "o_proj", "gate_proj", "up_proj", "down_proj"],
            },
            p4,
        )
        self.assertEqual(fit_4b["verdict"], "COMPATIBLE_ARENA")
        self.assertLessEqual(fit_4b["estimated_aligned_arena_bytes"], p4["arena_budget_bytes"])

        # Fused rank overflow: q_proj+k_proj+v_proj with r=32 -> fused rank 96 > 64.
        fused_rank_err = scanner.evaluate_config(
            {"base_model_name_or_path": "Qwen/Qwen3.5-9B", "r": 32, "target_modules": ["q_proj", "k_proj", "v_proj"]},
            p9,
        )
        self.assertEqual(fused_rank_err["verdict"], "REFUSED_RANK")

    def test_recipes_table(self) -> None:
        profiles = scanner.load_profiles()
        recipes = scanner.generate_recipes(profiles)
        self.assertIn("9b", recipes)
        self.assertIn("4b", recipes)
        compatible_9b = [r for r in recipes["9b"] if r["verdict"] == "COMPATIBLE_ARENA"]
        self.assertGreaterEqual(len(compatible_9b), 4)


if __name__ == "__main__":
    unittest.main(verbosity=2)

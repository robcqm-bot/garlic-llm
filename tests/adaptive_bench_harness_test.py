"""Unit tests for pc/adaptive_bench_harness.py (§5 & §6 criteria evaluator)."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from pc.adaptive_bench_harness import evaluate_acceptance, evaluate_backbone  # noqa: E402


class AdaptiveBenchHarnessTests(unittest.TestCase):
    def test_backbone_selection_and_hard_gates(self) -> None:
        base = evaluate_backbone(
            "Qwen3.5-9B", 3, 5.8, 1.0,
            fits_vram=True, lora_verifiable=True, acceptable_ps4_perf=True,
        )
        self.assertTrue(base["recommended_for_migration"])
        self.assertGreater(base["indicative_score"], 0.5)

        unfit = evaluate_backbone(
            "Hy4-Flash-220B", 50, 120.0, 10.0,
            fits_vram=False, lora_verifiable=False, acceptable_ps4_perf=False,
        )
        self.assertFalse(unfit["recommended_for_migration"])

    def test_acceptance_never_fakes_hardware_pass(self) -> None:
        host_only = {
            "correctness_isolation": {"host_verified": True, "hardware_verified": False},
            "security_recoverable": {"host_verified": True, "hardware_verified": False},
            "reproducibility": {"scripts_kept": True, "configs_kept": True, "host_suite_passed": True},
        }
        out = evaluate_acceptance(host_only)
        self.assertEqual(out["overall"], "PENDING_HARDWARE")
        self.assertEqual(out["criteria"]["reproducibility"], "PASS")
        self.assertEqual(out["criteria"]["specialization"], "PENDING_HARDWARE")
        self.assertEqual(out["criteria"]["memory_non_growing"], "PENDING_HARDWARE")

        failing = dict(host_only)
        failing["specialization"] = {"hardware_measured": True, "validated_loras": 1}
        out_fail = evaluate_acceptance(failing)
        self.assertEqual(out_fail["overall"], "FAIL")
        self.assertEqual(out_fail["criteria"]["specialization"], "FAIL")

        complete = {
            "specialization": {"hardware_measured": True, "validated_loras": 3},
            "memory_non_growing": {"hardware_measured": True, "cycles": 100, "cumulative_growth": False},
            "correctness_isolation": {"host_verified": True, "hardware_verified": True},
            "quality_improvement": {"hardware_measured": True, "improves_over_base": True},
            "measured_performance": {"hardware_measured": True, "prefill_s": 0.4, "decode_tps": 32.0, "task_s": 1.1},
            "hardware_profile": {"hardware_measured": True, "gpu_sclk": 800, "memory_peak_mb": 6100, "thermal": "normal"},
            "security_recoverable": {"host_verified": True, "hardware_verified": True},
            "reproducibility": {"scripts_kept": True, "configs_kept": True, "host_suite_passed": True},
        }
        self.assertEqual(evaluate_acceptance(complete)["overall"], "PASS")


if __name__ == "__main__":
    unittest.main(verbosity=2)

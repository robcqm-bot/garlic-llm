import json
import sys
import unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from pc import loop_eval as le


class ExtractTests(unittest.TestCase):
    def test_marker_beats_last_number_and_normalizes(self):
        self.assertEqual(le.extract_answer("5 + 3 = 8\nAnswer: $1,234.50 dollars, 7 days"), "1234.5")
        self.assertEqual(le.extract_answer("Respuesta: 18.0"), "18")
        self.assertEqual(le.extract_answer("we get 4 then 7"), "7")
        self.assertIsNone(le.extract_answer("no digits"))

    def test_think_block_is_removed_even_when_unclosed(self):
        self.assertEqual(le.extract_answer("<think>Answer: 3</think>result 9"), "9")
        self.assertIsNone(le.extract_answer("<think>Answer: 3 and then"))

    def test_gold(self):
        self.assertEqual(le.gold_answer("steps\n#### 1,000"), "1000")
        self.assertIsNone(le.gold_answer("no marker"))


class StatsTests(unittest.TestCase):
    def test_wilson(self):
        lo, hi = le.wilson(50, 100)
        self.assertAlmostEqual(lo, 0.4038, places=3)
        self.assertAlmostEqual(hi, 0.5962, places=3)
        self.assertEqual(le.wilson(0, 0), (0.0, 0.0))

    def test_mcnemar(self):
        self.assertEqual(le.mcnemar_exact(0, 0), 1.0)
        self.assertAlmostEqual(le.mcnemar_exact(0, 10), 2 / 1024)
        self.assertEqual(le.mcnemar_exact(5, 5), 1.0)

    def test_paired_summary(self):
        its = [{"idx": i, "passes": 1, "correct": i < 6, "tok_per_s": 4.0, "latency_s": 10.0} for i in range(10)]
        its += [{"idx": i, "passes": 2, "correct": i < 2, "tok_per_s": 3.0, "latency_s": 20.0} for i in range(10)]
        s = le.summarize(its, [1, 2])
        self.assertEqual(s["per_t"]["1"]["correct"], 6)
        self.assertEqual(s["paired"]["T2_vs_T1"]["losses"], 4)
        self.assertEqual(s["paired"]["T2_vs_T1"]["wins"], 0)


class ScheduleTests(unittest.TestCase):
    def test_interleaved_and_resume(self):
        self.assertEqual(le.schedule(2, [1, 2]), [(0, 1), (0, 2), (1, 1), (1, 2)])
        items = [{"idx": 0, "passes": 1, "correct": True}, {"idx": 0, "passes": 2, "error": "HTTP 500"}]
        self.assertEqual(le.pending(2, [1, 2], items), [(0, 2), (1, 1), (1, 2)])


if __name__ == "__main__":
    unittest.main()

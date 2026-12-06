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

    def test_alpha_in_the_field_the_resume_key_and_the_cli(self):
        self.assertEqual(le.loop_field(12, 23, 2), {"start": 12, "end": 23, "passes": 2})   # (default: not sent)
        self.assertEqual(le.loop_field(12, 23, 2, 0.5), {"start": 12, "end": 23, "passes": 2, "alpha": 0.5})
        items = [{"idx": 0, "passes": 1, "alpha": 0.5}, {"idx": 0, "passes": 2, "alpha": 0.5}]
        self.assertEqual(le.pending(1, [1, 2], items, 0.5), [])
        self.assertEqual(le.pending(1, [1, 2], items, 0.25), [(0, 1), (0, 2)])   # (another alpha: nothing is reused)
        self.assertEqual(le.pending(1, [1, 2], items), [(0, 1), (0, 2)])
        self.assertEqual(le.alpha_arg("0.25"), 0.25)
        for bad in ("0", "-0.5", "1.5", "nan", "inf"):
            with self.assertRaises(le.argparse.ArgumentTypeError):
                le.alpha_arg(bad)

    def test_euler_in_the_field_and_the_resume_key(self):
        self.assertEqual(le.loop_field(12, 23, 3, euler=True), {"start": 12, "end": 23, "passes": 3, "euler": True})
        self.assertEqual(le.loop_field(12, 23, 3, 0.5, True),
                         {"start": 12, "end": 23, "passes": 3, "alpha": 0.5, "euler": True})
        self.assertNotIn("euler", le.loop_field(12, 23, 3, 0.5, False))   # (default: not sent)
        items = [{"idx": 0, "passes": 2, "alpha": None, "euler": True}]
        self.assertEqual(le.pending(1, [2], items, None, True), [])
        self.assertEqual(le.pending(1, [2], items), [(0, 2)])   # (another mode: nothing is reused)
        old = [{"idx": 0, "passes": 2, "alpha": 0.5}]   # (a file from before F0c has no euler key = False)
        self.assertEqual(le.pending(1, [2], old, 0.5), [])
        self.assertEqual(le.pending(1, [2], old, 0.5, True), [(0, 2)])

    def test_resume_refuses_a_file_made_with_another_euler(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            out = Path(d) / "e.json"
            out.write_text(json.dumps({"meta": {"alpha": None}, "items": []}), encoding="utf-8")
            gsm = Path(d) / "g.jsonl"
            gsm.write_text(json.dumps({"question": "q", "answer": "#### 1"}) + "\n", encoding="utf-8")
            args = le.argparse.Namespace(passes="1", gsm8k=str(gsm), n=1, out=str(out), resume=True, alpha=None,
                                         euler=True, base_url="http://x", start=12, end=23, max_tokens=8, seed=1,
                                         key_file=None)
            with self.assertRaises(le.Abort):
                le.run(args)

    def test_resume_refuses_a_file_made_with_another_alpha(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            out = Path(d) / "e.json"
            out.write_text(json.dumps({"meta": {"alpha": 0.5}, "items": []}), encoding="utf-8")
            gsm = Path(d) / "g.jsonl"
            gsm.write_text(json.dumps({"question": "q", "answer": "#### 1"}) + "\n", encoding="utf-8")
            args = le.argparse.Namespace(passes="1", gsm8k=str(gsm), n=1, out=str(out), resume=True, alpha=0.25,
                                         euler=False, base_url="http://x", start=12, end=23, max_tokens=8, seed=1, key_file=None)
            with self.assertRaises(le.Abort):
                le.run(args)


if __name__ == "__main__":
    unittest.main()

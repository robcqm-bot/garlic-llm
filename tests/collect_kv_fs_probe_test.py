"""Independent receipts and negative controls for the native FS preflight."""
import json
from pathlib import Path
import sys
import unittest
ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from pc.collect_kv_fs_probe import parse_log, MAX_LOG_BYTES


def report(**updates):
    r = dict(schema_version=1, kind="kv_fs_syscall_probe", io_passed=True,
             completed_mask=1022, failed_step=0, error_code=0, cleanup_error=0,
             payload_bytes=4096, atomicity_verified=False, durability_verified=False)
    r.update(updates)
    return r


def log(r):
    return ("private boot metadata\n[0.007] kv fs probe: " + json.dumps(r) + "\n").encode()


class ReceiptTests(unittest.TestCase):
    def test_success_is_not_a_durability_gate(self):
        r = parse_log(log(report()))
        self.assertEqual(len(r["completed_steps"]), 9)
        self.assertEqual(r["kv_durability_gate"], "PENDING_HARDWARE")
        self.assertFalse(r["durability_verified"])
        self.assertNotIn("private boot metadata", json.dumps(r))

    def test_every_failure_frontier_and_cleanup(self):
        for phase in range(1, 10):
            with self.subTest(phase=phase):
                r = report(io_passed=False, completed_mask=(1 << phase)-2,
                           failed_step=phase, error_code=17)
                parsed = parse_log(log(r))
                self.assertEqual(len(parsed["completed_steps"]), phase-1)
        self.assertFalse(parse_log(log(report(io_passed=False, cleanup_error=5)))["native"]["io_passed"])

    def test_forged_and_ambiguous_evidence_rejected(self):
        for patch in (dict(durability_verified=True), dict(atomicity_verified=True),
                      dict(completed_mask=1023), dict(failed_step=6), dict(error_code=5),
                      dict(io_passed=1), dict(completed_mask=True), dict(payload_bytes=1),
                      dict(schema_version=2), dict(extra="secret"), dict(io_passed=False)):
            with self.subTest(patch=patch), self.assertRaises(ValueError):
                parse_log(log(report(**patch)))
        for raw in (b"no probe", b"kv fs probe: invalid/unreadable opt-in; skipped",
                    log(report()) * 2, b"x" * (MAX_LOG_BYTES+1),
                    b'kv fs probe: {"schema_version":1,"schema_version":1}'):
            with self.subTest(size=len(raw)), self.assertRaises(ValueError):
                parse_log(raw)


if __name__ == "__main__":
    unittest.main(verbosity=2)

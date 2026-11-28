"""Supervisor/receipt regressions with simulated processes; no network calls."""
import contextlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import patch

import api_soak


class SupervisorTests(unittest.TestCase):
    def setUp(self):
        api_soak.host.BUILD.mkdir(exist_ok=True)
        self.directory = tempfile.TemporaryDirectory(dir=api_soak.host.BUILD)
        self.addCleanup(self.directory.cleanup)
        self.report = Path(self.directory.name) / "report.json"

    def invoke(self, failure=None, receipt=None):
        calls = []

        def process(command, **kwargs):
            calls.append((command, kwargs))
            if failure == "compile" and len(calls) == 1:
                raise subprocess.CalledProcessError(1, command)
            if len(calls) == 2:
                if failure == "timeout":
                    raise subprocess.TimeoutExpired(command, kwargs["timeout"])
                if failure == "run":
                    raise subprocess.CalledProcessError(1, command)
                self.report.write_text(json.dumps(receipt) if receipt is not None else "invalid", encoding="utf-8")

        with patch.object(sys, "argv", ["api_soak.py", "--seconds", "1", "--report", str(self.report)]), \
             patch.object(api_soak.host, "find_compiler", return_value="fake-cc"), \
             patch.object(api_soak.subprocess, "run", side_effect=process), \
             contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            status = api_soak.main()
        self.assertFalse(Path(str(self.report) + ".lock").exists())
        return status, calls, json.loads(self.report.read_text(encoding="utf-8"))

    @staticmethod
    def good():
        return dict(complete=True, passed=True, elapsed_seconds=1.2,
                    unexpected_failures=0, final_server_fds=0, open_clients=0,
                    requests=100, sdk_error_readings=20, invalid_readings=10, zero_readings=10,
                    restarts=1, recoveries=1, mock_chats=1, queued_resets=1,
                    sampled_peak_server_fds=4, workers=3, max_response_seconds=0.1)

    def test_pass_and_process_isolation(self):
        status, calls, report = self.invoke(receipt=self.good())
        self.assertEqual(status, 0)
        self.assertTrue(report["passed"])
        self.assertEqual(calls[1][1]["timeout"], 46)
        self.assertTrue(any("-DAPI_KEY_FILE=" in s and "api-soak-key-" in s for s in calls[0][0]))
        self.assertIn("api_soak_server_", calls[1][0][0])

    def test_posix_math_linkage(self):
        with patch.object(api_soak, "os", SimpleNamespace(name="posix", getpid=lambda: 12345)):
            status, calls, report = self.invoke(receipt=self.good())
        self.assertEqual(status,0)
        self.assertIn("-lm",calls[0][0]); self.assertIn("-lpthread",calls[0][0])
        commands=[]
        def process(command,**kwargs):
            commands.append(command)
            return SimpleNamespace(returncode=0,stdout="",stderr="")
        with patch.object(api_soak.host,"os",SimpleNamespace(name="posix")), patch.object(api_soak.host.subprocess,"run",side_effect=process):
            self.assertTrue(api_soak.host.run_one("gcc","telemetry_test.c",["chat/telemetry.c","chat/api_proto.c"],"c99",False)[0])
        self.assertIn("-lm",commands[0])

    def test_failures_invalidate_old_success(self):
        for failure in ("compile", "run", "timeout"):
            with self.subTest(failure=failure):
                self.report.write_text(json.dumps(self.good()), encoding="utf-8")
                status, _, report = self.invoke(failure=failure)
                self.assertEqual(status, 1)
                self.assertFalse(report["complete"])
                self.assertFalse(report["passed"])

    def test_bad_receipts_cannot_pass(self):
        for field, value in (("complete", False), ("passed", False), ("elapsed_seconds", 0),
                             ("unexpected_failures", 1), ("final_server_fds", 1), ("open_clients", 1)):
            with self.subTest(field=field):
                receipt = self.good(); receipt[field] = value
                status, _, report = self.invoke(receipt=receipt)
                self.assertEqual(status, 1)
                self.assertFalse(report["passed"])
        status, _, report = self.invoke()  # malformed JSON
        self.assertEqual(status, 1)
        self.assertFalse(report["passed"])
        status, _, report = self.invoke(receipt=[])
        self.assertEqual(status, 1)
        self.assertFalse(report["passed"])

    def test_receipt_types_and_nonfinite_values(self):
        for field, value in (("complete", "false"), ("passed", "false"), ("passed", 1),
                             ("elapsed_seconds", None), ("elapsed_seconds", "300"),
                             ("elapsed_seconds", float("nan")), ("elapsed_seconds", float("inf")),
                             ("elapsed_seconds", True), ("max_response_seconds", float("nan")),
                             ("elapsed_seconds", 1 << 4096),
                             ("requests", True), ("requests", "100"), ("recoveries", 0),
                             ("final_server_fds", False), ("workers", 4)):
            with self.subTest(field=field, value=value):
                receipt = self.good(); receipt[field] = value
                status, _, report = self.invoke(receipt=receipt)
                self.assertEqual(status, 1)
                self.assertFalse(report["passed"])

    def test_locked_report_is_not_overwritten(self):
        self.report.write_text("prior", encoding="utf-8")
        guard = Path(str(self.report) + ".lock"); guard.write_text("fixture", encoding="utf-8")
        with patch.object(sys, "argv", ["api_soak.py", "--report", str(self.report)]), \
             contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(api_soak.main(), 2)
        self.assertEqual(self.report.read_text(encoding="utf-8"), "prior")
        guard.unlink()


if __name__ == "__main__":
    unittest.main()

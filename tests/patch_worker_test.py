"""A loopback API fixture generates an isolated code+test patch in disposable repos."""
import json
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pc"))
import patch_worker as worker


PATCH = """diff --git a/demo.py b/demo.py
new file mode 100644
--- /dev/null
+++ b/demo.py
@@ -0,0 +1,2 @@
+def add(a, b):
+    return a + b
diff --git a/test_demo.py b/test_demo.py
new file mode 100644
--- /dev/null
+++ b/test_demo.py
@@ -0,0 +1,6 @@
+import unittest
+from demo import add
+class AddTest(unittest.TestCase):
+    def test_signed(self):
+        self.assertEqual(add(-2, 5), 3)
+        self.assertEqual(add(0, 0), 0)
"""


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        self.server.requests += 1
        self.server.body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        if self.server.redirect:
            self.send_response(302)
            self.send_header("Location", "http://192.0.2.1/v1/chat/completions")
            self.end_headers()
            return
        result = dict(model="simulated-coder", choices=[dict(finish_reason=self.server.finish,
            message=dict(content=json.dumps(dict(summary="Add addition and unit tests", patch=self.server.patch))))],
                      usage=dict(completion_tokens=100))
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.end_headers()
        self.wfile.write(json.dumps(result).encode())


class WorkerTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.repo = self.root / "repo"
        self.repo.mkdir()
        worker.git(self.repo, "init", "-q")
        worker.git(self.repo, "-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                   "commit", "--allow-empty", "-qm", "baseline")
        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.server.patch, self.server.finish, self.server.redirect = PATCH, "stop", False
        self.server.requests = 0
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.endpoint = f"http://127.0.0.1:{self.server.server_port}"
        self.bundle = self.root / "proposal"
        self.task = dict(task="Add a small addition function and tests", allowed_paths=["demo.py", "test_demo.py"],
                         context_paths=[])

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join()
        self.temp.cleanup()

    def propose(self):
        return worker.propose(self.repo, self.task, self.endpoint, self.bundle)

    def test_review_apply_and_test(self):
        manifest = self.propose()
        self.assertEqual(self.server.requests, 1)
        self.assertEqual(self.server.body["stream"], False)
        self.assertEqual(manifest["status"], "awaiting_orchestrator_review")
        self.assertFalse((self.repo / "demo.py").exists())
        self.assertFalse(manifest["tests_executed"])
        self.assertEqual(worker.check(self.bundle), manifest["patch_sha256"])
        with self.assertRaises(ValueError):
            worker.check(self.bundle, "wrong")
        worker.check(self.bundle, manifest["patch_sha256"])
        receipt = json.loads((self.bundle / "integration.json").read_text())
        self.assertEqual(receipt["status"], "applied_by_orchestrator")
        self.assertFalse(receipt["tests_executed"])
        # the orchestrator chooses the command after reviewing this fixed fixture.
        subprocess.run([sys.executable, "-m", "unittest", "test_demo"], cwd=self.repo,
                       capture_output=True, check=True, timeout=20)
        self.assertIn("def add", (self.repo / "demo.py").read_text())

    def test_remote_refused_before_request(self):
        for endpoint in ("http://192.0.2.1:8080", "http://localhost:8080",
                         "http://127.0.0.1@192.0.2.1", "https://127.0.0.1:1234"):
            with self.assertRaises(ValueError):
                worker.propose(self.repo, self.task, endpoint, self.bundle)
        self.assertEqual(self.server.requests, 0)
        self.assertFalse(self.bundle.exists())

    def test_stale_target(self):
        self.propose()
        (self.repo / "demo.py").write_text("# concurrent work\n")
        with self.assertRaises(ValueError):
            worker.check(self.bundle)

    def test_tampered_patch(self):
        self.propose()
        (self.bundle / "proposal.patch").write_text(PATCH.replace("a + b", "a - b"))
        with self.assertRaises(ValueError):
            worker.check(self.bundle)

    def test_outside_scope(self):
        self.server.patch = PATCH.replace("demo.py", "other.py")
        with self.assertRaises(ValueError):
            self.propose()
        self.assertFalse((self.bundle / "manifest.json").exists())
        self.assertEqual(list(self.repo.glob("*.py")), [])

    def test_path_validation(self):
        for path in ("../escape", "a/../escape", ".git/config", "C:/file", "a\\file", "NUL.py", "a//b"):
            with self.assertRaises(ValueError):
                worker.safe_path(self.repo, path)

    def test_incomplete_and_redirect(self):
        self.server.finish = "length"
        with self.assertRaises(ValueError):
            self.propose()
        self.server.redirect = True
        with self.assertRaises(ValueError):
            worker.propose(self.repo, self.task, self.endpoint, self.root / "redirect")
        self.assertEqual(self.server.requests, 2)

    def test_mode_and_delete_refused(self):
        for patch in (PATCH.replace("100644", "120000"),
                      PATCH.replace("+++ b/demo.py", "+++ /dev/null")):
            with self.assertRaises(ValueError):
                worker.patch_paths(self.repo, patch.encode(), self.task["allowed_paths"])

    def test_hunk_text_is_not_metadata(self):
        (self.repo / "note.txt").write_text("-- note\n")
        patch = ("diff --git a/note.txt b/note.txt\n--- a/note.txt\n+++ b/note.txt\n"
                 "@@ -1 +1 @@\n--- note\n+++ result\n")
        self.assertEqual(worker.patch_paths(self.repo, patch.encode(), ["note.txt"]), ["note.txt"])

    def test_tampered_response_and_missing_context(self):
        self.task["context_paths"] = ["missing.txt"]
        with self.assertRaises(ValueError):
            self.propose()
        self.assertEqual(self.server.requests, 0)
        self.task["context_paths"] = []
        self.propose()
        (self.bundle / "response.json").write_text("{}")
        with self.assertRaises(ValueError):
            worker.check(self.bundle)

    def test_cli_propose_and_check(self):
        task_path = self.root / "task.json"
        task_path.write_text(json.dumps(self.task), encoding="utf-8")
        script = str(Path(worker.__file__).resolve())
        subprocess.run([sys.executable, script, "propose", "--repo", str(self.repo),
                        "--task", str(task_path), "--endpoint", self.endpoint,
                        "--bundle", str(self.bundle)], check=True, capture_output=True, timeout=20)
        subprocess.run([sys.executable, script, "check", "--bundle", str(self.bundle)],
                       check=True, capture_output=True, timeout=20)
        self.assertFalse((self.repo / "demo.py").exists())

    def test_receipt_when_output_grows_past_context_limit(self):
        (self.repo / "big.txt").write_bytes(b"x\n" * 32000)
        self.task["allowed_paths"] = ["big.txt"]
        self.server.patch = ("diff --git a/big.txt b/big.txt\n--- a/big.txt\n+++ b/big.txt\n"
                             "@@ -32000 +32000,1001 @@\n x\n" + "+y\n" * 1000)
        manifest = self.propose()
        worker.check(self.bundle, manifest["patch_sha256"])
        self.assertGreater((self.repo / "big.txt").stat().st_size, worker.LIMIT)
        receipt = json.loads((self.bundle / "integration.json").read_text())
        self.assertEqual(receipt["after"]["big.txt"], worker.sha((self.repo / "big.txt").read_bytes()))


if __name__ == "__main__":
    unittest.main()

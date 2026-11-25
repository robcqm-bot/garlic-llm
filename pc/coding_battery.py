#!/usr/bin/env python3
"""Compare two curated coding fixtures through a loopback API, not real models.

Only exact, pre-reviewed fixture patches may execute. This is not an executor for
arbitrary model output; a real candidate still needs orchestration and review.
"""
import argparse
from contextlib import contextmanager
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time

import patch_worker as worker

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
from coding_battery_fixtures import TASKS

PROFILES = ("mock_baseline", "mock_lora_candidate")
WINDOWS = os.name == "nt"


@contextmanager
def fixture_directory():
    directory = tempfile.TemporaryDirectory(prefix="garlic-mock-coding-")
    try:
        yield directory.name
    finally:
        # Windows may briefly retain an executable after its process has exited.
        # Retry only cleanup of this owned directory, never rerun the tests or
        # suppress a persistent permission failure.
        for attempt in range(6):
            try:
                directory.cleanup()
                break
            except PermissionError:
                if not WINDOWS or attempt == 5:
                    raise
                time.sleep(0.05 * 2 ** attempt)


def canonical_hash(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True, ensure_ascii=True).encode()).hexdigest()


def fixture_patch(task, profile):
    ext = "py" if task["language"] == "python" else "c"
    code = task["bad"] if task["bad_profile"] == profile else task["good"]
    patch = ""
    for name, content in [(f"solution.{ext}", code), (f"test_solution.{ext}", task["public"])]:
        lines = content.splitlines(keepends=True)
        patch += (f"diff --git a/{name} b/{name}\nnew file mode 100644\n"
                  f"--- /dev/null\n+++ b/{name}\n@@ -0,0 +1,{len(lines)} @@\n" +
                  "".join("+" + line for line in lines))
    return patch


class MockAPI(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        self.server.requests.append(body)
        result = dict(model=self.server.profile, choices=[dict(finish_reason="stop", message=dict(
            content=json.dumps(dict(summary="Curated simulation fixture", patch=self.server.patch))))])
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.end_headers()
        self.wfile.write(json.dumps(result).encode())


def execute(command, cwd, log):
    start = time.perf_counter()
    try:
        result = subprocess.run(command, cwd=cwd, capture_output=True, timeout=30)
        log.write_bytes(result.stdout + result.stderr)
        return dict(passed=result.returncode == 0, returncode=result.returncode,
                    wall_seconds=time.perf_counter() - start)
    except subprocess.TimeoutExpired:
        log.write_text("timeout after 30 seconds", encoding="utf-8")
        return dict(passed=False, returncode=None, wall_seconds=time.perf_counter() - start)


def run(out):
    if sys.flags.optimize:
        raise RuntimeError("coding battery requires Python optimization disabled; asserts are test evidence")
    out = out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    compiler = ROOT / "toolchain/zig/zig.exe"
    if not compiler.exists():
        raise ValueError("this fixture requires the project's Windows Zig toolchain")
    catalog = [{k: t[k] for k in ("id", "language", "instruction")} for t in TASKS]
    report = dict(schema_version=1, kind="simulated_coding_battery", real_model_evaluated=False,
                  real_adapter_compatibility_verified=False, complete=False,
                  task_catalog_sha256=canonical_hash(catalog),
                  heldout_sha256=canonical_hash({t["id"]:t["heldout"] for t in TASKS}),
                  fixture_sha256=canonical_hash(TASKS), profiles=list(PROFILES),
                  profile_identity={p: dict(simulated=True, intended_base="Qwen/Qwen3.5-9B",
                      adapter_sha256=None, compatibility="not_evaluated") for p in PROFILES}, runs=[])
    (out / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    server = ThreadingHTTPServer(("127.0.0.1", 0), MockAPI)
    server.requests = []
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        for index, task in enumerate(TASKS):
            # alternate order: timing still measures fixture plumbing, never model speed.
            for profile in PROFILES[index % 2:] + PROFILES[:index % 2]:
                case = out / task["id"] / profile
                repo = case / "repo"
                repo.mkdir(parents=True)
                worker.git(repo, "init", "-q")
                worker.git(repo, "-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                           "commit", "--allow-empty", "-qm", "baseline")
                ext = "py" if task["language"] == "python" else "c"
                task_input = dict(task=task["instruction"], context_paths=[],
                                  allowed_paths=[f"solution.{ext}", f"test_solution.{ext}"])
                server.profile, server.patch = profile, fixture_patch(task, profile)
                start = time.perf_counter()
                manifest = worker.propose(repo, task_input,
                    f"http://127.0.0.1:{server.server_port}", case / "bundle")
                # only our exact reviewed fixture bytes are authorized for execution.
                approved = worker.sha(fixture_patch(task, profile).encode())
                if manifest["patch_sha256"] != approved:
                    raise ValueError("unreviewed patch; execution refused")
                worker.check(case / "bundle", approved)
                proposal_seconds = time.perf_counter() - start
                hidden = case / f"independent.{ext}"
                prefix = f"import sys\nsys.path.insert(0, {str(repo)!r})\n" if ext == "py" else ""
                hidden.write_text(prefix + task["heldout"], encoding="utf-8")
                results = {}
                for kind, source in [("generated", repo / f"test_solution.{ext}"), ("independent", hidden)]:
                    if ext == "py":
                        # ignore PYTHONOPTIMIZE/PYTHONPATH inherited from the caller.
                        command = [sys.executable, "-E", "-m", "unittest", "test_solution"] if kind == "generated" else [sys.executable, "-E", str(source)]
                    else:
                        binary = case / f"{kind}.exe"
                        compiled = execute([str(compiler), "cc", "-std=c99", "-Wall", "-Wextra",
                                            "-I", str(repo), str(source), "-o", str(binary)], repo,
                                           case / f"{kind}-compile.log")
                        if not compiled["passed"]:
                            results[kind] = dict(compiled, stage="compile")
                            continue
                        command = [str(binary)]
                    results[kind] = dict(execute(command, repo, case / f"{kind}.log"), stage="test")
                report["runs"].append(dict(task=task["id"], profile=profile,
                    task_sha256=canonical_hash(task_input), patch_sha256=approved, patch_valid=True,
                    approval="curated_fixture_only", proposal_wall_seconds=proposal_seconds, results=results))
                (out / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        report["complete"] = True
        report["summaries"] = {p: dict(tasks=sum(r["profile"] == p for r in report["runs"]),
            generated_pass=sum(r["results"]["generated"]["passed"] for r in report["runs"] if r["profile"] == p),
            independent_pass=sum(r["results"]["independent"]["passed"] for r in report["runs"] if r["profile"] == p)) for p in PROFILES}
        report["requests"] = len(server.requests)
        (out / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        return report
    except BaseException as exc:
        report["complete"] = False
        report["error"] = type(exc).__name__ + ": " + str(exc)
        (out / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        raise
    finally:
        server.shutdown()
        server.server_close()
        thread.join()


def selftest():
    with fixture_directory() as temp:
        report = run(Path(temp) / "run")
        assert report["complete"] and report["requests"] == 8
        assert report["summaries"]["mock_baseline"] == dict(tasks=4, generated_pass=4, independent_pass=1)
        assert report["summaries"]["mock_lora_candidate"] == dict(tasks=4, generated_pass=4, independent_pass=3)
        for task in TASKS:
            rows = [r for r in report["runs"] if r["task"] == task["id"]]
            assert len({r["task_sha256"] for r in rows}) == 1
            for profile in PROFILES:
                request = json.loads((Path(temp) / "run" / task["id"] / profile /
                                      "bundle/request.json").read_text(encoding="utf-8"))
                prompt = json.loads(request["messages"][1]["content"])
                assert prompt["files"] == {} and prompt["task"]["context_paths"] == []
                assert task["good"] not in request["messages"][1]["content"]
                assert task["heldout"] not in request["messages"][1]["content"]
        assert not report["real_model_evaluated"] and not report["real_adapter_compatibility_verified"]
        optimized = subprocess.run([sys.executable, "-O", str(Path(__file__).resolve()), "--selftest"],
                                   capture_output=True, timeout=20)
        assert optimized.returncode != 0 and b"optimization disabled" in optimized.stderr
    print("coding battery: 8 mock patches, C/Python tests and independent defect detection PASS")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--selftest", action="store_true")
    parser.add_argument("--simulate", action="store_true")
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    if args.selftest and not args.simulate and args.out is None:
        return selftest()
    if not args.simulate or args.selftest or args.out is None:
        parser.error("use --selftest or --simulate --out NEW_DIRECTORY")
    report = run(args.out)
    print(json.dumps(report["summaries"], indent=2))
    print("Simulation only: no Qwen model or LoRA evaluated.")


if __name__ == "__main__":
    main()

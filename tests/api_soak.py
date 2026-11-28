#!/usr/bin/env python3
"""Bounded loopback API soak; builds the host facade, never uses a console URL."""
import argparse
import json
import math
import os
from pathlib import Path
import subprocess
import sys

import run as host


def validate_receipt(result, seconds):
    if not isinstance(result, dict) or result.get("complete") is not True or result.get("passed") is not True:
        raise ValueError("soak did not complete and pass")
    for name in ("elapsed_seconds", "max_response_seconds"):
        value = result.get(name)
        if type(value) not in (int, float) or value < 0 or value > seconds + 45 or not math.isfinite(value):
            raise ValueError("invalid soak duration")
    if result["elapsed_seconds"] < seconds:
        raise ValueError("soak stopped early")
    for name in ("requests", "unexpected_failures", "sdk_error_readings", "invalid_readings", "zero_readings",
                 "restarts", "recoveries", "mock_chats", "queued_resets", "sampled_peak_server_fds",
                 "final_server_fds", "open_clients", "workers"):
        if type(result.get(name)) is not int or result[name] < 0:
            raise ValueError("invalid soak counter")
    if (any(result[name] != 0 for name in ("unexpected_failures", "final_server_fds", "open_clients")) or
            any(result[name] <= 0 for name in ("requests", "sdk_error_readings", "invalid_readings", "zero_readings", "restarts")) or
            any(result[name] != result["restarts"] for name in ("recoveries", "mock_chats", "queued_resets")) or
            result["workers"] != 3 or not 1 <= result["sampled_peak_server_fds"] <= 4):
        raise ValueError("soak invariants failed")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--seconds", type=int, default=300)
    ap.add_argument("--report", type=Path, default=host.BUILD / "api-soak-report.json")
    args = ap.parse_args()
    if not 1 <= args.seconds <= 1800:
        ap.error("--seconds must be between 1 and 1800")
    report = args.report.resolve()
    if not report.is_relative_to(host.BUILD.resolve()):
        ap.error("--report must stay inside the local build directory")
    report.parent.mkdir(parents=True, exist_ok=True)
    lock_path = Path(str(report) + ".lock")
    try:
        guard = lock_path.open("x", encoding="utf-8")
    except FileExistsError:
        print("SOAK FAIL: report already locked", file=sys.stderr)
        return 2
    try:
        with guard:
            guard.write(str(os.getpid()))
            guard.flush()
            return run_profile(args, report)
    finally:
        lock_path.unlink(missing_ok=True)


def run_profile(args, report):
    pending = dict(complete=False, passed=False, requested_seconds=args.seconds,
                   evidence="host loopback simulation; no GPU or console")
    report.write_text(json.dumps(pending, indent=1), encoding="utf-8")
    compiler = host.find_compiler(None)
    test, sources, standard = next(t for t in host.TESTS if t[0] == "api_server_test.c")
    exe = host.BUILD / (f"api_soak_server_{os.getpid()}.exe" if os.name == "nt" else f"api_soak_server_{os.getpid()}")
    key_file = f"build/api-soak-key-{os.getpid()}.txt"
    command = ([compiler, "cc"] if host.is_zig(compiler) else [compiler]) + [
        f"-std={standard}", "-Wall", "-Wextra", "-g", "-I", str(host.ROOT / "chat"),
        "-I", str(host.ROOT / "tests"), str(host.ROOT / "tests" / test),
        f'-DAPI_KEY_FILE="{key_file}"',
        *[str(host.ROOT / s) for s in sources],
        *(["-lws2_32"] if os.name == "nt" else ["-lpthread", "-lm"]), "-o", str(exe)]
    try:
        subprocess.run(command, cwd=host.ROOT, timeout=300, check=True)
        subprocess.run([str(exe), "--soak-seconds", str(args.seconds), "--soak-report", str(report)],
                       cwd=host.ROOT, timeout=args.seconds + 45, check=True)
        result = json.loads(report.read_text(encoding="utf-8"))
        validate_receipt(result, args.seconds)
        result["requested_seconds"] = args.seconds
        report.write_text(json.dumps(result, indent=1), encoding="utf-8")
    except (subprocess.SubprocessError, OSError, ValueError) as error:
        pending["failure"] = type(error).__name__
        # Invalidate any partial/success-looking receipt if execution did not pass.
        report.write_text(json.dumps(pending, indent=1), encoding="utf-8")
        print("SOAK FAIL:", type(error).__name__, file=sys.stderr)
        return 1
    print("SOAK PASS:", report, flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())

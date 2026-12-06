#!/usr/bin/env python3
"""Runs the host tests (the ones whose headers document their build line): every tests/*_test.c is compiled with
its sources and executed; the exit code says whether all of them passed. The compiler is looked up in toolchain/
(zig, as build_chat.py uses) and then on the PATH (gcc, clang). Address/UB sanitizers are used where the compiler
supports them (not on Windows, where zig cc has no ASan).

Run: python tests/run.py [--compiler PATH] [--no-san]
"""

import argparse
import importlib.util
import os
import shutil
import subprocess
import sys
from os import environ as ENVIRON   # (a separate name: tests patch run.os with a stub)
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"

# one entry per test: the file, the sources it needs (as its header documents), and the C standard it wants
TESTS = [
    ("swar_target_dispatch_test.c", [], "c99"),
    ("kvcache_transfer_test.c", ["chat/engine_kv_transfer.c", "chat/kvcache_transfer.c", "chat/kvcache.c", "chat/sha256.c"], "c99"),
    ("kvcache_stream_test.c", ["chat/kvcache_journal.c", "chat/sha256.c", "chat/kvcache_registry.c", "chat/kvcache.c", "chat/time_travel.c"], "c99"),
    ("kvcache_storage_test.c", ["chat/kvcache_registry.c", "chat/kvcache.c", "chat/sha256.c", "chat/time_travel.c"], "c99"),
    ("kv_fs_probe_test.c", ["chat/kv_fs_probe.c"], "c99"),
    ("kv_fs_posix_test.c", ["chat/kv_fs_probe.c", "chat/kv_fs_posix.c"], "c99"),
    ("kv_fs_observer_test.c", ["chat/kv_fs_observer.c", "chat/kv_fs_posix.c", "chat/sha256.c"], "c99"),
    ("kv_fs_recovery_test.c", ["chat/kv_fs_recovery.c", "chat/kv_fs_posix.c", "chat/sha256.c"], "c99"),
    ("lora_profile_test.c", ["chat/lora_profile.c"], "c99"),
    ("lora_gpu_probe_test.c", ["chat/lora.c", "chat/sha256.c", "chat/api_proto.c"], "c99"),
    ("tokenizer_test.c", [], "c99"),
    ("lora_files_test.c", ["chat/lora.c", "chat/sha256.c", "chat/api_proto.c"], "c99"),
    ("api_message_oom_test.c", [], "c99"),
    ("api_memory_test.c", ["chat/api_memory.c", "chat/telemetry.c", "chat/api_proto.c"], "c99"),
    ("api_server_test.c", ["chat/api_transport.c", "chat/api_proto.c", "chat/api_memory.c", "chat/telemetry.c", "chat/api_audit.c"], "gnu99"),
    ("api_transport_test.c", ["chat/api_transport.c", "chat/api_proto.c"], "c99"),
    ("input_usb_test.c", ["chat/input_map.c"], "c99"),
    ("input_map_test.c", ["chat/input_map.c"], "c99"),
    ("spec_trace_test.c", ["chat/spec_control.c", "chat/spec_trace.c", "chat/api_proto.c"], "c99"),
    ("spec_bench_test.c", ["chat/spec_bench.c"], "c99"),
    ("log_line_test.c", ["chat/log_line.c"], "c99"),
    ("spec_control_test.c", ["chat/spec_control.c"], "c99"),
    ("api_proto_test.c", ["chat/api_proto.c"], "c99"),
    ("api_audit_test.c", ["chat/api_audit.c", "chat/api_proto.c"], "c99"),
    ("api_run_test.c", ["chat/api_proto.c", "chat/telemetry.c", "chat/lora.c", "chat/sha256.c", "chat/spec_trace.c"], "gnu99"),
    ("telemetry_test.c", ["chat/telemetry.c", "chat/api_proto.c"], "c99"),
    ("firewall_test.c", ["chat/firewall.c", "chat/api_proto.c"], "c99"),
    ("lora_test.c", ["chat/lora.c", "chat/sha256.c", "chat/api_proto.c"], "c99"),
    ("kvcache_test.c", ["chat/kvcache.c", "chat/sha256.c"], "c99"),
    ("kvcache_journal_test.c", ["chat/kvcache_journal.c", "chat/sha256.c"], "c99"),
    ("kvcache_registry_test.c", ["chat/kvcache_registry.c", "chat/kvcache.c", "chat/sha256.c"], "c99"),
    ("thermal_gov_test.c", ["chat/thermal_gov.c"], "c99"),
    ("thermal_sensor_test.c", ["chat/thermal_sensor.c", "chat/thermal_gov.c"], "c99"),
    ("ds4_feedback_test.c", ["chat/ds4_feedback.c"], "c99"),
    ("tool_runtime_test.c", ["chat/tool_runtime.c", "chat/firewall.c", "chat/api_proto.c"], "c99"),
    ("bg_sched_test.c", ["chat/bg_sched.c", "chat/thermal_gov.c"], "c99"),
    ("memory_rag_test.c", ["chat/memory_rag.c", "chat/sha256.c"], "c99"),
    ("sofa_mode_test.c", ["chat/sofa_mode.c", "chat/ds4_feedback.c"], "c99"),
    ("cpu_auditor_test.c", ["chat/cpu_auditor.c", "chat/firewall.c", "chat/api_proto.c"], "c99"),
    ("time_travel_test.c", ["chat/time_travel.c", "chat/kvcache_registry.c", "chat/kvcache.c", "chat/sha256.c"], "c99"),
    ("sidecar_test.c", ["chat/sidecar.c", "chat/firewall.c", "chat/api_proto.c"], "c99"),
    ("duplex_voice_test.c", ["chat/duplex_voice.c"], "c99"),
    ("worm_archive_test.c", ["chat/worm_archive.c", "chat/sha256.c"], "c99"),
    ("moe_cache_test.c", ["chat/moe_cache.c"], "c99"),
    ("game_gen_test.c", ["chat/game_gen.c", "chat/sidecar.c", "chat/cpu_auditor.c", "chat/firewall.c", "chat/api_proto.c"], "c99"),
    ("gameplay_index_test.c", ["chat/gameplay_index.c"], "c99"),
    ("disk_rag_test.c", ["chat/disk_rag.c", "chat/sha256.c"], "c99"),
    ("cluster_coord_test.c", ["chat/cluster_coord.c"], "c99"),
    ("capability_router_test.c", ["chat/capability_router.c"], "c99"),
    # c11: the test's clock is timespec_get/TIME_UTC (C11); glibc hides it under -std=c99, so Linux/CI failed to compile
    ("jaguar_microbench_test.c", ["chat/tokenizer.c", "chat/cpu_auditor.c", "chat/firewall.c", "chat/api_proto.c"], "c11"),
    ("expert_catalog_test.c", ["chat/expert_catalog.c", "chat/lora.c", "chat/sha256.c", "chat/api_proto.c"], "c99"),
    ("quant_budget_test.c", ["chat/quant_budget.c"], "c99"),
    ("loop_layers_test.c", ["chat/loop_layers.c"], "c99"),
    ("engine_gpu_pending_test.c", ["chat/lora.c", "chat/sha256.c", "chat/api_proto.c", "chat/telemetry.c", "chat/spec_trace.c"], "c99"),
]

PYTHON_TESTS = ["pc/spec_sampling_oracle.py", "pc/sampling_protocol.py", "tests/sampling_campaign_test.py", "tests/patch_worker_test.py",
                "tests/expert_source_watch_test.py",
                "tests/convert_qwen35_local_test.py",
                "tests/coding_real_test.py",
                "tests/coding_fixture_cleanup_test.py",
                "tests/knowledge_rag_test.py",
                "tests/rag_pair_eval_test.py",
                "tests/rag_diagnosis_test.py",
                "tests/mtp_parity_eval_test.py", "tests/mtp_boot_eval_test.py",
                "tests/local_rag_enrich_test.py",
                "tests/rag_assistant_test.py", "tests/rag_holdout_test.py", "tests/rag_holdout_eval_test.py",
                "tests/rag_router_test.py",
                "tests/rag_tools_test.py",
                "tests/rag_kiwix_test.py",
                "pc/kiwix_library_tool.py",
                "tests/rag_structure_test.py",
                "tests/rag_numbers_test.py",
                "tests/knowledge_campaign_test.py",
                "tests/collect_kv_fs_probe_test.py",
                "tests/collect_kv_fs_observer_test.py",
                "tests/kv_fs_recovery_campaign_test.py",
                "tests/quant_weight_samples_test.py",
                "tests/ftp_fixtures_test.py",
                "tests/swar_weights_test.py",
                "tests/model_pipeline_test.py",
                "pc/coding_battery.py", "pc/bench.py", "tests/api_soak_test.py", "tests/package_api_audit_test.py", "pc/import_lora.py", "tests/host_tools_test.py", "tests/bench_observer_test.py", "tests/validate_lora_generation_test.py", "tests/sidecar_sdk_test.py", "tests/neural_desktop_test.py", "tests/adaptive_bench_harness_test.py", "tests/ps4_gpu_profiler_test.py", "tests/lora_census_scanner_test.py", "tests/lora_quality_eval_test.py", "tests/expert_catalog_tool_test.py", "tests/quant_sensitivity_planner_test.py", "tests/validate_150_hardware_test.py", "tests/quant_error_eval_test.py", "tests/lora_gpu04_bench_test.py", "tests/validate_151_hardware_test.py", "tests/validate_153_hardware_test.py", "pc/garlic_worker.py", "pc/build_rag_pack.py", "tests/openapi_contract_test.py", "pc/moe_cluster_sim.py", "pc/console_regression.py", "tests/garlic_web_test.py", "tests/loop_eval_test.py"]


# Tests whose fixtures keep allocations alive on purpose, so LeakSanitizer (on with ASan on Linux/CI) reports them
# although every check passes. Address/UB checking stays on for them; only the end-of-process leak report is off.
#   lora_test: the fixtures' simulated Garlic memory, and the deliberate registry with no free function
#   engine_gpu_pending_test: retaining allocations after an unresolved GPU submit is the contract under test
NO_LEAK_CHECK = {"lora_test.c", "engine_gpu_pending_test.c"}


# Python checks that need something a plain checkout (or the Linux CI runner) does not have. They are reported as
# SKIP with the reason -- never as PASS -- and do not fail the run; on the owner's Windows machine they run as before.
def _zig_windows():
    return None if (ROOT / "toolchain/zig/zig.exe").exists() else "needs the Windows Zig toolchain (toolchain/zig/zig.exe)"
def _module(name, package):
    return lambda: None if importlib.util.find_spec(name) else f"needs Python module {name} (pip install {package})"
PREREQS = {
    "tests/coding_real_test.py": _zig_windows,
    "pc/coding_battery.py": _zig_windows,
    "tests/knowledge_rag_test.py": _module("fitz", "pymupdf"),
    "tests/rag_structure_test.py": _module("fitz", "pymupdf"),
}


def find_compiler(arg):
    if arg:
        return arg
    zig = ROOT / "toolchain" / "zig" / ("zig.exe" if os.name == "nt" else "zig")
    if zig.exists():
        return str(zig)
    for name in ("gcc", "clang"):
        found = shutil.which(name)
        if found:
            return found
    sys.exit("no compiler: put zig in toolchain/zig/ (see README, Build from source) or pass --compiler")


def is_zig(compiler):
    return Path(compiler).stem == "zig"


def run_one(compiler, test, sources, std, san, build_dir=BUILD):
    """Compiles and runs one test; returns (ok, note). Sanitizers are dropped if the compiler rejects them."""
    exe = build_dir / (Path(test).stem + (".exe" if os.name == "nt" else ""))
    base = [compiler] if not is_zig(compiler) else [compiler, "cc"]
    includes=["-I",str(ROOT/"tests/mock_orbis")] if test=="input_usb_test.c" else []
    if test=="api_server_test.c": includes += ["-I",str(ROOT/"tests")]
    if test=="engine_gpu_pending_test.c": includes += ["-I",str(ROOT/"tests/mock_engine_orbis")]
    libraries = (["-lws2_32"] if os.name == "nt" else ["-lpthread"]) if test == "api_server_test.c" else []
    if test == "kv_fs_observer_test.c" and os.name != "nt": libraries.append("-lpthread")
    # The real-sized crash matrix hashes hundreds of MiB. Match the console's
    # production optimization without reducing payloads or failure boundaries.
    optimization = ["-O2"] if test in ("kvcache_stream_test.c", "kvcache_transfer_test.c") else []
    if os.name != "nt": libraries.append("-lm")
    for flags in (["-fsanitize=address,undefined"], []) if san else ([],):
        cmd = [*base, f"-std={std}", "-Wall", "-Wextra", "-g", *optimization, "-I", str(ROOT / "chat"), *includes, *flags,
               str(ROOT / "tests" / test), *[str(ROOT / s) for s in sources], *libraries, "-o", str(exe)]
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=300, cwd=ROOT)
        except subprocess.TimeoutExpired:
            return False, "compile timed out"
        if r.returncode == 0:
            break
    else:
        return False, "compile failed:\n" + (r.stderr.strip() or r.stdout.strip())
    try:
        env = dict(ENVIRON)
        if test in NO_LEAK_CHECK:
            env["ASAN_OPTIONS"] = ":".join(filter(None, [env.get("ASAN_OPTIONS", ""), "detect_leaks=0"]))
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120, cwd=ROOT, env=env)
    except subprocess.TimeoutExpired:
        return False, "test hung (killed after 120 s)"
    note = (r.stdout + r.stderr).strip().replace("\n", " | ")
    return r.returncode == 0, note or "(no output)"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--compiler")
    ap.add_argument("--no-san", action="store_true", help="compile without -fsanitize=address,undefined")
    ap.add_argument("--build-dir", type=Path, default=BUILD,
                    help="C executable output directory (use a fresh directory for Windows file locks)")
    args = ap.parse_args()
    compiler = find_compiler(args.compiler)
    # zig cc rejects its sanitizers on Windows targets; start without them there
    san = not args.no_san and os.name != "nt"
    BUILD.mkdir(exist_ok=True)  # several fixtures use ROOT/build independently of executable output
    build_dir = args.build_dir.resolve()
    build_dir.mkdir(parents=True, exist_ok=True)
    print(f"compiler: {compiler}")
    failed = 0
    for test, sources, std in TESTS:
        ok, note = run_one(compiler, test, sources, std, san, build_dir)
        print(f"{'PASS' if ok else 'FAIL'}  {test}  ({note})")
        failed += not ok
    skipped = 0
    for script in PYTHON_TESTS:
        missing = PREREQS[script]() if script in PREREQS else None
        if missing:
            print(f"SKIP  {script}  ({missing})")
            skipped += 1
            continue
        try:
            flags = [] if script.startswith("tests/") else ["--selftest"]
            r = subprocess.run([sys.executable, str(ROOT / script), *flags],
                               capture_output=True, text=True, timeout=120, cwd=ROOT)
            ok, note = r.returncode == 0, (r.stdout + r.stderr).strip()
        except subprocess.TimeoutExpired:
            ok, note = False, "selftest timed out"
        print(f"{'PASS' if ok else 'FAIL'}  {script}  ({note})")
        failed += not ok
    total = len(TESTS) + len(PYTHON_TESTS) - skipped
    print(f"{total - failed}/{total} tests passed" + (f", {skipped} skipped (prerequisite missing)" if skipped else ""))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

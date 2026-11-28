"""Live PS4 Qwen3.5-9B verification campaign for firewall-gated tools & lexical RRF fusion (s094)."""

from __future__ import annotations

import argparse
import ftplib
import hashlib
import json
from pathlib import Path
import sys
import time
from typing import Any

if str(Path(__file__).resolve().parents[1]) not in sys.path:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
if str(Path(__file__).resolve().parent) not in sys.path:
    sys.path.insert(0, str(Path(__file__).resolve().parent))

from pc import rag_assistant as assistant
from pc.bench import stats_counter
from pc.bench_modes import MODE, fetch, restore, write
from pc.knowledge_corpus import digest_file
from pc.local_rag_enrich import local_url
from pc.mtp_boot_eval import policy_signature
from pc.ps4_gpu_profiler import ProfilerClient, load_key
from pc.rag_kiwix import load as load_kiwix
from pc.rag_tools import FirewallPolicy, FirewallToolRuntime

ALLOW_ALL_POLICY_TEXT = "\n".join(
    [
        "allow assistant tool:calculator math:* 10",
        "allow assistant tool:python_sandbox sandbox:* 10",
        "allow assistant tool:console_telemetry ps4:* 10",
    ]
)


def _digest(value: Any) -> str:
    return hashlib.sha256(json.dumps(value, ensure_ascii=False, sort_keys=True).encode("utf-8")).hexdigest()


def verify_console_identity(client: Any) -> dict[str, Any]:
    """Verify idle native API 1.60 / Qwen3.5-9B with no active LoRA."""
    client.wait_idle()
    state = {
        "openapi_version": client.get_json("/openapi.json")["info"]["version"],
        "health": client.get_json("/health"),
        "models": client.get_json("/v1/models"),
        "lora": client.get_json("/v1/lora"),
    }
    if (
        state["openapi_version"] != "1.60"
        or state["health"].get("api_job_state") != "idle"
        or state["lora"].get("active", "missing") is not None
        or [r["id"] for r in state["models"].get("data", [])] != ["Qwen3.5-9B"]
    ):
        raise ValueError("idle unchanged native 1.60/9B without LoRA required")
    return state


class LiveRecorder:
    """Wrap ProfilerClient to record every GPU call and enforce fixed-mode invariants."""

    def __init__(self, client: Any, ftp: Any, calls_dir: Path, expected_profile: str) -> None:
        self.client = client
        self.ftp = ftp
        self.calls_dir = Path(calls_dir)
        self.calls_dir.mkdir(parents=True, exist_ok=True)
        self.expected_profile = expected_profile
        self.boot_tsc: int | None = None
        self.calls: list[str] = sorted(p.name for p in self.calls_dir.glob("*.json"))
        self.case_id: str | None = None

    def __getattr__(self, name: str) -> Any:
        return getattr(self.client, name)

    def post_json(self, path: str, payload: dict[str, Any]) -> dict[str, Any]:
        before = self.client.get_json("/v1/stats")
        started = time.monotonic()
        reply = self.client.post_json(path, payload)
        self.client.wait_idle()
        after = self.client.get_json("/v1/stats")
        policy = json.loads(fetch(self.ftp, "/data/garlic_swar_policy.json"))
        system = payload["messages"][0]["content"]
        stage = (
            "expansion"
            if system == assistant.EXPAND_SYSTEM
            else ("rerank" if system == assistant.RERANK_SYSTEM else "answer")
        )
        name = f"{len(self.calls) + 1:04d}.json"
        record = {
            "case_id": self.case_id,
            "stage": stage,
            "payload": payload,
            "reply": reply,
            "wall_seconds": time.monotonic() - started,
            "stats_before": before,
            "stats_after": after,
            "swar_policy": policy,
        }
        (self.calls_dir / name).write_text(json.dumps(record, ensure_ascii=False, indent=2), encoding="utf-8")
        self.calls.append(name)

        if stats_counter(after, "bench_mode_fixed", True) - stats_counter(before, "bench_mode_fixed", True) != 1:
            raise ValueError("fixed mode counter did not increment by 1")
        sig = hashlib.sha256(json.dumps(policy_signature(policy)).encode("utf-8")).hexdigest()
        if policy["policy"] != 0 or policy["profile_revision"] != 1 or sig != self.expected_profile:
            raise ValueError("native numeric profile changed")
        if self.boot_tsc is not None and self.boot_tsc != policy["boot_tsc"]:
            raise ValueError("PS4 process changed (boot_tsc mismatch)")
        self.boot_tsc = policy["boot_tsc"]
        return reply


def build_campaign_items(s090_dataset_path: Path | str) -> list[dict[str, Any]]:
    """Build the 9 bounded live PS4 verification items from frozen s090 cases + tool checks."""
    ds = json.loads(Path(s090_dataset_path).read_text(encoding="utf-8"))
    by_id = {c["id"]: c for c in ds["cases"]}
    items = [
        {
            "id": "variance-denominator-tool-allow",
            "source_case_id": "variance-denominator",
            "question": by_id["variance-denominator"]["question"],
            "policy_mode": "allow",
            "expected_route": "tool_advisory",
            "expected_tool": "calculator",
            "gold_keys": sorted(by_id["variance-denominator"]["gold"].keys()),
        },
        {
            "id": "variance-denominator-tool-deny",
            "source_case_id": "variance-denominator",
            "question": by_id["variance-denominator"]["question"],
            "policy_mode": "deny",
            "expected_route": "tool_advisory",
            "expected_tool": "calculator",
            "gold_keys": sorted(by_id["variance-denominator"]["gold"].keys()),
        },
        {
            "id": "counter-zero-lex",
            "source_case_id": "counter-zero",
            "question": by_id["counter-zero"]["question"],
            "policy_mode": "allow",
            "expected_route": "hybrid_rag",
            "expected_tool": None,
            "gold_keys": sorted(by_id["counter-zero"]["gold"].keys()),
        },
        {
            "id": "beans-quick-method-lex",
            "source_case_id": "beans-quick-method",
            "question": by_id["beans-quick-method"]["question"],
            "policy_mode": "allow",
            "expected_route": "hybrid_rag",
            "expected_tool": None,
            "gold_keys": sorted(by_id["beans-quick-method"]["gold"].keys()),
        },
        {
            "id": "bond-coupon-price-lex",
            "source_case_id": "bond-coupon-price",
            "question": by_id["bond-coupon-price"]["question"],
            "policy_mode": "allow",
            "expected_route": "hybrid_rag",
            "expected_tool": None,
            "gold_keys": sorted(by_id["bond-coupon-price"]["gold"].keys()),
        },
        {
            "id": "compendium-gifts-lex",
            "source_case_id": "compendium-gifts",
            "question": by_id["compendium-gifts"]["question"],
            "policy_mode": "allow",
            "expected_route": "hybrid_rag",
            "expected_tool": None,
            "gold_keys": sorted(by_id["compendium-gifts"]["gold"].keys()),
        },
        {
            "id": "swot-boundaries-lex",
            "source_case_id": "swot-boundaries",
            "question": by_id["swot-boundaries"]["question"],
            "policy_mode": "allow",
            "expected_route": "hybrid_rag",
            "expected_tool": None,
            "gold_keys": sorted(by_id["swot-boundaries"]["gold"].keys()),
        },
        {
            "id": "live-console-telemetry",
            "source_case_id": None,
            "question": "Consulta /health y las estadísticas actuales de la consola PS4.",
            "policy_mode": "allow",
            "expected_route": "tool_advisory",
            "expected_tool": "console_telemetry",
            "gold_keys": [],
        },
        {
            "id": "live-python-sandbox",
            "source_case_id": None,
            "question": "Evalúa en Python la expresión `Counter(['b', 'a', 'b'])` y explica el conteo.",
            "policy_mode": "allow",
            "expected_route": "tool_advisory",
            "expected_tool": "python_sandbox",
            "gold_keys": [],
        },
    ]
    return items


def summarize_item_result(item_spec: dict[str, Any], result: dict[str, Any]) -> dict[str, Any]:
    """Produce mechanical verification summary of one live item output."""
    answer = result.get("answer", "")
    lower_ans = answer.lower()
    tool_exec = result.get("tool_execution", {})
    trace = result.get("retrieval_trace", {})
    fused_keys = [h["key"] for h in trace.get("fused_candidates", [])]
    provided_keys = trace.get("provided_keys", [])
    gold_keys = set(item_spec.get("gold_keys", []))

    checks: dict[str, Any] = {
        "answer_complete": result.get("finish_reason") == "stop",
        "no_replacement_char": "\ufffd" not in answer,
        "unknown_citations": result.get("unknown_citation_ids", []),
        "route": result.get("routing", {}).get("route"),
        "route_matched": result.get("routing", {}).get("route") == item_spec["expected_route"],
        "tool_allowed": bool(tool_exec.get("allowed", False)),
        "tool_reason": tool_exec.get("reason"),
        "tool_block_injected": "<verified_tool_output>" in result.get("messages", [{}])[-1].get("content", ""),
        "gold_in_fused": sorted(gold_keys & set(fused_keys)) if gold_keys else [],
        "gold_in_provided": sorted(gold_keys & set(provided_keys)) if gold_keys else [],
        "full_gold_in_fused": bool(gold_keys) and gold_keys.issubset(set(fused_keys)),
        "full_gold_in_provided": bool(gold_keys) and gold_keys.issubset(set(provided_keys)),
    }
    if item_spec["id"] == "variance-denominator-tool-allow":
        checks["mentions_sample_and_pop_values"] = ("4" in lower_ans) and ("8/3" in lower_ans or "2.67" in lower_ans or "2,67" in lower_ans)
    elif item_spec["id"] == "variance-denominator-tool-deny":
        checks["fail_closed_verified"] = (not checks["tool_allowed"]) and (checks["tool_reason"] == "default_deny") and (not checks["tool_block_injected"])
    elif item_spec["id"] == "live-console-telemetry":
        checks["telemetry_verified"] = checks["tool_allowed"] and checks["tool_block_injected"] and ("idle" in lower_ans)
    elif item_spec["id"] == "live-python-sandbox":
        checks["sandbox_verified"] = checks["tool_allowed"] and checks["tool_block_injected"] and ("2" in lower_ans and "1" in lower_ans)

    return checks


def run_campaign(
    client: Any,
    ftp: Any,
    index_path: Path | str,
    zim_path: Path | str,
    s090_dataset_path: Path | str,
    reader: Any,
    expected_profile: str,
    out_dir: Path | str,
) -> dict[str, Any]:
    """Run (or resume) the bounded live PS4 verification campaign with strict FTP mode restore."""
    index = Path(index_path)
    zim = Path(zim_path)
    wal = Path(str(index) + "-wal")
    if wal.exists() and wal.stat().st_size:
        raise ValueError("pending SQLite WAL changes")

    ds = json.loads(Path(s090_dataset_path).read_text(encoding="utf-8"))
    index_sha_before = digest_file(index)
    zim_sha_before = digest_file(zim)
    if index_sha_before != ds["index_sha256"] or zim_sha_before != ds["zim_sha256"]:
        raise ValueError("frozen corpus SHA mismatch before campaign")

    preflight = verify_console_identity(client)
    reader.verify()
    original_mode = fetch(ftp, MODE)
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    recorder = LiveRecorder(client, ftp, out / "calls", expected_profile)
    allow_rt = FirewallToolRuntime(FirewallPolicy.from_text(ALLOW_ALL_POLICY_TEXT))
    deny_rt = FirewallToolRuntime(FirewallPolicy())
    items = build_campaign_items(s090_dataset_path)

    report: dict[str, Any] = {
        "schema_version": 1,
        "kind": "ps4_live_tools_lexical_fusion_s094",
        "complete": False,
        "diagnostic_only": True,
        "preflight": preflight,
        "decoder": "fixed",
        "original_selector_hex": None if original_mode is None else original_mode.hex(),
        "restoration": "pending",
        "items": [],
        "index_sha256_before": index_sha_before,
        "zim_sha256_before": zim_sha_before,
    }

    def _save() -> None:
        report["gpu_calls"] = len(recorder.calls)
        report["boot_tsc"] = recorder.boot_tsc
        (out / "campaign.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")

    _save()
    try:
        write(ftp, MODE, b"fixed\n")
        for spec in items:
            item_file = out / f"{spec['id']}.json"
            if item_file.exists():
                result = json.loads(item_file.read_text(encoding="utf-8"))
            else:
                recorder.case_id = spec["id"]
                start_idx = len(recorder.calls)
                rt = allow_rt if spec["policy_mode"] == "allow" else deny_rt
                result = assistant.ask(
                    recorder,
                    index,
                    spec["question"],
                    domain=None,
                    k=4,
                    rewrite=True,
                    historical=False,
                    max_tokens=512,
                    kiwix=reader,
                    rag=True,
                    rerank=True,
                    verify_numbers=False,
                    trace=True,
                    auto_route=True,
                    tool_runtime=rt,
                    principal="assistant",
                    dedup_batches=True,
                    lexical_rerank=True,
                )
                result["case_id"] = spec["id"]
                result["call_files"] = recorder.calls[start_idx:]
                item_file.write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8")

            summary = summarize_item_result(spec, result)
            report["items"].append(
                {
                    "id": spec["id"],
                    "source_case_id": spec["source_case_id"],
                    "policy_mode": spec["policy_mode"],
                    "file": item_file.name,
                    "sha256": digest_file(item_file),
                    "wall_seconds": result.get("wall_seconds"),
                    "summary": summary,
                }
            )
            _save()
            print(spec["id"], result["finish_reason"], json.dumps(summary, ensure_ascii=False), flush=True)

        report["postflight"] = verify_console_identity(client)
        report["index_sha256_after"] = digest_file(index)
        report["zim_sha256_after"] = digest_file(zim)
        if report["index_sha256_after"] != index_sha_before or report["zim_sha256_after"] != zim_sha_before:
            raise ValueError("corpus changed during campaign")
        report["complete"] = True
    finally:
        client.wait_idle()
        if fetch(ftp, MODE) not in (b"fixed\n", original_mode):
            raise RuntimeError("selector modified externally")
        restore(ftp, MODE, original_mode)
        report["restoration"] = "verified" if fetch(ftp, MODE) == original_mode else "failed"
        _save()

    return report


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--index", type=Path, required=True)
    parser.add_argument("--zim", type=Path, required=True)
    parser.add_argument("--s090-dataset", type=Path, required=True)
    parser.add_argument("--kiwix-config", type=Path, required=True)
    parser.add_argument("--native-receipt", type=Path, required=True)
    parser.add_argument("--key-file", type=Path, required=True)
    parser.add_argument("--url", default="http://192.168.137.2:8080")
    parser.add_argument("--ftp-host", default="192.168.137.2")
    parser.add_argument("--ftp-port", type=int, default=2121)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()

    client = ProfilerClient(local_url(args.url), load_key(args.key_file), timeout=180)
    expected_profile = json.loads(args.native_receipt.read_text(encoding="utf-8"))["effective_profile_sha256"]
    reader = load_kiwix(args.kiwix_config, "http://127.0.0.1:18080")
    ftp = ftplib.FTP()
    ftp.connect(args.ftp_host, args.ftp_port, timeout=20)
    ftp.login()
    try:
        run_campaign(client, ftp, args.index, args.zim, args.s090_dataset, reader, expected_profile, args.out)
    finally:
        ftp.quit()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

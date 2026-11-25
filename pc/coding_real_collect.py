#!/usr/bin/env python3
"""Collect real coding responses without executing code or changing LoRA state."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import time

from coding_real_tasks import TASKS
from ps4_gpu_profiler import ProfilerClient, load_key, atomic_write_json


def digest(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True, ensure_ascii=True).encode()).hexdigest()


def source_text(text):
    # Preserve raw responses separately. Strip only an enclosing fence, never prose.
    text = text.strip()
    lines = text.splitlines()
    if len(lines) >= 3 and lines[0] in ("```", "```c", "```python", "```sql") and lines[-1] == "```":
        text = "\n".join(lines[1:-1])
    return text + "\n"


def collect(client, out, expected_adapter, label):
    out = Path(out)
    out.mkdir(parents=True, exist_ok=False)
    report = {"kind": "real_coding_collection", "complete": False, "executed": False,
              "label": label, "expected_adapter": expected_adapter,
              "task_sha256": digest(TASKS), "sampling": {"temperature": 0, "seed": 17, "max_tokens": 1024},
              "items": []}
    path = out / "collection.json"
    atomic_write_json(path, report)

    def state():
        client.wait_idle()
        lora = client.get_json("/v1/lora")
        if "active" not in lora or lora["active"] != expected_adapter:
            raise ValueError("adapter identity differs from requested profile")
        return {"health": client.get_json("/health"), "lora": lora,
                "models": client.get_json("/v1/models"),
                "stats": client.get_json("/v1/stats")}

    try:
        report["preflight"] = state()
        report["openapi_info"] = client.get_json("/openapi.json").get("info", {})
        for task in TASKS:
            before = state()
            started = time.monotonic()
            reply = client.post_json("/v1/chat/completions", {
                "messages": [{"role": "user", "content": task["prompt"]}],
                **report["sampling"], "stream": False})
            after = state()
            if before["models"] != report["preflight"]["models"] or after["models"] != before["models"]:
                raise ValueError("model identity changed during collection")
            choice = reply["choices"][0]
            raw = choice["message"]["content"]
            if not isinstance(raw, str):
                raise ValueError("response content must be text")
            source = source_text(raw)
            ext = {"c": "c", "sql": "sql", "python": "py"}[task["language"]]
            filename = task["id"] + "." + ext
            (out / filename).write_text(source, encoding="utf-8", newline="\n")
            report["items"].append({"id": task["id"], "language": task["language"],
                "file": filename, "raw_response": raw,
                "source_sha256": hashlib.sha256(source.encode()).hexdigest(),
                "finish_reason": choice.get("finish_reason"), "usage": reply.get("usage"),
                "model_reported": reply.get("model"), "wall_seconds": time.monotonic()-started,
                "before": before, "after": after, "text_integrity": "\ufffd" not in raw})
            atomic_write_json(path, report)
            print(task["id"], choice.get("finish_reason"), flush=True)
        report["postflight"] = state()
        report["complete"] = True
    except BaseException as exc:
        report["error"] = type(exc).__name__
        raise
    finally:
        atomic_write_json(path, report)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--url", default="http://192.168.137.2:8080")
    parser.add_argument("--key-file", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--adapter", default="none", help="exact active adapter ID, or none")
    parser.add_argument("--label", required=True, help="operator label; actual state is captured separately")
    args = parser.parse_args()
    client = ProfilerClient(args.url, load_key(args.key_file), timeout=180)
    collect(client, args.out, None if args.adapter == "none" else args.adapter, args.label)


if __name__ == "__main__":
    main()

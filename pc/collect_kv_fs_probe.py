"""Collect the bounded native KV filesystem preflight without promoting durability.

Read a supplied boot log or fetch only /data/ps4ai_log[ _4b].txt by FTP.
No console writes, payloads, credentials, or raw log text enter the receipt.
"""
from __future__ import annotations

import argparse
import datetime
import ftplib
import json
from pathlib import Path

MAX_LOG_BYTES = 2 * 1024 * 1024
PREFIX = "kv fs probe: "
STEPS = ("begin", "write_old", "sync_old", "write_next", "sync_next",
         "replace", "sync_dir", "verify", "absent")
FIELDS = {"schema_version", "kind", "io_passed", "completed_mask", "failed_step",
          "error_code", "cleanup_error", "payload_bytes", "atomicity_verified",
          "durability_verified"}


def parse_log(raw: bytes) -> dict:
    if len(raw) > MAX_LOG_BYTES:
        raise ValueError("boot log exceeds bounded input")
    reports = []
    for line in raw.decode("utf-8", errors="replace").splitlines():
        if PREFIX not in line:
            continue
        payload = line.split(PREFIX, 1)[1]
        if not payload.startswith("{"):
            continue  # explicit skipped/invalid opt-in log lines
        def unique_pairs(pairs):
            out = {}
            for key, value in pairs:
                if key in out:
                    raise ValueError("duplicate probe field")
                out[key] = value
            return out
        report = json.loads(payload, object_pairs_hook=unique_pairs)
        if not isinstance(report, dict) or set(report) != FIELDS:
            raise ValueError("unexpected probe schema")
        for key in ("schema_version", "completed_mask", "failed_step", "error_code",
                    "cleanup_error", "payload_bytes"):
            if type(report[key]) is not int:
                raise ValueError("non-integer probe field")
        if report["schema_version"] != 1 or report["kind"] != "kv_fs_syscall_probe":
            raise ValueError("unsupported probe schema")
        if type(report["io_passed"]) is not bool or report["atomicity_verified"] is not False or report["durability_verified"] is not False:
            raise ValueError("unsupported durability or atomicity claim")
        mask, step = report["completed_mask"], report["failed_step"]
        error, cleanup = report["error_code"], report["cleanup_error"]
        if report["payload_bytes"] != 4096 or step not in range(10):
            raise ValueError("invalid probe geometry or phase")
        if mask != ((1 << step) - 2 if step else 1022):
            raise ValueError("non-sequential probe evidence")
        if bool(error) != bool(step) or report["io_passed"] != (step == 0 and cleanup == 0):
            raise ValueError("inconsistent probe verdict")
        reports.append(report)
    if len(reports) != 1:
        raise ValueError("expected exactly one probe report in this boot log")
    native = reports[0]
    return {
        "schema_version": 1,
        "kind": "garlic_kv_fs_preflight_receipt",
        "native": native,
        "completed_steps": [name for i, name in enumerate(STEPS, 1)
                            if native["completed_mask"] & (1 << i)],
        "failed_step_name": STEPS[native["failed_step"] - 1] if native["failed_step"] else None,
        "kv_durability_gate": "PENDING_HARDWARE",
        "atomicity_verified": False,
        "durability_verified": False,
    }


def fetch_log(host: str, port: int, four_b: bool = False) -> bytes:
    data = bytearray()
    def receive(chunk):
        if len(data) + len(chunk) > MAX_LOG_BYTES:
            raise ValueError("boot log exceeds bounded input")
        data.extend(chunk)
    with ftplib.FTP() as ftp:
        ftp.connect(host, port, timeout=15)
        ftp.login()
        ftp.retrbinary("RETR /data/ps4ai_log_4b.txt" if four_b else "RETR /data/ps4ai_log.txt", receive)
    return bytes(data)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--log-file", type=Path)
    src.add_argument("--ftp-host")
    ap.add_argument("--ftp-port", type=int, default=2121)
    ap.add_argument("--4b", dest="four_b", action="store_true")
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args(argv)
    if args.log_file:
        with args.log_file.open("rb") as stream:
            raw = stream.read(MAX_LOG_BYTES + 1)
    else:
        raw = fetch_log(args.ftp_host, args.ftp_port, args.four_b)
    receipt = parse_log(raw)
    receipt["source"] = "provided_boot_log" if args.log_file else "ps4_ftp_boot_log"
    receipt["evidence_status"] = "Medido_Log_Provided" if args.log_file else "Medido"
    receipt["utc"] = datetime.datetime.now(datetime.timezone.utc).isoformat()
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"io_passed": receipt["native"]["io_passed"],
                      "kv_durability_gate": receipt["kv_durability_gate"], "out": str(args.out)}))
    return 0 if receipt["native"]["io_passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())

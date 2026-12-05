#!/usr/bin/env python3
"""Automated console regression for Garlic LLM (plan s121, F2 / backlog P0-05).

Runs a fixed battery against a console with the API on (L3) and writes
build/regression-<version>/report.json with a PASS/FAIL verdict:

  version     GET / (the served openapi.json) -> info.version; FAIL if --expect-version differs
  health      GET /health -> status ok, api_job_state idle
  auth        a wrong key must get 401 invalid_api_key (the real key must not)
  chat        non-streaming completion returns text and a finish_reason
  stream      streaming completion ends with finish_reason and [DONE]
  busy_503    a second chat while one is generating gets 503 code "busy"; the first still completes
  cancel      closing the socket mid-stream frees the console (health back to idle) and the next chat works
  lora        activate an adapter (--lora-name, else the first ready one) and deactivate it; SKIP if none
  rag         POST /v1/rag query returns ok with hits[]
  experts     POST /v1/experts/reload returns 200
  decode      tokens/s over --runs requests (bench.py "repetitive"), compared with the baseline
  prefill     time to first token over --runs requests (bench.py "long_context"), compared with the baseline
  soak        short chats for --soak-seconds: no errors, health stays ok, tokens/s does not sag

Performance figures are client-side measurements (Medido, cliente), via bench.run_once. Baselines live in
pc/regression_baselines/<version>.json and are written only by --record-baseline after an all-PASS run
(or later, from that run's report, with --record-baseline-from build/regression-<v>/report.json);
without a baseline the decode/prefill comparison is SKIP (the numbers are still recorded).

Exit code: 0 PASS, 1 FAIL, 2 console unreachable. The API key is read from --key-file and never printed or
written to the report.

Run: python pc/console_regression.py [--base-url http://HOST:8080] [--key-file F] [--expect-version 1.76]
     [--runs 30] [--soak-seconds 600] [--lora-name NAME] [--record-baseline] [--selftest]
     python pc/console_regression.py --record-baseline-from build/regression-1.79/report.json   (no console needed)
"""

import argparse
import json
import os
import socket
import statistics
import sys
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
sys.path.insert(0, str(HERE))
import bench  # noqa: E402  (shared client: stream_chat, run_once, percentile, SCENARIOS)

DEFAULT_BASE_URL = "http://192.168.137.2:8080"
DEFAULT_KEY_FILE = REPO / "build" / "hardware-s057" / "api-key.txt"
BASELINE_DIR = HERE / "regression_baselines"
TOLERANCE = 0.10          # decode tok/s may drop, and prefill TTFT may grow, at most 10 % vs. the baseline
SOAK_SAG = 0.15           # soak: last-quarter median tok/s may be at most 15 % below the first quarter's
SHORT = dict(prompt="Say hello in five words.", max_tokens=24, temperature=0.0)
RAG_QUERY = "history"


class Api:
    def __init__(self, base_url, key, timeout=120):
        self.base, self.key, self.timeout = base_url.rstrip("/"), key, timeout

    def call(self, method, path, body=None, key=None, timeout=None):
        """Returns (http_status, parsed_json_or_None). Network errors propagate."""
        key = self.key if key is None else key
        data = json.dumps(body).encode("utf-8") if body is not None else None
        req = urllib.request.Request(self.base + path, data=data, method=method,
                                     headers={"Content-Type": "application/json",
                                              **({"Authorization": f"Bearer {key}"} if key else {})})
        try:
            with urllib.request.urlopen(req, timeout=timeout or self.timeout) as r:
                status, raw = r.status, r.read()
        except urllib.error.HTTPError as e:
            status, raw = e.code, e.read()
            e.close()
        try:
            return status, json.loads(raw.decode("utf-8")) if raw else None
        except ValueError:
            return status, None

    def chat(self, sc, stream=False, timeout=None):
        body = {"messages": [{"role": "user", "content": sc["prompt"]}], "max_tokens": sc["max_tokens"],
                "temperature": sc["temperature"], "stream": stream, "seed": 1}
        return self.call("POST", "/v1/chat/completions", body, timeout=timeout)

    def wait_idle(self, timeout):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                st, h = self.call("GET", "/health", timeout=5)
                if st == 200 and isinstance(h, dict) and h.get("api_job_state", "idle") == "idle":
                    return True
            except OSError:
                pass
            time.sleep(0.5)
        return False


def err_code(body):
    return (body or {}).get("error", {}).get("code") if isinstance(body, dict) else None


# Each check returns (status, detail, metrics); status is PASS, FAIL or SKIP.

def check_version(api, a):
    st, spec = api.call("GET", "/")
    version = (spec or {}).get("info", {}).get("version") if isinstance(spec, dict) else None
    if st != 200 or not version:
        return "FAIL", f"GET / -> {st}, no info.version", {}
    a.version = version
    if a.expect_version and version != a.expect_version:
        return "FAIL", f"console runs {version}, expected {a.expect_version}", {"version": version}
    return "PASS", f"version {version}", {"version": version}


def check_health(api, a):
    st, h = api.call("GET", "/health")
    if st != 200 or not isinstance(h, dict) or h.get("status") != "ok":
        return "FAIL", f"/health -> {st} {err_code(h) or ''}".strip(), {}
    state = h.get("api_job_state")
    if state not in (None, "idle"):
        return "FAIL", f"console not idle at start ({state})", {}
    return "PASS", "ok, idle", {}


def check_auth(api, a):
    st, body = api.call("GET", "/v1/stats", key="regression-wrong-key")
    if st != 401 or err_code(body) != "invalid_api_key":
        return "FAIL", f"wrong key got {st} {err_code(body)}, expected 401 invalid_api_key", {}
    st, _ = api.call("GET", "/v1/stats")
    if st != 200:
        return "FAIL", f"configured key got {st} on /v1/stats", {}
    return "PASS", "wrong key 401, configured key 200", {}


def check_chat(api, a):
    t0 = time.perf_counter()
    st, body = api.chat(SHORT)
    wall = time.perf_counter() - t0
    try:
        choice = body["choices"][0]
        text, finish = choice["message"]["content"], choice["finish_reason"]
    except (TypeError, KeyError, IndexError):
        return "FAIL", f"-> {st} {err_code(body) or 'malformed body'}", {}
    if st != 200 or not text or not finish:
        return "FAIL", f"-> {st}, text={bool(text)}, finish={finish}", {}
    return "PASS", f"{len(text)} chars, finish={finish}", {"wall": round(wall, 3)}


def check_stream(api, a):
    r = bench.run_once(api.base, "short", SHORT, api.key, request_timeout=a.request_timeout)
    if r["error"] or not r["text"]:
        return "FAIL", r["error"] or "empty stream", {}
    return "PASS", f"{r['tokens']} tokens, finish={r['finish_reason']}", {"ttft": r["ttft"], "wall": r["wall"]}


def check_busy(api, a):
    first_token, result = threading.Event(), {}
    sc = dict(prompt="Count from one to forty, one number per line.", max_tokens=160, temperature=0.0)

    def long_stream():
        body = {"messages": [{"role": "user", "content": sc["prompt"]}], "max_tokens": sc["max_tokens"],
                "temperature": 0.0, "stream": True}
        req = urllib.request.Request(api.base + "/v1/chat/completions", data=json.dumps(body).encode(),
                                     headers={"Content-Type": "application/json",
                                              "Authorization": f"Bearer {api.key}"})
        finish = None
        try:
            with urllib.request.urlopen(req, timeout=a.request_timeout) as r:
                for raw in r:
                    line = raw.decode("utf-8").strip()
                    if not line.startswith("data: ") or line == "data: [DONE]":
                        continue
                    ch = json.loads(line[6:]).get("choices", [{}])[0]
                    if ch.get("delta", {}).get("content"):
                        first_token.set()
                    finish = ch.get("finish_reason") or finish
            result["finish"] = finish
        except Exception as e:
            result["error"] = type(e).__name__
        finally:
            first_token.set()

    t = threading.Thread(target=long_stream, daemon=True)
    t.start()
    if not first_token.wait(a.request_timeout) or "error" in result:
        t.join(a.request_timeout)
        return "FAIL", f"first stream did not start ({result.get('error', 'timeout')})", {}
    st, body = api.chat(SHORT)
    t.join(a.request_timeout)
    if st != 503 or err_code(body) != "busy":
        return "FAIL", f"concurrent chat got {st} {err_code(body)}, expected 503 busy", {}
    if result.get("error") or not result.get("finish"):
        return "FAIL", f"first stream broke after the 503 ({result.get('error', 'no finish_reason')})", {}
    return "PASS", "503 busy while generating; first stream completed", {}


def check_cancel(api, a):
    body = {"messages": [{"role": "user", "content": "Write a long story about a lighthouse."}],
            "max_tokens": 256, "temperature": 0.7, "stream": True}
    req = urllib.request.Request(api.base + "/v1/chat/completions", data=json.dumps(body).encode(),
                                 headers={"Content-Type": "application/json", "Authorization": f"Bearer {api.key}"})
    got = False
    r = urllib.request.urlopen(req, timeout=a.request_timeout)
    try:
        for raw in r:
            if b'"content"' in raw:
                got = True
                break
    finally:
        try:
            r.fp.raw._sock.shutdown(socket.SHUT_RDWR)   # make the console see the disconnect now
        except Exception:
            pass
        r.close()
    if not got:
        return "FAIL", "stream produced no content before cancel", {}
    t0 = time.monotonic()
    if not api.wait_idle(a.cancel_timeout):
        return "FAIL", f"console still busy {a.cancel_timeout:.0f}s after the client disconnected", {}
    freed = time.monotonic() - t0
    st, after = api.chat(SHORT)
    if st != 200:
        return "FAIL", f"chat after cancel got {st} {err_code(after)}", {}
    return "PASS", f"idle {freed:.1f}s after disconnect; next chat ok", {"seconds_to_idle": round(freed, 2)}


def check_lora(api, a):
    st, reg = api.call("GET", "/v1/lora")
    if st != 200 or not isinstance(reg, dict):
        return "FAIL", f"GET /v1/lora -> {st}", {}
    name = a.lora_name
    if not name:
        ready = [e.get("name") for e in reg.get("entries", []) if e.get("state") in ("ready", "active")]
        if not ready:
            return "SKIP", "no staged adapter on the console (pass --lora-name to force one)", {}
        name = ready[0]
    st, res = api.call("POST", "/v1/lora/activate", {"name": name})
    if st != 200 or not (res or {}).get("ok") or res.get("active") != name:
        return "FAIL", f"activate {name!r} -> {st} {(res or {}).get('error') or err_code(res)}", {}
    st, res = api.call("POST", "/v1/lora/deactivate", {})
    if st != 200 or (res or {}).get("active") is not None:
        return "FAIL", f"deactivate -> {st} {(res or {}).get('error') or err_code(res)}", {}
    return "PASS", f"activate/deactivate {name!r}", {"adapter": name}


def check_rag(api, a):
    st, res = api.call("POST", "/v1/rag", {"query": RAG_QUERY, "max_hits": 3})
    if st != 200 or not (res or {}).get("ok") or not isinstance(res.get("hits"), list):
        return "FAIL", f"rag query -> {st} {err_code(res)}", {}
    return "PASS", f"{res.get('count', len(res['hits']))} hits", {"hits": len(res["hits"])}


def check_experts(api, a):
    st, res = api.call("POST", "/v1/experts/reload", {})
    if st != 200:
        return "FAIL", f"experts reload -> {st} {err_code(res)}", {}
    return "PASS", "reloaded", {}


def _perf(api, a, scenario, column):
    runs = [bench.run_once(api.base, scenario, bench.SCENARIOS[scenario], api.key, request_timeout=a.request_timeout)
            for _ in range(a.runs)]
    errors = [r["error"] for r in runs if r["error"]]
    vals = [r[column] for r in runs if not r["error"] and r[column] is not None]
    if errors or not vals:
        return None, {"runs": len(runs), "errors": len(errors), "first_error": errors[0] if errors else "no data"}
    med = statistics.median(vals)
    return med, {"runs": len(runs), "median": round(med, 3), "p95": round(bench.percentile(vals, 95), 3),
                 "min": round(min(vals), 3), "max": round(max(vals), 3)}


def check_decode(api, a):
    med, m = _perf(api, a, "repetitive", "tokens_per_second")
    if med is None:
        return "FAIL", f"{m['errors']}/{m['runs']} errors ({m['first_error']})", m
    base = (a.baseline or {}).get("decode_tokens_per_second")
    if base is None:
        return "SKIP", f"median {med:.2f} tok/s (no baseline to compare)", m
    floor = base * (1 - TOLERANCE)
    m.update(baseline=base, floor=round(floor, 3))
    status = "PASS" if med >= floor else "FAIL"
    return status, f"median {med:.2f} tok/s vs baseline {base:.2f} (floor {floor:.2f})", m


def check_prefill(api, a):
    med, m = _perf(api, a, "long_context", "ttft")
    if med is None:
        return "FAIL", f"{m['errors']}/{m['runs']} errors ({m['first_error']})", m
    base = (a.baseline or {}).get("prefill_ttft_seconds")
    if base is None:
        return "SKIP", f"median TTFT {med:.3f}s (no baseline to compare)", m
    ceiling = base * (1 + TOLERANCE)
    m.update(baseline=base, ceiling=round(ceiling, 3))
    status = "PASS" if med <= ceiling else "FAIL"
    return status, f"median TTFT {med:.3f}s vs baseline {base:.3f}s (ceiling {ceiling:.3f}s)", m


def check_soak(api, a):
    if a.soak_seconds <= 0:
        return "SKIP", "soak disabled (--soak-seconds 0)", {}
    deadline, runs = time.monotonic() + a.soak_seconds, []
    while time.monotonic() < deadline:
        r = bench.run_once(api.base, "short", SHORT, api.key, request_timeout=a.request_timeout)
        runs.append(r)
        if r["error"]:
            return "FAIL", f"request {len(runs)} failed: {r['error']}", {"requests": len(runs)}
    st, h = api.call("GET", "/health")
    if st != 200 or (h or {}).get("status") != "ok":
        return "FAIL", f"/health after soak -> {st}", {"requests": len(runs)}
    tps = [r["tokens_per_second"] for r in runs if r["tokens_per_second"]]
    m = {"requests": len(runs)}
    if len(tps) >= 40:   # quarter medians of fewer samples are timer noise, not drift
        q = len(tps) // 4
        first, last = statistics.median(tps[:q]), statistics.median(tps[-q:])
        m.update(first_quarter_tps=round(first, 2), last_quarter_tps=round(last, 2))
        if last < first * (1 - SOAK_SAG):
            return "FAIL", f"tok/s sagged {first:.2f} -> {last:.2f} over the soak", m
    return "PASS", f"{len(runs)} requests, no errors", m


CHECKS = [("version", check_version), ("health", check_health), ("auth", check_auth), ("chat", check_chat),
          ("stream", check_stream), ("busy_503", check_busy), ("cancel", check_cancel), ("lora", check_lora),
          ("rag", check_rag), ("experts", check_experts), ("decode", check_decode), ("prefill", check_prefill),
          ("soak", check_soak)]
GATE = ("version", "health")   # if these fail, nothing else is meaningful


def load_baseline(version_hint=None, explicit=None):
    path = Path(explicit) if explicit else None
    if path is None and BASELINE_DIR.is_dir():
        files = sorted(BASELINE_DIR.glob("*.json"), key=lambda p: [int(x) for x in p.stem.split(".") if x.isdigit()])
        path = files[-1] if files else None
    if path is None or not path.is_file():
        return None, None
    return json.loads(path.read_text(encoding="utf-8")), str(path)


def run(a, key, out_root=None, log=print):
    api = Api(a.base_url, key, timeout=a.request_timeout)
    a.version = None
    a.baseline, baseline_path = load_baseline(explicit=a.baseline_file)
    results, started = [], time.strftime("%Y-%m-%d %H:%M:%S")
    for name, fn in CHECKS:
        if a.only and name not in a.only and name not in GATE:
            continue
        t0 = time.perf_counter()
        try:
            status, detail, metrics = fn(api, a)
        except (OSError, urllib.error.URLError) as e:
            code = f" {e.code}" if isinstance(e, urllib.error.HTTPError) else ""   # 503 busy vs 401/429: different causes
            status, detail, metrics = "FAIL", f"network error: {type(e).__name__}{code}", {}
        except Exception as e:   # a harness bug must not hide the remaining checks
            status, detail, metrics = "FAIL", f"harness error: {type(e).__name__}: {e}", {}
        detail = bench_scrub(detail, key)
        results.append(dict(check=name, status=status, detail=detail, metrics=metrics,
                            seconds=round(time.perf_counter() - t0, 2)))
        log(f"[{status:4}] {name:9} {detail}")
        if name in GATE and status == "FAIL":
            break
    verdict = "FAIL" if any(r["status"] == "FAIL" for r in results) else "PASS"
    report = dict(meta=dict(base_url=a.base_url, started=started, finished=time.strftime("%Y-%m-%d %H:%M:%S"),
                            version=a.version, expect_version=a.expect_version, runs=a.runs,
                            soak_seconds=a.soak_seconds, baseline=baseline_path, tolerance=TOLERANCE,
                            evidence="Medido (cliente)", report_version=1),
                  verdict=verdict, checks=results)
    out_dir = Path(out_root or REPO / "build") / f"regression-{a.version or 'unknown'}"
    out_dir.mkdir(parents=True, exist_ok=True)
    bench.save_report(report, out_dir / "report.json")
    report["path"] = str(out_dir / "report.json")
    if a.record_baseline:
        record_baseline(report, a)
    return report


def bench_scrub(text, key):
    return text.replace(key, "***") if key and isinstance(text, str) else text


def record_baseline(report, a, directory=None):
    by = {r["check"]: r for r in report["checks"]}
    if report["verdict"] != "PASS" or "decode" not in by or "prefill" not in by:
        print("baseline NOT recorded: needs an all-PASS run including decode and prefill", file=sys.stderr)
        return None
    data = dict(version=report["meta"]["version"], recorded=report["meta"]["finished"], runs=a.runs,
                decode_tokens_per_second=by["decode"]["metrics"]["median"],
                prefill_ttft_seconds=by["prefill"]["metrics"]["median"], evidence="Medido (cliente)")
    d = Path(directory or BASELINE_DIR)
    d.mkdir(parents=True, exist_ok=True)
    path = d / f"{data['version']}.json"
    path.write_text(json.dumps(data, indent=1) + "\n", encoding="utf-8")
    print(f"baseline recorded: {path}")
    return path


def read_key(path):
    p = Path(path)
    if not p.is_file():
        raise SystemExit(f"API key file not found: {p}")
    key = p.read_text(encoding="utf-8").strip()
    if not key:
        raise SystemExit(f"API key file is empty: {p}")
    return key


def reachable(base_url, timeout=5):
    host, _, port = base_url.split("//", 1)[-1].rstrip("/").partition(":")
    try:
        with socket.create_connection((host, int(port or 80)), timeout=timeout):
            return True
    except OSError:
        return False


def selftest():
    from console_regression_stub import StubServer
    import tempfile
    ok = True
    with tempfile.TemporaryDirectory() as tmp, StubServer() as stub:
        def args(**kw):
            base = dict(base_url=stub.url, expect_version="1.76", runs=3, soak_seconds=1.0, lora_name=None,
                        request_timeout=10.0, cancel_timeout=5.0, record_baseline=False, only=None,
                        baseline_file=os.path.join(tmp, "none.json"))
            base.update(kw)
            return argparse.Namespace(**base)
        quiet = lambda *_: None   # noqa: E731

        r = run(args(), stub.key, tmp, quiet)
        ok &= _expect("healthy stub -> PASS", r["verdict"] == "PASS", r)
        ok &= _expect("decode SKIP without baseline", _status(r, "decode") == "SKIP", r)
        ok &= _expect("report written", os.path.isfile(r["path"]), r)
        ok &= _expect("key not in report", stub.key not in open(r["path"], encoding="utf-8").read(), r)

        bdir = os.path.join(tmp, "baselines")
        path = record_baseline(r, args(), bdir)
        ok &= _expect("baseline recorded", path is not None and path.is_file(), r)
        saved = json.loads(open(r["path"], encoding="utf-8").read())   # --record-baseline-from path
        again = record_baseline(saved, argparse.Namespace(runs=saved["meta"]["runs"]), os.path.join(tmp, "b2"))
        ok &= _expect("baseline from saved report matches", again is not None
                      and again.read_text(encoding="utf-8") == path.read_text(encoding="utf-8"), r)

        r = run(args(baseline_file=str(path)), stub.key, tmp, quiet)
        ok &= _expect("same speed vs baseline -> PASS", r["verdict"] == "PASS"
                      and _status(r, "decode") == "PASS" and _status(r, "prefill") == "PASS", r)

        stub.state["token_delay"] *= 2.0   # induced regression: half the decode speed
        r = run(args(baseline_file=str(path), soak_seconds=0), stub.key, tmp, quiet)
        ok &= _expect("halved decode -> FAIL", r["verdict"] == "FAIL" and _status(r, "decode") == "FAIL", r)
        stub.state["token_delay"] /= 2.0

        r = run(args(), "wrong-key", tmp, quiet)
        ok &= _expect("wrong API key -> FAIL", r["verdict"] == "FAIL", r)

        r = run(args(lora_name="does-not-exist", only={"lora"}), stub.key, tmp, quiet)
        ok &= _expect("nonexistent LoRA -> FAIL", _status(r, "lora") == "FAIL", r)

        r = run(args(expect_version="9.99", only={"chat"}), stub.key, tmp, quiet)
        ok &= _expect("wrong version -> FAIL and stops", r["verdict"] == "FAIL" and len(r["checks"]) == 1, r)

        stub.state["ignore_disconnect"] = True   # induced regression: cancellation does not free the console
        r = run(args(only={"cancel"}, cancel_timeout=1.0), stub.key, tmp, quiet)
        ok &= _expect("cancel not honoured -> FAIL", _status(r, "cancel") == "FAIL", r)
        stub.state["ignore_disconnect"] = False
        while stub.state["busy"]:   # let the ignored generation run out before the next scenario
            time.sleep(0.1)

        stub.state["never_busy"] = True          # induced regression: no 503 while generating
        r = run(args(only={"busy_503"}), stub.key, tmp, quiet)
        ok &= _expect("no 503 when busy -> FAIL", _status(r, "busy_503") == "FAIL", r)
    print("selftest:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


def _status(report, name):
    return next((c["status"] for c in report["checks"] if c["check"] == name), None)


def _expect(label, cond, report):
    if not cond:
        print(f"  FAIL {label}: " + "; ".join(f"{c['check']}={c['status']} ({c['detail']})" for c in report["checks"]))
    return bool(cond)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--base-url", default=os.environ.get("GARLIC_BASE_URL", DEFAULT_BASE_URL))
    ap.add_argument("--key-file", default=str(DEFAULT_KEY_FILE))
    ap.add_argument("--expect-version", help="FAIL unless the console reports this version")
    ap.add_argument("--runs", type=int, default=30, help="requests per performance check (default 30)")
    ap.add_argument("--soak-seconds", type=float, default=600, help="soak duration (default 600; 0 disables)")
    ap.add_argument("--lora-name", help="adapter to activate/deactivate (default: first ready one)")
    ap.add_argument("--request-timeout", type=float, default=120)
    ap.add_argument("--cancel-timeout", type=float, default=60, help="max seconds to idle after a cancel")
    ap.add_argument("--baseline-file", help="compare with this baseline (default: newest in pc/regression_baselines)")
    ap.add_argument("--record-baseline", action="store_true", help="save this run's medians as the baseline")
    ap.add_argument("--record-baseline-from", metavar="REPORT",
                    help="save the baseline from a saved all-PASS report.json (no console needed)")
    ap.add_argument("--only", help="comma-separated subset of: " + ",".join(n for n, _ in CHECKS))
    ap.add_argument("--selftest", action="store_true", help="run against a local stub of the API")
    a = ap.parse_args(argv)
    if a.selftest:
        return selftest()
    if a.record_baseline_from:
        report = json.loads(Path(a.record_baseline_from).read_text(encoding="utf-8"))
        a.runs = report["meta"]["runs"]
        return 0 if record_baseline(report, a) else 1
    if a.runs < 1:
        ap.error("--runs must be >= 1")
    a.only = set(a.only.split(",")) if a.only else None
    if not reachable(a.base_url):
        print(f"console unreachable at {a.base_url} (is it on, with the API enabled by L3?)", file=sys.stderr)
        return 2
    report = run(a, read_key(a.key_file))
    print(f"verdict: {report['verdict']}  report: {report['path']}")
    return 0 if report["verdict"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Benchmark client for Garlic LLM's OpenAI-compatible API (P0-01, the baseline the backlog asks to record).

Runs scenarios (short prompt, long context, repetitive and unpredictable output, temperatures) against a console
with the API on (L3), timing each request from the client: time to the first token, tokens/s, and inter-token
latency between SSE text events (not necessarily token IDs). Exact token counts come from the deltas of GET /v1/stats (the API's own counters; PR-00); without the
endpoint, they are estimated from the stream's events and the report says so. Those deltas are exact only
while this client is the API's only one: a request from another client inside a run's window is counted into
it (the console serves one request at a time, so keep the console to yourself while benchmarking).

Every figure in the report is a measurement of the client side (Medido, cliente); engine-internal figures
(prefill, draft acceptance) are not visible here and stay to the console's log and /v1/stats.

Run: python pc/bench.py --base-url http://192.168.1.5:8080 --key K [--runs 5] [--scenarios short,long]
     [--out report.json] [--selftest]   (the selftest runs the harness against a local stub of the API)
"""

import argparse
import io
import json
import math
import os
import select
import statistics
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from unittest.mock import patch

# The backlog's minimum matrix (section 4.4): short and long prompts, predictable and unpredictable output, and
# two temperatures. max_tokens keeps every run in the tens of seconds on a console.
SCENARIOS = {
    "short": dict(prompt="Hello! How are you today?", max_tokens=64, temperature=0.7),
    "long_context": dict(prompt="Read this text and then answer. " + ("The quick brown fox jumps over the lazy dog. " * 120)
                         + "\n\nHow many times does the word fox appear? Answer with one word.", max_tokens=32,
                         temperature=0.0),
    "repetitive": dict(prompt="Count from one to sixty, one number per line.", max_tokens=192, temperature=0.0),
    "unpredictable": dict(prompt="Write four varied sentences about unrelated things.", max_tokens=160,
                          temperature=1.3),
    "code": dict(prompt="Write a Python function that reverses each word of a sentence. Only the function.",
                 max_tokens=160, temperature=0.2),
}


def http_json(base_url, path, key=None, timeout=30, max_bytes=None):
    req = urllib.request.Request(base_url.rstrip("/") + path)
    if key:
        req.add_header("Authorization", f"Bearer {key}")
    with urllib.request.urlopen(req, timeout=timeout) as r:
        data = r.read() if max_bytes is None else r.read(max_bytes + 1)
        if max_bytes is not None and len(data) > max_bytes:
            raise ValueError("response_too_large")
        return json.loads(data.decode("utf-8"))


def read_stats(base_url, key=None):
    try:
        return http_json(base_url, "/v1/stats", key)
    except Exception:
        return None


def health_probe(base_url, key=None, timeout=2):
    """Optional observation, never admission control or model readiness evidence."""
    snapshot = dict(observed_at=time.time(), status=None, api_job_state=None, error=None)
    try:
        body = http_json(base_url, "/health", key, timeout=timeout, max_bytes=4096)
        if not isinstance(body, dict) or body.get("status") != "ok":
            snapshot["error"] = "invalid_health_response"
        else:
            snapshot["status"] = "ok"
            if "api_job_state" in body:
                state = body["api_job_state"]
                if state in ("idle", "queued", "running"):
                    snapshot["api_job_state"] = state
                else:
                    snapshot["error"] = "invalid_api_job_state"
    except urllib.error.HTTPError as e:
        snapshot["error"] = f"http_{e.code}"
        e.close()
    except Exception as e:
        # avoid recording response bodies, keys or URLs from arbitrary exceptions.
        snapshot["error"] = type(e).__name__
    return snapshot


def read_health(base_url, key=None, timeout=2, startup_timeout=None):
    """Two bounded phases: interpreter startup (its own allowance) and the health exchange.

    Process creation on Windows costs hundreds of milliseconds (seconds under CPU contention); charging that
    to the exchange made healthy loopback probes expire during Python startup. The parent still kills and
    reaps the isolated observer on either deadline, so no background request outlives its budget.
    """
    snapshot = dict(observed_at=time.time(), status=None, api_job_state=None, error=None)
    if not math.isfinite(timeout) or timeout <= 0:
        raise ValueError("health timeout must be positive and finite")
    if startup_timeout is None:
        startup_timeout = max(15.0, timeout)
    if not math.isfinite(startup_timeout) or startup_timeout <= 0:
        raise ValueError("health startup timeout must be positive and finite")
    started = time.monotonic()
    startup_deadline = started + startup_timeout
    # stdin keeps the API key out of the command line. Process creation itself is an OS call, not interruptible.
    try:
        process = subprocess.Popen([sys.executable, "-E", os.path.abspath(__file__), "--health-probe"],
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                   text=True, encoding="utf-8",
                                   creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0)
    except OSError as e:
        snapshot["error"] = type(e).__name__
        return snapshot
    state = {}
    ready_event = threading.Event()

    def exchange():
        try:
            process.stdin.write(json.dumps(dict(base_url=base_url, key=key, timeout=timeout)))
            process.stdin.close()
            line = process.stdout.readline(128)
            if not line:
                state["error"] = "health_worker_failed" if process.poll() is not None else "health_startup_exceeded"
                return
            ack = json.loads(line)
            if not isinstance(ack, dict) or ack.get("ready") is not True:
                raise ValueError("invalid observer handshake")
            state["ready_at"] = time.monotonic()
            state["deadline"] = state["ready_at"] + timeout
            ready_event.set()
            state["body"] = process.stdout.read(8193)
            state["returncode"] = process.wait()
            state["finished_at"] = time.monotonic()
        except Exception as e:
            state["error"] = type(e).__name__
        finally:
            ready_event.set()

    reader = None
    reader_started = False
    try:
        reader = threading.Thread(target=exchange, name="health-observer", daemon=True)
        reader.start()
        reader_started = True
        ready_event.wait(max(0.0, startup_deadline-time.monotonic()))
        if "error" in state:
            snapshot["error"] = state["error"]
        elif "ready_at" not in state or state["ready_at"] > startup_deadline:
            snapshot["error"] = "health_startup_exceeded"
        else:
            snapshot["observer_startup_seconds"] = state["ready_at"]-started
            reader.join(max(0.0, state["deadline"]-time.monotonic()))
            snapshot["observer_exchange_seconds"] = state.get("finished_at",time.monotonic())-state["ready_at"]
            if reader.is_alive() or state.get("finished_at",0)>state["deadline"]:
                snapshot["error"] = "health_deadline_exceeded"
            elif "error" in state:
                snapshot["error"] = state["error"]
            elif state.get("returncode") != 0:
                snapshot["error"] = "health_worker_failed"
            else:
                try:
                    raw = state.get("body", "")
                    if len(raw)>8192: raise ValueError("oversized observer response")
                    body = json.loads(raw)
                    if not isinstance(body,dict): raise ValueError("invalid observer response")
                    snapshot_start = snapshot["observed_at"]
                    snapshot.update(body)
                    snapshot["observed_at"] = snapshot_start
                except (ValueError,TypeError):
                    snapshot["error"] = "invalid_health_worker_response"
    except Exception as e:
        snapshot["error"] = type(e).__name__
    finally:
        if process.poll() is None: process.kill()
        process.wait()   # after kill, reap before joining pipe readers or returning
        if reader_started: reader.join()
        for pipe in (process.stdin, process.stdout, getattr(process,"stderr",None)):
            if pipe is not None: pipe.close()
    return snapshot


def stats_counter(stats, name, missing_zero=False):
    if not isinstance(stats, dict) or not isinstance(stats.get("metrics"), dict):
        return None
    # Only a BEFORE snapshot may treat an omitted counter as zero; AFTER must prove the counter exists.
    if name not in stats["metrics"]:
        return 0 if missing_zero else None
    metric = stats["metrics"][name]
    try:
        count = int(metric["count"])
        return count if count >= 0 else None
    except (KeyError, TypeError, ValueError):
        return None


def stream_chat(base_url, body, key=None, timeout=600, metadata=None):
    """One streamed chat request; returns (events, ttft_seconds, finish, error). An event is (t, text)."""
    req = urllib.request.Request(base_url.rstrip("/") + "/v1/chat/completions",
                                 data=json.dumps(body).encode("utf-8"),
                                 headers={"Content-Type": "application/json",
                                          **({"Authorization": f"Bearer {key}"} if key else {})})
    events, t0, ttft, finish, error = [], time.perf_counter(), None, None, None
    done = False
    request_id = None
    if metadata is not None:
        metadata.clear()
    with urllib.request.urlopen(req, timeout=timeout) as r:
        for raw in r:
            if done:
                continue
            line = raw.decode("utf-8").strip()
            if not line.startswith("data: "):
                continue
            payload = line[6:]
            if payload == "[DONE]":
                done = True
                if metadata is None:
                    break
                # Garlic publishes final counters before closing this response.
                metadata["done_at"] = time.perf_counter()
                continue
            chunk = json.loads(payload)
            if "id" in chunk:
                identifier = chunk["id"]
                if not isinstance(identifier, str) or not identifier or len(identifier) > 128:
                    error = "invalid_request_id"
                    break
                if request_id is not None and request_id != identifier:
                    error = "inconsistent_request_id"
                    break
                request_id = identifier
                if metadata is not None:
                    metadata["request_id"] = identifier
            delta = chunk.get("choices", [{}])[0].get("delta", {})
            if delta.get("content"):
                t = time.perf_counter()
                if ttft is None:
                    ttft = t - t0
                events.append((t, delta["content"]))
            fr = chunk.get("choices", [{}])[0].get("finish_reason")
            if fr:
                finish = fr
            if chunk.get("error"):
                error = chunk["error"].get("message", "unknown error")
    if error is None and (not done or finish is None):
        error = "truncated_stream: missing finish_reason or [DONE]"
    return events, ttft, finish, error


def run_once(base_url, name, sc, key=None, request_timeout=90):
    """One timed request; the figures are the client's measurements of that request."""
    body = {"messages": [{"role": "user", "content": sc["prompt"]}], "max_tokens": sc["max_tokens"],
            "temperature": sc["temperature"], "stream": True, "seed": sc.get("seed", 1)}
    before = read_stats(base_url, key)
    t0 = time.perf_counter()
    metadata = {}
    events, ttft, finish, error = stream_chat(base_url, body, key, timeout=request_timeout, metadata=metadata)
    closed_at = time.perf_counter()
    wall = metadata.get("done_at", closed_at) - t0
    after = read_stats(base_url, key)
    after_tokens = stats_counter(after, "api_completion_tokens")
    before_tokens = stats_counter(before, "api_completion_tokens", missing_zero=True)
    exact = after_tokens is not None and before_tokens is not None and after_tokens >= before_tokens
    tokens = after_tokens - before_tokens if exact else len(events)
    # SSE text events need not correspond to token IDs (UTF-8 pieces may be joined).
    gaps = [events[i][0] - events[i - 1][0] for i in range(1, len(events))]
    return dict(scenario=name, wall=round(wall, 3), ttft=round(ttft, 3) if ttft is not None else None,
                post_done_seconds=round(closed_at - metadata["done_at"], 6) if "done_at" in metadata else None,
                tokens=tokens, tokens_per_second=round(tokens / wall, 2) if wall > 0 and tokens else None,
                inter_event_p50=round(statistics.median(gaps) * 1000, 1) if len(gaps) > 2 else None,
                inter_event_p95=round(percentile([g * 1000 for g in gaps], 95), 1) if len(gaps) > 2 else None,
                event_offsets_seconds=[round(t - events[0][0], 6) for t, _ in events],
                text="".join(text for _, text in events), seed=body["seed"],
                request_id=metadata.get("request_id"),
                counter_deltas=counter_deltas(before, after),
                stats_after=after, stats_window="session totals and last 512 samples; may include prior runs",
                finish_reason=finish, error=error, exact_tokens=exact)


def counter_deltas(before, after):
    """Only counters: a sample's count is observations, not its measured value."""
    out = {}
    for name, metric in (after or {}).get("metrics", {}).items():
        if "mean" in metric:
            continue
        previous = (before or {}).get("metrics", {}).get(name, {}).get("count", 0)
        value = metric.get("count", 0) - previous
        if before is not None and value >= 0:
            out[name] = value
    return out


def percentile(values, p):
    """Nearest-rank percentile, the same rule telemetry.c uses, of a list of numbers."""
    if not values:
        return None
    v = sorted(values)
    i = math.ceil(len(v) * p / 100.0) - 1
    return v[max(0, min(i, len(v) - 1))]


def summarize(runs):
    ok = [r for r in runs if not r["error"]]
    cols = ("wall", "ttft", "tokens_per_second", "inter_event_p50", "inter_event_p95")
    out = {"runs": len(runs), "errors": len(runs) - len(ok)}
    for c in cols:
        vals = [r[c] for r in ok if r[c] is not None]
        if vals:
            out[c] = dict(median=round(statistics.median(vals), 3), p95=round(percentile(vals, 95), 3),
                          min=round(min(vals), 3), max=round(max(vals), 3))
    return out


def save_report(report, out):
    if out:
        temporary = str(out) + ".tmp"
        with open(temporary, "w", encoding="utf-8") as f:
            json.dump(report, f, indent=1)
        os.replace(temporary, out)


def bench(base_url, runs, names, key=None, out=None, label=None, request_timeout=90, max_errors=3):
    if runs < 1 or not math.isfinite(request_timeout) or request_timeout <= 0 or max_errors < 1:
        raise ValueError("runs, request_timeout and max_errors must be positive")
    report = dict(meta=dict(base_url=base_url, started=time.strftime("%Y-%m-%d %H:%M:%S"), model=None,
                            stats_endpoint=None, evidence="Medido (cliente)", label=label,
                            latency_granularity="SSE text event at client; server token-ID gaps in stats_after",
                            report_version=3, requested_runs=runs, request_timeout=request_timeout,
                            health_timeout_seconds=min(2, request_timeout),
                            health_timeout_scope="exchange_budget_after_observer_ready",
                            health_startup_allowance_seconds=max(15.0, min(2, request_timeout)),
                            health_response_max_bytes=4096,
                            max_consecutive_errors=max_errors, complete=False), scenarios={})
    save_report(report, out)   # invalidate an older completed report even if the first network call is interrupted
    stats = read_stats(base_url, key)
    report["meta"]["stats_endpoint"] = bool(stats)
    try:
        report["meta"]["model"] = (http_json(base_url, "/v1/models", key).get("data") or [{}])[0].get("id")
    except Exception as e:
        print(f"warning: /v1/models failed ({e}); the report says so", flush=True)
    save_report(report, out)
    names = names or list(SCENARIOS)
    consecutive_errors = 0
    for name in names:
        sc = SCENARIOS[name]
        print(f"[{name}] {runs} runs of up to {sc['max_tokens']} tokens...", flush=True)
        runs_r = []
        report["scenarios"][name] = dict(configuration=sc, runs=runs_r, summary=summarize(runs_r))
        for _ in range(runs):
            health_before = read_health(base_url, key, timeout=report["meta"]["health_timeout_seconds"],
                                        startup_timeout=report["meta"]["health_startup_allowance_seconds"])
            try:
                runs_r.append(run_once(base_url, name, sc, key, request_timeout))
            except Exception as e:   # (a refused or broken request is a row, not the end of the benchmark:
                                     #  the runs before it stay in the report)
                runs_r.append(dict(scenario=name, error=f"{type(e).__name__}: {e}"))
            runs_r[-1]["health_before"] = health_before
            runs_r[-1]["health_after"] = read_health(base_url, key, timeout=report["meta"]["health_timeout_seconds"],
                                                     startup_timeout=report["meta"]["health_startup_allowance_seconds"])
            consecutive_errors = consecutive_errors + 1 if runs_r[-1]["error"] else 0
            report["scenarios"][name]["summary"] = summarize(runs_r)
            if consecutive_errors >= max_errors:
                report["meta"]["aborted"] = f"{consecutive_errors} consecutive request errors"
            save_report(report, out)
            if report["meta"].get("aborted"):
                break
        s = report["scenarios"][name]["summary"]
        tps = s.get("tokens_per_second", {}).get("median")
        print(f"[{name}] median {tps if tps is not None else '?'} tokens/s"
              f", ttft {s.get('ttft', {}).get('median', '?')} s, errors {s['errors']}", flush=True)
        if report["meta"].get("aborted"):
            print("benchmark stopped:", report["meta"]["aborted"], flush=True)
            break
    report["meta"]["complete"] = not report["meta"].get("aborted")
    save_report(report, out)
    if out:
        print("report:", out)
    return report


# ---- the selftest's stub of the API (the harness is checked against it, without a console) -------------------------

class Stub(BaseHTTPRequestHandler):
    """A minimal stand-in: streamed replies one token (word) at a time, a /v1/stats that counts, non-stream too."""

    def log_message(self, *a):   # (quiet)
        pass

    def do_GET(self):
        if self.path == "/health":
            body = b'{"status":"ok","api_job_state":"idle"}'
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif self.path == "/v1/stats":
            body = json.dumps(dict(ts=0.0, metrics={
                "api_completion_tokens": {"count": Stub.tokens_served},
                "api_prompt_tokens": {"count": Stub.prompts_served}})).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif self.path == "/v1/models":
            body = b'{"data":[{"id":"Stub-9B"}]}'
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        else:
            self.send_error(404)

    def do_POST(self):
        if self.path != "/v1/chat/completions":
            self.send_error(404)
            return
        n = int(self.headers.get("Content-Length", 0))
        body = json.loads(self.rfile.read(n))
        words = ("".join(chr((i % 26) + 97) + " " for i in range(body.get("max_tokens", 16)))).split()
        Stub.prompts_served += 1
        self.send_response(200)
        if body.get("stream"):
            self.send_header("Content-Type", "text/event-stream")
            self.end_headers()
            self.wfile.write(b'data: {"id":"c","object":"chat.completion.chunk","created":1,"model":"Stub-9B",'
                             b'"choices":[{"index":0,"delta":{"role":"assistant"},"finish_reason":null}]}\n\n')
            for w in words:
                self.wfile.write(b"data: " + json.dumps(dict(id="c", object="chat.completion.chunk", created=1,
                                                             model="Stub-9B",
                                                             choices=[dict(index=0, delta=dict(content=w + " "),
                                                                            finish_reason=None)])
                                                    ).encode() + b"\n\n")
                self.wfile.flush()
                time.sleep(0.002)
            self.wfile.write(b'data: {"id":"c","object":"chat.completion.chunk","created":1,"model":"Stub-9B",'
                             b'"choices":[{"index":0,"delta":{},"finish_reason":"stop"}]}\n\ndata: [DONE]\n\n')
            self.wfile.flush()
            time.sleep(0.02)  # exercise counters published after [DONE], before close
            Stub.tokens_served += len(words)
        else:
            Stub.tokens_served += len(words)
            text = " ".join(words)
            payload = dict(id="c", object="chat.completion", created=1, model="Stub-9B",
                           choices=[dict(index=0, message=dict(role="assistant", content=text), finish_reason="stop")],
                           usage=dict(prompt_tokens=5, completion_tokens=len(words), total_tokens=5 + len(words)))
            payload = json.dumps(payload).encode()
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)


Stub.tokens_served = 0
Stub.prompts_served = 0


def health_selftest():
    class HealthVariants(Stub):
        def do_GET(self):
            if self.path != "/health":
                return super().do_GET()
            self.server.health_calls += 1
            self.server.keys.append(self.headers.get("Authorization"))
            code, body = self.server.health_response
            if body is None:
                state = "queued" if self.server.health_calls % 2 else "running"
                body = json.dumps(dict(status="ok", api_job_state=state)).encode()
            self.send_response(code)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_POST(self):
            self.server.posts += 1
            return super().do_POST()

    server = ThreadingHTTPServer(("127.0.0.1", 0), HealthVariants)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{server.server_address[1]}"
    ok = True
    cases = [(200, None, "ok", None),
             (200, b'{"status":"ok"}', "ok", None),
             (404, b'{}', None, "http_404"),
             (503, b'{}', None, "http_503"),
             (200, b'broken', None, "JSONDecodeError"),
             (200, b'[]', None, "invalid_health_response"),
             (200, b'{"status":"bad"}', None, "invalid_health_response"),
             (200, b'{"status":"ok","api_job_state":"future"}', "ok", "invalid_api_job_state")]
    try:
        with tempfile.TemporaryDirectory(prefix="garlic_health_") as directory:
            path = os.path.join(directory, "report.json")
            for code, body, status, error in cases:
                server.health_response = (code, body)
                server.health_calls, server.posts, server.keys = 0, 0, []
                report = bench(url, 1, ["short"], key="health-test", out=path, request_timeout=2)
                with open(path, encoding="utf-8") as f:
                    ok &= json.load(f) == report
                row = report["scenarios"]["short"]["runs"][0]
                ok &= report["meta"]["complete"] and row["error"] is None
                ok &= server.posts == 1 and server.health_calls == 2
                ok &= server.keys == ["Bearer health-test"] * 2
                for phase, state in (("health_before", "queued"), ("health_after", "running")):
                    snap = row[phase]
                    if (snap["status"] != status or snap["error"] != error
                            or snap["api_job_state"] != (state if body is None else None)):
                        print("health case FAIL", code, body, phase, snap)
                    ok &= snap["status"] == status and snap["error"] == error
                    ok &= snap["api_job_state"] == (state if body is None else None)
                ok &= row["health_before"]["observed_at"] <= row["health_after"]["observed_at"]
    finally:
        server.shutdown()
        server.server_close()
    # bound health I/O independently of the stream timeout and do not leak exception text.
    with patch("urllib.request.urlopen", side_effect=TimeoutError("private-key")) as opened:
        snap = health_probe("http://selftest.invalid", "private-key", timeout=0.03)
        ok &= snap["error"] == "TimeoutError" and snap["status"] is None
        ok &= opened.call_args.kwargs["timeout"] == 0.03 and "private-key" not in json.dumps(snap)
    class DrippingHealth(Stub):
        def do_GET(self):
            if self.path != "/health":
                return super().do_GET()
            self.server.started.set()
            try:
                if self.server.mode == "headers":
                    self.wfile.write(b"HTTP/1.0 200 OK\r\nX-Slow: ")
                else:
                    self.send_response(200)
                    self.send_header("Content-Length", "1000")
                    self.end_headers()
                for _ in range(400):
                    self.wfile.write(b" ")
                    self.wfile.flush()
                    readable, _, _ = select.select([self.connection], [], [], 0.03)
                    if readable and not self.connection.recv(1):
                        break  # observe EOF directly; a successful send may just fill TCP buffers
            except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
                pass
            finally:
                self.server.closed.set()

    dripping = ThreadingHTTPServer(("127.0.0.1", 0), DrippingHealth)
    threading.Thread(target=dripping.serve_forever, daemon=True).start()
    try:
        for mode in ("headers", "body"):
            dripping.mode = mode
            dripping.started, dripping.closed = threading.Event(), threading.Event()
            start = time.monotonic()
            snapshot = read_health(f"http://127.0.0.1:{dripping.server_address[1]}", timeout=1.5)
            elapsed = time.monotonic() - start
            closed = dripping.closed.wait(10)
            drip_ok = (snapshot["error"] == "health_deadline_exceeded" and snapshot["status"] is None
                       and dripping.started.is_set() and 1.3 <= snapshot.get("observer_exchange_seconds",0) < 5 and closed)
            print("health drip", mode, "PASS" if drip_ok else "FAIL", snapshot["error"],
                  round(elapsed, 3), "socket closed:", closed)
            ok &= drip_ok
    finally:
        dripping.shutdown()
        dripping.server_close()
    with patch("subprocess.Popen", side_effect=OSError("private-key")):
        snap = read_health("http://selftest.invalid", "private-key")
        ok &= snap["error"] == "OSError" and "private-key" not in json.dumps(snap)

    class FakeProcess:
        def __init__(self, output, running):
            self.stdin = io.StringIO()
            self.stdout = io.StringIO(output)
            self.stderr = io.StringIO()
            self.running = running

        def poll(self):
            return None if self.running else 1

        def kill(self):
            self.running = False

        def wait(self, timeout=None):
            return 0

    with patch("subprocess.Popen", return_value=FakeProcess("", False)):
        snap = read_health("http://selftest.invalid", "private-key")
        ok &= snap["error"] == "health_worker_failed"
    with patch("subprocess.Popen", return_value=FakeProcess("", True)):
        snap = read_health("http://selftest.invalid", "private-key")
        ok &= snap["error"] == "health_startup_exceeded"
    with patch("urllib.request.urlopen", return_value=io.BytesIO(b" " * 4097)):
        ok &= health_probe("http://selftest.invalid")["error"] == "ValueError"
    return ok


def selftest():
    zero_counter_ok = (stats_counter({"metrics": {}}, "api_completion_tokens", missing_zero=True) == 0
                       and stats_counter({"metrics": {}}, "api_completion_tokens") is None
                       and stats_counter({"metrics": {"api_completion_tokens": None}},
                                         "api_completion_tokens", missing_zero=True) is None
                       and stats_counter(None, "api_completion_tokens") is None
                       and stats_counter({"metrics": []}, "api_completion_tokens") is None)
    server = ThreadingHTTPServer(("127.0.0.1", 0), Stub)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{server.server_address[1]}"
    report = bench(url, runs=2, names=["short", "repetitive"], out=None)
    server.shutdown()
    server.server_close()
    ok = zero_counter_ok
    for after_metrics, expected_tokens, expected_exact in (({"api_completion_tokens": {"count": 3}}, 3, True),
                                                          ({}, 2, False)):
        with patch.object(sys.modules[__name__], "read_stats", side_effect=[{"metrics": {}}, {"metrics": after_metrics}]), \
             patch.object(sys.modules[__name__], "stream_chat", return_value=([(1.0, "a"), (2.0, "b")], 0.1, "stop", None)):
            first = run_once("http://selftest.invalid", "short", SCENARIOS["short"])
            ok &= first["tokens"] == expected_tokens and first["exact_tokens"] is expected_exact
    for name in ("short", "repetitive"):
        s = report["scenarios"][name]["summary"]
        ok &= s["runs"] == 2 and s["errors"] == 0
    # exact figures: each run of "short" (64 tokens) and "repetitive" (192) served that many stub tokens
    shorts = [r["tokens"] for r in report["scenarios"]["short"]["runs"]]
    reps = [r["tokens"] for r in report["scenarios"]["repetitive"]["runs"]]
    ok &= shorts == [64, 64] and reps == [192, 192]
    ok &= report["meta"]["stats_endpoint"] is True
    ok &= report["meta"]["report_version"] == 3
    ok &= all(r[phase]["api_job_state"] == "idle" and r[phase]["error"] is None
              and r[phase]["observed_at"] > 0
              for rs in report["scenarios"].values() for r in rs["runs"]
              for phase in ("health_before", "health_after"))
    ok &= all(r["request_id"] == "c" for rs in report["scenarios"].values() for r in rs["runs"])
    ok &= all(r["inter_event_p50"] is not None for rs in report["scenarios"].values() for r in rs["runs"])
    ok &= all(len(r["event_offsets_seconds"]) == r["tokens"] and r["event_offsets_seconds"][0] == 0
              and r["counter_deltas"]["api_completion_tokens"] == r["tokens"] and r["seed"] == 1
              and r["post_done_seconds"] > 0
              for rs in report["scenarios"].values() for r in rs["runs"])
    ok &= counter_deltas({"metrics": {"a": {"count": 4}}},
                         {"metrics": {"a": {"count": 7}, "s": {"count": 8, "mean": 1}}}) == {"a": 3}
    # A modal PS4 screen can keep the model queue waiting. Preserve partial results and stop on repeated errors.
    class Unavailable(Stub):
        def do_POST(self):
            self.send_error(503, "selftest: model unavailable")
    unavailable = ThreadingHTTPServer(("127.0.0.1", 0), Unavailable)
    threading.Thread(target=unavailable.serve_forever, daemon=True).start()
    try:
        with tempfile.TemporaryDirectory(prefix="garlic_bench_") as directory:
            path = os.path.join(directory, "partial.json")
            partial = bench(f"http://127.0.0.1:{unavailable.server_address[1]}", 5,
                            ["short", "code"], out=path, request_timeout=2, max_errors=2)
            with open(path, encoding="utf-8") as f:
                saved = json.load(f)
            ok &= saved == partial and not partial["meta"]["complete"]
            ok &= partial["scenarios"]["short"]["summary"] == {"runs": 2, "errors": 2}
            ok &= all(r[phase]["api_job_state"] == "idle"
                      for r in partial["scenarios"]["short"]["runs"]
                      for phase in ("health_before", "health_after"))
            ok &= "code" not in partial["scenarios"] and not os.path.exists(path + ".tmp")
    finally:
        unavailable.shutdown()
        unavailable.server_close()
    with patch("urllib.request.urlopen", return_value=io.BytesIO(
            b'data: {"choices":[{"delta":{"content":"partial"},"finish_reason":null}]}\n\n')):
        events, _, finish, error = stream_chat("http://selftest.invalid", {})
        ok &= len(events) == 1 and finish is None and error.startswith("truncated_stream")
    metadata = {"request_id": "stale"}
    with patch("urllib.request.urlopen", return_value=io.BytesIO(
            b'data: {"id":"a","choices":[{"delta":{"content":"first"}}]}\n\n'
            b'data: {"id":"b","choices":[{"delta":{},"finish_reason":"stop"}]}\n\n'
            b'data: [DONE]\n\n')):
        _, _, _, error = stream_chat("http://selftest.invalid", {}, metadata=metadata)
        ok &= error == "inconsistent_request_id" and metadata == {"request_id": "a"}
    with patch("urllib.request.urlopen", return_value=io.BytesIO(
            b'data: {"choices":[{"delta":{},"finish_reason":"stop"}]}\n\ndata: [DONE]\n\n')):
        _, _, _, error = stream_chat("http://selftest.invalid", {}, metadata=metadata)
        ok &= error is None and set(metadata) == {"done_at"}
    with tempfile.TemporaryDirectory(prefix="garlic_bench_interrupt_") as directory:
        path = os.path.join(directory, "report.json")
        save_report({"meta": {"complete": True}}, path)
        try:
            with patch("urllib.request.urlopen", side_effect=KeyboardInterrupt):
                bench("http://selftest.invalid", 1, ["short"], out=path)
        except KeyboardInterrupt:
            pass
        with open(path, encoding="utf-8") as f:
            ok &= json.load(f)["meta"]["complete"] is False
    class Stalled(Stub):
        def do_POST(self):
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.end_headers()
            self.wfile.flush()
            time.sleep(0.2)   # actual socket timeout, bounded and independent of the console
    stalled = ThreadingHTTPServer(("127.0.0.1", 0), Stalled)
    threading.Thread(target=stalled.serve_forever, daemon=True).start()
    try:
        try:
            stream_chat(f"http://127.0.0.1:{stalled.server_address[1]}", {}, timeout=0.03)
            ok = False
        except TimeoutError:
            pass
    finally:
        stalled.shutdown()
        stalled.server_close()
    for timeout in (float("nan"), float("inf"), 0):
        try:
            bench("http://selftest.invalid", 1, ["short"], request_timeout=timeout)
            ok = False
        except ValueError:
            pass
    ok &= health_selftest()
    print("SELFTEST", "PASS" if ok else "FAIL")
    return 0 if ok else 1


def main():
    if sys.argv[1:] == ["--health-probe"]:
        print(json.dumps({"ready": True}), flush=True)   # interpreter up: the exchange budget starts now
        print(json.dumps(health_probe(**json.load(sys.stdin))))
        return
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--base-url", help="the API's base URL, e.g. http://192.168.1.5:8080")
    ap.add_argument("--runs", type=int, default=5, help="requests per scenario (default 5; the backlog asks >=30 for A/B)")
    ap.add_argument("--scenarios", help="comma-separated subset of: " + ",".join(SCENARIOS))
    ap.add_argument("--key", help="server API key (/data/garlic_api_key.txt; required by Garlic 1.36+)")
    ap.add_argument("--out", help="write the JSON report here")
    ap.add_argument("--label", help="record the manually selected console configuration (does not change it)")
    ap.add_argument("--request-timeout", type=float, default=90, help="stream socket timeout in seconds (default 90)")
    ap.add_argument("--max-errors", type=int, default=3, help="stop after this many consecutive errors (default 3)")
    ap.add_argument("--selftest", action="store_true", help="run the harness against a local stub of the API")
    args = ap.parse_args()
    if args.selftest:
        sys.exit(selftest())
    if not args.base_url:
        ap.error("--base-url is required (or --selftest)")
    if args.runs < 1 or not math.isfinite(args.request_timeout) or args.request_timeout <= 0 or args.max_errors < 1:
        ap.error("--runs, --request-timeout and --max-errors must be positive")
    names = [n.strip() for n in args.scenarios.split(",")] if args.scenarios else None
    for n in names or []:
        if n not in SCENARIOS:
            ap.error(f"unknown scenario {n}; pick from {', '.join(SCENARIOS)}")
    report = bench(args.base_url, args.runs, names, args.key, args.out, args.label,
                   args.request_timeout, args.max_errors)
    if not report["meta"]["complete"]:
        sys.exit(1)


if __name__ == "__main__":
    main()

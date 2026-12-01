"""Loopback stub of the Garlic LLM API for console_regression.py --selftest.

Mirrors the console's observable contract that the regression battery depends on: every route needs the key
(401 invalid_api_key), one chat at a time (a concurrent one gets 503 code "busy"), a streamed chat stops and
frees the slot when the client disconnects, and /health reports api_job_state. `state` switches induce the
regressions the selftest must catch: token_delay (speed), ignore_disconnect, never_busy.
"""

import json
import secrets
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

CHUNK = 8   # tokens per sleep: larger sleeps keep the stub's speed steady on Windows timers


class StubServer:
    def __init__(self, version="1.76"):
        self.key = "stub-" + secrets.token_hex(8)
        self.state = dict(version=version, token_delay=0.0025, prefill_per_char=0.00007, busy=False,
                          ignore_disconnect=False, never_busy=False, tokens=0, active_lora=None)
        self.lock = threading.Lock()
        stub = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def send_json(self, status, body):
                raw = json.dumps(body).encode()
                self.send_response(status)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)

            def error(self, status, message, code):
                self.send_json(status, {"error": {"message": message, "type": "invalid_request_error"
                                                  if status < 500 else "server_error", "code": code}})

            def authed(self):
                if self.headers.get("Authorization") != f"Bearer {stub.key}":
                    self.error(401, "Missing or wrong API key.", "invalid_api_key")
                    return False
                return True

            def body(self):
                n = int(self.headers.get("Content-Length") or 0)
                try:
                    return json.loads(self.rfile.read(n) or b"{}")
                except ValueError:
                    return {}

            def do_GET(self):
                if not self.authed():
                    return
                s = stub.state
                if self.path in ("/", "/openapi.json"):
                    self.send_json(200, {"openapi": "3.1.0", "info": {"title": "stub", "version": s["version"]}})
                elif self.path == "/health":
                    self.send_json(200, {"status": "ok", "api_job_state": "running" if s["busy"] else "idle"})
                elif self.path == "/v1/stats":
                    self.send_json(200, {"metrics": {"api_completion_tokens": {"count": s["tokens"]}}})
                elif self.path == "/v1/lora":
                    self.send_json(200, {"active": s["active_lora"], "entries": [
                        {"name": "stub-adapter", "state": "active" if s["active_lora"] else "ready"}]})
                else:
                    self.error(404, "Not found.", None)

            def do_POST(self):
                if not self.authed():
                    return
                s, req = stub.state, self.body()
                if self.path == "/v1/chat/completions":
                    return self.chat(req)
                if self.path == "/v1/lora/activate":
                    if req.get("name") != "stub-adapter":
                        return self.send_json(400, {"ok": False, "active": s["active_lora"],
                                                    "error": "no such adapter"})
                    s["active_lora"] = "stub-adapter"
                    return self.send_json(200, {"ok": True, "active": "stub-adapter"})
                if self.path == "/v1/lora/deactivate":
                    s["active_lora"] = None
                    return self.send_json(200, {"ok": True, "active": None})
                if self.path == "/v1/rag":
                    if not req.get("query"):
                        return self.error(400, "RAG query must not be empty.", "invalid_body")
                    return self.send_json(200, {"ok": True, "action": "query", "count": 1, "hits": [
                        {"id": "h1", "topic": "t", "title": "T", "score_x1000": 900, "text": "stub"}]})
                if self.path == "/v1/experts/reload":
                    return self.send_json(200, {"ok": True})
                self.error(404, "Not found.", None)

            def chat(self, req):
                s = stub.state
                with stub.lock:
                    if s["busy"] and not s["never_busy"]:
                        return self.error(503, "The model is busy with another request.", "busy")
                    s["busy"] = True
                try:
                    n = int(req.get("max_tokens") or 16)
                    prompt = "".join(m.get("content", "") for m in req.get("messages", []))
                    time.sleep(len(prompt) * s["prefill_per_char"])
                    if not req.get("stream"):
                        time.sleep(n * s["token_delay"])
                        s["tokens"] += n
                        return self.send_json(200, {"id": "chatcmpl-stub", "choices": [
                            {"index": 0, "message": {"role": "assistant", "content": "w " * n},
                             "finish_reason": "length"}]})
                    self.send_response(200)
                    self.send_header("Content-Type", "text/event-stream")
                    self.end_headers()
                    try:
                        for i in range(n):
                            if i % CHUNK == 0:
                                time.sleep(CHUNK * s["token_delay"])
                            self.event({"id": "chatcmpl-stub", "choices": [{"index": 0, "delta": {"content": "w "},
                                                                            "finish_reason": None}]})
                            s["tokens"] += 1
                        self.event({"id": "chatcmpl-stub", "choices": [{"index": 0, "delta": {},
                                                                        "finish_reason": "length"}]})
                        self.wfile.write(b"data: [DONE]\n\n")
                        self.wfile.flush()
                    except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
                        if s["ignore_disconnect"]:
                            time.sleep(3.0)   # keeps generating to nobody, like a console that misses the cancel
                finally:
                    if not s["never_busy"]:
                        s["busy"] = False

            def event(self, obj):
                self.wfile.write(b"data: " + json.dumps(obj).encode() + b"\n\n")
                self.wfile.flush()

        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.server.daemon_threads = True
        self.url = f"http://127.0.0.1:{self.server.server_address[1]}"

    def __enter__(self):
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        return self

    def __exit__(self, *_):
        self.server.shutdown()
        self.server.server_close()

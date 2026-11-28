"""GarlicLLM Sidecar Modding Python SDK (P2-05, stdlib-only).

Host-side HTTP client matching the firewall-gated Sidecar v1 IPC contract.
Uses loopback/LAN host validation by default, hides bearer tokens from repr and
exceptions, and restricts automatic retries to idempotent discovery requests.
"""

from __future__ import annotations

from collections import deque
from collections.abc import Callable
import ipaddress
import json
import time
import urllib.error
import urllib.parse
import urllib.request
from typing import Any

API_VERSION = 1
_IDEMPOTENT_OPS = frozenset({"ping", "capabilities"})
_RETRYABLE_HTTP = frozenset({502, 503, 504})


class SidecarError(Exception):
    """Base error raised for Sidecar SDK failures."""

    def __init__(
        self,
        message: str,
        status_code: int | None = None,
        code: str = "sidecar_error",
    ) -> None:
        self.status_code = status_code
        self.code = code
        self.message = message
        super().__init__(message)


class SidecarAuthError(SidecarError):
    """Authentication rejected by the Sidecar endpoint."""


class SidecarDeniedError(SidecarError):
    """Semantic firewall or operation mask denied the request."""


class SidecarQuotaError(SidecarError):
    """Per-request token or payload quota exceeded."""


class SidecarRateError(SidecarError):
    """Per-minute client request rate exceeded."""


class SidecarVersionError(SidecarError):
    """Protocol version mismatch with Sidecar runtime."""


def _is_allowed_host(host: str | None, allow_remote: bool) -> bool:
    if not host:
        return False
    if allow_remote:
        return True
    cleaned = host.strip("[]").lower()
    if cleaned in ("localhost", "ip6-localhost"):
        return True
    try:
        addr = ipaddress.ip_address(cleaned)
    except ValueError:
        return False
    return addr.is_loopback or addr.is_private or addr.is_link_local


def _sanitize(text: str, *secrets: str | None) -> str:
    if not text:
        return text
    out = text
    for secret in secrets:
        if secret:
            out = out.replace(secret, "<redacted>")
    return out


def _map_http_error(
    status: int, raw_body: str, *secrets: str | None
) -> SidecarError:
    msg = f"HTTP {status}"
    code = f"http_{status}"
    if raw_body:
        try:
            parsed = json.loads(raw_body)
            if isinstance(parsed, dict):
                err = parsed.get("error")
                if isinstance(err, dict):
                    msg = str(err.get("message") or msg)
                    code = str(err.get("code") or code)
                elif isinstance(parsed.get("message"), str):
                    msg = parsed["message"]
                    code = str(parsed.get("code") or code)
        except ValueError:
            msg = raw_body.strip() or msg
    msg = _sanitize(msg, *secrets)
    if status == 401:
        return SidecarAuthError(msg, status_code=status, code=code)
    if status == 403:
        return SidecarDeniedError(msg, status_code=status, code=code)
    if status in (402, 413):
        return SidecarQuotaError(msg, status_code=status, code=code)
    if status == 429:
        return SidecarRateError(msg, status_code=status, code=code)
    if status == 426:
        return SidecarVersionError(msg, status_code=status, code=code)
    return SidecarError(msg, status_code=status, code=code)


class SidecarClient:
    """Minimal, fail-closed client for GarlicLLM's /v1/sidecar endpoint."""

    def __init__(
        self,
        base_url: str,
        app_id: str,
        token: str,
        timeout: float = 10.0,
        max_retries: int = 2,
        retry_backoff_s: float = 0.05,
        allow_remote: bool = False,
        api_key: str | None = None,
    ) -> None:
        parsed = urllib.parse.urlparse(base_url)
        if parsed.scheme not in ("http", "https") or not parsed.netloc:
            raise ValueError("base_url must use http:// or https:// with host")
        if not _is_allowed_host(parsed.hostname, allow_remote):
            raise ValueError(
                f"refusing non-LAN/non-loopback sidecar host: {parsed.hostname}"
            )
        if not app_id or any(ch.isspace() for ch in app_id):
            raise ValueError("app_id must be non-empty without whitespace")
        if not token or len(token) < 16 or any(ch.isspace() for ch in token):
            raise ValueError(
                "token must be at least 16 non-whitespace characters"
            )
        if api_key is not None and (not api_key or any(ch.isspace() for ch in api_key)):
            raise ValueError("api_key must be non-empty without whitespace")
        if timeout <= 0:
            raise ValueError("timeout must be positive")
        if max_retries < 0 or retry_backoff_s < 0:
            raise ValueError("retry settings must be non-negative")

        self.base_url = base_url.rstrip("/")
        self.app_id = app_id
        self._token = token
        self._api_key = api_key
        self.timeout = float(timeout)
        self.max_retries = int(max_retries)
        self.retry_backoff_s = float(retry_backoff_s)
        self.allow_remote = bool(allow_remote)

    def __repr__(self) -> str:
        return (
            f"SidecarClient(base_url={self.base_url!r}, "
            f"app_id={self.app_id!r}, token='<redacted>')"
        )

    __str__ = __repr__

    def _post(
        self,
        path: str,
        body: bytes,
        headers: dict[str, str],
        *,
        idempotent: bool,
    ) -> dict[str, Any]:
        url = f"{self.base_url}{path}"
        attempts = (self.max_retries + 1) if idempotent else 1
        secrets = (self._token, self._api_key)

        for attempt in range(attempts):
            req = urllib.request.Request(url, data=body, headers=headers, method="POST")
            try:
                with urllib.request.urlopen(req, timeout=self.timeout) as resp:
                    raw = resp.read().decode("utf-8", errors="replace")
                data = json.loads(raw)
                if not isinstance(data, dict):
                    raise SidecarError("sidecar response must be a JSON object")
                return data
            except urllib.error.HTTPError as exc:
                raw_err = exc.read().decode("utf-8", errors="replace")
                if (
                    idempotent
                    and exc.code in _RETRYABLE_HTTP
                    and attempt + 1 < attempts
                ):
                    time.sleep(self.retry_backoff_s * (attempt + 1))
                    continue
                raise _map_http_error(exc.code, raw_err, *secrets) from None
            except (urllib.error.URLError, TimeoutError, OSError) as exc:
                if idempotent and attempt + 1 < attempts:
                    time.sleep(self.retry_backoff_s * (attempt + 1))
                    continue
                reason = _sanitize(str(exc), *secrets)
                raise SidecarError(f"transport error: {reason}", code="transport_error") from None
            except ValueError as exc:
                msg = _sanitize(str(exc), *secrets)
                raise SidecarError(f"invalid JSON reply: {msg}", code="invalid_json") from None

        raise SidecarError("unreachable retry exhaustion")

    def _request(
        self, op: str, max_tokens: int = 0, payload: str = ""
    ) -> dict[str, Any]:
        body = json.dumps(
            {
                "api_version": API_VERSION,
                "app_id": self.app_id,
                "token": self._token,
                "op": op,
                "max_tokens": int(max_tokens),
                "payload": payload,
            }
        ).encode("utf-8")
        headers = {
            "Content-Type": "application/json",
            "Authorization": f"Bearer {self._api_key or self._token}",
            "X-Garlic-Sidecar-App": self.app_id,
            "X-Garlic-Sidecar-Version": str(API_VERSION),
        }
        return self._post("/v1/sidecar", body, headers, idempotent=op in _IDEMPOTENT_OPS)

    def reload(self) -> dict[str, Any]:
        headers = {"Authorization": f"Bearer {self._api_key or self._token}"}
        return self._post("/v1/sidecar/reload", b"", headers, idempotent=False)

    def ping(self) -> dict[str, Any]:
        return self._request("ping")

    def capabilities(self) -> dict[str, Any]:
        return self._request("capabilities")

    def completion(self, prompt: str, max_tokens: int = 128) -> dict[str, Any]:
        if max_tokens <= 0:
            raise ValueError("max_tokens must be positive for completion")
        return self._request("completion", max_tokens=max_tokens, payload=prompt)

    def memory_query(self, query: str, max_tokens: int = 0) -> dict[str, Any]:
        if max_tokens < 0:
            raise ValueError("max_tokens must be non-negative")
        return self._request("memory-query", max_tokens=max_tokens, payload=query)

    def event_emit(self, event_payload: str) -> dict[str, Any]:
        return self._request("event-emit", max_tokens=0, payload=event_payload)


class SidecarToolBridge:
    """Firewall-gated host bridge unifying Sidecar SDK operations and deterministic tools.

    Mirrors C `sidecar.c` bounds: enforces per-request `max_tokens_per_req`
    quota, 60-second sliding-window `max_reqs_per_min` rate limit, secret
    redaction, and fail-closed `FirewallPolicy` rules (both `sidecar:<op>`
    and C-console `sidecar <app_id>` syntax) before dispatching IPC calls.
    """

    def __init__(
        self,
        client: SidecarClient,
        policy: Any,
        principal: str | None = None,
        tool_runtime: Any = None,
        max_tokens_per_req: int = 512,
        max_reqs_per_min: int = 60,
        clock_fn: Callable[[], float] | None = None,
    ) -> None:
        self.client = client
        self.policy = policy
        self.principal = principal or client.app_id
        self.tool_runtime = tool_runtime
        self.max_tokens_per_req = int(max_tokens_per_req)
        self.max_reqs_per_min = int(max_reqs_per_min)
        self._clock = clock_fn if clock_fn is not None else time.monotonic
        self._window_timestamps: deque[float] = deque()
        self.audit_log: list[dict[str, Any]] = []

    def _audit(
        self, capability: str, target: str, allowed: bool, reason: str, quota: int
    ) -> None:
        self.audit_log.append(
            {
                "seq": len(self.audit_log) + 1,
                "principal": self.principal,
                "capability": capability,
                "target": target,
                "allowed": allowed,
                "reason": reason,
                "quota_remaining": quota,
            }
        )

    def _gate(
        self, capability: str, target: str, max_tokens: int = 0
    ) -> tuple[bool, str, int]:
        if max_tokens > self.max_tokens_per_req:
            self._audit(capability, target, False, "token_quota_exceeded", 0)
            raise SidecarQuotaError(
                f"max_tokens {max_tokens} exceeds per-request limit {self.max_tokens_per_req}",
                status_code=413,
                code="sidecar_quota",
            )
        now_s = float(self._clock())
        while self._window_timestamps and now_s - self._window_timestamps[0] >= 60.0:
            self._window_timestamps.popleft()
        if len(self._window_timestamps) >= self.max_reqs_per_min:
            self._audit(capability, target, False, "rate_limit_exceeded", 0)
            raise SidecarRateError(
                f"rate limit {self.max_reqs_per_min} req/min exceeded",
                status_code=429,
                code="sidecar_rate",
            )

        allowed, reason, quota = self.policy.check_and_consume(
            self.principal, capability, target
        )
        if not allowed and reason == "default_deny" and capability.startswith("sidecar:"):
            allowed, reason, quota = self.policy.check_and_consume(
                self.principal, "sidecar", self.client.app_id
            )
        self._audit(capability, target, allowed, reason, quota)
        if not allowed:
            raise SidecarDeniedError(
                f"local firewall denied {capability} on {target}: {reason}",
                status_code=403,
                code=reason,
            )
        self._window_timestamps.append(now_s)
        return allowed, reason, quota

    def _redact_payload(self, text: str) -> str:
        patterns = tuple(getattr(self.policy, "redact_patterns", ()))
        return _sanitize(text, *patterns)

    def ping(self, target: str = "sidecar:ping") -> dict[str, Any]:
        self._gate("sidecar:ping", target)
        return self.client.ping()

    def capabilities(self, target: str = "sidecar:capabilities") -> dict[str, Any]:
        self._gate("sidecar:capabilities", target)
        return self.client.capabilities()

    def completion(
        self, prompt: str, max_tokens: int = 128, target: str = "sidecar:completion"
    ) -> dict[str, Any]:
        self._gate("sidecar:completion", target, max_tokens=max_tokens)
        return self.client.completion(self._redact_payload(prompt), max_tokens=max_tokens)

    def memory_query(
        self, query: str, target: str = "memory:default", max_tokens: int = 0
    ) -> dict[str, Any]:
        self._gate("sidecar:memory-query", target, max_tokens=max_tokens)
        return self.client.memory_query(self._redact_payload(query), max_tokens=max_tokens)

    def event_emit(
        self, event_payload: str, target: str = "event:default"
    ) -> dict[str, Any]:
        self._gate("sidecar:event-emit", target)
        return self.client.event_emit(self._redact_payload(event_payload))

    def reload(self, target: str = "sidecar:reload") -> dict[str, Any]:
        self._gate("sidecar:reload", target)
        return self.client.reload()

    def execute_tool(
        self,
        tool_name: str,
        target: str,
        payload: dict[str, Any] | str | None = None,
        console_client: Any = None,
    ) -> dict[str, Any]:
        if self.tool_runtime is None:
            try:
                from pc.rag_tools import FirewallToolRuntime
            except ModuleNotFoundError:
                from rag_tools import FirewallToolRuntime
            self.tool_runtime = FirewallToolRuntime(self.policy)
        return self.tool_runtime.execute(
            self.principal, tool_name, target, payload=payload, client=console_client
        )


def selftest() -> dict[str, Any]:
    """Run self-checks for SidecarClient validation and SidecarToolBridge fail-closed behavior."""
    try:
        from pc.rag_tools import FirewallPolicy
    except ModuleNotFoundError:
        from rag_tools import FirewallPolicy

    # 1. Parameter validations
    try:
        SidecarClient(base_url="ftp://127.0.0.1", app_id="test_app", token="0123456789abcdef")
        raise AssertionError("invalid scheme must raise ValueError")
    except ValueError:
        pass

    try:
        SidecarClient(base_url="http://127.0.0.1", app_id="", token="0123456789abcdef")
        raise AssertionError("empty app_id must raise ValueError")
    except ValueError:
        pass

    try:
        SidecarClient(base_url="http://127.0.0.1", app_id="test_app", token="short")
        raise AssertionError("short token must raise ValueError")
    except ValueError:
        pass

    # 2. Mock client verifying bridge behavior
    class _MockClient:
        def __init__(self) -> None:
            self.app_id = "test_app"
            self.last_op = ""
            self.last_payload: str | None = None

        def ping(self) -> dict[str, Any]:
            self.last_op = "ping"
            return {"ok": True, "op": "ping", "version": 1}

        def capabilities(self) -> dict[str, Any]:
            self.last_op = "capabilities"
            return {"ok": True, "op": "capabilities", "ops": ["ping", "capabilities", "memory-query"]}

        def memory_query(self, query: str, max_tokens: int = 0) -> dict[str, Any]:
            self.last_op = "memory-query"
            self.last_payload = query
            return {"ok": True, "op": "memory-query", "version": 1}

        def reload(self) -> dict[str, Any]:
            self.last_op = "reload"
            return {"ok": True, "fw_rules": 1, "clients": 1}

    mock = _MockClient()
    pol = FirewallPolicy.from_text(
        "allow agent sidecar test_app\n"
        "allow agent sidecar:ping *\n"
        "allow agent sidecar:memory-query *\n"
        "redact SECRET_TOP\n"
    )
    bridge = SidecarToolBridge(
        client=mock,  # type: ignore[arg-type]
        policy=pol,
        principal="agent",
        max_tokens_per_req=256,
        max_reqs_per_min=30,
    )

    r_ping = bridge.ping()
    assert r_ping["ok"] is True
    assert mock.last_op == "ping"

    r_mem = bridge.memory_query("info on SECRET_TOP now")
    assert r_mem["ok"] is True
    assert mock.last_payload == "info on <redacted> now"

    # 3. Test denial on unallowed principal
    bridge_denied = SidecarToolBridge(
        client=mock,  # type: ignore[arg-type]
        policy=pol,
        principal="unauthorized_agent",
        max_tokens_per_req=256,
        max_reqs_per_min=30,
    )
    try:
        bridge_denied.ping()
        raise AssertionError("unauthorized principal must raise SidecarDeniedError")
    except SidecarDeniedError:
        pass

    return {
        "ok": True,
        "checks": 6,
        "bridge_redacted": mock.last_payload,
    }


def main() -> None:
    import argparse

    parser = argparse.ArgumentParser(description="GarlicLLM Sidecar SDK CLI / Self-Test")
    parser.add_argument("--selftest", action="store_true", help="Run offline self-tests")
    args = parser.parse_args()

    if args.selftest:
        res = selftest()
        print(json.dumps(res, indent=2))
    else:
        parser.print_help()


if __name__ == "__main__":
    main()


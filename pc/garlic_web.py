#!/usr/bin/env python3
"""Garlic Studio — Local PC Web UI backend (stdlib-only) for Garlic LLM.

Connects the local browser workspace to:
  - Live PS4 OpenAI-compatible + telemetry/LoRA/RAG/thermal endpoints (http://<ps4>:8080)
  - Offline SQLite FTS5 knowledge corpus (e.g., s128-knowledge-v4.sqlite)
  - Multi-ZIM loopback Kiwix reader (kiwix-serve.exe + kiwix-library-config.json)
  - Native PS4 disk-backed BM25 .grag pack (/v1/rag)

Security & privacy invariants:
  - Loopback-only bind by default (refuses non-loopback without --allow-lan-bind).
  - Enforces Host and same-origin POST checks to prevent DNS rebinding / CSRF.
  - API key is kept strictly in process memory and never returned or logged.
  - Zero quarantined deploy/FTP calls; zero external CDN dependencies.
"""

from __future__ import annotations

import argparse
import atexit
from collections import deque
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import http.client
import ipaddress
import json
import os
from pathlib import Path
import re
import sqlite3
import subprocess
import sys
import threading
import time
from typing import Any
from urllib.parse import urlsplit
import webbrowser
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parent.parent
WEB_DIR = Path(__file__).resolve().parent / "web"

if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from pc.local_rag_enrich import local_url
from pc.ps4_gpu_profiler import load_key
from pc import rag_assistant
from pc import rag_kiwix
from pc import rag_router

DEFAULT_PS4_URL = "http://192.168.137.2:8080"
DEFAULT_KIWIX_URL = "http://127.0.0.1:18080"
DEFAULT_KEY_CANDIDATES = (
    ROOT / "build" / "hardware-s057" / "api-key.txt",
    ROOT.parent / "secrets_local" / "garlic_api_key.txt",
)
DEFAULT_SQLITE_CANDIDATES = (
    Path(r"E:\GarlicKnowledge\experiments\s128-knowledge-v4.sqlite"),
    Path(r"E:\GarlicKnowledge\s128-knowledge-v4.sqlite"),
    Path(r"E:\GarlicKnowledge\experiments\s083-knowledge-v3.sqlite"),
    Path(r"E:\GarlicKnowledge\s083-knowledge-v3.sqlite"),
)
DEFAULT_KIWIX_CONFIG = Path(r"E:\GarlicKnowledge\kiwix-library-config.json")
DEFAULT_KIWIX_XML = Path(r"E:\GarlicKnowledge\kiwix-library.xml")
DEFAULT_KIWIX_EXE = Path(r"E:\GarlicKnowledge\tools\kiwix-tools-3.8.1\kiwix-serve.exe")

MAX_JSON_BODY = 256 * 1024
MAX_CONVO_TURNS = 12
MIME_TYPES = {
    ".html": "text/html; charset=utf-8",
    ".css": "text/css; charset=utf-8",
    ".js": "application/javascript; charset=utf-8",
    ".json": "application/json; charset=utf-8",
    ".svg": "image/svg+xml",
    ".png": "image/png",
}


def _is_loopback_host(host: str) -> bool:
    if not host:
        return False
    h = host.strip().lower()
    if h == "localhost":
        return True
    try:
        return ipaddress.ip_address(h).is_loopback
    except ValueError:
        return False


def _first_existing(env_var: str, candidates: tuple[Path, ...]) -> Path | None:
    env_val = os.environ.get(env_var, "").strip()
    if env_val:
        p = Path(env_val)
        if p.exists():
            return p
    for cand in candidates:
        if cand.exists():
            return cand
    return None


def _normalize_ps4_url(url: str) -> str:
    cleaned = local_url((url or "").strip()).rstrip("/")
    parsed = urlsplit(cleaned)
    if parsed.path not in ("", "/"):
        raise ValueError("PS4 URL must not contain a path")
    return cleaned


def _safe_host_header(host_header: str | None, server_port: int, allow_lan: bool) -> bool:
    if not host_header:
        return False
    raw = host_header.strip()
    # Handle IPv6 [::1]:port or host:port
    if raw.startswith("["):
        end = raw.find("]")
        if end < 0:
            return False
        hostname = raw[1:end]
        rest = raw[end + 1 :]
        port_str = rest[1:] if rest.startswith(":") else ""
    else:
        parts = raw.rsplit(":", 1)
        hostname = parts[0]
        port_str = parts[1] if len(parts) == 2 and parts[1].isdigit() else ""
    if port_str and int(port_str) != server_port:
        return False
    if allow_lan:
        return True
    return _is_loopback_host(hostname)


def _safe_origin_header(origin: str | None, server_port: int, allow_lan: bool) -> bool:
    if not origin:
        return True
    parsed = urlsplit(origin.strip())
    if parsed.scheme not in ("http", "https") or not parsed.hostname:
        return False
    if parsed.port is not None and parsed.port != server_port:
        return False
    if allow_lan:
        return True
    return _is_loopback_host(parsed.hostname)


def _http_conn_for(base_url: str, timeout: float) -> tuple[http.client.HTTPConnection, str]:
    parsed = urlsplit(base_url)
    host = parsed.hostname or ""
    port = parsed.port or (443 if parsed.scheme == "https" else 80)
    prefix = parsed.path.rstrip("/")
    if parsed.scheme == "https":
        return http.client.HTTPSConnection(host, port, timeout=timeout), prefix
    return http.client.HTTPConnection(host, port, timeout=timeout), prefix


class WebAppState:
    """Thread-safe backend state for Garlic Studio."""

    def __init__(
        self,
        *,
        ps4_url: str = DEFAULT_PS4_URL,
        key_file: Path | None = None,
        sqlite_path: Path | None = None,
        kiwix_config: Path | None = None,
        kiwix_xml: Path | None = None,
        kiwix_exe: Path | None = None,
        kiwix_url: str = DEFAULT_KIWIX_URL,
        allow_lan: bool = False,
    ) -> None:
        self._lock = threading.RLock()
        self.ps4_url = _normalize_ps4_url(ps4_url)
        self.allow_lan = bool(allow_lan)
        self.key_file = Path(key_file) if key_file else None
        self._api_key: str | None = load_key(self.key_file) if (self.key_file and self.key_file.is_file()) else None
        self.sqlite_path = Path(sqlite_path) if sqlite_path else None
        self.kiwix_config = Path(kiwix_config) if kiwix_config else None
        self.kiwix_xml = Path(kiwix_xml) if kiwix_xml else None
        self.kiwix_exe = Path(kiwix_exe) if kiwix_exe else None
        self.kiwix_url = rag_kiwix._validate_loopback(kiwix_url)

        self._sqlite_cache_key: tuple[str, int, int] | None = None
        self._sqlite_cache_val: dict[str, Any] | None = None
        self._kiwix_proc: subprocess.Popen[bytes] | None = None
        self._kiwix_reader_cache: Any = None
        self._kiwix_reader_key: tuple[str, str] | None = None
        self._tok_s_history: deque[dict[str, Any]] = deque(maxlen=64)

        atexit.register(self.shutdown)

    @property
    def api_key_loaded(self) -> bool:
        with self._lock:
            return bool(self._api_key)

    def shutdown(self) -> None:
        with self._lock:
            proc = self._kiwix_proc
            self._kiwix_proc = None
        if proc is not None and proc.poll() is None:
            try:
                proc.terminate()
                proc.wait(timeout=3.0)
            except Exception:
                try:
                    proc.kill()
                except Exception:
                    pass

    def _auth_headers(self) -> dict[str, str]:
        with self._lock:
            if not self._api_key:
                return {}
            return {"Authorization": f"Bearer {self._api_key}"}

    def ps4_request(
        self,
        method: str,
        path: str,
        payload: dict[str, Any] | None = None,
        timeout: float = 4.0,
    ) -> tuple[int, dict[str, Any] | None, str | None]:
        """Execute a bounded JSON request to the PS4 without ever leaking secrets."""
        with self._lock:
            base_url = self.ps4_url
            headers = {"Accept": "application/json", **self._auth_headers()}
        body_bytes: bytes | None = None
        if payload is not None:
            body_bytes = json.dumps(payload, ensure_ascii=False).encode("utf-8")
            headers["Content-Type"] = "application/json"
        conn: http.client.HTTPConnection | None = None
        try:
            conn, prefix = _http_conn_for(base_url, timeout)
            conn.request(method, prefix + path, body=body_bytes, headers=headers)
            resp = conn.getresponse()
            raw = resp.read(2 << 20)
            status = resp.status
            text = raw.decode("utf-8", errors="replace").strip()
            data: dict[str, Any] | None = None
            if text:
                try:
                    parsed = json.loads(text)
                    data = parsed if isinstance(parsed, dict) else {"data": parsed}
                except json.JSONDecodeError:
                    data = {"raw": text[:400]}
            err = None
            if status >= 400:
                if isinstance(data, dict):
                    e = data.get("error")
                    if isinstance(e, dict):
                        err = str(e.get("message") or e.get("code") or f"HTTP {status}")
                    elif isinstance(e, str):
                        err = e
                if not err:
                    err = f"HTTP {status}"
            return status, data, err
        except (OSError, http.client.HTTPException, ValueError) as exc:
            return 0, None, f"{type(exc).__name__}: {exc}"
        finally:
            if conn is not None:
                try:
                    conn.close()
                except Exception:
                    pass

    def open_ps4_stream(
        self,
        payload: dict[str, Any],
        timeout: float = 180.0,
    ) -> tuple[http.client.HTTPConnection, http.client.HTTPResponse]:
        with self._lock:
            base_url = self.ps4_url
            headers = {
                "Accept": "text/event-stream",
                "Content-Type": "application/json",
                **self._auth_headers(),
            }
        body_bytes = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        conn, prefix = _http_conn_for(base_url, timeout)
        conn.request("POST", prefix + "/v1/chat/completions", body=body_bytes, headers=headers)
        resp = conn.getresponse()
        return conn, resp

    def sqlite_summary(self) -> dict[str, Any]:
        with self._lock:
            path = self.sqlite_path
        if not path or not path.is_file():
            return {
                "available": False,
                "path": str(path) if path else "",
                "size_bytes": 0,
                "sources": 0,
                "chunks": 0,
                "domains": {},
                "profile": "",
            }
        try:
            st = path.stat()
            cache_key = (str(path.resolve()), int(st.st_mtime_ns), int(st.st_size))
            with self._lock:
                if self._sqlite_cache_key == cache_key and self._sqlite_cache_val is not None:
                    return dict(self._sqlite_cache_val)
            conn = sqlite3.connect(f"file:{path.resolve().as_posix()}?mode=ro", uri=True)
            try:
                sources = int(conn.execute("SELECT COUNT(*) FROM sources").fetchone()[0])
                chunks = int(conn.execute("SELECT COUNT(*) FROM chunks").fetchone()[0])
                domains = {
                    str(r[0]): int(r[1])
                    for r in conn.execute("SELECT domain, COUNT(*) FROM chunks GROUP BY domain ORDER BY COUNT(*) DESC")
                }
                profile = ""
                tables = {r[0] for r in conn.execute("SELECT name FROM sqlite_master WHERE type='table'")}
                if "extraction_profile" in tables:
                    row = conn.execute("SELECT version FROM extraction_profile LIMIT 1").fetchone()
                    if row:
                        profile = str(row[0])
            finally:
                conn.close()
            summary = {
                "available": True,
                "path": str(path),
                "size_bytes": int(st.st_size),
                "sources": sources,
                "chunks": chunks,
                "domains": domains,
                "profile": profile,
            }
            with self._lock:
                self._sqlite_cache_key = cache_key
                self._sqlite_cache_val = summary
            return dict(summary)
        except Exception as exc:
            return {
                "available": False,
                "path": str(path),
                "size_bytes": 0,
                "sources": 0,
                "chunks": 0,
                "domains": {},
                "profile": "",
                "error": f"{type(exc).__name__}: {exc}",
            }

    def _configured_books(self) -> list[dict[str, Any]]:
        with self._lock:
            cfg_path = self.kiwix_config
        if not cfg_path or not cfg_path.is_file():
            return []
        try:
            data = json.loads(cfg_path.read_text(encoding="utf-8"))
            books = data.get("books") if isinstance(data, dict) else []
            out = []
            for b in books if isinstance(books, list) else []:
                out.append(
                    {
                        "source_id": str(b.get("source_id", "")),
                        "book": str(b.get("book", "")),
                        "domains": list(b.get("domains") or []),
                        "edition": str(b.get("edition", "")),
                        "license": str(b.get("license", "")),
                        "priority": int(b.get("priority", 100)),
                        "allow_critical": bool(b.get("allow_critical", False)),
                    }
                )
            return out
        except Exception:
            return []

    def kiwix_status(self) -> dict[str, Any]:
        with self._lock:
            url = self.kiwix_url
            cfg_path = self.kiwix_config
            xml_path = self.kiwix_xml
            exe_path = self.kiwix_exe
            managed_alive = self._kiwix_proc is not None and self._kiwix_proc.poll() is None
        books = self._configured_books()
        running = False
        catalog_count = 0
        probe_err = None
        conn: http.client.HTTPConnection | None = None
        try:
            conn, prefix = _http_conn_for(url, 1.0)
            conn.request("GET", prefix + "/catalog/v2/entries?count=200")
            resp = conn.getresponse()
            raw = resp.read(2 << 20)
            if resp.status == 200:
                running = True
                try:
                    root = ET.fromstring(raw)
                    catalog_count = len(root.findall("{http://www.w3.org/2005/Atom}entry"))
                except ET.ParseError:
                    catalog_count = 0
        except Exception as exc:
            probe_err = str(exc)
        finally:
            if conn is not None:
                try:
                    conn.close()
                except Exception:
                    pass
        return {
            "running": running,
            "managed": managed_alive,
            "url": url,
            "config_exists": bool(cfg_path and cfg_path.is_file()),
            "xml_exists": bool(xml_path and xml_path.is_file()),
            "exe_exists": bool(exe_path and exe_path.is_file()),
            "configured_books": len(books),
            "served_books": catalog_count,
            "books": books,
            "error": None if running else probe_err,
        }

    def start_kiwix(self) -> dict[str, Any]:
        st = self.kiwix_status()
        if st["running"]:
            return {"ok": True, "already_running": True, "status": st}
        with self._lock:
            exe = self.kiwix_exe
            xml = self.kiwix_xml
            url = self.kiwix_url
            if self._kiwix_proc is not None and self._kiwix_proc.poll() is None:
                pass
            elif not exe or not exe.is_file():
                raise FileNotFoundError(f"kiwix-serve.exe no encontrado: {exe}")
            elif not xml or not xml.is_file():
                raise FileNotFoundError(f"kiwix-library.xml no encontrado: {xml}")
            else:
                parsed = urlsplit(url)
                host = parsed.hostname or "127.0.0.1"
                port = parsed.port or 18080
                kwargs: dict[str, Any] = {
                    "stdout": subprocess.DEVNULL,
                    "stderr": subprocess.DEVNULL,
                    "cwd": str(xml.parent),
                }
                if os.name == "nt":
                    kwargs["creationflags"] = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)
                self._kiwix_proc = subprocess.Popen(
                    [str(exe), "--address", host, "--port", str(port), "--library", str(xml)],
                    **kwargs,
                )
        deadline = time.monotonic() + 6.0
        while time.monotonic() < deadline:
            cur = self.kiwix_status()
            if cur["running"]:
                with self._lock:
                    self._kiwix_reader_cache = None
                return {"ok": True, "already_running": False, "status": cur}
            time.sleep(0.25)
        return {"ok": False, "error": "kiwix-serve no respondió a tiempo en loopback", "status": self.kiwix_status()}

    def stop_kiwix(self) -> dict[str, Any]:
        with self._lock:
            proc = self._kiwix_proc
            self._kiwix_proc = None
            self._kiwix_reader_cache = None
        if proc is None:
            return {"ok": True, "stopped": False, "note": "Sin proceso gestionado por Garlic Studio", "status": self.kiwix_status()}
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=3.0)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=2.0)
        return {"ok": True, "stopped": True, "status": self.kiwix_status()}

    def get_kiwix_reader(self) -> Any:
        with self._lock:
            cfg = self.kiwix_config
            url = self.kiwix_url
            cached = self._kiwix_reader_cache
            key = (str(cfg), url) if cfg else None
        if not cfg or not cfg.is_file():
            return None
        if cached is not None and self._kiwix_reader_key == key:
            return cached
        st = self.kiwix_status()
        if not st["running"]:
            return None
        reader = rag_kiwix.load(cfg, url)
        reader.verify()
        with self._lock:
            self._kiwix_reader_cache = reader
            self._kiwix_reader_key = key
        return reader

    def overview(self) -> dict[str, Any]:
        with self._lock:
            ps4_url = self.ps4_url
            history = list(self._tok_s_history)
            api_loaded = bool(self._api_key)
            allow_lan = self.allow_lan

        h_code, h_data, h_err = self.ps4_request("GET", "/health", timeout=2.0)
        reachable = h_code in (200, 401)
        auth_ok = h_code == 200
        models: list[str] = []
        lora: dict[str, Any] | None = None
        thermal: dict[str, Any] | None = None
        rag_disk: dict[str, Any] | None = None
        kvcache: dict[str, Any] | None = None
        tools_info: dict[str, Any] | None = None
        openapi_ver = ""
        stats: dict[str, Any] | None = None

        if auth_ok:
            m_code, m_data, _ = self.ps4_request("GET", "/v1/models", timeout=2.0)
            if m_code == 200 and isinstance(m_data, dict):
                models = [str(it.get("id", "")) for it in m_data.get("data", []) if isinstance(it, dict) and it.get("id")]
            l_code, l_data, _ = self.ps4_request("GET", "/v1/lora", timeout=2.0)
            if l_code == 200 and isinstance(l_data, dict):
                lora = l_data
            t_code, t_data, _ = self.ps4_request("GET", "/v1/thermal", timeout=2.0)
            if t_code == 200 and isinstance(t_data, dict):
                thermal = t_data
            r_code, r_data, _ = self.ps4_request("GET", "/v1/rag", timeout=2.0)
            if r_code == 200 and isinstance(r_data, dict):
                rag_disk = r_data
            k_code, k_data, _ = self.ps4_request("GET", "/v1/kvcache", timeout=2.0)
            if k_code == 200 and isinstance(k_data, dict):
                kvcache = k_data
            tl_code, tl_data, _ = self.ps4_request("GET", "/v1/tools", timeout=2.0)
            if tl_code == 200 and isinstance(tl_data, dict):
                tools_info = tl_data
            o_code, o_data, _ = self.ps4_request("GET", "/openapi.json", timeout=2.0)
            if o_code == 200 and isinstance(o_data, dict):
                openapi_ver = str((o_data.get("info") or {}).get("version", ""))
            s_code, s_data, _ = self.ps4_request("GET", "/v1/stats", timeout=2.0)
            if s_code == 200 and isinstance(s_data, dict):
                stats = s_data

        return {
            "ps4": {
                "url": ps4_url,
                "reachable": reachable,
                "auth_ok": auth_ok,
                "http_status": h_code,
                "error": h_err if not auth_ok else None,
                "health": h_data if auth_ok else None,
                "version": openapi_ver,
                "models": models,
                "lora": lora,
                "thermal": thermal,
                "rag": rag_disk,
                "kvcache": kvcache,
                "tools": tools_info,
                "stats": stats,
            },
            "sqlite": self.sqlite_summary(),
            "kiwix": self.kiwix_status(),
            "security": {
                "api_key_loaded": api_loaded,
                "loopback_only": not allow_lan,
            },
            "domains": list(rag_router.CORPUS_DOMAINS),
            "critical_domains": sorted(rag_router.CRITICAL_DOMAINS),
            "tok_s_history": history,
        }

    def stats_snapshot(self) -> dict[str, Any]:
        h_code, h_data, h_err = self.ps4_request("GET", "/health", timeout=2.5)
        s_code, s_data, s_err = self.ps4_request("GET", "/v1/stats", timeout=2.5)
        t_code, t_data, _ = self.ps4_request("GET", "/v1/thermal", timeout=2.5)
        k_code, k_data, _ = self.ps4_request("GET", "/v1/kvcache", timeout=2.5)
        tl_code, tl_data, _ = self.ps4_request("GET", "/v1/tools", timeout=2.5)
        with self._lock:
            history = list(self._tok_s_history)
            ps4_url = self.ps4_url
        return {
            "ps4_url": ps4_url,
            "reachable": h_code in (200, 401),
            "auth_ok": h_code == 200,
            "health": h_data if h_code == 200 else None,
            "stats": s_data if s_code == 200 else None,
            "thermal": t_data if t_code == 200 else None,
            "kvcache": k_data if k_code == 200 else None,
            "tools": tl_data if tl_code == 200 else None,
            "error": s_err or h_err if s_code != 200 else None,
            "tok_s_history": history,
        }

    def experts_snapshot(self) -> dict[str, Any]:
        e_code, e_data, e_err = self.ps4_request("GET", "/v1/experts", timeout=3.0)
        l_code, l_data, l_err = self.ps4_request("GET", "/v1/lora", timeout=3.0)
        return {
            "ok": e_code == 200 or l_code == 200,
            "experts_status": e_data if e_code == 200 else None,
            "lora": l_data if l_code == 200 else None,
            "error": e_err if e_code != 200 else (l_err if l_code != 200 else None),
        }

    def record_telemetry(
        self,
        *,
        tok_per_s: float,
        tokens: int,
        ttft_s: float | None,
        model: str,
        lora: str | None,
        rag_sources: int,
    ) -> None:
        entry = {
            "ts": round(time.time(), 3),
            "tok_per_s": round(tok_per_s, 2),
            "tokens": int(tokens),
            "ttft_s": round(ttft_s, 3) if ttft_s is not None else None,
            "model": model,
            "lora": lora,
            "rag_sources": int(rag_sources),
        }
        with self._lock:
            self._tok_s_history.append(entry)

    def update_config(self, body: dict[str, Any]) -> dict[str, Any]:
        with self._lock:
            if "ps4_url" in body and isinstance(body["ps4_url"], str) and body["ps4_url"].strip():
                self.ps4_url = _normalize_ps4_url(body["ps4_url"])
            if "sqlite_path" in body and isinstance(body["sqlite_path"], str):
                raw = body["sqlite_path"].strip()
                self.sqlite_path = Path(raw) if raw else None
                self._sqlite_cache_key = None
                self._sqlite_cache_val = None
            if "kiwix_url" in body and isinstance(body["kiwix_url"], str) and body["kiwix_url"].strip():
                self.kiwix_url = rag_kiwix._validate_loopback(body["kiwix_url"].strip())
                self._kiwix_reader_cache = None
                self._kiwix_reader_key = None
        return self.overview()

    def rag_search(self, body: dict[str, Any]) -> dict[str, Any]:
        query = str(body.get("query") or "").strip()
        if not 1 <= len(query) <= 3000:
            raise ValueError("La consulta debe tener entre 1 y 3000 caracteres")
        raw_sources = body.get("sources")
        if not isinstance(raw_sources, list) or not raw_sources:
            sources_sel = ["sqlite", "kiwix", "console"]
        else:
            sources_sel = [str(s) for s in raw_sources if s in ("sqlite", "kiwix", "console")]
            if not sources_sel:
                sources_sel = ["sqlite"]

        req_domain = str(body.get("domain") or "auto").strip()
        k = int(body.get("k") or 6)
        k = max(1, min(8, k))
        historical = bool(body.get("historical", False))
        lexical_fusion = bool(body.get("lexical_fusion", True))

        routing = rag_router.route_query(query)
        eff_domain: str | None
        if req_domain == "auto":
            eff_domain = routing["domain"]
        elif req_domain == "":
            eff_domain = None
        else:
            eff_domain = req_domain

        hits: list[dict[str, Any]] = []
        backends: dict[str, Any] = {}

        sqlite_ok = "sqlite" in sources_sel and self.sqlite_path and self.sqlite_path.is_file()
        kiwix_reader = None
        if "kiwix" in sources_sel:
            try:
                kiwix_reader = self.get_kiwix_reader()
                backends["kiwix"] = {"ok": kiwix_reader is not None, "note": None if kiwix_reader else "kiwix-serve apagado"}
            except Exception as exc:
                backends["kiwix"] = {"ok": False, "error": str(exc)}

        if sqlite_ok or kiwix_reader is not None:
            try:
                if sqlite_ok:
                    local_hits = rag_assistant.fused(
                        self.sqlite_path,
                        [query],
                        eff_domain,
                        k,
                        historical,
                        kiwix=kiwix_reader,
                        dedup_batches=True,
                        lexical_rerank=lexical_fusion,
                    )
                    backends["sqlite"] = {"ok": True, "count": sum(1 for h in local_hits if h.get("metadata", {}).get("retrieval") != "kiwix-offline")}
                    if kiwix_reader is not None:
                        backends["kiwix"] = {"ok": True, "count": sum(1 for h in local_hits if h.get("metadata", {}).get("retrieval") == "kiwix-offline")}
                else:
                    local_hits = kiwix_reader.search(query, k=k, domain=eff_domain)
                    backends["kiwix"] = {"ok": True, "count": len(local_hits)}
                for h in local_hits:
                    md = h.get("metadata") or {}
                    st = h.get("structure") or {}
                    hits.append(
                        {
                            "key": h.get("key", ""),
                            "backend": "kiwix-offline" if md.get("retrieval") == "kiwix-offline" else "sqlite-bm25",
                            "title": md.get("title") or h.get("source") or "Documento",
                            "source": h.get("source", ""),
                            "domain": h.get("domain") or eff_domain or "general",
                            "locator": h.get("locator", ""),
                            "url": h.get("url", ""),
                            "edition": md.get("source_updated") or md.get("edition") or "",
                            "license": md.get("license", ""),
                            "historical": bool(h.get("historical", 0)),
                            "text": h.get("text", ""),
                            "structure": st,
                        }
                    )
            except Exception as exc:
                if sqlite_ok:
                    backends["sqlite"] = {"ok": False, "error": str(exc)}
        elif "sqlite" in sources_sel:
            backends["sqlite"] = {"ok": False, "note": "Índice SQLite no disponible"}

        if "console" in sources_sel:
            rag_payload: dict[str, Any] = {"action": "query", "query": query, "max_hits": min(k, 8)}
            if eff_domain:
                # PS4 /v1/rag rejects null for topic; only attach when non-empty.
                pass
            c_code, c_data, c_err = self.ps4_request("POST", "/v1/rag", payload=rag_payload, timeout=3.0)
            if c_code == 200 and isinstance(c_data, dict) and c_data.get("ok"):
                c_hits = c_data.get("hits") or []
                backends["console"] = {"ok": True, "count": len(c_hits)}
                for ch in c_hits:
                    hits.append(
                        {
                            "key": str(ch.get("id", "")),
                            "backend": "console-grag",
                            "title": str(ch.get("title") or "PS4 .grag"),
                            "source": f"console:{ch.get('topic', 'pack')}",
                            "domain": str(ch.get("topic") or eff_domain or "general"),
                            "locator": f"score:{(ch.get('score_x1000', 0) or 0) / 1000:.3f}",
                            "url": "",
                            "edition": "PS4 .grag",
                            "license": "",
                            "historical": False,
                            "text": str(ch.get("text") or ""),
                            "structure": {},
                        }
                    )
            else:
                backends["console"] = {"ok": False, "error": c_err or "Pack .grag no disponible"}

        return {
            "ok": True,
            "query": query,
            "effective_domain": eff_domain,
            "critical_domain": bool(eff_domain in rag_router.CRITICAL_DOMAINS),
            "routing": routing,
            "backends": backends,
            "hits": hits,
        }

    def prepare_chat_payload(
        self,
        body: dict[str, Any],
    ) -> tuple[dict[str, Any], list[dict[str, Any]], dict[str, Any]]:
        """Build bounded PS4 /v1/chat/completions payload + grounded RAG context if enabled."""
        raw_msgs = body.get("messages")
        if not isinstance(raw_msgs, list) or not raw_msgs:
            raise ValueError("Se requiere al menos un mensaje")

        clean_msgs: list[dict[str, str]] = []
        for m in raw_msgs[-MAX_CONVO_TURNS:]:
            if not isinstance(m, dict):
                continue
            role = str(m.get("role") or "")
            content = str(m.get("content") or "").strip()
            if role in ("user", "assistant") and content:
                clean_msgs.append({"role": role, "content": content})
        if not clean_msgs or clean_msgs[-1]["role"] != "user":
            raise ValueError("El último mensaje debe ser del usuario")

        temperature = float(body.get("temperature", 0.7))
        temperature = max(0.0, min(2.0, temperature))
        max_tokens = int(body.get("max_tokens", 768))
        max_tokens = max(32, min(4096, max_tokens))
        seed_val = body.get("seed")
        system_custom = str(body.get("system_prompt") or "").strip()

        rag_cfg = body.get("rag") if isinstance(body.get("rag"), dict) else {}
        rag_mode = str(rag_cfg.get("mode") or "off")
        req_domain = str(rag_cfg.get("domain") or "auto").strip()
        k = max(1, min(8, int(rag_cfg.get("k") or 4)))
        use_kiwix = bool(rag_cfg.get("use_kiwix", True))
        historical = bool(rag_cfg.get("historical", False))
        lexical_fusion = bool(rag_cfg.get("lexical_fusion", True))
        attached = rag_cfg.get("attached") if isinstance(rag_cfg.get("attached"), list) else []

        question = clean_msgs[-1]["content"]
        routing = rag_router.route_query(question) if rag_mode != "off" else {"status": "disabled"}

        retrieved_hits: list[dict[str, Any]] = []
        for idx, att in enumerate(attached[:4]):
            if not isinstance(att, dict) or not str(att.get("text") or "").strip():
                continue
            retrieved_hits.append(
                {
                    "key": str(att.get("key") or f"ATT{idx+1}"),
                    "source": str(att.get("source") or "adjunto"),
                    "domain": str(att.get("domain") or "general"),
                    "historical": int(bool(att.get("historical", False))),
                    "locator": str(att.get("locator") or "pasaje-adjunto"),
                    "url": str(att.get("url") or ""),
                    "text": str(att.get("text") or ""),
                    "structure": att.get("structure") if isinstance(att.get("structure"), dict) else {},
                    "metadata": {
                        "title": str(att.get("title") or "Pasaje adjunto"),
                        "edition": str(att.get("edition") or ""),
                        "license": str(att.get("license") or ""),
                        "retrieval": str(att.get("backend") or "attached"),
                    },
                }
            )

        if rag_mode in ("auto", "sqlite"):
            eff_domain: str | None
            if req_domain == "auto":
                eff_domain = routing.get("domain") if routing.get("needs_memory_rag", True) else None
                if routing.get("domain") is None and not routing.get("needs_memory_rag", True):
                    eff_domain = None
            elif req_domain == "":
                eff_domain = None
            else:
                eff_domain = req_domain

            should_search = (req_domain != "auto") or bool(routing.get("needs_memory_rag", False)) or (eff_domain is not None)
            if should_search and len(retrieved_hits) < k:
                rem = k - len(retrieved_hits)
                kiwix_reader = None
                if rag_mode == "auto" and use_kiwix:
                    try:
                        kiwix_reader = self.get_kiwix_reader()
                    except Exception:
                        kiwix_reader = None
                if self.sqlite_path and self.sqlite_path.is_file():
                    found = rag_assistant.fused(
                        self.sqlite_path,
                        [question],
                        eff_domain,
                        rem,
                        historical,
                        kiwix=kiwix_reader,
                        dedup_batches=True,
                        lexical_rerank=lexical_fusion,
                    )
                    retrieved_hits.extend(found)
                elif kiwix_reader is not None:
                    retrieved_hits.extend(kiwix_reader.search(question, k=rem, domain=eff_domain))

        elif rag_mode == "console":
            rem = max(1, k - len(retrieved_hits))
            c_code, c_data, _ = self.ps4_request(
                "POST",
                "/v1/rag",
                payload={"action": "query", "query": question, "max_hits": min(rem, 8)},
                timeout=3.0,
            )
            if c_code == 200 and isinstance(c_data, dict) and c_data.get("ok"):
                for ch in c_data.get("hits") or []:
                    retrieved_hits.append(
                        {
                            "key": str(ch.get("id") or "GRAG"),
                            "source": f"console:{ch.get('topic', 'pack')}",
                            "domain": str(ch.get("topic") or "general"),
                            "historical": 0,
                            "locator": f"score:{(ch.get('score_x1000', 0) or 0) / 1000:.3f}",
                            "url": "",
                            "text": str(ch.get("text") or ""),
                            "structure": {},
                            "metadata": {
                                "title": str(ch.get("title") or "PS4 .grag"),
                                "edition": "PS4 .grag",
                                "retrieval": "console-grag",
                            },
                        }
                    )

        sources_out: list[dict[str, Any]] = []
        if retrieved_hits:
            packed_msgs, provided = rag_assistant.pack_context(question, retrieved_hits)
            sys_content = packed_msgs[0]["content"]
            if system_custom:
                sys_content = f"{system_custom}\n\n{sys_content}"
            final_msgs = [{"role": "system", "content": sys_content}]
            # Keep prior conversation turns up to a safe byte ceiling so the final packed RAG turn fits easily.
            prior = clean_msgs[:-1]
            budget_prior = 6000
            kept_prior: list[dict[str, str]] = []
            for turn in reversed(prior):
                cost = len(turn["content"].encode("utf-8"))
                if budget_prior - cost < 0 or cost > 3500:
                    break
                kept_prior.append(turn)
                budget_prior -= cost
            final_msgs.extend(reversed(kept_prior))
            final_msgs.append(packed_msgs[1])
            for alias, h in provided:
                md = h.get("metadata") or {}
                sources_out.append(
                    {
                        "id": alias,
                        "key": h.get("key", ""),
                        "title": md.get("title") or h.get("source") or "Documento",
                        "domain": h.get("domain", ""),
                        "backend": md.get("retrieval") or "sqlite-bm25",
                        "source": h.get("source", ""),
                        "locator": h.get("locator", ""),
                        "url": h.get("url", ""),
                        "edition": md.get("source_updated") or md.get("edition") or "",
                        "license": md.get("license", ""),
                        "historical": bool(h.get("historical", 0)),
                        "text": h.get("text", ""),
                        "structure": h.get("structure") or {},
                    }
                )
        else:
            final_msgs = []
            if system_custom:
                final_msgs.append({"role": "system", "content": system_custom})
            final_msgs.extend(clean_msgs)

        payload: dict[str, Any] = {
            "model": str(body.get("model") or "Qwen3.5-9B"),
            "messages": final_msgs,
            "temperature": temperature,
            "max_tokens": max_tokens,
            "stream": True,
            "stream_options": {"include_usage": True},
        }
        if isinstance(seed_val, int) and 0 <= seed_val <= 4294967295:
            payload["seed"] = seed_val

        return payload, sources_out, {"rag_mode": rag_mode, "routing": routing}


def _make_handler(state: WebAppState, server_port: int):
    class GarlicStudioHandler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, format: str, *args: Any) -> None:
            # Suppress noisy per-request console chatter while keeping server clean.
            return

        def _check_host(self) -> bool:
            if not _safe_host_header(self.headers.get("Host"), server_port, state.allow_lan):
                self._send_json(HTTPStatus.FORBIDDEN, {"ok": False, "error": "Host no autorizado"})
                return False
            return True

        def _check_origin(self) -> bool:
            if not _safe_origin_header(self.headers.get("Origin"), server_port, state.allow_lan):
                self._send_json(HTTPStatus.FORBIDDEN, {"ok": False, "error": "Origin no autorizado"})
                return False
            return True

        def _read_json_body(self) -> dict[str, Any] | None:
            raw_len = self.headers.get("Content-Length")
            if not raw_len:
                return {}
            try:
                length = int(raw_len)
            except ValueError:
                self._send_json(HTTPStatus.BAD_REQUEST, {"ok": False, "error": "Content-Length inválido"})
                return None
            if length < 0 or length > MAX_JSON_BODY:
                self._send_json(HTTPStatus.REQUEST_ENTITY_TOO_LARGE, {"ok": False, "error": "Cuerpo demasiado grande"})
                return None
            raw = self.rfile.read(length) if length else b""
            if not raw:
                return {}
            try:
                parsed = json.loads(raw.decode("utf-8"))
            except (UnicodeDecodeError, json.JSONDecodeError):
                self._send_json(HTTPStatus.BAD_REQUEST, {"ok": False, "error": "JSON inválido"})
                return None
            if not isinstance(parsed, dict):
                self._send_json(HTTPStatus.BAD_REQUEST, {"ok": False, "error": "Se esperaba un objeto JSON"})
                return None
            return parsed

        def _send_json(self, status: int, data: Any) -> None:
            body = json.dumps(data, ensure_ascii=False).encode("utf-8")
            self.send_response(int(status))
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.end_headers()
            self.wfile.write(body)

        def _send_static(self, rel_path: str) -> None:
            clean_rel = rel_path.lstrip("/") or "index.html"
            if clean_rel == "":
                clean_rel = "index.html"
            web_root = WEB_DIR.resolve()
            candidate = (web_root / clean_rel).resolve()
            try:
                candidate.relative_to(web_root)
            except ValueError:
                self._send_json(HTTPStatus.FORBIDDEN, {"ok": False, "error": "Ruta fuera de web/"})
                return
            if not candidate.is_file():
                self._send_json(HTTPStatus.NOT_FOUND, {"ok": False, "error": "No encontrado"})
                return
            data = candidate.read_bytes()
            ctype = MIME_TYPES.get(candidate.suffix.lower(), "application/octet-stream")
            self.send_response(HTTPStatus.OK)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.end_headers()
            self.wfile.write(data)

        def _write_sse(self, event: str, data: dict[str, Any]) -> None:
            payload = f"event: {event}\ndata: {json.dumps(data, ensure_ascii=False)}\n\n".encode("utf-8")
            self.wfile.write(payload)
            self.wfile.flush()

        def do_GET(self) -> None:
            if not self._check_host():
                return
            path = urlsplit(self.path).path
            if path == "/api/overview":
                self._send_json(HTTPStatus.OK, state.overview())
            elif path == "/api/stats":
                self._send_json(HTTPStatus.OK, state.stats_snapshot())
            elif path == "/api/experts":
                self._send_json(HTTPStatus.OK, state.experts_snapshot())
            elif path in ("/", "/index.html", "/styles.css", "/app.js", "/favicon.svg"):
                self._send_static("index.html" if path == "/" else path)
            else:
                self._send_static(path)

        def do_POST(self) -> None:
            if not self._check_host() or not self._check_origin():
                return
            path = urlsplit(self.path).path
            body = self._read_json_body()
            if body is None:
                return

            if path == "/api/config":
                try:
                    ov = state.update_config(body)
                except ValueError as exc:
                    self._send_json(HTTPStatus.BAD_REQUEST, {"ok": False, "error": str(exc)})
                    return
                self._send_json(HTTPStatus.OK, ov)
                return

            if path == "/api/kiwix/start":
                try:
                    res = state.start_kiwix()
                except FileNotFoundError as exc:
                    self._send_json(HTTPStatus.BAD_REQUEST, {"ok": False, "error": str(exc)})
                    return
                self._send_json(HTTPStatus.OK, res)
                return

            if path == "/api/kiwix/stop":
                self._send_json(HTTPStatus.OK, state.stop_kiwix())
                return

            if path == "/api/lora/activate":
                name = str(body.get("name") or "").strip()
                if not name:
                    self._send_json(HTTPStatus.BAD_REQUEST, {"ok": False, "error": "Nombre de adaptador requerido"})
                    return
                code, data, err = state.ps4_request("POST", "/v1/lora/activate", {"name": name}, timeout=12.0)
                if code == 0:
                    self._send_json(HTTPStatus.BAD_GATEWAY, {"ok": False, "error": err or "PS4 inaccesible"})
                    return
                self._send_json(code, data if data is not None else {"ok": False, "error": err or "Error"})
                return

            if path == "/api/lora/deactivate":
                code, data, err = state.ps4_request("POST", "/v1/lora/deactivate", {}, timeout=6.0)
                if code == 0:
                    self._send_json(HTTPStatus.BAD_GATEWAY, {"ok": False, "error": err or "PS4 inaccesible"})
                    return
                self._send_json(code, data if data is not None else {"ok": False, "error": err or "Error"})
                return

            if path == "/api/experts/reload":
                code, data, err = state.ps4_request("POST", "/v1/experts/reload", {}, timeout=6.0)
                if code == 0:
                    self._send_json(HTTPStatus.BAD_GATEWAY, {"ok": False, "error": err or "PS4 inaccesible"})
                    return
                self._send_json(code, data if data is not None else {"ok": False, "error": err or "Error"})
                return

            if path == "/api/experts/route":
                # PS4 parser rejects JSON null for string fields (e.g. "domain": null -> HTTP 400).
                route_req: dict[str, Any] = {}
                dom = body.get("domain")
                if isinstance(dom, str) and dom.strip():
                    route_req["domain"] = dom.strip()
                if isinstance(body.get("require_hw_validated"), bool):
                    route_req["require_hw_validated"] = body["require_hw_validated"]
                if isinstance(body.get("min_quality_delta_bps"), int):
                    route_req["min_quality_delta_bps"] = body["min_quality_delta_bps"]
                if isinstance(body.get("max_arena_bytes"), int) and body["max_arena_bytes"] > 0:
                    route_req["max_arena_bytes"] = body["max_arena_bytes"]
                code, data, err = state.ps4_request("POST", "/v1/experts/route", route_req, timeout=4.0)
                if code == 0:
                    self._send_json(HTTPStatus.BAD_GATEWAY, {"ok": False, "error": err or "PS4 inaccesible"})
                    return
                self._send_json(code, data if data is not None else {"ok": False, "error": err or "Error"})
                return

            if path == "/api/kvcache/probe":
                valid_len = int(body.get("valid_len") or 1)
                if valid_len < 0:
                    valid_len = 1
                code, data, err = state.ps4_request("POST", "/v1/kvcache", {"action": "probe", "valid_len": valid_len}, timeout=4.0)
                if code == 0:
                    self._send_json(HTTPStatus.BAD_GATEWAY, {"ok": False, "error": err or "PS4 inaccesible"})
                    return
                self._send_json(code, data if data is not None else {"ok": False, "error": err or "Error"})
                return

            if path == "/api/tools/invoke":
                payload = dict(body) if isinstance(body, dict) else {}
                payload.setdefault("target", "local")
                code, data, err = state.ps4_request("POST", "/v1/tools", payload, timeout=4.0)
                if code == 0:
                    self._send_json(HTTPStatus.BAD_GATEWAY, {"ok": False, "error": err or "PS4 inaccesible"})
                    return
                self._send_json(code, data if data is not None else {"ok": False, "error": err or "Error"})
                return

            if path == "/api/rag/search":
                try:
                    res = state.rag_search(body)
                except ValueError as exc:
                    self._send_json(HTTPStatus.BAD_REQUEST, {"ok": False, "error": str(exc)})
                    return
                self._send_json(HTTPStatus.OK, res)
                return

            if path == "/api/chat/stream":
                self._handle_chat_stream(body)
                return

            self._send_json(HTTPStatus.NOT_FOUND, {"ok": False, "error": "Ruta POST no encontrada"})

        def _handle_chat_stream(self, body: dict[str, Any]) -> None:
            self.send_response(HTTPStatus.OK)
            self.send_header("Content-Type", "text/event-stream; charset=utf-8")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Connection", "close")
            self.send_header("X-Accel-Buffering", "no")
            self.end_headers()
            self.close_connection = True

            started = time.monotonic()
            conn: http.client.HTTPConnection | None = None
            try:
                self._write_sse("meta", {"phase": "retrieving"})
                payload, sources_out, meta_info = state.prepare_chat_payload(body)
                if sources_out or meta_info.get("rag_mode") != "off":
                    self._write_sse(
                        "sources",
                        {
                            "rag_mode": meta_info.get("rag_mode"),
                            "routing": meta_info.get("routing"),
                            "sources": sources_out,
                        },
                    )
                self._write_sse("meta", {"phase": "generating"})

                conn, resp = state.open_ps4_stream(payload)
                if resp.status != 200:
                    err_raw = resp.read(8192).decode("utf-8", errors="replace").strip()
                    err_msg = f"PS4 respondió HTTP {resp.status}"
                    try:
                        ej = json.loads(err_raw)
                        if isinstance(ej, dict) and isinstance(ej.get("error"), dict):
                            err_msg = str(ej["error"].get("message") or err_msg)
                        elif isinstance(ej, dict) and isinstance(ej.get("error"), str):
                            err_msg = ej["error"]
                    except json.JSONDecodeError:
                        if err_raw:
                            err_msg = f"{err_msg}: {err_raw[:200]}"
                    self._write_sse("error", {"message": err_msg, "status": resp.status})
                    return

                first_token_at: float | None = None
                gen_started = time.monotonic()
                content_parts: list[str] = []
                reasoning_parts: list[str] = []
                chunk_count = 0
                last_usage: dict[str, Any] | None = None
                last_finish: str | None = None

                while True:
                    raw_line = resp.readline()
                    if not raw_line:
                        break
                    line = raw_line.decode("utf-8", errors="replace").rstrip("\r\n")
                    if not line or line.startswith(":"):
                        continue
                    if not line.startswith("data:"):
                        continue
                    data_str = line[5:].strip()
                    if data_str == "[DONE]":
                        break
                    try:
                        chunk = json.loads(data_str)
                    except json.JSONDecodeError:
                        continue

                    if isinstance(chunk.get("usage"), dict):
                        last_usage = chunk["usage"]
                    choices = chunk.get("choices") or []
                    c0 = choices[0] if choices and isinstance(choices[0], dict) else {}
                    delta = c0.get("delta") if isinstance(c0.get("delta"), dict) else {}
                    finish = c0.get("finish_reason")
                    if finish:
                        last_finish = str(finish)

                    d_content = delta.get("content") or ""
                    d_reason = delta.get("reasoning_content") or ""
                    if d_content or d_reason:
                        if first_token_at is None:
                            first_token_at = time.monotonic()
                        chunk_count += 1
                    if d_content:
                        content_parts.append(d_content)
                    if d_reason:
                        reasoning_parts.append(d_reason)

                    now = time.monotonic()
                    elapsed_gen = max(0.001, now - (first_token_at or gen_started))
                    comp_tokens = int((last_usage or {}).get("completion_tokens") or chunk_count)
                    tok_s = comp_tokens / elapsed_gen if comp_tokens > 0 else 0.0
                    ttft_s = (first_token_at - gen_started) if first_token_at is not None else None

                    self._write_sse(
                        "delta",
                        {
                            "content": d_content,
                            "reasoning": d_reason,
                            "finish_reason": finish,
                            "usage": last_usage,
                            "elapsed_s": round(now - started, 3),
                            "ttft_s": round(ttft_s, 3) if ttft_s is not None else None,
                            "tok_per_s": round(tok_s, 2),
                        },
                    )

                full_content = "".join(content_parts)
                cited = sorted(set(re.findall(r"\[(S\d{1,3})\]", full_content)))
                known_ids = {s["id"] for s in sources_out}
                total_elapsed = time.monotonic() - started
                ttft_s = (first_token_at - gen_started) if first_token_at is not None else None
                comp_tokens = int((last_usage or {}).get("completion_tokens") or chunk_count)
                decode_window = max(0.001, time.monotonic() - (first_token_at or gen_started))
                final_tok_s = comp_tokens / decode_window if comp_tokens > 0 else 0.0

                if comp_tokens > 0:
                    _, lora_now, _ = state.ps4_request("GET", "/v1/lora", timeout=1.5)
                    active_lora = lora_now.get("active") if isinstance(lora_now, dict) else None
                    state.record_telemetry(
                        tok_per_s=final_tok_s,
                        tokens=comp_tokens,
                        ttft_s=ttft_s,
                        model=payload.get("model", "Qwen3.5-9B"),
                        lora=active_lora,
                        rag_sources=len(sources_out),
                    )

                self._write_sse(
                    "done",
                    {
                        "finish_reason": last_finish or "stop",
                        "usage": last_usage,
                        "cited_ids": cited,
                        "unknown_citation_ids": sorted(set(cited) - known_ids),
                        "elapsed_s": round(total_elapsed, 3),
                        "ttft_s": round(ttft_s, 3) if ttft_s is not None else None,
                        "tok_per_s": round(final_tok_s, 2),
                    },
                )
            except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
                # Browser aborted/disconnected: close PS4 socket in finally so console halts work.
                return
            except Exception as exc:
                try:
                    self._write_sse("error", {"message": f"{type(exc).__name__}: {exc}"})
                except OSError:
                    pass
            finally:
                if conn is not None:
                    try:
                        conn.close()
                    except Exception:
                        pass

    return GarlicStudioHandler


def create_server(
    host: str = "127.0.0.1",
    port: int = 8787,
    state: WebAppState | None = None,
    allow_lan_bind: bool = False,
) -> ThreadingHTTPServer:
    if not allow_lan_bind and not _is_loopback_host(host):
        raise ValueError("Refusing non-loopback bind without --allow-lan-bind")
    app_state = state or WebAppState(allow_lan=allow_lan_bind)

    class _Server(ThreadingHTTPServer):
        allow_reuse_address = True
        daemon_threads = True

    srv = _Server((host, port), _make_handler(app_state, port))
    # Rebind handler with actual ephemeral port when port == 0
    actual_port = int(srv.server_address[1])
    if actual_port != port:
        srv.RequestHandlerClass = _make_handler(app_state, actual_port)
    return srv


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    p = argparse.ArgumentParser(description="Garlic Studio — local PC web UI for Garlic LLM")
    p.add_argument("--host", default="127.0.0.1", help="Bind address (default 127.0.0.1)")
    p.add_argument("--port", type=int, default=8787, help="HTTP port (default 8787)")
    p.add_argument("--allow-lan-bind", action="store_true", help="Allow binding outside loopback")
    p.add_argument("--ps4-url", default=os.environ.get("GARLIC_PS4_URL", DEFAULT_PS4_URL))
    p.add_argument("--key-file", type=Path, default=_first_existing("GARLIC_API_KEY_FILE", DEFAULT_KEY_CANDIDATES))
    p.add_argument("--sqlite-index", type=Path, default=_first_existing("GARLIC_SQLITE_INDEX", DEFAULT_SQLITE_CANDIDATES))
    p.add_argument("--kiwix-config", type=Path, default=DEFAULT_KIWIX_CONFIG)
    p.add_argument("--kiwix-xml", type=Path, default=DEFAULT_KIWIX_XML)
    p.add_argument("--kiwix-exe", type=Path, default=DEFAULT_KIWIX_EXE)
    p.add_argument("--kiwix-url", default=DEFAULT_KIWIX_URL)
    p.add_argument("--open", action="store_true", help="Open browser automatically")
    return p.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    state = WebAppState(
        ps4_url=args.ps4_url,
        key_file=args.key_file,
        sqlite_path=args.sqlite_index,
        kiwix_config=args.kiwix_config,
        kiwix_xml=args.kiwix_xml,
        kiwix_exe=args.kiwix_exe,
        kiwix_url=args.kiwix_url,
        allow_lan=args.allow_lan_bind,
    )
    srv = create_server(args.host, args.port, state=state, allow_lan_bind=args.allow_lan_bind)
    port = srv.server_address[1]
    url = f"http://{args.host}:{port}"
    print(
        f"Garlic Studio listo en {url} | PS4={state.ps4_url} | "
        f"API-key={'sí' if state.api_key_loaded else 'no'} | "
        f"SQLite={'sí' if state.sqlite_summary()['available'] else 'no'}",
        flush=True,
    )
    if args.open:
        webbrowser.open(url)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        srv.server_close()
        state.shutdown()
    return 0


if __name__ == "__main__":
    sys.exit(main())

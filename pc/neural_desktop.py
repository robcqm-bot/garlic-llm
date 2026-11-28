"""GarlicLLM Neural Desktop Client (P3-08, stdlib-only).

Host-side cognitive workspace session layered cleanly over pc/sidecar_sdk.py
(RAG memory query -> grounded completion -> workspace event log).
"""

from __future__ import annotations

import json
import re
from typing import Any

from pc.sidecar_sdk import SidecarClient

_WS_RE = re.compile(r"^[A-Za-z0-9._-]{1,48}$")


class NeuralDesktopSession:
    """Grounded host workspace orchestrator on top of SidecarClient."""

    def __init__(
        self,
        client: SidecarClient,
        workspace_id: str,
        max_context_chars: int = 1024,
    ) -> None:
        if not isinstance(client, SidecarClient):
            raise TypeError("client must be a SidecarClient")
        if not _WS_RE.match(workspace_id or ""):
            raise ValueError(
                "workspace_id must match ^[A-Za-z0-9._-]{1,48}$"
            )
        if max_context_chars < 64:
            raise ValueError("max_context_chars must be >= 64")
        self.client = client
        self.workspace_id = workspace_id
        self.max_context_chars = int(max_context_chars)

    def __repr__(self) -> str:
        return (
            f"NeuralDesktopSession(workspace_id={self.workspace_id!r}, "
            f"client={self.client!r})"
        )

    def connect(self) -> dict[str, Any]:
        """Verifies Sidecar connectivity and retrieves capability advertisement."""
        ping_res = self.client.ping()
        caps_res = self.client.capabilities()
        return {"ping": ping_res, "capabilities": caps_res}

    def ask_grounded(self, question: str, max_tokens: int = 128) -> dict[str, Any]:
        """Runs scoped memory retrieval, bounded completion, and audit event emission."""
        q = (question or "").strip()
        if not q:
            raise ValueError("question must be non-empty")
        scoped_query = f"ws:{self.workspace_id}:{q}"
        mem = self.client.memory_query(scoped_query, max_tokens=0)
        mem_json = json.dumps(mem, separators=(",", ":"), sort_keys=True)
        budget_ctx = max(16, self.max_context_chars - len(q) - 48)
        if len(mem_json) > budget_ctx:
            mem_json = mem_json[:budget_ctx]
        prompt = f"[workspace={self.workspace_id}]\ncontext={mem_json}\nquestion={q}"
        if len(prompt) > self.max_context_chars:
            prompt = prompt[: self.max_context_chars]
        comp = self.client.completion(prompt, max_tokens=max_tokens)
        ev_payload = json.dumps(
            {
                "kind": "neural_desktop_turn",
                "workspace": self.workspace_id,
                "prompt_len": len(prompt),
            },
            separators=(",", ":"),
        )
        ev = self.client.event_emit(ev_payload)
        return {
            "workspace_id": self.workspace_id,
            "memory": mem,
            "completion": comp,
            "event": ev,
        }

    def record_note(self, note: str) -> dict[str, Any]:
        """Emits a workspace-scoped note event to Sidecar."""
        text = (note or "").strip()
        if not text:
            raise ValueError("note must be non-empty")
        payload = json.dumps(
            {
                "kind": "neural_desktop_note",
                "workspace": self.workspace_id,
                "note": text[: self.max_context_chars],
            },
            separators=(",", ":"),
        )
        return self.client.event_emit(payload)

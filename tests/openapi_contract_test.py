#!/usr/bin/env python3
"""Contract test verifying parity between HTTP routes in chat/api.c and chat/assets/openapi.json."""

from __future__ import annotations

import json
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
API_C = ROOT / "chat" / "api.c"
OPENAPI = ROOT / "chat" / "assets" / "openapi.json"
BUILD_CHAT = ROOT / "build_chat.py"


def parse_api_c_routes(text: str) -> dict[str, set[str]]:
    routes: dict[str, set[str]] = {}
    pat = re.compile(r'!strcmp\(req\.method,\s*"([A-Z]+)"\)\s*&&[^\n]*')
    for m in pat.finditer(text):
        method = m.group(1).lower()
        line = m.group(0)
        for p in re.findall(r'"(/[^"]*)"', line):
            routes.setdefault(p, set()).add(method)
    return routes


class OpenApiContractTests(unittest.TestCase):
    def test_every_api_c_route_and_method_is_documented(self) -> None:
        api_routes = parse_api_c_routes(API_C.read_text(encoding="utf-8"))
        spec = json.loads(OPENAPI.read_text(encoding="utf-8"))
        paths = spec.get("paths", {})
        self.assertGreaterEqual(len(api_routes), 25)
        for route, methods in api_routes.items():
            self.assertIn(route, paths, f"Missing route in openapi.json: {route}")
            for method in methods:
                self.assertIn(
                    method,
                    paths[route],
                    f"Missing method {method.upper()} for {route} in openapi.json",
                )

    def test_168_to_171_endpoints_present(self) -> None:
        spec = json.loads(OPENAPI.read_text(encoding="utf-8"))
        paths = spec.get("paths", {})
        expected = [
            "/v1/router",
            "/v1/time-travel",
            "/v1/voice/duplex",
            "/v1/moe",
            "/v1/cluster",
            "/v1/game-gen",
            "/v1/gameplay",
            "/v1/rag",
        ]
        for route in expected:
            self.assertIn(route, paths)
            self.assertIn("get", paths[route])
            self.assertIn("post", paths[route])

    def test_version_matches_build_chat(self) -> None:
        spec = json.loads(OPENAPI.read_text(encoding="utf-8"))
        txt = BUILD_CHAT.read_text(encoding="utf-8")
        m = re.search(r'TITLE,\s*VERSION,\s*TITLE_ID,\s*SUFFIX\s*=\s*"Garlic LLM",\s*"([0-9]+\.[0-9]+)"', txt)
        self.assertIsNotNone(m)
        self.assertEqual(spec["info"]["version"], m.group(1))


if __name__ == "__main__":
    unittest.main()

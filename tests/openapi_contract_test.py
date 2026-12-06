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


class ExperimentalRoutesInPackagedSpecTests(unittest.TestCase):
    """F1.3: the packaged spec leaves out the routes of experimental subsystems the build does not compile."""

    @classmethod
    def setUpClass(cls) -> None:
        import sys
        sys.path.insert(0, str(ROOT))
        import build_chat
        cls.bc = build_chat
        cls.api_c = API_C.read_text(encoding="utf-8")
        cls.routes = build_chat.experimental_routes(cls.api_c)

    def test_every_experimental_flag_gates_at_least_one_documented_route(self) -> None:
        spec = json.loads(OPENAPI.read_text(encoding="utf-8"))
        self.assertEqual(len(self.routes), 8, sorted(self.routes))
        for flag, paths in self.routes.items():
            self.assertTrue(paths, f"{flag} gates no /v1/ route")
            for p in paths:
                self.assertIn(p, spec["paths"], f"{flag} route {p} missing from the source spec")

    def test_default_build_prunes_exactly_the_experimental_routes(self) -> None:
        spec = json.loads(OPENAPI.read_text(encoding="utf-8"))
        before = set(spec["paths"])
        removed = set(self.bc.prune_openapi(spec, self.api_c, ["-O2"]))
        gated = set().union(*self.routes.values())
        self.assertEqual(removed, gated)
        self.assertEqual(set(spec["paths"]), before - gated)
        for core in ("/v1/chat/completions", "/health", "/v1/lora/activate", "/v1/rag", "/v1/router"):
            self.assertIn(core, spec["paths"])

    def test_enabled_flag_keeps_its_routes(self) -> None:
        spec = json.loads(OPENAPI.read_text(encoding="utf-8"))
        flag = "GARLIC_EXPERIMENTAL_MOE"
        removed = set(self.bc.prune_openapi(spec, self.api_c, [f"-D{flag}"]))
        self.assertTrue(self.routes[flag])
        self.assertFalse(removed & self.routes[flag])
        for p in self.routes[flag]:
            self.assertIn(p, spec["paths"])


    def test_loop_field_only_in_a_build_with_the_loop_flag(self) -> None:
        """P3-13: "loop" rides on the core /v1/chat/completions route, so only the field is pruned."""
        def props(cflags):
            spec = json.loads(OPENAPI.read_text(encoding="utf-8"))
            self.bc.prune_openapi(spec, self.api_c, cflags)
            self.assertIn("/v1/chat/completions", spec["paths"])
            return spec["components"]["schemas"]["ChatCompletionRequest"]["properties"]
        source = json.loads(OPENAPI.read_text(encoding="utf-8"))["components"]["schemas"]["ChatCompletionRequest"]["properties"]
        self.assertIn("loop", source)   # (the source spec documents the whole surface)
        self.assertNotIn("loop", props(["-O2"]))
        self.assertNotIn("loop", props(["-DGARLIC_EXPERIMENTAL_MOE"]))
        self.assertIn("loop", props(["-O2", "-DGARLIC_EXPERIMENTAL_LOOP"]))
        self.assertIn("messages", props(["-O2"]))   # (the rest of the request is untouched)
        # F0b: "alpha" lives inside "loop", so it goes (and stays) with it
        alpha = source["loop"]["properties"]["alpha"]
        self.assertEqual((alpha["type"], alpha["exclusiveMinimum"], alpha["maximum"], alpha["default"]),
                         ("number", 0, 1, 1))
        self.assertNotIn("alpha", source["loop"]["required"])
        self.assertIn("alpha", props(["-O2", "-DGARLIC_EXPERIMENTAL_LOOP"])["loop"]["properties"])
        # F0c: "euler" too, an optional boolean
        euler = source["loop"]["properties"]["euler"]
        self.assertEqual((euler["type"], euler["default"]), ("boolean", False))
        self.assertNotIn("euler", source["loop"]["required"])
        self.assertIn("euler", props(["-O2", "-DGARLIC_EXPERIMENTAL_LOOP"])["loop"]["properties"])

    def test_experimental_flag_in_build_chat_is_named_and_separate(self) -> None:
        import importlib.util
        import sys

        def load(argv):
            spec = importlib.util.spec_from_file_location("build_chat_argv_probe", BUILD_CHAT)
            mod = importlib.util.module_from_spec(spec)
            saved, sys.argv = sys.argv, ["build_chat.py", *argv]
            try:
                spec.loader.exec_module(mod)
            finally:
                sys.argv = saved
            return mod
        plain, loop = load([]), load(["--experimental", "LOOP"])
        self.assertEqual((plain.EXPERIMENTAL_DEFS, plain.OUT.name, plain.TITLE), ([], "chat", "Garlic LLM"))
        self.assertEqual(loop.EXPERIMENTAL_DEFS, ["-DGARLIC_EXPERIMENTAL_LOOP"])
        self.assertEqual(loop.OUT.name, "chat-exp-loop")                      # (no shared folder with the normal build)
        self.assertEqual(loop.TITLE, "Garlic LLM LOOP-EXP")
        self.assertTrue(loop.REMOTE.endswith("-LOOP-EXP.pkg") and loop.REMOTE != plain.REMOTE)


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

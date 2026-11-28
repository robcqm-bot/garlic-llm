"""Unit tests for pc/rag_tools.py, SidecarToolBridge, RRF batch dedup, and rag_assistant tool wiring."""

from __future__ import annotations

import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from pc import rag_assistant as assistant
from pc import rag_fusion_diag as fusion_diag
from pc import rag_tools as tools
from pc.sidecar_sdk import SidecarClient, SidecarDeniedError, SidecarToolBridge


class _FakeConsoleClient:
    answer = "La media es 3, la varianza muestral es 4 y la poblacional es 8/3. [S1]"
    expand = '{"es":["varianza"],"en":["variance"]}'
    model = "Qwen3.5-9B"

    def __init__(self) -> None:
        self.calls: list[dict] = []

    def wait_idle(self) -> None:
        return None

    def get_json(self, path: str) -> dict:
        if path == "/v1/models":
            return {"data": [{"id": self.model}]}
        if path == "/v1/lora":
            return {"active": None}
        if path == "/health":
            return {"status": "ok", "api_job_state": "idle", "soc_temp_c": 49.5}
        if path == "/v1/stats":
            return {"requests_total": 12, "tokens_generated_total": 640, "errors_total": 0}
        raise ValueError(f"unexpected path: {path}")

    def post_json(self, path: str, payload: dict) -> dict:
        self.calls.append(payload)
        raw = self.expand if payload["messages"][0]["content"] == assistant.EXPAND_SYSTEM else self.answer
        return {"choices": [{"finish_reason": "stop", "message": {"content": raw}}]}


class RagToolsTests(unittest.TestCase):
    def test_selftest_and_default_deny_quota_and_redaction(self) -> None:
        summary = tools.selftest()
        self.assertEqual(summary["selftest"], "pass")

        with tempfile.TemporaryDirectory() as tmp:
            audit_path = Path(tmp) / "audit.jsonl"
            policy = tools.FirewallPolicy.from_text(
                "\n".join(
                    [
                        "# bounded policy",
                        "allow assistant tool:calculator math:* 1",
                        "deny evil_mod tool:* *",
                    ]
                )
            )
            rt = tools.FirewallToolRuntime(
                policy, audit_path=audit_path, extra_secrets=("secret_xyz_999",)
            )
            ok = rt.execute(
                "assistant",
                "calculator",
                "math:arithmetic",
                "10 + 5 # Bearer abcdef123456 secret_xyz_999",
            )
            self.assertTrue(ok["allowed"])
            self.assertEqual(ok["output"]["result"], "15")
            self.assertEqual(ok["quota_remaining"], 0)

            denied_quota = rt.execute("assistant", "calculator", "math:arithmetic", "1 + 1")
            self.assertFalse(denied_quota["allowed"])
            self.assertEqual(denied_quota["reason"], "quota_exhausted")

            denied_actor = rt.execute("evil_mod", "calculator", "math:arithmetic", "1 + 1")
            self.assertFalse(denied_actor["allowed"])
            self.assertEqual(denied_actor["reason"], "explicit_deny")

            lines = [json.loads(line) for line in audit_path.read_text(encoding="utf-8").splitlines()]
            self.assertEqual(len(lines), 3)
            self.assertNotIn("secret_xyz_999", lines[0]["input_summary"])
            self.assertNotIn("abcdef123456", lines[0]["input_summary"])

    def test_calculator_variance_and_python_sandbox_security(self) -> None:
        stats = tools.run_calculator(
            "¿Cuál es la diferencia entre varianza muestral (n-1) y varianza poblacional (N) para los datos 1, 3 y 5?"
        )
        self.assertEqual(stats["mode"], "statistics")
        self.assertEqual(stats["count"], 3)
        self.assertEqual(stats["mean"]["exact"], "3")
        self.assertEqual(stats["sample_variance"]["exact"], "4")
        self.assertEqual(stats["population_variance"]["exact"], "8/3")
        self.assertEqual(stats["population_variance"]["denominator"], "N=3")

        sb = tools.run_python_sandbox("Counter(['b', 'a', 'b'])")
        self.assertEqual(sb["result"], {"b": 2, "a": 1})
        sb2 = tools.run_python_sandbox("sorted([5, 1, 3])")
        self.assertEqual(sb2["result"], [1, 3, 5])

        for dangerous in (
            "__import__('subprocess').run(['echo', 'hi'])",
            "Counter(['a']).items()",
            "(lambda x: x + 1)(2)",
            "[x for x in range(10)]",
            "open('/etc/passwd')",
            "2 ** 100",
        ):
            with self.assertRaises(ValueError):
                tools.run_python_sandbox(dangerous)

    def test_sidecar_tool_bridge_enforces_local_policy(self) -> None:
        class _DummySidecarClient(SidecarClient):
            def __init__(self) -> None:
                super().__init__("http://127.0.0.1:8080", "mod_alpha", "tok_secret_0123456789abcdef")
                self.sent: list[tuple[str, str]] = []

            def capabilities(self) -> dict:
                self.sent.append(("capabilities", ""))
                return {"ok": True, "op": "capabilities"}

            def memory_query(self, query: str, max_tokens: int = 0) -> dict:
                self.sent.append(("memory-query", query))
                return {"ok": True, "op": "memory-query", "hits": []}

            def event_emit(self, event_payload: str) -> dict:
                self.sent.append(("event-emit", event_payload))
                return {"ok": True, "op": "event-emit"}

        policy = tools.FirewallPolicy.from_text(
            "\n".join(
                [
                    "allow mod_alpha sidecar:capabilities sidecar:* 1",
                    "allow mod_alpha sidecar:memory-query memory:inventory 1",
                    "allow mod_alpha tool:calculator math:arithmetic 1",
                ]
            )
        )
        bridge = SidecarToolBridge(_DummySidecarClient(), policy)
        self.assertEqual(bridge.capabilities()["op"], "capabilities")
        self.assertEqual(bridge.memory_query("slot:wood", target="memory:inventory")["op"], "memory-query")
        with self.assertRaises(SidecarDeniedError):
            bridge.memory_query("slot:wood", target="memory:inventory")
        with self.assertRaises(SidecarDeniedError):
            bridge.event_emit('{"ev":1}')
        calc = bridge.execute_tool("calculator", "math:arithmetic", "6 * 7")
        self.assertTrue(calc["allowed"])
        self.assertEqual(calc["output"]["result"], "42")

    def test_assistant_tool_injection_and_budget_and_dedup_batches(self) -> None:
        policy = tools.FirewallPolicy.from_text("allow assistant tool:calculator math:* 4\n")
        rt = tools.FirewallToolRuntime(policy)
        c = _FakeConsoleClient()
        hit = {
            "key": "Kvar1",
            "source": "openstax-stats",
            "locator": "page:10",
            "url": "https://example.test/stats",
            "text": "Sample variance divides by n-1 whereas population variance divides by N.",
            "metadata": {"title": "Intro Stats"},
        }
        with patch.object(assistant, "fused", return_value=[hit]):
            res = assistant.ask(
                c,
                "unused.sqlite",
                "¿Cuál es la diferencia entre varianza muestral y varianza poblacional y cuánto valen para 1, 3 y 5?",
                rewrite=False,
                auto_route=True,
                tool_runtime=rt,
            )
        self.assertTrue(res["tool_execution"]["allowed"])
        self.assertEqual(res["tool_execution"]["output"]["sample_variance"]["exact"], "4")
        self.assertIn("<verified_tool_output>", res["messages"][-1]["content"])
        self.assertIn("8/3", res["messages"][-1]["content"])
        msg_bytes = sum(len(m["content"].encode("utf-8")) for m in res["messages"])
        self.assertLessEqual(msg_bytes, 14500)

        # Verify RRF duplicate-batch deduplication matches fusion_diag selftest and assistant.fused()
        self.assertEqual(fusion_diag.selftest()["selftest"], "pass")

        noisy = [{"key": f"N{i}", "source": "py315", "locator": f"l{i}", "url": "", "text": "noise", "metadata": {"title": "N", "retrieval": "sqlite-bm25"}} for i in range(1, 7)]
        other = [{"key": f"M{i}", "source": "other", "locator": f"m{i}", "url": "", "text": "other", "metadata": {"title": "M", "retrieval": "sqlite-bm25"}} for i in range(2, 7)]
        gold = [{"key": "GOLD1", "source": "py312", "locator": "doc1", "url": "", "text": "gold", "metadata": {"title": "G", "retrieval": "sqlite-bm25"}}] + other
        with patch.object(assistant, "search", side_effect=[noisy, list(noisy), gold]):
            res_orig = assistant.fused("unused.sqlite", ["q1", "q2", "q3"], "programming", 3, False, dedup_batches=False)
        with patch.object(assistant, "search", side_effect=[noisy, list(noisy), gold]):
            res_dedup = assistant.fused("unused.sqlite", ["q1", "q2", "q3"], "programming", 3, False, dedup_batches=True)
        self.assertNotIn("GOLD1", [h["key"] for h in res_orig])
        self.assertIn("GOLD1", [h["key"] for h in res_dedup])

        # Verify kerning-aware lexical IDF fusion + structural demotion
        repaired = fusion_diag.repair_kerning("H ow to Cook D ried Beans in w ater and m inutes")
        self.assertEqual(repaired, "How to Cook Dried Beans in water and minutes")

        kerned_gold = {
            "key": "G_KERN",
            "source": "good-and-cheap",
            "locator": "page:37:fragment:227",
            "url": "",
            "text": "H ow to Cook D ried Beans: boil for 2 m inutes and discard w ater before cooking.",
            "structure": {"kind": "prose", "heading": "D ried Beans"},
            "metadata": {"title": "Good and Cheap", "retrieval": "sqlite-bm25"},
        }
        toc_noise = {
            "key": "N_TOC",
            "source": "good-and-cheap",
            "locator": "page:1:fragment:0",
            "url": "",
            "text": "By the end of this section, you will review Good and Cheap beans recipe intro.",
            "structure": {"kind": "contents", "heading": "Contents"},
            "metadata": {"title": "Good and Cheap", "retrieval": "sqlite-bm25"},
        }
        fillers = [
            {
                "key": f"F{i}",
                "source": "good-and-cheap",
                "locator": f"page:{i}:fragment:{i}",
                "url": "",
                "text": "Good and Cheap beans salad breakfast recipe note.",
                "structure": {"kind": "prose", "heading": "Note"},
                "metadata": {"title": "Good and Cheap", "retrieval": "sqlite-bm25"},
            }
            for i in range(1, 6)
        ]
        b0 = [toc_noise] + fillers
        b1 = fillers[::-1] + [toc_noise]
        b2 = fillers[:3] + [kerned_gold] + fillers[3:]
        with patch.object(assistant, "search", side_effect=[b0, b1, b2]):
            res_lex = assistant.fused(
                "unused.sqlite",
                ["frijoles secos Good and Cheap", "frijoles minutos agua", "dried beans boiling minutes water"],
                "cooking",
                3,
                False,
                dedup_batches=True,
                lexical_rerank=True,
            )
        self.assertIn("G_KERN", [h["key"] for h in res_lex])
        self.assertEqual(res_lex[0]["key"], "G_KERN")

        ds_path = ROOT / "tests" / "data" / "fusion-heldout-s093.json"
        ds = json.loads(ds_path.read_text(encoding="utf-8"))
        self.assertEqual(len(ds["cases"]), 16)
        self.assertEqual(len({c["domain"] for c in ds["cases"]}), 16)

    def test_real_ps4_stats_telemetry_schema_and_live_s094_helpers(self) -> None:
        from pc import rag_live_s094 as live94

        class _RealShapeClient:
            def get_json(self, path: str) -> dict:
                if path == "/health":
                    return {"status": "ok", "api_job_state": "idle"}
                if path == "/v1/stats":
                    return {
                        "ts": 8428.9,
                        "metrics": {
                            "api_finish_stop": {"count": 159},
                            "api_completion_tokens": {"count": 20540},
                            "api_tokens_per_second": {"p50": 35.735},
                        },
                        "memory": {
                            "direct_pool_total": {"bytes": 4831838208},
                            "flexible_pool_available": {"bytes": 30408704},
                        },
                    }
                raise ValueError(path)

        tele = tools.run_console_telemetry(_RealShapeClient())
        self.assertEqual(tele["api_finish_stop"], 159)
        self.assertEqual(tele["api_finish_stop_requests_count"], 159)
        self.assertEqual(tele["api_completion_tokens"], 20540)
        self.assertEqual(tele["flexible_pool_available_bytes"], 30408704)

        ds95 = json.loads((ROOT / "tests" / "data" / "router-fusion-heldout-s095.json").read_text(encoding="utf-8"))
        self.assertEqual(len(ds95["router_cases"]), 24)
        self.assertEqual(len(ds95["fusion_cases"]), 12)
        self.assertEqual(len({c["domain"] for c in ds95["fusion_cases"]}), 12)

        # C firewall.h parity: redact directives, infix single-* wildcards, double-* rejection
        c_pol = tools.FirewallPolicy.from_text(
            "\n".join(
                [
                    "redact LITERAL_KEY_XYZ",
                    "allow assistant tool:calc* math:a*c 1",
                ]
            )
        )
        c_rt = tools.FirewallToolRuntime(c_pol)
        c_res = c_rt.execute("assistant", "calculator", "math:arithmetic", "2 + 3 # LITERAL_KEY_XYZ")
        self.assertTrue(c_res["allowed"])
        self.assertNotIn("LITERAL_KEY_XYZ", c_rt.audit_log[-1]["input_summary"])
        with self.assertRaises(ValueError):
            tools.FirewallPolicy.from_text("redact bad*wild\n")
        with self.assertRaises(ValueError):
            tools.FirewallPolicy.from_text("allow * tool:* a*b*c\n")

        spec = {
            "id": "variance-denominator-tool-allow",
            "expected_route": "tool_advisory",
            "gold_keys": ["Kbb1824fb3b04518f"],
        }
        fake_res = {
            "finish_reason": "stop",
            "answer": "La varianza muestral es 4 y la poblacional es 8/3. [S1]",
            "unknown_citation_ids": [],
            "routing": {"route": "tool_advisory"},
            "tool_execution": {"allowed": True, "reason": "allowed"},
            "messages": [{"role": "user", "content": "<verified_tool_output>{}</verified_tool_output>"}],
            "retrieval_trace": {
                "fused_candidates": [{"key": "Kbb1824fb3b04518f"}],
                "provided_keys": ["Kbb1824fb3b04518f"],
            },
        }
        summary = live94.summarize_item_result(spec, fake_res)
        self.assertTrue(summary["answer_complete"])
        self.assertTrue(summary["mentions_sample_and_pop_values"])
        self.assertTrue(summary["full_gold_in_provided"])

        # Keyless DuckDuckGo web_search bridge (germanf fork port) behind default-deny firewall
        ddg_html = (
            '<div class="result">'
            '<a class="result__a" href="https://example.org/garlic">Garlic LLM SECRET_DDG</a>'
            '<a class="result__snippet">PS4 local LLM engine note.</a>'
            '</div>'
        )
        ws_denied = c_rt.execute("assistant", "web_search", "html.duckduckgo.com", payload={"query": "garlic llm"}, client=lambda _u: ddg_html)
        self.assertFalse(ws_denied["allowed"])

        ws_pol = tools.FirewallPolicy.from_text(
            "redact SECRET_DDG\nallow assistant tool:web_search html.duckduckgo.com 2\n"
        )
        ws_rt = tools.FirewallToolRuntime(ws_pol)
        ws_ok = ws_rt.execute("assistant", "web_search", "html.duckduckgo.com", payload={"query": "garlic llm"}, client=lambda _u: ddg_html)
        self.assertTrue(ws_ok["allowed"])
        self.assertEqual(ws_ok["output"]["count"], 1)
        self.assertNotIn("SECRET_DDG", ws_ok["output"]["results"][0]["title"])
        self.assertIn("<redacted>", ws_ok["output"]["results"][0]["title"])


if __name__ == "__main__":
    unittest.main()

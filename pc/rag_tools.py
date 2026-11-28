"""Firewall-gated deterministic host/assistant tools (P2-03, P0-03, stdlib-only).

Mirrors GarlicLLM's C firewall and tool_runtime fail-closed security model:
- Default deny unless an explicit matching `allow` rule with remaining quota permits the call.
- Model outputs and router suggestions never grant permissions on their own.
- All inputs and outputs are secret-redacted and appended to a structured audit trail.
- Provides three bounded deterministic tools:
  1. tool:calculator (exact Decimal arithmetic and sample/population variance statistics)
  2. tool:python_sandbox (zero-exec AST-whitelist evaluator)
  3. tool:console_telemetry (read-only /health and /v1/stats snapshot)
"""

from __future__ import annotations

import argparse
import ast
from collections import Counter
from dataclasses import dataclass
from decimal import Decimal, InvalidOperation, ROUND_HALF_UP
from fractions import Fraction
from html.parser import HTMLParser
import json
import math
from pathlib import Path
import re
import sys
import time
from typing import Any
import urllib.parse
import urllib.request

MAX_EXPR_CHARS = 512
MAX_AST_NODES = 128
MAX_AST_DEPTH = 16
MAX_CONTAINER_ITEMS = 64
MAX_POW_ABS = 12
MAX_EXP_BASE = 10_000_000
MAX_AUDIT_SUMMARY = 200

_SECRET_PATTERNS = (
    (re.compile(r"(?i)\b(authorization\s*[:=]\s*bearer\s+)[^\s,;\"']+"), r"\1<redacted>"),
    (re.compile(r"(?i)\b(bearer\s+)[A-Za-z0-9._\-]{8,}"), r"\1<redacted>"),
    (re.compile(r"(?i)\b(api_key|api-key|token|password|passwd|secret)\s*([:=])\s*[^\s,;\"']+"), r"\1\2<redacted>"),
    (re.compile(r"\bsk-[A-Za-z0-9_\-]{8,}\b"), "<redacted>"),
)

_STATS_KEYWORDS = re.compile(
    r"\b(?:varianza|desviaci[oó]n(?:\s+est[aá]ndar|\s+t[ií]pica)?|media|promedio|"
    r"sample\s+variance|population\s+variance|variance|mean|std(?:dev)?)\b",
    re.IGNORECASE,
)
_CALC_KEYWORDS = re.compile(
    r"\b(?:calcula(?:r)?|compute|eval[uú]a(?:r)?|cu[aá]nto\s+(?:es|vale(?:n)?))\b",
    re.IGNORECASE,
)
_SAFE_FUNC_NAMES = frozenset(
    {"len", "sum", "min", "max", "abs", "round", "sorted", "int", "float", "str", "bool", "list", "tuple", "set", "dict", "Counter"}
)


def redact_text(text: str, extra_secrets: tuple[str, ...] = ()) -> str:
    """Redact common credential patterns and caller-supplied secrets."""
    if not text:
        return ""
    out = str(text)
    for secret in extra_secrets:
        if secret:
            out = out.replace(secret, "<redacted>")
    for pattern, repl in _SECRET_PATTERNS:
        out = pattern.sub(repl, out)
    return out


def _pattern_matches(pattern: str, value: str) -> bool:
    star_idx = pattern.find("*")
    if star_idx < 0:
        return pattern == value
    prefix = pattern[:star_idx]
    suffix = pattern[star_idx + 1 :]
    if len(value) < len(prefix) + len(suffix):
        return False
    return value.startswith(prefix) and value.endswith(suffix)


@dataclass
class FirewallRule:
    """Single deterministic firewall policy rule."""

    allow: bool
    principal: str
    capability: str
    target: str
    quota: int = -1
    used: int = 0

    def matches(self, principal: str, capability: str, target: str) -> bool:
        return (
            _pattern_matches(self.principal, principal)
            and _pattern_matches(self.capability, capability)
            and _pattern_matches(self.target, target)
        )

    def quota_remaining(self) -> int:
        if self.quota < 0:
            return -1
        return max(0, self.quota - self.used)


class FirewallPolicy:
    """Fail-closed policy evaluator matching C firewall.h syntax and semantics."""

    def __init__(
        self,
        rules: list[FirewallRule] | None = None,
        redact_patterns: list[str] | None = None,
    ) -> None:
        self.rules: list[FirewallRule] = list(rules or [])
        self.redact_patterns: list[str] = list(redact_patterns or [])

    @classmethod
    def from_text(cls, text: str) -> "FirewallPolicy":
        rules: list[FirewallRule] = []
        redact_patterns: list[str] = []
        for lineno, raw in enumerate(text.splitlines(), 1):
            line = raw.split("#", 1)[0].strip()
            if not line:
                continue
            parts = line.split()
            if parts[0] == "redact":
                if len(parts) != 2 or "*" in parts[1]:
                    raise ValueError(f"invalid redact directive on line {lineno}: {line!r}")
                redact_patterns.append(parts[1])
                continue
            if len(parts) not in (4, 5):
                raise ValueError(f"invalid firewall rule on line {lineno}: {line!r}")
            action, principal, capability, target = parts[:4]
            if action not in ("allow", "deny"):
                raise ValueError(f"invalid firewall action on line {lineno}: {action!r}")
            if any(field.count("*") > 1 for field in (principal, capability, target)):
                raise ValueError(f"multiple wildcards in field on line {lineno}: {line!r}")
            quota = -1
            if len(parts) == 5:
                try:
                    quota = int(parts[4])
                except ValueError as exc:
                    raise ValueError(f"invalid quota on line {lineno}: {parts[4]!r}") from exc
                if quota < -1:
                    raise ValueError(f"quota must be >= -1 on line {lineno}")
            rules.append(
                FirewallRule(
                    allow=(action == "allow"),
                    principal=principal,
                    capability=capability,
                    target=target,
                    quota=quota,
                )
            )
        return cls(rules, redact_patterns=redact_patterns)

    @classmethod
    def from_file(cls, path: Path | str) -> "FirewallPolicy":
        return cls.from_text(Path(path).read_text(encoding="utf-8"))

    def check_and_consume(self, principal: str, capability: str, target: str) -> tuple[bool, str, int]:
        """Return (allowed, reason, quota_remaining). Explicit deny wins; default deny."""
        if not principal or not capability or not target:
            return False, "invalid_request", 0
        for rule in self.rules:
            if not rule.allow and rule.matches(principal, capability, target):
                return False, "explicit_deny", 0
        matched_exhausted = False
        for rule in self.rules:
            if rule.allow and rule.matches(principal, capability, target):
                if rule.quota >= 0 and rule.used >= rule.quota:
                    matched_exhausted = True
                    continue
                rule.used += 1
                return True, "allowed", rule.quota_remaining()
        if matched_exhausted:
            return False, "quota_exhausted", 0
        return False, "default_deny", 0


def _decimal_to_str(value: Decimal) -> str:
    normalized = value.normalize()
    text = format(normalized, "f")
    if "." in text:
        text = text.rstrip("0").rstrip(".")
    return text or "0"


def _eval_decimal_ast(node: ast.AST, depth: int = 0) -> Decimal:
    if depth > MAX_AST_DEPTH:
        raise ValueError("expression depth exceeded")
    if isinstance(node, ast.Expression):
        return _eval_decimal_ast(node.body, depth + 1)
    if isinstance(node, ast.Constant):
        if isinstance(node.value, bool) or not isinstance(node.value, (int, float)):
            raise ValueError("numeric literal required")
        return Decimal(str(node.value))
    if isinstance(node, ast.UnaryOp):
        operand = _eval_decimal_ast(node.operand, depth + 1)
        if isinstance(node.op, ast.UAdd):
            return +operand
        if isinstance(node.op, ast.USub):
            return -operand
        raise ValueError("unsupported unary operator")
    if isinstance(node, ast.BinOp):
        left = _eval_decimal_ast(node.left, depth + 1)
        right = _eval_decimal_ast(node.right, depth + 1)
        if isinstance(node.op, ast.Add):
            return left + right
        if isinstance(node.op, ast.Sub):
            return left - right
        if isinstance(node.op, ast.Mult):
            return left * right
        if isinstance(node.op, ast.Div):
            if right == 0:
                raise ValueError("division by zero")
            return left / right
        if isinstance(node.op, ast.FloorDiv):
            if right == 0:
                raise ValueError("division by zero")
            return left // right
        if isinstance(node.op, ast.Mod):
            if right == 0:
                raise ValueError("modulo by zero")
            return left % right
        if isinstance(node.op, ast.Pow):
            if right != right.to_integral_value() or abs(right) > MAX_POW_ABS:
                raise ValueError("exponent must be an integer within [-12, 12]")
            if abs(left) > MAX_EXP_BASE and abs(right) > 1:
                raise ValueError("base magnitude too large for exponentiation")
            return left ** int(right)
        raise ValueError("unsupported binary operator")
    if isinstance(node, ast.Call):
        if not isinstance(node.func, ast.Name) or node.keywords or len(node.args) not in (1, 2):
            raise ValueError("unsupported function call")
        fname = node.func.id
        args = [_eval_decimal_ast(arg, depth + 1) for arg in node.args]
        if fname == "abs" and len(args) == 1:
            return abs(args[0])
        if fname == "sqrt" and len(args) == 1:
            if args[0] < 0:
                raise ValueError("sqrt domain error")
            return args[0].sqrt()
        if fname == "round":
            digits = int(args[1]) if len(args) == 2 else 0
            if not -12 <= digits <= 12:
                raise ValueError("round precision out of range")
            quant = Decimal("1") if digits == 0 else Decimal("1e" + str(-digits))
            return args[0].quantize(quant, rounding=ROUND_HALF_UP)
        raise ValueError(f"function {fname!r} is not allowed")
    raise ValueError(f"unsupported expression node: {type(node).__name__}")


def _extract_arithmetic_expr(question: str) -> str | None:
    stripped = question.strip().replace("^", "**")
    if re.fullmatch(r"[0-9\.\+\-\*/\(\)\s\*]+", stripped):
        return stripped
    # Prefer balanced parenthesized/operator math sub-expression containing at least one operator
    candidates = re.findall(
        r"(?:sqrt|abs|round)?\s*[\(\-]?\s*\d+(?:\.\d+)?(?:\s*(?:\*\*|//|[+\-*/%])\s*(?:\(\s*[-+]?\d+(?:\.\d+)?(?:\s*[+\-*/%]\s*[-+]?\d+(?:\.\d+)?)*\s*\)|[-+]?\d+(?:\.\d+)?))+",
        stripped,
    )
    for cand in candidates:
        cand_clean = cand.strip()
        if re.search(r"[\+\*/%]|\*\*", cand_clean) or re.search(r"\d\s*-\s*\d", cand_clean):
            return cand_clean
    return None


def _extract_sample_numbers(question: str) -> list[Decimal]:
    # Strip bracketed citations or N-1 / n-1 formula tokens before extracting numeric samples
    cleaned = re.sub(r"\[S\d+\]", " ", question)
    cleaned = re.sub(r"\b[nN]\s*-\s*1\b", " ", cleaned)
    list_match = re.search(
        r"(?:datos|valores|n[uú]meros|muestra|conjunto|values|data|numbers)\s*[:=]?\s*([-+]?\d+(?:\.\d+)?(?:\s*(?:,|;|y|and)\s*[-+]?\d+(?:\.\d+)?)+)",
        cleaned,
        re.IGNORECASE,
    )
    target_text = list_match.group(1) if list_match else cleaned
    raw_nums = re.findall(r"(?<![A-Za-z0-9_\.])[-+]?\d+(?:\.\d+)?(?![A-Za-z0-9_])", target_text)
    out: list[Decimal] = []
    for item in raw_nums:
        try:
            out.append(Decimal(item))
        except InvalidOperation:
            continue
    return out


def _fraction_and_decimal(frac: Fraction) -> dict[str, str]:
    approx = (Decimal(frac.numerator) / Decimal(frac.denominator)).quantize(Decimal("0.000001"), rounding=ROUND_HALF_UP)
    exact_str = str(frac.numerator) if frac.denominator == 1 else f"{frac.numerator}/{frac.denominator}"
    return {"exact": exact_str, "decimal": _decimal_to_str(approx)}


def compute_statistics(numbers: list[Decimal | int | float | str]) -> dict[str, Any]:
    """Compute exact rational and rounded decimal summary statistics."""
    if not 2 <= len(numbers) <= MAX_CONTAINER_ITEMS:
        raise ValueError("between 2 and 64 numeric values required for statistics")
    fracs = [Fraction(Decimal(str(n))) for n in numbers]
    n = len(fracs)
    total = sum(fracs, Fraction(0))
    mean = total / n
    sq_diff = sum((x - mean) ** 2 for x in fracs)
    pop_var = sq_diff / n
    sample_var = sq_diff / (n - 1)
    pop_std = math.sqrt(float(pop_var))
    sample_std = math.sqrt(float(sample_var))
    return {
        "mode": "statistics",
        "values": [_decimal_to_str(Decimal(str(x))) for x in numbers],
        "count": n,
        "sum": _fraction_and_decimal(total),
        "mean": _fraction_and_decimal(mean),
        "population_variance": _fraction_and_decimal(pop_var) | {"denominator": f"N={n}"},
        "sample_variance": _fraction_and_decimal(sample_var) | {"denominator": f"n-1={n - 1}"},
        "population_std": f"{pop_std:.6f}".rstrip("0").rstrip(".") or "0",
        "sample_std": f"{sample_std:.6f}".rstrip("0").rstrip(".") or "0",
        "min": _fraction_and_decimal(min(fracs)),
        "max": _fraction_and_decimal(max(fracs)),
    }


def run_calculator(query_or_expr: str, numbers: list[Decimal | int | float | str] | None = None) -> dict[str, Any]:
    """Deterministic calculator handling explicit numbers, stats queries, or arithmetic expressions."""
    if numbers is not None:
        return compute_statistics(numbers)
    if not isinstance(query_or_expr, str) or not 1 <= len(query_or_expr) <= MAX_EXPR_CHARS * 6:
        raise ValueError("bounded calculator input required")
    if _STATS_KEYWORDS.search(query_or_expr):
        extracted = _extract_sample_numbers(query_or_expr)
        if len(extracted) >= 2:
            return compute_statistics(extracted)
    expr = _extract_arithmetic_expr(query_or_expr)
    if not expr:
        raise ValueError("no deterministic arithmetic expression or number list detected")
    if len(expr) > MAX_EXPR_CHARS:
        raise ValueError("expression exceeds maximum character limit")
    tree = ast.parse(expr, mode="eval")
    if sum(1 for _ in ast.walk(tree)) > MAX_AST_NODES:
        raise ValueError("expression AST node limit exceeded")
    val = _eval_decimal_ast(tree)
    exact_str = _decimal_to_str(val)
    return {"mode": "arithmetic", "expression": expr, "result": exact_str}


def _eval_sandbox_ast(node: ast.AST, depth: int = 0) -> Any:
    if depth > MAX_AST_DEPTH:
        raise ValueError("sandbox AST depth exceeded")
    if isinstance(node, ast.Expression):
        return _eval_sandbox_ast(node.body, depth + 1)
    if isinstance(node, ast.Constant):
        if isinstance(node.value, str) and len(node.value) > MAX_EXPR_CHARS:
            raise ValueError("string constant exceeds limit")
        if node.value is None or isinstance(node.value, (bool, int, float, str)):
            return node.value
        raise ValueError("unsupported constant type")
    if isinstance(node, (ast.Tuple, ast.List, ast.Set)):
        if len(node.elts) > MAX_CONTAINER_ITEMS:
            raise ValueError("container exceeds maximum element count")
        items = [_eval_sandbox_ast(elt, depth + 1) for elt in node.elts]
        if isinstance(node, ast.Tuple):
            return tuple(items)
        if isinstance(node, ast.List):
            return items
        return set(items)
    if isinstance(node, ast.Dict):
        if len(node.keys) > MAX_CONTAINER_ITEMS:
            raise ValueError("dict exceeds maximum item count")
        if any(k is None for k in node.keys):
            raise ValueError("dict unpacking is not allowed")
        return {
            _eval_sandbox_ast(k, depth + 1): _eval_sandbox_ast(v, depth + 1)
            for k, v in zip(node.keys, node.values)
        }
    if isinstance(node, ast.UnaryOp):
        val = _eval_sandbox_ast(node.operand, depth + 1)
        if isinstance(node.op, ast.UAdd):
            return +val
        if isinstance(node.op, ast.USub):
            return -val
        if isinstance(node.op, ast.Not):
            return not val
        raise ValueError("unsupported unary op")
    if isinstance(node, ast.BinOp):
        left = _eval_sandbox_ast(node.left, depth + 1)
        right = _eval_sandbox_ast(node.right, depth + 1)
        if isinstance(node.op, ast.Add):
            return left + right
        if isinstance(node.op, ast.Sub):
            return left - right
        if isinstance(node.op, ast.Mult):
            if isinstance(left, (str, list, tuple)) and isinstance(right, int) and right > MAX_CONTAINER_ITEMS:
                raise ValueError("sequence repetition limit exceeded")
            if isinstance(right, (str, list, tuple)) and isinstance(left, int) and left > MAX_CONTAINER_ITEMS:
                raise ValueError("sequence repetition limit exceeded")
            return left * right
        if isinstance(node.op, ast.Div):
            return left / right
        if isinstance(node.op, ast.FloorDiv):
            return left // right
        if isinstance(node.op, ast.Mod):
            return left % right
        if isinstance(node.op, ast.Pow):
            if not isinstance(right, (int, float)) or abs(right) > MAX_POW_ABS:
                raise ValueError("exponent out of bounds")
            if isinstance(left, (int, float)) and abs(left) > MAX_EXP_BASE and abs(right) > 1:
                raise ValueError("base magnitude out of bounds")
            return left ** right
        raise ValueError("unsupported binary op")
    if isinstance(node, ast.BoolOp):
        vals = [_eval_sandbox_ast(v, depth + 1) for v in node.values]
        if isinstance(node.op, ast.And):
            res: Any = True
            for v in vals:
                res = v
                if not v:
                    break
            return res
        if isinstance(node.op, ast.Or):
            res = False
            for v in vals:
                res = v
                if v:
                    break
            return res
        raise ValueError("unsupported boolean op")
    if isinstance(node, ast.Compare):
        left = _eval_sandbox_ast(node.left, depth + 1)
        for op, comp in zip(node.ops, node.comparators):
            right = _eval_sandbox_ast(comp, depth + 1)
            ok = (
                (isinstance(op, ast.Eq) and left == right)
                or (isinstance(op, ast.NotEq) and left != right)
                or (isinstance(op, ast.Lt) and left < right)
                or (isinstance(op, ast.LtE) and left <= right)
                or (isinstance(op, ast.Gt) and left > right)
                or (isinstance(op, ast.GtE) and left >= right)
                or (isinstance(op, ast.In) and left in right)
                or (isinstance(op, ast.NotIn) and left not in right)
            )
            if not ok:
                return False
            left = right
        return True
    if isinstance(node, ast.IfExp):
        return (
            _eval_sandbox_ast(node.body, depth + 1)
            if _eval_sandbox_ast(node.test, depth + 1)
            else _eval_sandbox_ast(node.orelse, depth + 1)
        )
    if isinstance(node, ast.Subscript):
        value = _eval_sandbox_ast(node.value, depth + 1)
        if isinstance(node.slice, ast.Slice):
            lower = None if node.slice.lower is None else _eval_sandbox_ast(node.slice.lower, depth + 1)
            upper = None if node.slice.upper is None else _eval_sandbox_ast(node.slice.upper, depth + 1)
            step = None if node.slice.step is None else _eval_sandbox_ast(node.slice.step, depth + 1)
            return value[slice(lower, upper, step)]
        return value[_eval_sandbox_ast(node.slice, depth + 1)]
    if isinstance(node, ast.Call):
        if not isinstance(node.func, ast.Name) or node.keywords:
            raise ValueError("unsafe_ast_node: only direct positional calls to safe builtins allowed")
        fname = node.func.id
        if fname not in _SAFE_FUNC_NAMES:
            raise ValueError(f"unsafe_ast_node: function {fname!r} is not whitelisted")
        args = [_eval_sandbox_ast(arg, depth + 1) for arg in node.args]
        fn_map = {
            "len": len,
            "sum": sum,
            "min": min,
            "max": max,
            "abs": abs,
            "round": round,
            "sorted": sorted,
            "int": int,
            "float": float,
            "str": str,
            "bool": bool,
            "list": list,
            "tuple": tuple,
            "set": set,
            "dict": dict,
            "Counter": lambda x: dict(Counter(x)),
        }
        return fn_map[fname](*args)
    if isinstance(node, ast.Name):
        if node.id in ("True", "False", "None"):
            return {"True": True, "False": False, "None": None}[node.id]
        raise ValueError(f"unsafe_ast_node: unknown identifier {node.id!r}")
    raise ValueError(f"unsafe_ast_node: {type(node).__name__} is forbidden")


def _extract_python_expr(question: str) -> str | None:
    code_block = re.search(r"```(?:python)?\s*([^`]+?)\s*```", question, re.DOTALL | re.IGNORECASE)
    if code_block:
        return code_block.group(1).strip()
    inline = re.search(r"`([^`]+)`", question)
    if inline:
        return inline.group(1).strip()
    if "\n" not in question and len(question) <= MAX_EXPR_CHARS:
        stripped = question.strip()
        try:
            ast.parse(stripped, mode="eval")
            return stripped
        except SyntaxError:
            return None
    return None


def run_python_sandbox(expr: str) -> dict[str, Any]:
    """Safely evaluate a bounded Python expression without exec/eval."""
    if not isinstance(expr, str) or not 1 <= len(expr) <= MAX_EXPR_CHARS:
        raise ValueError("expression must be 1..512 characters")
    tree = ast.parse(expr, mode="eval")
    if sum(1 for _ in ast.walk(tree)) > MAX_AST_NODES:
        raise ValueError("unsafe_ast_node: AST node limit exceeded")
    result = _eval_sandbox_ast(tree)
    if isinstance(result, set):
        result_out: Any = sorted(result, key=repr)
    elif isinstance(result, tuple):
        result_out = list(result)
    else:
        result_out = result
    return {"mode": "ast_eval", "expression": expr, "result": result_out, "result_type": type(result).__name__}


def run_console_telemetry(client: Any) -> dict[str, Any]:
    """Read bounded non-secret telemetry from /health and /v1/stats on a client."""
    if client is None or not hasattr(client, "get_json"):
        raise ValueError("client_unavailable")
    health = client.get_json("/health")
    stats = client.get_json("/v1/stats")
    if not isinstance(health, dict) or not isinstance(stats, dict):
        raise ValueError("invalid telemetry response")
    summary: dict[str, Any] = {
        "api_job_state": health.get("api_job_state", health.get("status", "unknown")),
        "status": health.get("status", "unknown"),
    }
    for key in ("model", "soc_temp_c", "pkg_temp_c", "uptime_seconds"):
        if key in health:
            summary[key] = health[key]
    for key in ("requests_total", "tokens_generated_total", "errors_total", "queue_depth"):
        if key in stats:
            summary[key] = stats[key]
    if "ts" in stats:
        summary["ts_seconds"] = stats["ts"]
    metrics = stats.get("metrics")
    if isinstance(metrics, dict):
        for mkey in ("api_finish_stop", "api_finish_length", "api_prompt_tokens", "api_completion_tokens"):
            entry = metrics.get(mkey)
            if isinstance(entry, dict) and "count" in entry:
                summary[mkey] = entry["count"]
                if mkey in ("api_finish_stop", "api_finish_length"):
                    summary[f"{mkey}_requests_count"] = entry["count"]
        tps = metrics.get("api_tokens_per_second")
        if isinstance(tps, dict) and "p50" in tps:
            summary["api_tokens_per_second_p50"] = tps["p50"]
    memory = stats.get("memory")
    if isinstance(memory, dict):
        for mem_key in ("direct_pool_total", "flexible_pool_available"):
            entry = memory.get(mem_key)
            if isinstance(entry, dict) and "bytes" in entry:
                summary[f"{mem_key}_bytes"] = entry["bytes"]
    return summary


class _DdgHtmlParser(HTMLParser):
    """Minimal stdlib-only DuckDuckGo HTML result parser."""

    def __init__(self, max_results: int = 5) -> None:
        super().__init__()
        self.max_results = max(1, min(10, int(max_results)))
        self.results: list[dict[str, str]] = []
        self._in_title = False
        self._in_snippet = False
        self._cur_title: list[str] = []
        self._cur_url: str = ""
        self._cur_snippet: list[str] = []

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        attr_map = dict(attrs)
        cls = attr_map.get("class") or ""
        if tag == "a" and "result__a" in cls:
            self._in_title = True
            self._cur_title = []
            self._cur_url = attr_map.get("href") or ""
        elif tag in ("a", "div", "span") and "result__snippet" in cls:
            self._in_snippet = True
            self._cur_snippet = []

    def handle_endtag(self, tag: str) -> None:
        if tag == "a" and self._in_title:
            self._in_title = False
        elif self._in_snippet and tag in ("a", "div", "span"):
            self._in_snippet = False
            title = " ".join("".join(self._cur_title).split())
            snippet = " ".join("".join(self._cur_snippet).split())
            url = self._cur_url.strip()
            if title and url and len(self.results) < self.max_results:
                self.results.append({"title": title, "url": url, "snippet": snippet})
            self._cur_title = []
            self._cur_url = ""
            self._cur_snippet = []

    def handle_data(self, data: str) -> None:
        if self._in_title:
            self._cur_title.append(data)
        elif self._in_snippet:
            self._cur_snippet.append(data)


def parse_duckduckgo_html(html: str, max_results: int = 5) -> list[dict[str, str]]:
    """Extract bounded title/url/snippet records from DuckDuckGo HTML markup."""
    if not isinstance(html, str) or not html:
        return []
    parser = _DdgHtmlParser(max_results=max_results)
    parser.feed(html)
    parser.close()
    return parser.results


def run_web_search(
    query: str, max_results: int = 5, fetcher: Any = None
) -> dict[str, Any]:
    """Keyless DuckDuckGo HTML web search (only invoked after FirewallPolicy approval)."""
    if not isinstance(query, str) or not 1 <= len(query.strip()) <= 256:
        raise ValueError("bounded web_search query (1..256 chars) required")
    clean_q = query.strip()
    url = "https://html.duckduckgo.com/html/?q=" + urllib.parse.quote_plus(clean_q)
    if callable(fetcher):
        html = fetcher(url)
    else:
        req = urllib.request.Request(
            url,
            headers={"User-Agent": "GarlicLLM-SearchBridge/1.0"},
        )
        with urllib.request.urlopen(req, timeout=8) as resp:
            html = resp.read().decode("utf-8", errors="replace")
    results = parse_duckduckgo_html(str(html), max_results=max_results)
    return {
        "mode": "duckduckgo_html",
        "query": clean_q,
        "count": len(results),
        "results": results,
    }


def format_tool_block(execution: dict[str, Any]) -> str:
    """Format an allowed deterministic tool output for bounded prompt injection."""
    if not execution.get("allowed"):
        return ""
    body = {
        "tool": execution["tool_name"],
        "target": execution["target"],
        "output": execution["output"],
    }
    return redact_text(json.dumps(body, ensure_ascii=False))


class FirewallToolRuntime:
    """Fail-closed runtime executing deterministic host tools behind a FirewallPolicy."""

    def __init__(
        self,
        policy: FirewallPolicy | None = None,
        audit_path: Path | str | None = None,
        extra_secrets: tuple[str, ...] = (),
    ) -> None:
        self.policy = policy if policy is not None else FirewallPolicy()
        self.audit_path = Path(audit_path) if audit_path is not None else None
        self.extra_secrets = tuple(extra_secrets) + tuple(getattr(self.policy, "redact_patterns", ()))
        self.audit_log: list[dict[str, Any]] = []

    def _record(
        self,
        principal: str,
        capability: str,
        target: str,
        allowed: bool,
        reason: str,
        quota_remaining: int,
        raw_input: str,
        raw_output: str,
        started: float,
    ) -> None:
        entry = {
            "seq": len(self.audit_log) + 1,
            "principal": principal,
            "capability": capability,
            "target": target,
            "allowed": allowed,
            "reason": reason,
            "quota_remaining": quota_remaining,
            "input_summary": redact_text(raw_input, self.extra_secrets)[:MAX_AUDIT_SUMMARY],
            "output_summary": redact_text(raw_output, self.extra_secrets)[:MAX_AUDIT_SUMMARY],
            "elapsed_us": int((time.monotonic() - started) * 1_000_000),
        }
        self.audit_log.append(entry)
        if self.audit_path is not None:
            self.audit_path.parent.mkdir(parents=True, exist_ok=True)
            with self.audit_path.open("a", encoding="utf-8") as fh:
                fh.write(json.dumps(entry, ensure_ascii=False) + "\n")

    def execute(
        self,
        principal: str,
        tool_name: str,
        target: str,
        payload: dict[str, Any] | str | None = None,
        client: Any = None,
    ) -> dict[str, Any]:
        """Check firewall permission and quota, then execute a supported deterministic tool."""
        started = time.monotonic()
        capability = tool_name if tool_name.startswith("tool:") else f"tool:{tool_name}"
        short_name = capability.split(":", 1)[1]
        raw_input = json.dumps(payload, ensure_ascii=False) if isinstance(payload, dict) else str(payload or "")
        allowed, reason, quota_remaining = self.policy.check_and_consume(principal, capability, target)
        if not allowed:
            self._record(principal, capability, target, False, reason, quota_remaining, raw_input, reason, started)
            return {
                "status": "denied",
                "allowed": False,
                "reason": reason,
                "principal": principal,
                "capability": capability,
                "tool_name": short_name,
                "target": target,
                "quota_remaining": quota_remaining,
                "output": None,
                "formatted_block": "",
            }

        try:
            if short_name == "calculator":
                if isinstance(payload, dict):
                    out = run_calculator(str(payload.get("expr") or payload.get("query") or ""), payload.get("numbers"))
                else:
                    out = run_calculator(raw_input)
            elif short_name == "python_sandbox":
                expr = payload.get("expr", "") if isinstance(payload, dict) else raw_input
                out = run_python_sandbox(str(expr))
            elif short_name == "console_telemetry":
                out = run_console_telemetry(client)
            elif short_name == "web_search":
                q = payload.get("query", "") if isinstance(payload, dict) else raw_input
                max_res = int(payload.get("max_results", 5)) if isinstance(payload, dict) else 5
                out = run_web_search(str(q), max_results=max_res, fetcher=client)
            else:
                raise ValueError(f"unknown tool: {short_name}")
        except ValueError as exc:
            err_msg = redact_text(str(exc), self.extra_secrets)
            err_code = "unsafe_ast_node" if "unsafe_ast_node" in err_msg else "tool_error"
            self._record(principal, capability, target, False, err_code, quota_remaining, raw_input, err_msg, started)
            return {
                "status": "error",
                "allowed": False,
                "reason": f"{err_code}: {err_msg}",
                "principal": principal,
                "capability": capability,
                "tool_name": short_name,
                "target": target,
                "quota_remaining": quota_remaining,
                "output": None,
                "formatted_block": "",
            }

        redacted_json = redact_text(json.dumps(out, ensure_ascii=False), self.extra_secrets)
        clean_out = json.loads(redacted_json)
        res = {
            "status": "ok",
            "allowed": True,
            "reason": reason,
            "principal": principal,
            "capability": capability,
            "tool_name": short_name,
            "target": target,
            "quota_remaining": quota_remaining,
            "output": clean_out,
            "formatted_block": "",
        }
        res["formatted_block"] = format_tool_block(res)
        self._record(principal, capability, target, True, reason, quota_remaining, raw_input, redacted_json, started)
        return res

    def execute_for_query(
        self,
        principal: str,
        question: str,
        routing: dict[str, Any] | None = None,
        client: Any = None,
    ) -> dict[str, Any]:
        """Infer a deterministic tool request from router metadata or explicit stats/math inputs."""
        route = routing.get("route") if isinstance(routing, dict) else None
        suggestion = routing.get("tool_suggestion") if isinstance(routing, dict) else None

        if route == "tool_advisory" and suggestion == "console_telemetry":
            return self.execute(principal, "console_telemetry", "ps4:health_stats", {"query": question}, client=client)

        if route == "tool_advisory" and suggestion == "python_sandbox":
            expr = _extract_python_expr(question)
            if expr is None:
                return {"status": "skipped", "allowed": False, "reason": "no_sandbox_expression", "formatted_block": ""}
            return self.execute(principal, "python_sandbox", "sandbox:ast_eval", {"expr": expr}, client=client)

        is_stats_question = bool(_STATS_KEYWORDS.search(question) and len(_extract_sample_numbers(question)) >= 2)
        if suggestion == "calculator" or is_stats_question or (
            route != "abstain_missing_data" and _CALC_KEYWORDS.search(question) and _extract_arithmetic_expr(question)
        ):
            target = "math:stats" if is_stats_question else "math:arithmetic"
            return self.execute(principal, "calculator", target, {"query": question}, client=client)

        return {"status": "skipped", "allowed": False, "reason": "no_tool_requested", "formatted_block": ""}


def selftest() -> dict[str, Any]:
    """Run deterministic self-checks covering firewall, quotas, redaction, and all 3 tools."""
    class _FakeClient:
        def get_json(self, path: str) -> dict[str, Any]:
            if path == "/health":
                return {"status": "ok", "api_job_state": "idle", "soc_temp_c": 51.0}
            if path == "/v1/stats":
                return {"requests_total": 7, "tokens_generated_total": 340, "errors_total": 0}
            raise ValueError(path)

    empty_rt = FirewallToolRuntime(FirewallPolicy())
    denied = empty_rt.execute("assistant", "calculator", "math:arithmetic", "2+2")
    assert denied["status"] == "denied" and denied["reason"] == "default_deny" and not denied["allowed"]

    policy = FirewallPolicy.from_text(
        "\n".join(
            [
                "allow assistant tool:calculator math:* 2",
                "allow assistant tool:python_sandbox sandbox:ast_eval 2",
                "allow assistant tool:console_telemetry ps4:health_stats 1",
                "deny untrusted_mod tool:* *",
            ]
        )
    )
    rt = FirewallToolRuntime(policy, extra_secrets=("topsecret_12345678",))

    stats_res = rt.execute(
        "assistant",
        "calculator",
        "math:stats",
        {"query": "¿Cuál es la diferencia entre varianza muestral y varianza poblacional para 1, 3 y 5?"},
    )
    assert stats_res["allowed"] and stats_res["quota_remaining"] == 1
    assert stats_res["output"]["mean"]["exact"] == "3"
    assert stats_res["output"]["sample_variance"]["exact"] == "4"
    assert stats_res["output"]["population_variance"]["exact"] == "8/3"

    arith_res = rt.execute("assistant", "calculator", "math:arithmetic", "100 * (1 + 0.05)**3")
    assert arith_res["allowed"] and arith_res["quota_remaining"] == 0
    assert arith_res["output"]["result"] == "115.7625"

    exhausted = rt.execute("assistant", "calculator", "math:arithmetic", "1+1")
    assert not exhausted["allowed"] and exhausted["reason"] == "quota_exhausted"

    sb_ok = rt.execute("assistant", "python_sandbox", "sandbox:ast_eval", {"expr": "sum([1, 3, 5]) / len([1, 3, 5])"})
    assert sb_ok["allowed"] and sb_ok["output"]["result"] == 3.0

    sb_bad = rt.execute("assistant", "python_sandbox", "sandbox:ast_eval", {"expr": "__import__('os').system('id')"})
    assert not sb_bad["allowed"] and "unsafe_ast_node" in sb_bad["reason"]

    tele = rt.execute("assistant", "console_telemetry", "ps4:health_stats", client=_FakeClient())
    assert tele["allowed"] and tele["output"]["soc_temp_c"] == 51.0

    assert "<redacted>" in redact_text("Bearer tok_abcd12345678 topsecret_12345678", ("topsecret_12345678",))
    assert rt.execute("untrusted_mod", "calculator", "math:arithmetic", "1+1")["reason"] == "explicit_deny"

    return {
        "selftest": "pass",
        "checks": 8,
        "audit_entries": len(rt.audit_log),
        "sample_variance_1_3_5": stats_res["output"]["sample_variance"]["exact"],
        "population_variance_1_3_5": stats_res["output"]["population_variance"]["exact"],
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--selftest", action="store_true", help="Run built-in deterministic verification checks")
    args = parser.parse_args()
    if args.selftest:
        print(json.dumps(selftest(), ensure_ascii=False, indent=2))
        return 0
    parser.print_help()
    return 1


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""F0 evaluation of P3-13 (docs/design/P3-13-capas-en-bucle-F0.md): GSM8K accuracy with a block of middle layers run
T = 1, 2, 3 times (the "loop" field of /v1/chat/completions; needs the LOOP-EXP build of the app).

Every question is asked at every T in turn (question i: T=1, T=2, T=3; then question i+1) so thermal drift hits all of
them alike. Greedy (temperature 0), fixed seed, no streaming. Prompt (English): system "Solve step by step, briefly.
End with a line 'Answer: <number>'.", user = the question. The server gives no tok/s or TTFT, so both are measured
here: latency is the whole request (prefill + decode), tok/s = completion_tokens / latency, and "ttft" is that latency
for a non-streamed reply (reported as latency).

Run: python pc/loop_eval.py --base-url http://<console-ip>:8080 --gsm8k <test.jsonl> --key-file <api-key.txt> --out build/loop_eval.json [--n 100] [--passes 1,2,3] [--resume]
     python pc/loop_eval.py --selftest
Standard library only. The API key is never printed.
"""

import argparse
import json
import math
import os
import re
import statistics
import sys
import time
import urllib.error
import urllib.request
from decimal import Decimal, InvalidOperation
from pathlib import Path

SYSTEM_PROMPT = "Solve step by step, briefly. End with a line 'Answer: <number>'."
DEFAULT_GSM8K = None   # (required: --gsm8k <path to GSM8K test.jsonl>)
NUM_RE = re.compile(r"-?\$?\s?-?\d[\d,]*(?:\.\d+)?|-?\.\d+")
MARK_RE = re.compile(r"(?:respuesta|answer)\s*[:=]", re.I)


class Abort(Exception):
    pass


# ---------------------------------------------------------------- pure functions

def strip_think(text):
    """Removes a <think>...</think> block (an unclosed one swallows the rest: no answer was reached)."""
    text = text or ""
    text = re.sub(r"<think>.*?</think>", "", text, flags=re.S)
    return re.sub(r"<think>.*\Z", "", text, flags=re.S).strip()


def normalize_number(s):
    """'$1,234.50' -> '1234.5', '18.0' -> '18', '-3' -> '-3'; None if it is not a number."""
    if s is None:
        return None
    s = s.replace(",", "").replace("$", "").replace(" ", "").strip().rstrip(".")
    try:
        d = Decimal(s)
    except InvalidOperation:
        return None
    if not d.is_finite():
        return None
    if d == d.to_integral_value():
        return str(int(d))
    return format(d.normalize(), "f")


def extract_answer(text):
    """The number after the last 'Respuesta:'/'Answer:' if there is one, else the last number of the text."""
    text = strip_think(text)
    marks = list(MARK_RE.finditer(text))
    if marks:
        m = NUM_RE.search(text[marks[-1].end():].split("\n", 1)[0])
        if m:
            return normalize_number(m.group(0))
    nums = NUM_RE.findall(text)
    return normalize_number(nums[-1]) if nums else None


def gold_answer(answer_field):
    """What follows '#### ' in a GSM8K answer."""
    m = re.search(r"####\s*(.+)", answer_field or "")
    return normalize_number(m.group(1).strip()) if m else None


def wilson(k, n, z=1.96):
    if n <= 0:
        return (0.0, 0.0)
    p = k / n
    d = 1 + z * z / n
    c = (p + z * z / (2 * n)) / d
    h = z * math.sqrt(p * (1 - p) / n + z * z / (4 * n * n)) / d
    return (max(0.0, c - h), min(1.0, c + h))


def mcnemar_exact(b, c):
    """Two-sided exact binomial p for b, c discordant pairs."""
    n = b + c
    if n == 0:
        return 1.0
    tail = sum(math.comb(n, i) for i in range(min(b, c) + 1)) / 2 ** n
    return min(1.0, 2 * tail)


def schedule(n, passes):
    """Interleaved order: (question 0, T1), (0, T2), (0, T3), (1, T1), ..."""
    return [(i, t) for i in range(n) for t in passes]


def pending(n, passes, items, alpha=None, euler=False):
    """The schedule minus what --out already holds without an error (errored items are retried). Only items of the same
    alpha count (F0b: alpha None = the field is not sent) and the same euler (F0c; absent = False): a file is never
    completed with another alpha's or mode's items."""
    done = {(it["idx"], it["passes"]) for it in items
            if not it.get("error") and it.get("alpha") == alpha and bool(it.get("euler")) == euler}
    return [(i, t) for (i, t) in schedule(n, passes) if (i, t) not in done]


def summarize(items, passes, base=None):
    """Per-T table and paired comparisons against T=base (the first pass count)."""
    base = base if base is not None else passes[0]
    ok = [it for it in items if not it.get("error")]
    by = {t: {it["idx"]: it for it in ok if it["passes"] == t} for t in passes}
    per_t = {}
    for t in passes:
        its = list(by[t].values())
        k = sum(1 for it in its if it["correct"])
        lo, hi = wilson(k, len(its))
        tps = [it["tok_per_s"] for it in its if it.get("tok_per_s")]
        lat = [it["latency_s"] for it in its if it.get("latency_s") is not None]
        per_t[str(t)] = {"n": len(its), "correct": k, "accuracy": (k / len(its)) if its else None,
                         "wilson95": [lo, hi], "tok_per_s_median": statistics.median(tps) if tps else None,
                         "latency_s_median": statistics.median(lat) if lat else None,
                         "errors": sum(1 for it in items if it.get("error") and it["passes"] == t)}
    paired = {}
    for t in passes:
        if t == base:
            continue
        common = sorted(set(by[base]) & set(by[t]))
        gains = sum(1 for i in common if by[t][i]["correct"] and not by[base][i]["correct"])
        losses = sum(1 for i in common if by[base][i]["correct"] and not by[t][i]["correct"])
        paired[f"T{t}_vs_T{base}"] = {"pairs": len(common), "wins": gains, "losses": losses,
                                      "p_mcnemar": mcnemar_exact(gains, losses)}
    return {"per_t": per_t, "paired": paired}


def format_summary(s):
    def f(x, d=2):
        return "-" if x is None else f"{x:.{d}f}"
    lines = ["T   acc (x/N)        Wilson 95%        tok/s med  latency med (s)  errors"]
    for t, r in s["per_t"].items():
        lo, hi = r["wilson95"]
        lines.append(f"{t:<3} {r['correct']:>3}/{r['n']:<4} {f(r['accuracy'], 3):>6}  [{lo:.3f}, {hi:.3f}]  "
                     f"{f(r['tok_per_s_median']):>9}  {f(r['latency_s_median'], 1):>15}  {r['errors']:>6}")
    for name, r in s["paired"].items():
        lines.append(f"{name}: {r['pairs']} pairs, wins {r['wins']}, losses {r['losses']}, McNemar exact p = {r['p_mcnemar']:.4f}")
    return "\n".join(lines)


# ---------------------------------------------------------------- network

def load_key(key_file):
    if key_file and Path(key_file).is_file():
        v = Path(key_file).read_text(encoding="utf-8").strip()
        if v:
            return v
    v = os.environ.get("GARLIC_API_KEY", "").strip()
    if v:
        return v
    raise SystemExit("API key not found; pass --key-file or set GARLIC_API_KEY")


def ask(base_url, key, question, loop, max_tokens, seed, timeout=900, busy_retries=120, busy_wait=5.0, sleep=time.sleep):
    """One request. Returns the item fields; raises Abort on loop_unavailable. 503 busy is retried with a wait."""
    body = json.dumps({"messages": [{"role": "system", "content": SYSTEM_PROMPT}, {"role": "user", "content": question}],
                       "max_tokens": max_tokens, "temperature": 0, "seed": seed, "stream": False, "loop": loop}).encode()
    url = base_url.rstrip("/") + "/v1/chat/completions"
    t0 = time.monotonic()
    for attempt in range(busy_retries + 1):
        req = urllib.request.Request(url, data=body, method="POST",
                                     headers={"Content-Type": "application/json", "Authorization": f"Bearer {key}"})
        try:
            with urllib.request.urlopen(req, timeout=timeout) as r:
                data = json.loads(r.read().decode("utf-8"))
            break
        except urllib.error.HTTPError as e:
            raw = e.read().decode("utf-8", "replace")
            try:
                code = (json.loads(raw).get("error") or {}).get("code")
            except (ValueError, AttributeError):
                code = None
            if e.code == 400 and code == "loop_unavailable":
                raise Abort("loop_unavailable: la app instalada no es el build LOOP-EXP") from None
            if e.code == 503 and attempt < busy_retries:
                sleep(min(busy_wait * (attempt + 1), 30.0))
                continue
            return {"error": f"HTTP {e.code} {code or ''}".strip(), "http_status": e.code, "error_code": code,
                    "latency_s": round(time.monotonic() - t0, 3)}
        except (urllib.error.URLError, OSError, ValueError) as e:
            return {"error": f"connection: {type(e).__name__}", "latency_s": round(time.monotonic() - t0, 3)}
    dt = max(1e-4, time.monotonic() - t0)
    ch = (data.get("choices") or [{}])[0]
    ctok = int((data.get("usage") or {}).get("completion_tokens") or 0)
    return {"content": (ch.get("message") or {}).get("content") or "", "finish_reason": ch.get("finish_reason"),
            "completion_tokens": ctok, "latency_s": round(dt, 3), "tok_per_s": round(ctok / dt, 3) if ctok else None}


def loop_field(start, end, passes, alpha=None, euler=False):
    """The "loop" object of a request; alpha (F0b) is only sent when given (None = the field is left out), euler (F0c,
    damped Euler: the server then defaults alpha to 1/passes) only when set."""
    loop = {"start": start, "end": end, "passes": passes}
    if alpha is not None:
        loop["alpha"] = alpha
    if euler:
        loop["euler"] = True
    return loop


def alpha_arg(text):
    a = float(text)
    if not 0.0 < a <= 1.0:
        raise argparse.ArgumentTypeError("alpha must satisfy 0 < alpha <= 1")
    return a


def load_gsm8k(path, n):
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            if line.strip():
                row = json.loads(line)
                out.append({"question": row["question"], "gold": gold_answer(row["answer"])})
                if len(out) >= n:
                    break
    return out


def save(path, doc):
    tmp = str(path) + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(doc, f, indent=1)
    os.replace(tmp, path)


def run(args):
    passes = [int(x) for x in args.passes.split(",")]
    qs = load_gsm8k(args.gsm8k, args.n)
    out = Path(args.out)
    meta = {"base_url": args.base_url, "n": len(qs), "passes": passes, "start": args.start, "end": args.end,
            "max_tokens": args.max_tokens, "seed": args.seed, "system_prompt": SYSTEM_PROMPT, "alpha": args.alpha,
            "euler": args.euler}
    items = []
    if args.resume and out.is_file():
        prev = json.loads(out.read_text(encoding="utf-8"))
        if (prev.get("meta") or {}).get("alpha") != args.alpha:   # (a file without the key was made without alpha)
            raise Abort(f"--resume: {out} was made with alpha={(prev.get('meta') or {}).get('alpha')}, this run uses "
                        f"alpha={args.alpha}; use another --out")
        if bool((prev.get("meta") or {}).get("euler")) != args.euler:   # (a file without the key was made without euler)
            raise Abort(f"--resume: {out} was made with euler={bool((prev.get('meta') or {}).get('euler'))}, this run "
                        f"uses euler={args.euler}; use another --out")
        items = prev.get("items", [])
    key = load_key(args.key_file)
    todo = pending(len(qs), passes, items, args.alpha, args.euler)
    print(f"{len(todo)} requests pending ({len(items)} already in {out})", flush=True)
    for i, t in todo:
        res = ask(args.base_url, key, qs[i]["question"], loop_field(args.start, args.end, t, args.alpha, args.euler),
                  args.max_tokens, args.seed)
        items = [it for it in items if not (it["idx"] == i and it["passes"] == t)]
        item = {"idx": i, "passes": t, "alpha": args.alpha, "euler": args.euler, "gold": qs[i]["gold"]}
        if "error" in res:
            item.update(res, correct=False, pred=None)
        else:
            pred = extract_answer(res["content"])
            item.update(res, pred=pred, correct=pred is not None and pred == qs[i]["gold"])
        items.append(item)
        save(out, {"meta": meta, "items": items})
        print(f"q{i} T={t}: pred={item.get('pred')} gold={item['gold']} "
              f"{'ok' if item['correct'] else item.get('error', 'wrong')}", flush=True)
    summary = summarize(items, passes)
    save(out, {"meta": meta, "items": items, "summary": summary})
    print(format_summary(summary))


# ---------------------------------------------------------------- selftest (no network)

def selftest():
    assert extract_answer("so 5+3=8\nAnswer: $1,234.50") == "1234.5"
    assert extract_answer("Respuesta: 18.0") == "18"
    assert extract_answer("<think>Answer: 3</think>we get 4 then 7") == "7"
    assert extract_answer("<think>Answer: 3 unfinished") is None
    assert extract_answer("Answer: 3\nAnswer: -12") == "-12"
    assert extract_answer("no digits") is None
    assert gold_answer("a\n#### 1,000") == "1000" and gold_answer("x") is None
    assert normalize_number("0.50") == "0.5" and normalize_number("abc") is None
    assert wilson(0, 0) == (0.0, 0.0)
    lo, hi = wilson(50, 100)
    assert abs(lo - 0.4038) < 1e-3 and abs(hi - 0.5962) < 1e-3
    assert mcnemar_exact(0, 0) == 1.0 and abs(mcnemar_exact(0, 10) - 2 / 1024) < 1e-12 and mcnemar_exact(5, 5) == 1.0
    assert loop_field(12, 23, 2) == {"start": 12, "end": 23, "passes": 2}
    assert loop_field(12, 23, 2, 0.5) == {"start": 12, "end": 23, "passes": 2, "alpha": 0.5}
    assert loop_field(12, 23, 3, euler=True) == {"start": 12, "end": 23, "passes": 3, "euler": True}
    assert loop_field(12, 23, 3, 0.5, True) == {"start": 12, "end": 23, "passes": 3, "alpha": 0.5, "euler": True}
    assert alpha_arg("0.25") == 0.25 and alpha_arg("1") == 1.0
    for bad in ("0", "-0.5", "1.5", "nan"):
        try:
            alpha_arg(bad)
            raise AssertionError(bad)
        except argparse.ArgumentTypeError:
            pass
    assert schedule(2, [1, 2]) == [(0, 1), (0, 2), (1, 1), (1, 2)]
    items = [{"idx": 0, "passes": 1, "correct": True}, {"idx": 0, "passes": 2, "error": "HTTP 500"}]
    assert pending(2, [1, 2], items) == [(0, 2), (1, 1), (1, 2)]
    items_a = [{"idx": 0, "passes": 1, "alpha": 0.5}, {"idx": 0, "passes": 2, "alpha": 0.5}]
    assert pending(1, [1, 2], items_a, 0.5) == [] and pending(1, [1, 2], items_a, 0.25) == [(0, 1), (0, 2)]
    assert pending(1, [1, 2], items_a) == [(0, 1), (0, 2)]   # (no alpha: another run)
    assert pending(1, [1, 2], items_a, 0.5, True) == [(0, 1), (0, 2)]   # (euler: another run)
    items_e = [{"idx": 0, "passes": 2, "alpha": None, "euler": True}]
    assert pending(1, [2], items_e, None, True) == [] and pending(1, [2], items_e) == [(0, 2)]
    its = [{"idx": i, "passes": 1, "correct": i < 6, "tok_per_s": 4.0, "latency_s": 10.0} for i in range(10)]
    its += [{"idx": i, "passes": 2, "correct": i < 2, "tok_per_s": 3.0, "latency_s": 20.0} for i in range(10)]
    s = summarize(its, [1, 2])
    assert s["per_t"]["1"]["correct"] == 6 and s["paired"]["T2_vs_T1"] == {"pairs": 10, "wins": 0, "losses": 4,
                                                                          "p_mcnemar": mcnemar_exact(0, 4)}
    assert "McNemar" in format_summary(s)
    print("loop_eval selftest OK")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--base-url", help="e.g. http://<console-ip>:8080")
    ap.add_argument("--key-file")
    ap.add_argument("--gsm8k", help="GSM8K test.jsonl (openai/grade-school-math)")
    ap.add_argument("--n", type=int, default=100)
    ap.add_argument("--passes", default="1,2,3")
    ap.add_argument("--start", type=int, default=12)
    ap.add_argument("--end", type=int, default=23)
    ap.add_argument("--alpha", type=alpha_arg, default=None,
                    help="F0b: mixing scalar of the extra passes, 0 < alpha <= 1 (default: the field is not sent = F0)")
    ap.add_argument("--euler", action="store_true",
                    help="F0c: damped Euler, every pass (the first too) mixes with alpha (default 1/passes on the server)")
    ap.add_argument("--max-tokens", type=int, default=512)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--out", default="build/loop_eval.json")
    ap.add_argument("--resume", action="store_true")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()
    if args.selftest:
        return selftest()
    if not args.base_url or not args.gsm8k:
        ap.error("--base-url and --gsm8k are required")
    try:
        run(args)
    except Abort as e:
        sys.exit(f"ABORT: {e}")


if __name__ == "__main__":
    main()

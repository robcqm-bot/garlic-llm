#!/usr/bin/env python3
"""Probe: does an API request reuse a prompt prefix after the console UI used the engine in between?

chat/api_run.inc keeps the ids of the last API conversation (api_live_ids) and, when the next request extends them,
prefills only the new tail. Only api_run.inc invalidates that record; the console chat (main_chat_ui.inc) and the
voice path (voice_tts.inc, which lends the KV memory) run the same engine without touching it. If so, a request that
extends the previous one continues from a state the UI overwrote.

Steps (greedy, temperature 0):
  1. A, then B = A + reply + follow-up: the reference answer to B (and a cache hit is expected).
  2. A, then B again with nothing in between: must equal step 1 (determinism control).
  3. A, then the operator uses the console chat once (asks anything there), then B.
Verdict: CONFIRMED if step 3 hits the cache and B differs from the reference; NOT REPRODUCED if it equals it;
INCONCLUSIVE if B never hits the cache or the control is not deterministic.

  python pc/probe_prefix_reuse.py [all|prime|finish] [--base-url URL] [--key-file F]   (prime, use the console chat, finish)
Exit: 0 not reproduced, 1 confirmed, 2 inconclusive / unreachable. The key is never printed."""
import argparse
import json
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from console_regression import DEFAULT_BASE_URL, DEFAULT_KEY_FILE, Api, read_key  # noqa: E402

QUESTION = "Responde con una sola palabra: ¿de qué color es una hoja de pasto?"
FOLLOW = "Ahora escribe tres palabras que rimen con la palabra que respondiste."


def find_counter(node, name):
    """The value of `name` anywhere in the stats JSON (0 if absent)."""
    if isinstance(node, dict):
        for k, v in node.items():
            if k == name:   # telemetry counters are {"count": N}
                return v.get("count", 0) if isinstance(v, dict) else v
            got = find_counter(v, name)
            if got:
                return got
    elif isinstance(node, list):
        for v in node:
            got = find_counter(v, name)
            if got:
                return got
    return 0


def hits(api):
    st, js = api.call("GET", "/v1/stats")
    if st != 200:
        raise SystemExit(f"/v1/stats -> {st}")
    return find_counter(js, "api_prompt_cache_hits")


def ask(api, messages, max_tokens, busy_wait=300):
    """Greedy completion; waits out 503 "busy" (another client) for up to busy_wait seconds."""
    deadline = time.monotonic() + busy_wait
    while True:
        st, js = api.call("POST", "/v1/chat/completions",
                          {"messages": messages, "max_tokens": max_tokens, "temperature": 0.0, "stream": False})
        if st != 503 or time.monotonic() > deadline:
            break
        time.sleep(5)
    if st != 200 or not js:
        raise SystemExit(f"chat -> {st} {json.dumps(js)[:200] if js else ''}")
    return js["choices"][0]["message"].get("content") or ""


def pair(api):
    """A then B; returns (B's answer, cache hits during B)."""
    a_msgs = [{"role": "user", "content": QUESTION}]
    ra = ask(api, a_msgs, 16)
    h0 = hits(api)
    rb = ask(api, a_msgs + [{"role": "assistant", "content": ra}, {"role": "user", "content": FOLLOW}], 48)
    return rb, hits(api) - h0, a_msgs, ra


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("phase", nargs="?", choices=("all", "prime", "finish"), default="all",
                    help="all = steps 1-3 interactively; prime = steps 1-2 + A of step 3, then stop so the operator "
                         "uses the console chat; finish = B of step 3 and the verdict")
    ap.add_argument("--base-url", default=DEFAULT_BASE_URL)
    ap.add_argument("--key-file", default=str(DEFAULT_KEY_FILE))
    ap.add_argument("--state", default=str(Path(__file__).resolve().parent.parent / "build" / "probe-prefix-reuse.json"))
    a = ap.parse_args(argv)
    api = Api(a.base_url, read_key(a.key_file), timeout=300)
    a_msgs = [{"role": "user", "content": QUESTION}]
    state = Path(a.state)
    if a.phase == "finish":
        if not state.is_file():
            print(f"no state file {state}: run `prime` first")
            return 2
        s = json.loads(state.read_text(encoding="utf-8"))
        ref, ra = s["ref"], s["ra"]
    else:
        try:
            ref, h1, _, _ = pair(api)
            ctl, h2, _, _ = pair(api)
        except OSError as e:
            print(f"console unreachable: {e}")
            return 2
        print(f"1 reference : hit={h1} B={ref!r}")
        print(f"2 control   : hit={h2} B={ctl!r}")
        if not h1 or ctl != ref:
            print("INCONCLUSIVE: " + ("B never reused the prefix" if not h1 else "greedy output not deterministic"))
            return 2
        ra = ask(api, a_msgs, 16)
        if a.phase == "prime":
            state.parent.mkdir(parents=True, exist_ok=True)
            state.write_text(json.dumps({"ref": ref, "ra": ra}, ensure_ascii=False), encoding="utf-8")
            print("primed: now ask any question in the console chat, wait for the reply, then run `finish`")
            return 0
        input("3: en la consola, escribe una pregunta cualquiera en el chat, espera la respuesta y pulsa Enter aquí... ")
    h0 = hits(api)
    rb = ask(api, a_msgs + [{"role": "assistant", "content": ra}, {"role": "user", "content": FOLLOW}], 48)
    h3 = hits(api) - h0
    print(f"3 after UI  : hit={h3} B={rb!r}")
    if not h3:
        print("NOT REPRODUCED: the cache was not reused after the UI (something invalidates it)")
        return 0
    if rb != ref:
        print("CONFIRMED: B reused a prefix the console UI overwrote (answer differs from the reference)")
        return 1
    print("NOT REPRODUCED: reused, but the answer matches the reference")
    return 0


if __name__ == "__main__":
    sys.exit(main())

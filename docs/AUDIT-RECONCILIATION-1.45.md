# Reconciliation of the 2026-11-21 audit against 1.45

Reviewed 2026-11-21 against HEAD `bd9761e`; `build_chat.py` declares 1.45.
Scope: README, findings, five proposed patches and two reproducers in
`docs/audit-2026-11-21/`. Those external artifacts remain unchanged and untracked,
as requested by their README. This note records their current disposition.

| Finding | Current disposition | Implementation and regression |
|---|---|---|
| GL-01: long pre-token loses its tail | Fixed in `00aa2d8` | `chat/tokenizer.c`, `tests/tokenizer_test.c`: lengths 511/512/513/600/15000, UTF-8, merges, heap failure and output bounds. The delivered patch is historical; its OOM fallback is not the current implementation. |
| GL-02: LoRA fallback Content-Length | Fixed in `00aa2d8` | `chat/main.c` calls `api_reply_control` in `chat/api.c`; stack header uses actual body length, including static OOM body. `tests/api_server_test.c` checks lengths and JSON for 200/409/OOM replies. |
| GL-03: parse-pool OOM classification | Fixed in `00aa2d8` | `chat/api.c` rejects failed pool allocations with 500/out_of_memory. Server regression injects allocation failure for chat and LoRA; malformed input remains 400. The parser itself does not allocate the pool. |
| GL-04: name validation after filesystem access | Fixed in `00aa2d8` | `chat/lora_files.inc` validates before stat/read. `tests/lora_files_test.c` asserts zero filesystem calls for invalid names. |
| GL-05: unchecked snprintf length | Fixed in `00aa2d8` | `reply` rejects negative or truncated header lengths before sending. Server regression supplies an oversized reason. Original reachability was latent. |
| GL-06: observer startup consumes health budget | Fixed in `03e9f40` | `pc/bench.py` separates startup/exchange budgets, captures an absolute deadline on ready, checks exit status and cleans up process/thread/pipes. Real loopback selftest plus `tests/bench_observer_test.py` cover timeout and failure paths. |

No finding in this report requires another production-code change in 1.45.
Patch 0005 is committed and further hardened; statements that it is uncommitted
describe the original audit snapshot. Likewise, the report's lack of SDK/build
evidence is a limit of that audit, not the current project: s053 records a
successful 1.45 ELF/PKG build. No new console build is needed for this documentation
change. No PS4 runtime validation is inferred.

Independent read-only review confirmed all six dispositions and ran the observer
failure-path suite (4 tests passed). Current full-suite results and limitations
are recorded in `todo+s054.md`. Historical build/package hashes remain in s053.

Reusable lesson: retain immutable audit evidence, but reconcile each finding
against a named version and its regression before applying historical patches.
Future review should start with this table and only reopen a finding with new
reproduction evidence; host results do not establish PS4/GPU behavior.

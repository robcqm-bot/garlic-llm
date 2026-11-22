# GPU lifetime 1.49 — host record (s058)

Author: GLM Starter (implementation dispatches) · Verifier: root Codex (independent rebuilds/witnesses + this record).
Date: 2026-11-22. Host only. **No hardware trigger or corruption was measured; no semantic quality or performance
claims.** Hashes identify bytes only — no authenticity or GPU-proof inference. Machine receipt:
`docs/validation/gpu-lifetime-1.49-host.json` (schema 1).

## Source problem and result

`submit_go` arms `gpu_pending` before `sceGnmSubmitCommandBuffers` (engine.c:1063); only an observed end-of-pipe
label clears it (engine.c:1093). A post-arm refusal or 10 s timeout leaves it set — the GPU may still own the
command buffer, staging and caches. Before the initial API fix its error cleanup unconditionally released the
captured generation reference; a later deactivate / hot-swap could then free the factors at the next control
frontier. The first pass introduced the `gpu_pending` lifetime flag with three engine-entry refusals
(`engine_run`, `engine_reset`, `engine_state_copy`) plus the API `done:` halt, which closed that release; residual
review then found and fixed the continuations still reachable past those guards: voice T3/S3G re-arms, dictation
re-runs and the Python borrow of ASR flexible memory, boot/init tune continuation, and `spec_load` tuning the MTP
head in the lent T3 block while `spec_lend` did not halt.

Result: new C code closes **all known reachable production post-ambiguous-submit continuations** — API
refs/allocations retained then fatal main loop via `show_error` (classification by the `gpu_pending` flag, never
error text; the 500 / SSE error already went out; no retry; `api_chat_end` never runs); boot/tune propagation
(init tail, `swar_tune`, `t3_init`/`t3_tune`, `s3g_load`/`s3_attn_tune`); ASR entry + `run_python` borrow guard;
T3/S3G entry/tune guards with the -1/-2 codes; `engine_spec_step` entry guard; MTP `spec_load` guard + `spec_lend`
fatal. Allocations retained, no retries, nothing freed on the ambiguous path; safe pre-arm failures (DCB/kargs
overflow, missing files, small blocks) keep their normal fallbacks. `engine_flex_test` stays dead/informational —
an unused revival prerequisite, not a closed gate.

## Final static review

`build/hardware-s058/gpu-final-static/REVIEW.md` (full read of the 9 runtime units, caller graph traced): **no new
findings OTHER than the then-pending known MTP `spec_load`/`spec_lend` issue** (separate worker, in flight at
review time). Root reviewed the landed MTP delta and ran the 56-check extracted-function witness after that
review; the cross-compile receipt below was captured after the MTP change. All runtime dispatches are terminal.

## Facts kept straight (corrections enforced)

- `kv_hi` is the TurboQuant spare block, or upper-context positions under the tq16 split — **not** "LM quantized
  weights read by every matvec" (rejected in `gpu-residual-review/CODEX-DISPOSITIONS.md`); `engine_kv_return`
  only restores `ctx_limit`.
- The Asr engine field is `unloaded`. An ambiguous dictation failure does NOT set it: `asr_transcribe` refuses on
  `gpu_pending` at entry (engine.c:1660) and its `submit()` failures (engine.c:1731, 1746) leave `gpu_pending` set
  without touching `unloaded` — so after a live ASR fault ASR is still loaded, and `asr_release` (engine.c:1834,
  a no-op only when `!flex_len || unloaded`) would NOT be a no-op by that flag. What protects the flexible memory
  is the `run_python` fatal guard — `if (eng.gpu_pending) show_error(eng.error)` BEFORE `asr_release`/`asr_lent`
  (main.c:1587-1591) — not an assumed-unloaded state. Never write "Asr.loaded"; never claim a post-fault release
  is a no-op.

## Evidence — root independently ran; scopes are per-item and NEVER summed

| Log / report | Scope |
|---|---|
| `gpu-lifetime-review/codex-independent-run.log` | 14 checks — HISTORICAL pre-guard reproducer (documents the original API release bug; not a current regression) |
| `gpu-lifetime-review/codex-fix-review.log` | 1030 checks — API suite incl. lifetime regressions (negative control without the halt fails 8) |
| `gpu-residual-review/codex-repro.log` | 1055 checks — API stream/spec witness; includes older checks (never sum) |
| `gpu-init-followup/codex-witness.log` | 44 checks — verbatim orchestration extracts: init tail, swar stop, state_copy refusal |
| `gpu-spec-guard/codex-witness.log` | 17 checks — extracted real `engine_spec_step` + real `spec_control.c` |
| `gpu-voice-engine/codex-run/witness_run.log` | 30 checks — REAL `chat/engine.c` compiled GARLIC_4B with fake Orbis stubs; no kernels |
| `gpu-voice-callers/codex-f1fix.log` | 97 checks — real `voice_tts.inc` include + four verbatim main.c fragments; engine mocked |
| `gpu-spec-load/codex-witness.log` | 56 checks — REAL extracted `spec_load`/`spec_lend` with fake IO/tune; caller+callee in one unit |
| `cross-runtime-149/receipt.json` + `compile.log` | Actual PS4 cross-compile, 9B default GARLIC_SPEC: engine.c + main.c exit=0 PASS; 45-file source hash capture, sources unchanged during compile |

All witnesses are host CPU-orchestration proofs against mocked/stubbed GPU boundaries. The real Orbis runtime and
shaders cannot execute on host, but test-only SDK headers with fake Orbis stubs permit CPU-orchestration
compilation of the real `chat/engine.c`/GARLIC_4B — that is exactly the 30-check `gpu-voice-engine` witness, scoped
with no GPU. The 9B PS4 cross objects (`cross-runtime-149`) are a separate actual cross-compile. No kernels
execute anywhere.

## Hashes (verified this session — all match, no discrepancies)

All 9 runtime file hashes re-computed from the raw worktree bytes and compared against
`cross-runtime-149/receipt.json`: **9/9 match** (engine.c, engine.h, engine_spec.inc, engine_t3.inc,
engine_s3g.inc, main.c, voice_tts.inc, api_run.inc, lora_gpu_probe.inc). The on-disk 1.49 package was re-hashed
read-only and matches its recorded value. Full lists in the JSON receipt.

## Remaining gates

- **Full package rebuild PENDING.** Latest PKG 1.49 `fb31a53c…` (41222144 B) was built BEFORE the MTP followup —
  obsolete/held, never promoted; the earlier `f09e…` is also obsolete. `BUILD149-INTEGRATED-PRE-MTP.json` and
  `BUILD149-REVIEW.json` are historical snapshots. The KV codec worker may add `chat/*.c` and the build script
  globs all chat C — the whole package also waits on a stable codec. No claim that any current linked package
  contains the latest MTP code.
- **Hardware validation PENDING.** Driver must be exact 1.49 with the expected installed hash (49 tests passed on
  the version gate; 1.48 explicitly refused before mutations). PS4 FTP/API last TCP-timeout
  (`availability-followup.json`, 2026-11-22T14:35:47Z). No generation/staging/install/publish. Numerical kernel
  proof is last-1.47 only, not complete chat 1.49. Actual production memory profile and base-adapter-base hardware
  gates pending. Quarantine CLOSE/INSTALL/LAUNCH/CLEAN/9090 intact.

## Learnings

- A caller-contract flag needs the **whole call graph**: after the flag existed, reachable continuations kept
  surfacing (voice, dictation, boot tunes, spec load) until every caller and engine entry was traced.
- **Callee return-code changes require caller branch integration tests**: the `s3g_load`/`t3_init` -1 propagation
  silently bypassed the old after-load branch until the f1fix witness added the exact -1+pending case.
- **Static geometry verified, not assumed**: kv_hi/Asr claims were corrected by reading engine.c/engine.h, not by
  repeating review prose.

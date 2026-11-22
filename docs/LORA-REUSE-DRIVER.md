# LoRA reuse driver — `pc/validate_lora_generation.py`

Opt-in, hand-run validation of the pinned LoRA pair (base → adapter → base) through the API only.
Never executed by tests or builds; the host-side tests (`tests/validate_lora_generation_test.py`)
exercise only its logic against in-memory fixtures. No network, keys, commits, or packages are
touched by anything except an explicit manual run.

## Cycle contract (exact)

- `--cycles N` takes an integer **1..100** (default when omitted: one cycle per prompt → 2 cycles
  with the original `PROMPTS`). The value is validated in `main()` **before** the `--out` collision
  walk, the key read, and any FTP contact; parsing is bounded (a digit run longer than 4 characters
  is refused as JSON `complete=false`, exit code 2, without ever converting an unlimited number —
  `int()` itself raises past the platform digit limit).
- One cycle = exactly three phases: `base_before`, `adapter`, `base_after`. So **N cycles = 3N
  phases total; `--cycles 100` = exactly 300 phases**. Prompts rotate `PROMPTS[i % len(PROMPTS)]`
  (at 100 cycles each original prompt is used 50 times).
- The speculative-conflict negative probe (fixed mode + active adapter must be refused with
  `lora_spec_unvalidated` before any generation) runs **once, in cycle 1 only**, and stays a
  first-cycle-only probe in long runs.
- `planned_cycles` / `completed_cycles` ride in **every** atomic save. A cycle is counted as
  completed only after all of its phase checks passed **and** the `base_after` response/tokens
  compared equal to `base_before`. The run stops at the first failure (one partial cycle may remain
  in the report, never counted); cleanup then runs.
- `complete=true` requires every planned cycle completed **and** `restoration == 'verified'`.

## Preconditions (all checked before any mutation)

1. The owner manually installed and opened **1.49**; the API-reported version must equal `1.49`
   (the held 1.48, with its GPU lifetime bug, is refused explicitly before any mutation or FTP mode
   write; anything else is refused as well). `--package-sha256` (64 hex digits, normalized to
   lowercase) must match the hash of the installed `app.pkg`, streamed over FTP.
2. Provenance: every save carries `installed_package_sha256`, `version`, `validation_script_sha256`,
   `input_receipt_sha256`, and the pair hashes (`binary_sha256`, `manifest_sha256`). The pair is
   hashed and the receipt parsed **locally, before any FTP contact**; a changed local pair aborts
   before connecting.
3. Exclusivity: the API must be idle (`api_job_state == 'idle'`) and used exclusively by this run;
   the LoRA registry must be **empty** (owner adapters are preserved: the run refuses instead of
   touching them). The validation marker file must be absent. Every phase's counters confirm normal
   mode, one prefill attempt, and zero speculative cycles.
4. `--out` must not resolve onto any input (key, receipt, either pair file, the script itself —
   symlinks, `..` aliases and Windows case-aliases included); the guard fires before anything is
   read, written, or sent. The report lands `complete=false` before any client contact; if it
   cannot, the run stays local.

## Registry invariants (checked at every phase and every activation)

Stage-2 invariants are re-checked at **every checkpoint**: the preflight, each of the 3N phase
checkpoints, each activation checkpoint, the cycle-1 refused-probe checkpoint, and the final
cleanup GET (for 100 cycles: **403** verified checkpoints = preflight + 100×(activation + 3 phases)
+ cycle-1 probe + final cleanup GET, counted in the report):

- `budget == policy_budget == 16 MiB` exactly, on every checkpoint.
- While the adapter is active: `used == 13107456` **exact** (the pinned pair's staging reservation),
  the active adapter is `chart-qa-real`, and `entries` holds **exactly one** entry with
  `name == 'chart-qa-real'`, `state == 'active'`, and the strict integers `refs == 0` and
  `reserved == 13107456`.
- In every base phase (and preflight): `used == 0`, `active == None`, `entries == []` — no residual
  factors or entries may survive a deactivation.
- Every entry is a dict whose `refs` is the **strict integer** `0` (`type(...) is int`, so a
  `False` bool is refused — `isinstance(False, int)` is true in Python); a reference leak fails
  the run.
- `arena_high_water` is a strict integer (bools/floats refused) with `used ≤ arena_high_water ≤
  budget`. The **baseline is `max(preflight mark, 13107456)`** — the mark may carry history from
  earlier runs, so an initial 0 is never demanded. After the **first activation** the high water
  must equal the baseline **exactly** (`arena_high_water == max(preflight mark, 13107456)`); from
  then on it is pinned and must be **stable at every subsequent checkpoint**: any growth afterwards
  (a second-cycle growth included) fails the run. A grown mark is history and is never "reset" —
  only observed.

The final report carries a **bounded** `memory_evidence` summary: scope, baseline / stable / final
high water, final `used`/`active`, the checkpoint count, and a state string. Its scope field says so
explicitly: this is the **LoRA adapter arena as reported by `v1/lora` — NOT the global process
memory**. No claim about process-wide memory is made or implied.

## Cleanup and honesty

- **Idle sync**: between the mutant/generation requests and on entering cleanup, the driver waits for
  `/health` `api_job_state == 'idle'` (bounded wait `IDLE_WAIT_SECONDS`, polled every
  `IDLE_POLL_SECONDS`; health GETs only, never blind POST retries) because the 1.49 observations show
  `fsync`/`api_done` can lag an HTTP-200 reply, so an immediate follow-up request could hit a busy job.
- Stop at the first failure; the finally-block cleanup is the current safe one: deactivate an
  adapter this run activated (also recovering a lost activation reply), remove only pair files this
  run provably wrote, restore the mode file only if it still holds a value this run wrote, sweep
  only temporaries this run staged, and verify the registry afterwards.
- The **final cleanup GET** re-runs the full invariant checkpoint (`checkpoint(end, False, 'final
  cleanup')`) before `complete=true` can be reported; its failure rides as pending and is never
  claimed verified.
- `memory_evidence.state` is honest: **`'not verified: validation or cleanup failed'`** whenever
  any validation error or pending cleanup exists — never `stable` in that case.
- Anything that cannot be proven ours — or that changed underneath us — is **left in place and
  reported** in `cleanup_pending` / as a `pending:` restoration (residual staged factors included);
  nothing is ever claimed restored that is not.
- Only files this run created are removed; a file that cannot be proven ours stays and is reported.

## Gates this driver does NOT close

- **Adapter quality Gate**: equal base/adapter text is a legitimate outcome; `adapter_text_differs`
  is recorded, never required.
- **Speculative decoding enablement**: only the fixed-mode + LoRA refusal is exercised; adaptive or
  fixed operation is never validated here.
- **Global process memory**: evidence is arena-scoped counters only; no process-wide leak claim.
- **Performance/throughput**: wall times are recorded per phase, never gated.
- **Owner state**: never mutated — preserved by refusal, not by cleanup.

## Safe invocation (no secrets on any command line)

The API key is read from a file, never printed, never echoed in errors, and leaves the process only
inside the `Authorization` header. Placeholder command (run from the repo root, after the owner has
opened 1.49 and staged the pair + receipt locally):

```
python pc/validate_lora_generation.py \
  --base-url http://192.168.137.2:8080 \
  --key-file <path-to-api-key-file> \
  --pair-dir <dir-with-chart-qa-real.lora.bin/.json> \
  --input-receipt <path-to-s057-receipt.json> \
  --package-sha256 <64-hex-of-installed-1.49-app.pkg> \
  --out <report-path.json> \
  --cycles 100
```

`--cycles 100` runs the full bounded contract (100 cycles / 300 phases / 403 invariant checkpoints);
omit it for the default 2-cycle smoke. Refusals print a single `complete=false` JSON line and exit 2
without touching anything.

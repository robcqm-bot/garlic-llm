# Real coding campaign (s074)

The four easy Python functions from s070 are a baseline, not broad coding
qualification. This campaign adds three fixed tasks before a 4B/LoRA comparison:
C99 signed 32-bit parsing, SQLite regional customer leaders with ties, and an
LRU cache repair in Python. The same prompts and independent tests must be used
for 9B, 4B base and 4B+adapter. Results do not establish expertise beyond this set.

## Collection without execution

```powershell
python pc/coding_real_collect.py --key-file build/hardware-s057/api-key.txt --out build/hardware-s074/base9b-next --label ps4-154-base9b
```

The output directory must be fresh. The collector checks idle and exact expected
active adapter (default none) before/after each request. It captures /v1/models,
stats, response model name and OpenAPI info; the operator label alone does not
prove model identity. Model metadata must stay identical throughout the run.
It uses temperature0, seed17 and max_tokens1024, with no fallback/retry that could
silently change a task or sampling. It records raw responses, limited fence
normalization and exact source hashes. It executes no code, changes no adapter,
and writes no API key. Errors leave incomplete evidence, never a passing battery.
`pc/coding_battery.py` remains the separate legacy mock-only plumbing test.

## Reviewed execution

Review every collected C/Python/SQL source before execution. Inspect filesystem,
network/process access, imports, loops, dynamic evaluation, compiler directives
and unexpected behavior. A review manifest is a JSON mapping from all three task
IDs to the exact source SHA256 already reviewed by the operator/agent.

```powershell
python pc/coding_real_eval.py --collection build/hardware-s074/base9b-next --review build/hardware-s074/reviewed-shas.json --out build/hardware-s074/base9b-results.json
```

The evaluator validates the complete task set and prompt fingerprint, all source
hashes, correspondence with the raw response and review hashes before executing
any source. Truncated or replacement-character-damaged responses are refused.
C/Python run in temporary working directories and child processes with deadlines;
this is not a security sandbox. Only reviewed sources may execute. SQL runs against
fresh in-memory databases with read-only authorizer and an instruction budget.
Artifacts and existing evaluation reports are not overwritten.

Independent checks:
- C: 821 fixed/randomized inputs, boundary values, leading zeros, very long numbers,
  signs/junk/whitespace and unchanged output on rejection. Compile warnings are
  errors. Dynamic checks do not prove absence of every undefined behavior.
- SQL: 60 independently computed datasets, including zero-order regions, ties,
  negative paid amounts and ignored non-paid orders; exact result ordering.
- Python: seeded operations for capacities0..6, repeated updates, recency changes,
  misses and values0/-1, compared with a simple list reference.

Functional tests do not prove asymptotic complexity. Review algorithm structure
separately for O(n)/O(1) parser memory and average O(1) cache operations. Evaluator
SHA, prompt SHA and interpreter/SQLite versions are recorded for paired campaigns.

## Evidence and current limit

Four host tests pass using explicitly simulated reference responses. Correct
implementations pass all three evaluators; known tie loss, zero-hit and rejected
parse-output bugs fail. Review-hash mismatch, truncation, changed sources, adapter
mismatch, SQL mutation and overwrite refusal are covered. These tests validate the
harness, not a real model. Full host and standalone API evidence live in s074 ledger.

The actual PS4 collection attempt in build/hardware-s074/base9b is incomplete:
API8080 returned connection refused, zero responses and zero generated code
executed. Last verified native version remains1.54/9B from earlier evidence;
current API availability is not assumed. Retry with a fresh output directory only
after observing service recovery. Keep the existing failure receipt.

The 4B source download/conversion dependency continues independently. License and
model card were saved under the source folder with exact metadata SHA256 in
build/hardware-s073/source-license-receipt.json. That does not finish the payload
verification or native model conversion.

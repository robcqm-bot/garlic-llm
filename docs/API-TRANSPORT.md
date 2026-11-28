# Bounded HTTP service

Host verified and built with OpenOrbis for 9B (1.29). Console installation and hardware behavior
remain unverified. This does not establish the cause of the observed idle failure.

The old single thread read an entire connection and then waited for the main
loop's model job. A partial request or a job behind a UI could consequently stop
`/health` and every other route. Socket timeout options alone did not isolate work
and a progress-based timeout would still permit an indefinitely slow request.

The replacement has one nonblocking acceptor and three persistent workers.
Workers do not spawn per connection. There is still exactly one model/LoRA job
queued or running, protected by `api_mu`; concurrent model requests return503.
Health, model metadata, stats and LoRA snapshots can use the remaining workers.
The API remains off by default. Since 1.36, enabling it requires a valid key in
`/data/garlic_api_key.txt`; missing/unreadable/empty or invalid files keep the
listener closed. The bounded reader accepts at most 1024 file bytes and trims
trailing spaces/CR/LF. The remaining key must contain 1–248 visible ASCII bytes,
without embedded spaces, control bytes or NUL. This fits the complete Bearer
header; a key must never be silently truncated. Use a randomly generated secret.
Correcting the file permits another enable attempt; once loaded, a key remains
immutable until process restart. No open fallback or plaintext key logging.
`api_auth_ok` also rejects absent/empty configured keys as defense in depth.
Host tests cover startup failure with no listener/workers, correction/recovery,
invalid key bytes, exact header capacity and HTTP 401 without credentials.
This closes the default-authentication gap recorded in s002; host tests do not
verify filesystem permissions or socket behavior on PS4.

## Deadlines and bounds

- The listener and every accepted socket must successfully set `SO_NBIO`, then
  read back a nonzero integer with the expected four-byte length. A failed/mismatched
  option is fail-closed; no potentially blocking socket reaches an accept/read.
- Reception expires20 seconds after acceptance. Header/body progress does not
  extend the absolute deadline. A timed-out receiver returns408 when it can send.
  The buffer never exceeds1 MiB body plus16 KiB header; a header over16 KiB is
  rejected even if its terminator arrived in the same read.
- Each `api_send` call has an absolute20-second deadline, including partial
  writes. This is not a limit on an entire streamed generation: each bounded
  emission has its own budget. A disconnected/stalled client causes send failure.
- Requests waiting behind all three workers remain in the kernel backlog.
  **There is no guarantee of immediate health under full saturation.** Three
  incomplete clients expire by their reception deadlines (plus bounded reply
  sending), allowing progress. One pending job plus one incomplete client leave
  another worker available for health.
- The three worker stacks and acceptor stack are256 KiB each, allocated once.
  Per-request parsing/copy buffers are bounded; there is no unbounded thread or
  request queue. A queued/running model job can retain one worker until the main
  loop calls `api_done`; this change does not cancel model work or invent a
  generation timeout.

## Socket and job ownership

The acceptor uses `api_mu` while calling nonblocking accept. Listener close also
uses that mutex; there is no asynchronous `SocketAbort` aimed at a numeric FD
which might already have been recycled. A fatal accept error retires only that
listener, then retries opening it after a1-second backoff while API is enabled.
Retry/configuration errors and recovery transitions are logged outside the network
mutex. Idle worker and acceptor polling slows to 100 ms with the API disabled.

Each worker owns its accepted FD until handling has finished. A monotonically
increasing ticket distinguishes reuse of a slot or a descriptor number. The
worker returns the slot and closes its socket under the same mutex. Disabling
API closes only the listener and flags pending/receiving peers for cancellation;
workers observe cancellation without blocking and close their own descriptors.
Requests already admitted to routing may finish, including admission to the
model queue after the toggle if the request was still being decoded.

Once a model/LoRA job has been admitted, its worker waits for the atomic `done`
publication. The main loop owns reply writing in that interval. Off/on and
listener recovery never close that job FD, free the job, or retry its model work.
The worker frees the job/body and closes the FD only after `api_done` published
that the main loop finished using it. New requests cannot replace an occupied
model slot.

Since 1.37, queued chat jobs are probed with nonblocking `MSG_PEEK` under
`api_mu`, both by their waiting worker and immediately before `api_take` claims
them. A fatal receive error detaches the queued job, clears busy and publishes
`done`; only the worker frees its allocation and closes the socket. Checking and
claiming under the same mutex prevents cancellation of an already taken job.
Once taken, the job retains its socket and memory until normal `api_done`, even
if the client resets. Execution checkpoints added in 1.38 stop subsequent work
without changing this ownership or calling `api_done` early.
Control jobs are unchanged.

TCP EOF is deliberately preserved: `shutdown(SHUT_WR)` can end request sending
while the client continues reading. EOF cannot distinguish that valid half-close
from a graceful client close, so only confirmed reset/fatal errors cancel queued
work. Buffered inbound data may also delay observing an error through peek.
Loopback tests reproduce the original abandoned-reset queue, repeated resets,
recovery/reuse, BSD and encoded SCE errors at claim, half-close completion and
running-job ownership. MSG_PEEK is defined as 0x0002 in the local SDK; actual
PS4 behavior remains subject to the hardware gate.

Active chat jobs (1.38) latch fatal connection probes at entry, before and after
synchronous prefill, between emitted tokens and before further decode calls.
No receive probe runs concurrently with a worker reading that taken socket.
A reset during `engine_run` is observed on return: the current prefill or GPU
step is not interrupted. The next decode/response is skipped, shared generation
references and UI state are cleaned normally, then the caller invokes `api_done`.
Non-streaming replies now probe without relying on a send to reveal disconnects.
Final response send failures also count as disconnected; a failed final SSE event
does not send `[DONE]`. EOF and buffered-data limitations above still apply.

`api_client_disconnected` counts detected execution disconnects, including those
before decode. `api_finish_disconnected` classifies requests that reached the
decode/response phase, instead of calling them normal stop/length completions.
Token counters count produced tokens, not acknowledged delivery. A request
cancelled during prefill can have a disconnect count without a decode finish.
`api_run_test.c` injects a one-shot reset before entry, on prefill return and
during decode, for streaming/non-streaming and plain/speculative steps. It checks
no further model calls, no whole response/DONE, cleanup and classification.
`api_server_test.c` checks the same probe with a real TCP reset and valid half-close;
the engine itself is mocked, so this does not validate GPU cancellation latency.

Since 1.39, each actual prefill `engine_run` call increments
`api_prefill_attempts`. A monotonic timer surrounds only that synchronous call,
before the post-call connection probe and outside decode. This is host elapsed
time (including CPU, I/O, GPU waits and sampling), not pure GPU execution time.
Exactly one distribution receives its duration on return:

- `api_prefill_seconds`: engine success and no disconnect observed at the post-call probe.
- `api_prefill_failed_seconds`: nonzero engine return, including simultaneous disconnect.
- `api_prefill_cancel_seconds`: engine success with a disconnect observed on return.

Each distribution's `count` is its number of returned attempts. When no prefill
call is outstanding, their counts sum to `api_prefill_attempts`; a live stats
read during prefill can see an attempt without a returned sample yet. Validation
failure, diagnostic-mode refusal or cancellation before the call adds neither
attempt nor timing. A later decode failure/disconnect does not reclassify a
successful prefill. The existing disconnect counter still records simultaneous
engine failure and disconnect; no successful response is implied by a prefill
success. A cancelled sample does not mean the GPU call was interrupted.
The registry holds 48 names, accommodating the 41 distinct existing/new API
metrics; names fit the existing 27-byte limit. Clock/motor tests verify exact
durations for all three outcomes, overlap precedence, absent attempts and later
decode failures. Capacity tests verify all outcome names survive together.

## Concurrency audit

`api_stats_json` delegates to the telemetry instance, which guards reads, writes
and percentile scratch with `tel_mu`. `api_lora_json` guards registry traversal
with `lora_mu`. Both build replies in caller-local `Sb` buffers. Their static
name tables are immutable. Model and API-key strings are initialized before
workers start and remain immutable. Main/worker queue ownership remains under
`api_mu`; no new mutex is taken in the token send loop.

The network adapter consults the thread-local value from `sceNetErrnoLoc`, not
host/global `errno`. It accepts either -1 plus BSD EAGAIN/EINTR or the encoded
SCE statuses `0x80410123`/`0x80410104`. For a different encoded failure it does
not consult an old EAGAIN value, which could otherwise hide a permanently broken
listener. Numeric constants are protocol facts from the primary
[shadPS4 net definitions](https://github.com/shadps4-emu/shadPS4/blob/main/src/core/libraries/net/net_error.h)
and [socket types](https://github.com/shadps4-emu/shadPS4/blob/main/src/core/libraries/net/net_types.h).
No emulator implementation was copied. The actual console option/error behavior
still requires a hardware run; the host socket facade is not that evidence.

## Host validation

Since 1.41, whole-completion and `api_error` builders check `Sb.oom` as well as
buffer presence before sending headers or JSON. An allocated pointer can still
hold a partial document after growth failed. In that case the reply is a fixed
HTTP 500 JSON error with code `out_of_memory`, built from static bytes and a
stack header without another Sb allocation or synchronous logging on that path.
Completion construction failure counts as `api_finish_error`; only transport
failure while sending the fallback counts as disconnected. Normal cleanup still
runs and the next request can succeed. Host injections cover partial and null
buffers, valid framing/JSON, cleanup, metrics and a disconnected fallback send.

Since 1.42, text/UTF-8-pending buffer failures also stop generation before more
tokens are emitted or engine steps are scheduled. SSE role, text, finish and
engine-error events must have complete JSON before a prefix is sent. The event
sender distinguishes local construction OOM from transport failure; it frames
the existing JSON with three writes sharing one absolute 20-second deadline,
without a second heap buffer. Progress between fragments never renews the budget.
Once SSE headers are sent, local OOM is one static error event with code
`out_of_memory`, never another HTTP response or `[DONE]`. The static error needs
no serializer/frame allocation; if sending it fails, the result is disconnected.
Whole replies use the static HTTP500 fallback. Token counts remain production
counts, not guaranteed delivery counts; cleanup still runs before api_done.
Host cases include partial/null event buffers, accumulation on a split UTF-8
code point, stop before another model step, final-error send failure and a good
Unicode stream after recovery. This does not simulate physical GPU/heap exhaustion.

Since 1.43, worker-side HTTP error builders also reject partial/null `Sb`
buffers. Their allocation-free `out_of_memory` fallback preserves the original
HTTP status (for example 400, 401, 404 or 503), so an authentication failure
still refuses access. It counts exactly one rejection. Failed model-list
construction on `/models` or `/v1/models` returns HTTP 500 instead of a partial
200 document. All buffers are freed through the normal worker cleanup path.
Loopback tests inject both partial and null builder buffers, verify JSON and
Content-Length, detect fallback recursion/double counting, and confirm that
normal model-list requests recover. These are host contract tests, not evidence
of physical heap exhaustion or console execution.

`python tests/api_soak.py --seconds 300 --report build/api-soak/report.json`
builds a separate host executable and runs a bounded loopback-only soak. Three
clients check framing/JSON, authentication/parser refusals, fixed counters and
sample percentiles under a fixture mutex, and seven deterministic SDK outcome
patterns. Every ten-second epoch drains clients, completes a simulated chat
with half-close, cancels a queued reset, toggles the API and verifies recovery.
Default server regression includes a two-second smoke version.

The supervisor uses PID-isolated binaries/key fixtures, a per-report exclusive
lock, prior-receipt invalidation and a process timeout. Receipts require actual
boolean flags, finite numeric durations and typed counters/invariants; strings
such as `"false"`, NaN or null never authorize PASS. Mocked supervisor tests
cover compile/run/timeout failures, malformed receipts and concurrent ownership
of the same report. C negative controls corrupt bytes, metrics and framing.
An external termination may leave a lock: verify its owning process before
removing that specific local file. No automatic stale-lock takeover.

Reports distinguish injected SDK errors from unexpected validation failures,
and include duration, requests, recoveries and final tracked descriptor/client
counts. Peak descriptor count is sampled, not an exact kernel high-water mark.
These checks do not measure heap/RSS leaks, GPU stability or physical-console
behavior. No URL or payload endpoint is accepted by the runner.

Since 1.40, `/v1/stats` adds a `memory` object beside `ts` and `metrics`, with
`direct_pool_total` (`sceKernelGetDirectMemorySize`) and
`flexible_pool_available` (`sceKernelAvailableFlexibleMemorySize`). Each reading
contains source, status, bytes and error_code. SDK failures publish null bytes
with the signed result; missing providers publish unavailable/null. Invalid
outputs (above signed 64-bit range, or zero direct capacity) publish
invalid_value/null with the SDK result zero. Flexible available zero is valid.
Neither reading is global RAM usage or GPU free memory. Direct total is a pool
capacity, not remaining capacity. There is no allocation/reservation probe.

SDK queries occur on each stats request outside the telemetry mutex. Both
results are request-local; queries are sequential and not an atomic cross-pool
snapshot, nor synchronized to the metric timestamp. No engine allocation fields
are read concurrently, no session metric slots are consumed, and no peak or
history is inferred. Existing benchmark stats snapshots preserve this new field.
Failure of one reading does not invalidate the other or fail the stats endpoint.

Local SDK evidence: `include/orbis/libkernel.h` declares the direct-total query;
its flexible-available declaration incorrectly takes size_t instead of size_t*.
The main.c adapter follows existing startup/voice/engine call sites' typed cast,
checks the return code and uses the output only on success. The ambiguous
`sceKernelAvailableDirectMemorySize` declaration is not used to invent a free
direct-memory reading. SDK headers are unchanged. Host tests validate injected
query results and composition; actual ABI/pool behavior on PS4 is not newly
verified. Build/link against the local SDK passes only the compilation gate.

`api_memory_test.c` checks errors, independent outcomes, zeros, invalid ranges,
missing queries, preservation of ts/metrics and query execution outside the
telemetry lock. The real loopback server test exercises the same memory writer
with simulated SDK values over an authenticated `/v1/stats` response.

Since 1.35, `/health` retains `status: "ok"` and reports `api_job_state`.
`idle` means no admitted API job, `queued` means waiting for `api_take`, and
`running` spans `api_take` through `api_done`, including preparation and response.
The two queue fields are sampled together under `api_mu`; sending the reply
does not hold that mutex. A response is an instantaneous observation, not a
reservation. Local UI generation is outside this queue, so neither HTTP 200 nor
`idle` proves model/GPU readiness. The loopback server test verifies the complete
state cycle and retains `running` across off/on while the old job owns its socket.
This distinction should also be preserved by future client availability checks.

Benchmark report v3 records `health_before`/`health_after` on every run, including
request failures. These observations happen outside the generation timer and
stats window. Legacy responses retain an unknown queue state (`null`); missing,
invalid or timed-out health responses carry a diagnostic without replacing the
generation result. No queue observation authorizes or retries model work.
Each health query runs in an isolated process. Interpreter startup has its own
bounded allowance (15 s by default; Windows process creation can take seconds
under CPU contention) and, once the observer prints its ready line, the exchange
keeps one monotonic budget covering DNS, connection, headers and body, including peers
that keep delivering bytes. The parent kills/reaps the observer on either
expiry; no background request is left running. Credentials travel over stdin,
not command-line arguments. Health JSON is capped at 4096 bytes; stats/models
keep their existing timeouts. Loopback cases in `pc/bench.py --selftest` cover
compatibility, diagnostics, persistence and exactly one POST per run; the
selftest is registered in `tests/run.py`. Real header/body drip tests verify
deadline expiry and socket closure, separately from mocked socket timeout
errors. Healthy compatibility cases keep the normal 2-second exchange budget;
the startup allowance is separate (`health_startup_exceeded` versus
`health_deadline_exceeded`), so interpreter startup no longer consumes it.
Cancellation tests have their own budget and require the server to observe the
actual request and EOF, rather than treating successful writes into TCP
buffers as evidence. The startup deadline is accounted from before process
creation; that OS call and termination/reaping can add non-interruptible latency.
The pipe reader records the ready deadline, so waking the parent later cannot
renew the exchange budget. A failed read, failed worker exit or failed reader
startup is a diagnostic; all started readers are joined and pipes closed after
reaping. Reports include observer startup and exchange durations separately.

`tests/api_transport_test.c` checks deadline expiry despite goteo/partial
progress, incomplete bodies, exact buffer boundaries, strict header limit,
send expiry, cancellation, saturation, slot tickets, stale-owner rejection and
BSD/encoded SCE error classification.

`tests/api_server_test.c` includes the actual `api.c` with an Orbis facade backed
by real loopback TCP and native host threads. It checks health while a connection
is incomplete and a job is queued/running, busy503, off/on with a live job and
deliberately reused listener descriptor, real slow header delivery, three-client
saturation/recovery, fatal accept recovery, encoded retry versus fatal status,
setsockopt/read-back failure, and descriptor cleanup. Test deadlines are shortened;
no console or non-loopback network service is contacted.

These tests are evidence for source behavior under the facade. A hardware run
with an available recovery path is still required to verify the socket options,
deadlines and concurrent health behavior on PS4.

### External audit integration (2026-11-21)

Prompt construction checks the 16384-id capacity for every special id and every
encoded fragment, including roles, separators and the optional thought suffix.
The 15000-byte content limit alone cannot bound chat-template overhead. A full
encoding buffer is conservatively rejected as `400 context_length_exceeded`:
the tokenizer does not report whether it truncated. No rejected prompt reaches
the engine. Message decoding allocation failures (role, string or multipart
content) propagate as `500 out_of_memory`, before any stream headers or prefill.
Host tests inject allocation failures; console heap pressure remains unmeasured.

The adaptive mode without tracing now emits `bench_mode_adapt_untraced` (25 bytes),
within the 27-byte metric-name budget. This replaces the documented overlong
`bench_mode_adaptive_untraced`, previously emitted as `bench_mode_adaptive_untrace`.
Clients reading the old truncated name must update. Authorization scheme matching
accepts `Bearer` in any ASCII case; the credential remains case-sensitive and
uses the existing constant-time comparison.

When integrating snapshot patches, inspect the whole diff even if `git apply
--check` passes: the external R01 patch also removed newer SSE/OOM coverage.
Only its new prompt/message regressions were retained, alongside existing tests.

### Offline audit snapshot metadata

`python pc/package_api_audit.py --out build/external-audit` exports the default
build variant (without `--4b`). It reads literal metadata from `build_chat.py`
with the Python AST; it never imports or executes the builder. An unrecognized
layout or dynamic version refuses export. Manifest format 2 records `build`
metadata (version, title, title ID, variant, source path and source SHA256).
The generated README uses that same version and the actual audit-suite count.
The build script itself remains outside the archive, but participates in the
source-change guard and `dirty_whitelist` alongside the exported source files.

The audit runner includes the message-decoder allocation regression as well as
the existing API, transport, memory and telemetry suites. Since 1.44, the real
tokenizer/template and LoRA filesystem regression sources are also included:
nine C suites and one
Python supervisor suite. Validate `MANIFEST.json`, its identical external copy,
the ZIP SHA256 sidecar and the extracted file hashes before running the host
tests. Git HEAD and dirty status describe the source snapshot, not a PS4 runtime
measurement. Historical version labels in the bug-hunt spec remain historical.

### Audit fixes in 1.44

The shared tokenizer no longer discards the tail of a pre-token longer than
512 bytes. It uses the output region as BPE scratch when all raw bytes fit;
otherwise it allocates the complete piece. Allocation failure in that latter
case fills the explicit capacity with byte IDs, so the API rejects saturation
before prefill. It never accepts alternate BPE due to that failure. The chat
template reserves 32 IDs for its suffix (at most 19 with byte-level tokens),
including when unread history precedes a long user message. Host tests cover
merge and no-merge fixtures, UTF-8, allocation failure and a prompt canary.
The existing BPE algorithm remains quadratic; real-vocabulary and console
performance for long pieces have not been measured.

Pool allocation failures in both chat admission and execution, and in LoRA
admission, now return 500 `out_of_memory`; malformed requests still return 400.
The parser itself does not allocate. Control responses use the same stack
header writer as worker replies, with the actual body length and an entirely
static fallback for partial/null bodies. This preserves their 200/409 contract
without trying to allocate another header/body on OOM. The writer refuses a
truncated `snprintf` header; current callers use short literals, so that guard
closes a latent hazard rather than a remotely reachable overflow.

LoRA file staging validates the adapter name before any `stat` or `read_all`.
The stage helper and user-template helper are shared `.inc` files so host
regressions execute the same code as the console integration. These tests use
filesystem and allocator facades, not real console heap/filesystem pressure.

# Host audit hardening in 1.45

The audit findings were checked against the source and local synthetic inputs.
These changes do not establish console runtime behavior or a remote exploit.

| Report item | Result and regression evidence |
|---|---|
| 1: PTOK loader | Validate the complete serialized layout and IDs before allocating. Check capacity arithmetic and all six allocations, clean partial construction, publish an aligned owned byte map. Truncation boundaries, extreme counts, invalid IDs, six OOM stages, and the real local tokenizer asset are covered. Empty vocabulary holes remain supported. Call tok_free before reloading a populated object. |
| 2: firewall | More than one star in user, capability or target rejects the entire policy; it cannot fall through to a later allow. |
| 3–5: importer layout | NUL-pad module names and emit one full supported target per matrix. Gate/up and q/k/v members use independent rank columns with zero padding outside their row blocks. wqkv covers q/k/v only: its output-gate remains base and the unsupported PEFT gate target is refused. DeltaNet requires both supported in-projection members. |
| 6: importer check | Pure generation is separated from writing. --check compares the existing binary and manifest without changing bytes or mtimes. Corrupted originals fail the comparison. |
| 7: FP16 | Reject non-finite values and magnitudes above 65504 before converting scaled FP32 to FP16. |
| 8–9: numeric JSON | Apply the JSON number grammar, reject embedded NUL and non-finite results, and validate seed as an integer from 0 to UINT_MAX before casting. OpenAPI states the 32-bit maximum. |
| 10: HTTP | Refuse embedded bare CR and header lines without a field name/colon. Existing healthy LF-only requests remain supported. |
| 11: OOM | Admission allocations, decoded adapter names, stats and registry response builders consistently emit static 500 out_of_memory and count one rejection. Invalid requests remain 400. |
| 12: telemetry | Drop non-finite samples before creating a metric, and drop any finite sample that would overflow its cumulative sum; dropped samples do not increment count. Invalid or unrepresentable clock timestamps serialize as null. Percentiles only receive retained finite samples. |
| 13: POSIX linkage | Repository runner and soak supervisor both link libm on POSIX. The archive preserves the same setting rather than adding a private workaround. Platform command regressions cover both paths; Windows host results are not a Linux execution claim. |
| 14: input contracts | Normalize nested text_config and require every common model dimension. Validate identities/dimensions, paired 2D tensors, complete module suffixes and expected layer kinds. Preflight the binary size before allocating fused B matrices. |
| 15: error response send | Propagate HTTP error send failure into disconnected classification, including when sending the static OOM fallback fails. |
| 16: host tools | Diagnostics supports --key-file; without a key it explicitly skips authenticated HTTP captures. Truncated FTP captures close the interrupted session without QUIT and retain captured bytes. Upload timing uses one monotonic elapsed value with a nonzero denominator. Tests use only fake FTP/HTTP. |
| Bonus: registry JSON | Shared portable serializer emits one object per entry, including the second and later adapters. |
| Bonus: manifest fields | Check finite/range before numeric casts and avoid memcpy with a null empty-string buffer. |

Importer interoperability tests feed synthetic Python-generated artifacts through
real C manifest parsing, staging, activation and delta math. The C model view is
an independent tiny fixture; it does not infer dimensions from the artifact.
Tests compare padded/fused numerical deltas and reject deliberately corrupted
module padding and incompatible fingerprints. This is not an HF adapter or GPU
validation.

The loader defect concerns a local startup asset. Its memory-safety impact is
confirmed, but the report supplied no route to replace that asset through the
API; its P0/remote implications are not established. The finite-value telemetry
fix closes invalid JSON and inconsistent NaN ordering; no exploitable qsort
failure is claimed.

The separate health observer correction (GL-06) uses independent startup and
exchange budgets, an absolute deadline captured at ready, checked worker exit,
and cleanup on pipe or thread-start failures. See API-TRANSPORT.md. Its ready
allowance does not make OS process creation interruptible.

No console, deployment, external service, real key or real model upload is used
by these regressions. Original reports remain evidence, not executable project
instructions. Next validation: real adapters and the console under the existing
hardware gates, with the exact built artifact hash recorded.

The subsequent [real PEFT validation](PEFT-REAL-VALIDATION-1.45.md) used the
actual local index/weights and a pinned public adapter. It was rejected before
output: HF source vocabulary differs from the trimmed runtime vocabulary, and
the real gated q_proj has twice the rows accepted by the current importer.
Those host interoperability contracts must be addressed before this candidate
can reach C staging or any hardware Gate; synthetic PASS does not imply real
adapter compatibility.

The [1.46 follow-up](PEFT-REAL-VALIDATION-1.46.md) resolves both contracts and
validates that original adapter in host C, with an independent factor/math
oracle. This supersedes the pending host work above, not the hardware Gates.

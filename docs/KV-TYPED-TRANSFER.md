# Native-layout body transfer (PR-52, s069)

`kvcache_transfer` now gathers and restores actual byte layouts rather than
assuming that K, V and scales form a compact per-position blob. Dense K is
transposed and compacted by valid positions; V is position-major. V-int8 includes
its separate per-position/per-head float scales. TQ uses its 160-byte table,
fixed-stride K codes/scales and V codes/scales. Capture zeroes every unused TQ
position. Recurrent conv/state/carry segments are padded with zeroes to 256 bytes.
This body order must be included in the trusted runtime compatibility descriptor.

Restore checks shape, exact lengths, span bounds/aliasing, trusted body SHA-256,
TQ table equality and all canonical tail/padding bytes before its first write.
It clears unused attention positions. No fallible operation remains after writing
starts. These are CPU byte operations: the caller must hold the generation lease,
prove CPU/GPU coherence, authenticate identity/prefix and validate the whole block.
A matching caller-supplied body digest alone is not authorization or identity.

`engine_kv_transfer_view` maps the real Qwen3.5 Engine allocation addresses to
these typed views without reading GPU bytes. It handles separate 8K TQ blocks,
the fp16-K/int8-V split layout and recurrent conv/state with an explicitly supplied
carry. Every span must fit the engine allocation; GPU-pending and output aliases
are refused. It does not acquire the lease or claim cache coherence. No runtime
checkpoint endpoint or persistence policy calls this module yet.

## Executed evidence

The independent host oracle enumerates shader (head, word, position) indices and
V position-major indices for a real 8,650,912-byte TQ body. Poisoned tails never
escape capture, and nonzero tails with recomputed hashes fail restore. Tests also
cover dense/V-int8 zero/partial/full prefixes, scales, recurrent padding, bitwise
round trips, body corruption, alias/cap/overflow errors and native mapping across
both attention halves with a fake Engine allocation. The other half remains
untouched when restoring one half. Final test: 2,056 checks, zero failures.
Strict host/OpenOrbis compilation and both model link/package checks passed;
original measured release packages are restored. No new package was deployed.

## Complete-checkpoint gaps discovered in source

`engine_state_copy` saves recurrent state and the MTP carry. That is insufficient
for an independent full checkpoint. Besides all backbone KV bodies, native MTP
maintains its own attention caches, `pbase`, ready/on/drafted state, draft status,
and adaptive controller state (`engine_spec.inc` Spec). A complete integration
must capture those coherently or define and verify an explicit equivalent
reconstruction. Silently disabling MTP on restore is not equivalent continuation.
The application's seed, pending next token, position and conversation history
also need a canonical binding; Time Travel's small sampler metadata is not proof
that all native sampling state is captured. CPU/GPU coherence, continuation,
latency and memory budget remain PENDING_HARDWARE.

Reusable learning: test the shader's real strided geometry and poisoned unused
positions, not only a body length/hash. No new skill is needed.

Owner steering after this work: prioritize programming experts, image/video
creation and general knowledge. Full checkpoint integration remains tracked,
but the next sprint follows those expert priorities.

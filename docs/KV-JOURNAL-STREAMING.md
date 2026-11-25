# Bounded journal block verification (PR-50, s067)

`KvFsOps` can supply the optional pair `read_range` / `max_block_bytes`.
Publication and recovery then hash complete block files incrementally, requesting
at most 16 KiB per call. Short reads continue; zero bytes means EOF. At the byte
cap an extra one-byte EOF probe rejects a valid prefix with trailing data. Both
fields zero retain the legacy 64 KiB whole-file block limit. Incoherent pairs and
caps beyond SHA-256's byte-length range fail before filesystem mutation.

Metadata scratch remains bounded at 64 KiB; no payload-sized scratch allocation
was added. Publication still takes full caller-owned block buffers and computes
the input hash before writing. This is streamed verification, not streamed input
capture. The adapter must keep files immutable under the supplied lease and obey
its read contract. Caps still require atomic rename and file/directory fsync.

## Immutable history

New failure controls reproduced two existing gaps: a block identifier could be
reused for different bytes, and a manifest identifier for different metadata.
Both could damage a previously published snapshot. Existing files are now checked
before BEGIN; identical files may be reused, conflicting files are refused, and
aliases inside one transaction are refused before any mutation. Reused files are
synced and checked again. Manifest and current.tmp bytes are verified before the
current pointer is promoted. A corrupted write cannot silently select it.

## Executed evidence and limits

`tests/kvcache_stream_test.c` uses an 8,651,294-byte file: a serialized KV header
plus an 8,650,912-byte TQ body. It exercises 997-byte short reads, bounded requests,
I/O errors, disappearing files, invalid callback byte counts, corruption,
truncation, trailing bytes at the cap, legacy refusal, immutable collisions,
identical reuse, duplicate identifiers, corrupt writes and each mutating
publication boundary. The simulated filesystem assumes atomic rename; it does
not model power-loss persistence. Recovery returns a complete old or new snapshot
in that model, and every acquired lease is released.

Manifest and Time Travel limits are now 64 references. The test publishes,
recovers, retains, restores and deletes 42- and 64-reference snapshots and refuses
65 manifest references. One journal block has real size; remaining references use
small fixtures. This proves capacity and ownership, not full engine continuation.
The final standalone run passed 47,202 checks. Existing journal tests passed 327
checks and API standalone 1,047. Both OpenOrbis variants link/package; measured
release artifacts are restored rather than replaced with these library checks.

## Pending integration

- PR-51 adds optional bounded range scanning of `journal.log` (see below).
  Metadata and legacy log adapters retain 64 KiB limits; compaction is pending.
- Full typed attention/recurrent/carry/sampler capture and validated restore,
  identity binding, zeroed unused tails and GPU coherence are not connected.
- No native range adapter, storage allocator or persistence policy is enabled.
- PS4 1.54 syscall acceptance does not establish concurrent atomic visibility or
  crash/power-loss durability. The full §5.6 gate remains pending.

The reusable improvement is the real-sized failure matrix in the normal runner
(with production optimization to keep hashing bounded in runtime), rather than
another skill. Next integration should preserve complete-state semantics instead
of treating the raised reference limit as a completed snapshot feature.

## Long journal policy (PR-51, s068)

The optional pair `max_journal_bytes` / `max_journal_records` enables range reads
for the log using the same bounded 16 KiB window. Both values must be nonzero,
`read_range` must exist, and the record limit is at most 65,536. The byte cap is
independent of the block cap. Both zero preserve the legacy whole-file log read.
Incomplete records survive window boundaries and arbitrary short reads. An exact
byte cap still gets an EOF probe, and exceeding either cap fails explicitly.
BEGIN tracking is bounded by the record policy; it still uses dynamic storage
and linear searches, so this is not a measured latency/memory budget for PS4.

Before BEGIN, publication scans the existing log and budgets both new records.
An unhealthy suffix or insufficient byte/record capacity refuses the transaction
before mutation. Recovery similarly budgets any missing-COMMIT repair. A clean
post-swap/pre-COMMIT log retains the original one-time repair behavior. A malformed
suffix after an already visible current COMMIT may be ignored on recovery, but
publication refuses to append behind it. If that COMMIT is missing, recovery
preserves every complete record and writes that prefix plus the missing COMMIT
to journal.tmp. It syncs and verifies the full SHA-256/length before replacing
journal.log and syncing its directory. Appending after the invalid suffix would
hide the new COMMIT and repeat the repair on every recovery. Always check the return
code; a populated verified-current field on failure is not success.

Compaction of valid history is not implemented. Capacity exhaustion still fails
closed. Automatic torn-suffix replacement only accompanies a missing-current
COMMIT repair; it preserves every valid record and never changes current or its
manifest. Other invalid tails still block new publication. No native policy has
been enabled.

Executed tests use a 108,100-byte / 2,002-record log, short reads of 1, 14, 15, 47,
997 and 16,384 bytes, exact cap, record/byte budget refusal before BEGIN, read
errors/disappearance/invalid byte counts, legacy refusal, healthy append, corrupt
suffixes and idempotent clean-COMMIT repair. PR-50 code failed 37 controls in the
initial long-log battery. Final code passes
173,701 checks including PR-50's real-sized blocks and reference/crash tests.
A separate repair matrix uses a >105 KiB valid prefix and injects failure at
every temporary write, sync, rename and directory-sync boundary. Retry recovers
the original snapshot and a visible COMMIT exactly once; prefix bytes are
preserved. Corrupt temporary writes and a source read error leave the original
log intact. This models atomic rename, not physical power-loss persistence. Both
model packages link and original measured
release files are restored. Complete native continuation remains pending.

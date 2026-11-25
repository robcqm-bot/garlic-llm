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

- `journal.log` and metadata reads still have a 64 KiB cap; long-session journal
  scanning/compaction needs an explicit design and boundary tests.
- Full typed attention/recurrent/carry/sampler capture and validated restore,
  identity binding, zeroed unused tails and GPU coherence are not connected.
- No native range adapter, storage allocator or persistence policy is enabled.
- PS4 1.54 syscall acceptance does not establish concurrent atomic visibility or
  crash/power-loss durability. The full §5.6 gate remains pending.

The reusable improvement is the real-sized failure matrix in the normal runner
(with production optimization to keep hashing bounded in runtime), rather than
another skill. Next integration should preserve complete-state semantics instead
of treating the raised reference limit as a completed snapshot feature.

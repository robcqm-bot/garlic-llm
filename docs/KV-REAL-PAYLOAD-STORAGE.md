# Real-sized KV payload storage (PR-49)

The §5.6 integration cannot use the old host fixture limits as a runtime memory
design. `KvReg` originally stored at most 4096 bytes inline per block. The native
9B TQ layout for one full-attention layer and one 8192-position block contains
8,650,752 bytes of K/V plus a 160-byte table: **8,650,912 bytes**. A small-payload
unit test does not establish that this state can be held or restored.

## Registry storage policy

`kv_reg_set_storage` optionally configures caller-supplied allocate/release
callbacks, an external L1 byte budget and a per-payload cap. It only accepts an
empty registry and runs under its lease. Defaults retain the previous inline
behavior; no allocator or native runtime feature is enabled implicitly.

Payloads are copied into uniquely owned buffers. Caller memory is never borrowed.
`payload_used_bytes` separately counts actual external allocations, including
evicted blocks retained by references and old+new peak during growth/COW.
`used_bytes` remains the registry's logical cache-cost accounting. Inline storage
and fixed registry metadata occupy the registry struct; they are not additional
dynamic L1 allocations. A native integrator must budget all of these, capture
staging and any transfer buffers together.

Allocation failure happens before eviction for insertion, preserving the prior
cache. Replacement retains old content until allocation succeeds. Private
payloads may shrink back to inline storage. All released external bytes are
cleared before the callback, and referenced/retiring blocks release exactly once
when pins and durable refs drain. Callbacks may not reenter the registry. A live
registry must not be copied, reinitialized or directly mutated by callers.

Linear COW uses the explicit byte-per-position layout and protects its parent.
Opaque payloads (`bytes_per_pos=0`), including recurrent and TQ bodies, now refuse
partial COW. Copying the entire opaque body while changing the valid prefix would
not reconstruct a state at the fork point. Format-aware capture/reconstruction is
still required. Trusted runtime code must bind identity, preceding-block prefix,
token trace and typed body validation; storage does not prove those semantics.

## Executed evidence

The host tests use a real 8,650,912-byte payload and check copy ownership,
cross-principal refusal, deferred frees, L1 pressure, allocation failures before
eviction, old+new replacement peak, linear COW isolation, shrinking, full-slot
rollback and zeroed release. The snapshot module also retains/restores a durable
reference to this large body and rejects another principal. This is a storage and
metadata lifecycle test, not a native inference continuation.

`tests/kvcache_storage_test.c`: 239 checks, zero failures. Existing registry and
Time Travel tests still pass. The registry compiles with strict C99 warnings on
host and OpenOrbis; both model variants link/package. No native allocator is
configured and no new package from this library-only change was deployed.

## Remaining integration limits

- PR-50 adds optional bounded block verification and raises manifest/Time Travel
  limits to 64 references; see [journal evidence](KV-JOURNAL-STREAMING.md). Legacy
  adapters retain the 64 KiB block limit. PR-51 adds opt-in bounded log scanning;
  legacy logs remain capped at 64 KiB and atomic compaction is still pending.
- A 16K snapshot can require 16 attention bodies plus 24 recurrent bodies, carry
  and sampler references; raising capacity does not implement their capture.
- Capture must include full attention KV, recurrent state, MTP carry and sampler,
  under a generation lease; unused tail/padding must not export prior-session
  bytes. `engine_state_copy` alone is not a complete snapshot.
- Native CPU/GPU read coherence, restore equivalence, pressure behavior, latency
  and memory peak remain unmeasured. No L1 budget is inferred from host tests.
- PS4 1.54 accepted the FS syscall preflight, but concurrent replacement
  visibility and crash/power-loss durability still require separate evidence.

These limits keep the complete KV §5.6 gate pending. The storage change removes a
real size barrier; it does not redefine the acceptance criteria around one block.

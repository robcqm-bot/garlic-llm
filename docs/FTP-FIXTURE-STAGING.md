# Adapter fixture staging (PR-47)

`pc/ftp_fixtures.py` centralizes temporary LoRA-pair uploads used by hardware
validation and quality/scaling campaigns. It validates the native adapter-name
alphabet/63-byte bound, opens and checks both local regular files before any
console write (binary <=64 MiB, manifest <=64 KiB), refuses either preexisting
destination, uploads, and verifies each file by full remote SHA-256 readback.
It does not claim the adapter itself is valid: the native loader still checks
the manifest, fingerprint, weights and arena at activation.

Failed STOR may leave a prefix. The helper records a destination before each
attempt and rolls back only attempted new paths. A readback mismatch of identical
size is a failure. `StagingError` retains attempted paths and `cleanup_errors`;
incomplete/unknown rollback never becomes a successful transfer receipt. A lost QUIT acknowledgement after verified upload does not erase fixture ownership; failed login closes the connection before any STOR.

The quality evaluator stages inside its cleanup scope, tracks only successfully
owned pairs and refuses an active/nonempty registry before work. If a later
pair collides or fails, earlier owned pairs are cleaned while the unowned pair
is preserved. A secondary cleanup failure raises `EvaluationCleanupError` with
the original failure as its cause. Its CLI now writes `complete=false` and exits
nonzero if normal completion leaves cleanup errors or an unclean postflight.
Quality scores remain measurements, independently of operational completion.

The 1.51/1.53 validators and GPU-04 harness delete a pair only after their uploader
returned ownership. This is important when an upload refuses a collision.

**Concurrency limit:** this FTP server exposes no exclusive STOR transaction.
The listing check is not race-free against another writer between precheck and
upload. Run these fixtures with a single console writer. They are not an atomic
publication mechanism and establish no filesystem durability property.

Validation: 13 failure-injection tests, an HTTP-mock collision regression for
1.53, existing quality/validator/scaling tests, and a live PS4 1.53 round trip of
the 163,916-byte terse binary and 729-byte manifest. The live receipt is
`docs/validation/ftp-fixture-readback-153.json`; both files were removed afterward,
API idle, registry empty, no LoRA leftovers. Mock interruptions and failed
rollbacks were not injected into the physical console.

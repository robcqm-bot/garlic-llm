# Disposable native restart recovery probe (PR-63)

This diagnostic extends the measured syscall and concurrent-reader preflights.
It tests exact records across separate app launches without connecting native KV
persistence or asserting filesystem capabilities. It is not the journal/engine
integration gate and never produces `KvFsCaps`.

## Identity and ownership

A fresh host plan chooses 16 random bytes, represented as 32 lower-case hex digits.
One boundary is selected per experiment. The exclusively created directory is
`/data/garlic-kv-recovery-<run_id>-<boundary>`. Existing directories are refused;
preparation never adopts, cleans, repairs or overwrites an existing experiment.
The native module syncs the parent directory before creating baseline records.
A failed preparation retains its partial owned experiment for diagnosis.

Each exact 4,096-byte record contains `KVRP`, schema u32 LE 1, boundary u32 LE,
epoch u32 LE (0 old / 1 new), the 16-byte run ID, a 32-byte SHA-256 of header
bytes 0..31 plus payload bytes 64..4095, and a deterministic ID/boundary/epoch
pattern. Verification compares the entire record against an independently
regenerated expected old/new record, including header, digest, payload and EOF.
The one-byte oversize guard rejects oversized files. Records from a different
experiment or boundary cannot be reused. The Python plan independently encodes
both records and freezes their whole-file SHA-256 digests.

## Write order and boundaries

Every preparation first exclusively creates the directory, syncs its parent,
exclusively writes old `current`, syncs the file and syncs the directory. Only
then does it write the new `next`. The selected boundary controls the final
mutation:

| Boundary | Last mutation/barrier | Exact immediate state | Accepted recovery state |
|---|---|---|---|
| 1 | write/close next, no file sync | current=old, next=new | current=old; next may be absent, partial or complete |
| 2 | file sync next | current=old, next=new | current=old; next absent or exact new |
| 3 | rename next over current, no final directory sync | current=new, next absent | current exact old or new; next absent or exact new |
| 4 | final directory sync | current=new, next absent | current exact new, next absent |

A missing or invalid `current` always fails. Boundary 4 also fails if the old
pointer or any `next` survives. Read failures remain distinct from invalid data.
There is no fallback to an old record, file repair, snapshot reclassification or
cleanup in native verification. Preparation checks the exact immediate state
and leaves it on disk; verification only opens/reads/closes the two known names.

Successful prepare mask includes steps 1..6, optional 7 (boundary >=2), 8 (>=3),
9 (>=4), and verification steps 10/11. Steps are: exclusive begin, sync parent,
write old, sync old, sync baseline directory, write next, sync next, replace,
sync new directory, verify current, verify next/absence. A failure records only
completed steps and the first failed operation. Verification has mask 0 and
never independently claims that it performed the baseline sync.

## Opt-in and app versions

9B 1.56 / 4B 1.21 read an optional exact 35-byte
`/data/garlic_kv_recovery.txt` before GPU initialization:
`P` or `V`, 32 hex digits, boundary digit `1`..`4`, schema byte `1`.
`P` prepares, `V` verifies. Newlines, extra bytes, malformed IDs and unknown
schema/action/boundary skip the diagnostic. The app never deletes the flag.
Default boot has no recovery-probe writes. The older serial/concurrent probe
flag remains separate and should be absent for this experiment.

Native output is one JSON line after `kv fs recovery: `. The tool requires exact
schema/types, native POSIX backend, plan identity, boundary, mask/failure
frontiers and recomputed observation verdict. It omits unrelated boot metadata,
addresses and keys. Windows preparation explicitly stops at parent sync with
ENOSYS; host injected-ops tests are not native durability evidence.

## Reproducible workflow

```powershell
python pc/kv_fs_recovery_campaign.py plan --boundary 4 --out-dir build/fresh-recovery-case
```

The command refuses an existing output directory and creates `plan.json`,
`prepare.flag` and `verify.flag`, without console writes. Stage the verified
candidate and exact prepare flag only after checking the flag and experiment
paths are absent. The owner installs/opens the app normally and enables its API.
Remote CLOSE/INSTALL/LAUNCH/CLEAN and payload port 9090 remain quarantined.

```powershell
python pc/kv_fs_recovery_campaign.py capture --plan build/fresh-recovery-case/plan.json --ftp-host 192.168.137.2 --4b --out build/fresh-recovery-case/prepared.json
```

Only after a successful prepare receipt, confirm the remote flag still matches
the exact owned prepare bytes, then replace it with the planned verify bytes.
The owner closes and reopens the app through the console interface, enables the
API, and explicitly reports which restart action occurred. This initial campaign
uses an ordinary **app relaunch**, not console reboot or power loss.

```powershell
python pc/kv_fs_recovery_campaign.py capture --plan build/fresh-recovery-case/plan.json --ftp-host 192.168.137.2 --4b --out build/fresh-recovery-case/verified.json
python pc/kv_fs_recovery_campaign.py compare --plan build/fresh-recovery-case/plan.json --prepare build/fresh-recovery-case/prepared.json --verify build/fresh-recovery-case/verified.json --restart-kind app_relaunch --out build/fresh-recovery-case/compared.json
```

Each output is fresh; existing evidence is never overwritten. Comparison requires
distinct prepare/verify actions bound to the same plan. The reported restart kind
is operator testimony, not independently measured proof of boot or power state.
After collection, restore the original absent flag only if it still matches the
owned verify bytes. Retain failed/corrupt records. For successful owned cleanup,
list only the exact experiment directory, refuse unknown names, fully hash every
expected file before deletion and verify final absence. If private mode 0700
prevents FTP traversal, retain the experiment and record that limitation; do not
loosen permissions or invent a remote CLEAN operation. Native verification can
still read its own records. Never clean arbitrary
probe-like directories or remove a changed operator flag.

## Evidence limits and next gate

A clean app relaunch preserves the OS page cache; survival after it does not
prove storage durability. Even a reported unclean restart cannot establish a
universal guarantee. The diagnostic logs and later app initialization perform
other filesystem writes/syncs; those and elapsed time can flush earlier dirty
state. Boundary labels identify the last experiment mutation, not a guaranteed
still-dirty cache window when the operator interrupts power. Preparing several
boundaries in one boot would worsen that problem and is deliberately avoided.
Filesystem calls have bounded data/operation counts, not a hard latency timeout.

All reports keep `durability_verified=false`, `capabilities_promoted=false` and
the KV durability gate PENDING_HARDWARE. No automatic power action, restart or
remote process operation exists. A subsequent controlled crash/power protocol
needs externally correlated interruption timing, disposable namespaces, repeat
trials at each barrier, exact recovery receipts and explicit operator-managed
hardware actions. Journal recovery, GPU state identity, performance and the full
DOCX section 5.6 remain separate acceptance gates.


## Initial console preparation (2026-11-25)

4B 1.21 was installed/opened by the owner. API confirmed version/model/idle.
Experiment `40a20544c4b0c24784459a7edeaefe00`, boundary 4, completed all 11
operations (mask 4094), with baseline synced, exact new current and absent next,
zero error. The native immediate readback passed. FTP root listing shows the
experiment as a directory with mode 0700; absolute/relative CWD/NLST and direct
SIZE of current are refused. Thus there is **no FTP SHA readback of the record**.
Permission isolation is a plausible explanation, not a reproduced errno-level
cause. Package full SHA readback is separately verified. Permissions were not
changed; data is intentionally retained. The flag was switched to verify only
after guarding the exact owned prepare bytes. The subsequent verify startup also passed: mask 0, no baseline-write claim,
exact new current, absent next and zero errors. API 1.21/4B/idle plus two exact
inference smokes passed afterward. The owned flag absence was restored. The
private experiment is intentionally retained. The owner subsequently confirmed the requested normal app close/reopen. The
final comparison records operator-reported `app_relaunch`; the earlier unspecified
comparison is preserved separately. No console reboot or power loss is claimed.
See `docs/validation/native-fs-recovery-4b-121.json`.

Host: 694 C checks, five campaign tests, full 84/84 regression, independent API
1,047/0, strict C99 host/OpenOrbis and both package builds passed. Host tests
cover every injected prepare-operation failure, every recovery state pair,
corrupt/truncated/oversized/wrong-ID records, native read-through-EOF, refusal
to adopt an existing directory, Windows ENOSYS and strict capture/plan binding.
They do not establish PS4 recovery or storage durability.

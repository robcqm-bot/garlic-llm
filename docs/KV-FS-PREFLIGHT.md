# KV filesystem preflight (PR-45)

This diagnostic precedes the PS4 KV persistence gate in
`docs/design/P1-03-kv-cache-contract.md` §7/§10. It does not enable persistent
KV, return `KvFsCaps`, or promote the §5.6 gate.

## What is measured

The native C99 probe creates a new private scratch directory and refuses any
existing directory. It exclusively creates a 4096-byte `current` file, syncs it,
creates and syncs a different `next` file, calls `rename(next, current)` over the
existing target, syncs the directory, rereads the exact replacement bytes through
EOF, and checks that `next` is absent. Cleanup removes only these two names and
the newly owned directory. Unknown files cause directory removal to fail; cleanup
errors remain separate from the first operation failure.

`io_passed=true` means these operations returned success and cleanup completed.
It **does not establish concurrent atomic visibility or power-loss durability**.
Both verified fields stay false. No unlink-then-rename workaround is permitted.
File and directory sync acceptance are necessary observations, not proof that the
storage device persisted data. A filesystem call itself has no userland timeout;
the amount of data and number of calls are bounded, not storage latency.

## Console candidate (9B 1.54 / 4B 1.19)

Default boot only checks for the optional flag and does no probe writes. The exact
one-byte file `/data/garlic_kv_fs_probe.txt` containing `1` enables one diagnostic
per boot, before device/GPU initialization. Newlines and unreadable flags skip it.
The owner must arrange the normal manual package installation/launch; remote
INSTALL/LAUNCH and port 9090 remain quarantined.

Scratch directory: `/data/garlic-kv-fs-probe`. An existing directory is never
adopted or deleted. A failed cleanup is reported; inspect any leftover manually.
Results are written only as a JSON line after `kv fs probe: ` in the app's normal
boot log (`/data/ps4ai_log.txt`, or `_4b.txt`). The diagnostic flag is not deleted
by the app. Restore/remove an operator-created flag after the measurement.

Collect a receipt without console writes:

```powershell
python pc/collect_kv_fs_probe.py --ftp-host 192.168.137.2 --out build/hardware-s062/kv-fs-ps4.json
```

Use `--4b` for the 4B log, or `--log-file <saved-log>` for offline parsing. A
missing, duplicated, malformed, inconsistent, or stronger-than-supported report
is rejected. Raw boot logs, host addresses and credentials are omitted from the
receipt. `kv_durability_gate` remains `PENDING_HARDWARE`, even if I/O passes.

## Host reproduction

```powershell
$env:ZIG_GLOBAL_CACHE_DIR="$PWD/build/zig-cache"
$env:ZIG_LOCAL_CACHE_DIR="$PWD/build/zig-local"
toolchain/zig/zig.exe cc -std=c99 -Wall -Wextra -Werror -I chat pc/kv_fs_probe_main.c chat/kv_fs_probe.c chat/kv_fs_posix.c -o build/kv_fs_probe.exe
build/kv_fs_probe.exe build/new-exclusive-scratch
python tests/run.py --build-dir build/new-host-run
```

The host CLI exits 0 for complete I/O success, 1 for a measured failure, 2 for
usage/formatting errors. Windows uses `_commit` for file sync, standard C
`rename` for replacement and explicitly reports directory sync as unsupported.
The measured Windows backend fails at replacement (`failed_step=6`, errno 17),
with cleanup successful. This is a result for this backend, not a claim that
every Windows API lacks replacement support. The application uses native POSIX
calls on Orbis; its runtime result is still pending.

## Next evidence

1. Run this exact native candidate on PS4 and retain the syscall receipt.
2. If accepted, measure concurrent readers across repeated replacements with
   old-or-new byte equality, never treating a single reread as atomicity proof.
3. Plan crash/restart boundaries and independently verify directory/file
   persistence. Do not simulate a power cut by killing the host FTP client.
4. Only after backend requirements are established, connect the journal and
   engine snapshot path, then measure all §5.6 correctness/performance criteria.


## PS4 measurement on 2026-11-24

Version1.54 on firmware13.508.001 (native Pro/Neo flags0) completed every syscall probe step with io_passed=true and cleanup_error=0. See docs/validation/kv-fs-preflight-ps4-154.json. The original absent flag was restored and the scratch directory verified absent. Functional LoRA/MTP/Sidecar gates passed; the warm run had zero memory drift. Atomicity and power-loss durability remain unverified; this receipt is not KvFsCaps approval.


## Concurrent observation candidate (PR-62, 9B 1.55 / 4B 1.20)

Exact flag byte `2` runs the serial preflight followed by a calibrated concurrent
reader/writer observer before GPU initialization. Byte `1` retains the serial
probe alone; absent/malformed flags do not enable diagnostic writes.

Each record is 65,536 bytes: `KVAT`, version/epoch/size (LE u32), SHA-256 of the
16-byte header plus payload, and an independently predictable epoch pattern.
The writer exclusively creates and file-syncs `next`, then replaces `current`.
The reader opens its own handle, reads through EOF, validates full size/digest/
pattern, and counts missing, invalid and backwards epochs. A handshake requires
an initial read and observation after each publication; scheduler starvation
cannot pass without real reader activity. Production observation is 128 replaces;
max reader samples is 4,096. Each software wait permits 5,000 scheduler pauses
(1 ms requested each); filesystem calls and thread join have no hard wall-clock
timeout. Blocked kernel I/O can therefore still block this diagnostic.

The two-round negative control deliberately removes `current` before replacement
and waits until the reader detects the missing pointer. Only a completed control
with a detected gap and successful cleanup enables the production observation.
Scratch directories are `/data/garlic-kv-fs-observer-control` and
`/data/garlic-kv-fs-observer`. Both must be absent; ownership is acquired by
exclusive directory creation. Only owned `current`/`next` are cleaned. A failed
join retains its context and owned directory rather than freeing a live reader's
memory. Existing directories and unknown entries are never adopted or erased.

Native code uses existing SDK pthread exports and POSIX `rename`. Windows host
uses share-delete reader handles and `SetFileInformationByHandle`, class 22
(`FileRenameInfoEx`), with replace/POSIX flags. An earlier `MoveFileEx` backend
intermittently returned error 5 at replacement while a reader held the target;
its failed receipt is retained in build/hardware-s079. There is no unlink fallback
or retry-to-green. The bundled MinGW header incorrectly hides the class name
behind an NTDDI-sized `_WIN32_WINNT` comparison, so the documented class value is
used without falsifying the supported OS version. Host Windows evidence never
qualifies the native POSIX backend.

Primary API references:
- https://learn.microsoft.com/windows-hardware/drivers/ddi/ntifs/ns-ntifs-_file_rename_information
- https://learn.microsoft.com/windows/win32/api/winbase/ns-winbase-file_rename_info
- https://learn.microsoft.com/windows/win32/api/minwinbase/ne-minwinbase-file_info_by_handle_class

Collect sanitized evidence with:

```powershell
python pc/collect_kv_fs_observer.py --ftp-host 192.168.137.2 --4b --out build/hardware-s079/kv-fs-native4b-120.json
```

The collector requires exactly one serial report, one negative control and one
128-round observation, strict types/counters, recomputed verdicts and native
`posix_rename` backend. It refuses overwritten output, duplicate fields and
Windows evidence. It never emits raw boot metadata or credentials. A passing
finite observation does not prove universal rename atomicity, crash recovery or
power-loss durability. No native KV persistence or filesystem capability is
promoted; the durability gate remains PENDING_HARDWARE. Do not cut power or kill
processes as part of this probe. Those need a separate controlled recovery
protocol using disposable records, recovery across restart and operator-managed
hardware actions.

Host observer tests use process-specific scratch names. An initial full-suite
attempt collided with separately running repetition tests at the old fixed
scratch name, yielding EEXIST at begin with zero reads/replacements. That failure
is preserved, distinct from the earlier real replacement error. Two parallel
isolated test processes subsequently both passed 32 checks. Do not interpret
exclusive-directory collision as a filesystem visibility failure.


## PS4 concurrent measurement on 2026-11-25

Owner installed 4B 1.20; API confirmed version, Qwen3.5-4B and idle state. Serial
preflight passed all nine steps. Negative control completed two replacements and
eight reads, detecting one deliberately missing pointer. Positive observation
completed 128 replacements and 341 reads (340 during writer phase), 128 epoch
transitions, last epoch 128, zero missing/invalid/backwards reads and zero I/O or
cleanup errors. The owned opt-in flag's original absence was restored after a
value guard; all three scratch directories were verified absent. Two exact
post-probe inference smokes passed. See
`docs/validation/native-fs-concurrent-4b-120.json`.

Full host regression: 82/82; independent API: 1,047 checks, zero failures. Both
native packages built; 9B 1.55 remains local and unmeasured. The finite native
concurrent observation gate is passed, while universal atomicity, power-loss
durability and native KV persistence acceptance remain unestablished.

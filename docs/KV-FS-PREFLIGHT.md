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

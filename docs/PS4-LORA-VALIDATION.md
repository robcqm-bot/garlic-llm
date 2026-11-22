# PS4 LoRA validation â€” s057

Prepared 2026-11-21; hardware result recorded 2026-11-22 America/Hermosillo.
Current state: **1.47 kernel/arena experiment PASS on the owner's PS4. Own
temporary marker and root pair removed; no active adapter.** The default 64 MiB
arena still does not fit the observed 9B-plus-voice profile.
Receipt: [preflight and preparation](validation/ps4-preflight-s057.json).

## Measured with 1.47

The owner manually installed and opened the exact prepared package. SFO and
OpenAPI report 1.47; the full installed app.pkg SHA256 matches
`720b3f3cae730fae39b2b2fe37c2945634f80889ab4f767b7ec9c742fb4d364c`.
The fresh log records:

```text
lora: arena reserved 16 MiB; validation=1
lora: chart-qa-real ready, 12 of 16 MiB of the arena reserved
lora GPU validation: PASS cases=32 values=458752 max_abs=0 gpu_ms=58.504350
```

Both production kernels completed the bounded real-adapter experiment:
16 slots, one decode row and three prefill rows per slot, **458752 output values**
plus exact guard checks. The recorded GPU/CPU difference is zero for those
inputs and converted FP16 factors. GPU timestamps total **58.504350 ms** across
the dispatches; this is not total startup time, generation speed or a performance
A/B. The log interval from pair-ready to result is about 10.9 seconds, including
CPU reference work and synchronization.

Authenticated `/v1/lora` subsequently reports budget **16777216**, high-water
**13107456**, used **0**, active **null**, entries empty. This demonstrates actual
arena reservation, staging and reclamation, rather than inferring capacity from
the budget field. Health is idle. The source adapter and imported factors are
the same hash-pinned artifacts validated in host s056.

Cleanup verified expected remote hashes and removed only the three files owned
by this experiment: the one-byte marker and `chart-qa-real.lora.bin/.json` from
`/data`. Their absence was confirmed. API key and model files were untouched;
post-cleanup API still reports idle with no active/charged adapter. The running
process keeps its 16 MiB arena until exit. On the next manual launch the absent
marker selects the unchanged 64 MiB default, which was observed not to fit.

The bounded **kernel equivalence and 16 MiB validation-arena Gates** are now
measured on this console. This does not establish HF forward equivalence,
adapter quality, full LoRA chat behavior, sustained stability, performance A/B,
100-cycle reuse, concurrency, active-voice behavior, or usability of the default
production memory profile. Remote process/install
quarantine remains in force; no remote close/install/launch/clean or BinLoader
operation was used.

## Measured with 1.46

The owner installed and opened 1.46 manually. SFO reports 1.46 and a full FTP
read-back of installed app.pkg matches SHA256
`47efd2334ddf8c65691ab01b7fc50a27d2831772310e59e1c063a3f30218ef53`.
Authenticated health, LoRA and stats requests return 200. Fresh log:

```text
GPU memory used: 4494 of 4512 MiB
lora: Garlic had no 64 MiB left for the arena; no adapter can be staged
```

`/v1/lora` reports policy budget 67108864, used 0, high-water 0 and no active
adapter. The budget is not evidence of a successful reservation. The ordinary
GPU selftest checks add/cache behavior only, not LoRA kernels. No real LoRA
generation was attempted.

The 1.46 OpenAPI asset reported 1.34. Actual package/SFO hashes, not
that stale string, identify the build. 1.47 fixes its source and has the build
script inject the package version into the packaged schema automatically.

## Experiment definition (implemented and executed)

Default behavior keeps the 64 MiB policy. Only a file
`/data/garlic_lora_validate.txt` containing exactly byte `1` selects a 16 MiB
validation arena. That size was selected from the observed free tail and the
12.5 MiB converted pair; the reservation is now measured as described above.

In validation mode the startup scan accepts only `chart-qa-real.lora.json`.
It stages and activates the existing host-validated pair, compares production
`lora_mv` and `lora_mvr` dispatches with `lora_delta_ref`, then ends the generation
reference and deactivates the adapter before normal API use. It does not send
chat prompts or retain an active adapter.

For each of the 16 real plan slots the probe exercises one decode row and three
prefill rows, using distinct signed inputs and nonzero initial outputs. Eight
guard floats per row verify the output stride. Tolerance is
`1e-7 + 2e-4*abs(reference_delta)`; guard values must match exactly. Both CPU
reference and GPU output must be finite. The result logs case/value counts,
maximum absolute error and GPU dispatch time. Only an actual logged PASS can
close this bounded kernel-equivalence experiment.

Any failure stops startup in the existing CPU-drawn error screen before API
activation. On a submission error/timeout the probe returns -2, retains scratch
and staged factors and does not reuse command buffers; timeout does not prove
that GPU work stopped. A completed numerical failure may reclaim scratch, but
the error screen still prevents silent continuation of this validation boot.

Host mocks test correct results, corrupt output, a missing prefill row, failed
allocation, ambiguous submission failure and guard corruption: **13 checks PASS**.
These are control-flow tests, not GPU evidence. Full host runner is 27/28 because
the canonical api_run output is locked; the prior alternate build passed 987
checks. Independent read-only review covered the timeout lifetime issue and the
final failure paths. Local ELF/oelf/eboot/PKG build succeeded.

Verified package installed manually on PS4:

```text
/data/pkg/Garlic-1.47-720b3f3c-6b1855ea.pkg
41222144 bytes
SHA256 720b3f3cae730fae39b2b2fe37c2945634f80889ab4f767b7ec9c742fb4d364c
```

The pair has the same binary/manifest hashes as s056. The package, pair and
marker were read back after FTP upload. A previous staged 1.47 package with
hash prefix 43708819 was superseded during review: do not install that file.
Source hashes and ownership of staged files are recorded in the receipt.

## Reproduction and restoration

For another authorized reproduction, after manual installation/opening verify SFO and
installed package hash, capture the fresh log and read the probe result. If
startup succeeds, enable API with L3 and record its version/idle state and LoRA
budget/use/high-water. A PASS validates only these kernels, inputs, shapes and
hardware; it does not establish HF forward equivalence or adapter quality.

As completed in this run, after collecting a result remove only marker and root pair files created
by this experiment, after checking their expected hashes. Leave the API key and
model files intact. Removing the marker restores the default on the **next**
manual restart; it does not resize the arena in a running process. Record any
cleanup that remains pending instead of silently leaving a validation profile.

CLOSE/INSTALL/LAUNCH/CLEAN remote operations remain quarantined. No BinLoader
payload has been sent. Raw logs and the API key remain in ignored build output;
no credential is included in this document or its receipt.

## Sprint learning and next work

Keep the existing distinction between policy budget and measured reservation,
and between host tests, GPU kernel equivalence and model quality. The retained
harness and build-time OpenAPI version injection prevent repeating the manual
one-shot preparation and stale-version diagnosis; no extra skill is needed.
Next useful work is a separately controlled production memory profile and a
held-out adapter evaluation, with generation and voice behavior measured. Do
not turn this chart-QA kernel probe into a claim of coding-model improvement.

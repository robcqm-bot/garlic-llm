# PS4 LoRA validation — s057

2026-11-21. Current state: **1.46 identity verified; no 64 MiB arena in the
9B-plus-voice profile. 1.47 hardware probe prepared, not yet executed.**
Receipt: [preflight and preparation](validation/ps4-preflight-s057.json).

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

The installed OpenAPI asset still reports 1.34. Actual package/SFO hashes, not
that stale string, identify the build. 1.47 fixes its source and has the build
script inject the package version into the packaged schema automatically.

## Prepared 1.47 experiment

Default behavior keeps the 64 MiB policy. Only a file
`/data/garlic_lora_validate.txt` containing exactly byte `1` selects a 16 MiB
validation arena. That size is a hypothesis based on the observed free tail and
12.5 MiB converted pair; it remains unmeasured until this build starts.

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

Verified package waiting on PS4:

```text
/data/pkg/Garlic-1.47-720b3f3c-6b1855ea.pkg
41222144 bytes
SHA256 720b3f3cae730fae39b2b2fe37c2945634f80889ab4f767b7ec9c742fb4d364c
```

The pair has the same binary/manifest hashes as s056. The package, pair and
marker were read back after FTP upload. A previous staged 1.47 package with
hash prefix 43708819 was superseded during review: do not install that file.
Source hashes and ownership of staged files are recorded in the receipt.

## Resume and restore

After the owner manually installs this exact 1.47 and opens it, verify SFO and
installed package hash, capture the fresh log and read the probe result. If
startup succeeds, enable API with L3 and record its version/idle state and LoRA
budget/use/high-water. A PASS validates only these kernels, inputs, shapes and
hardware; it does not establish HF forward equivalence or adapter quality.

After collecting the result, remove only the marker and root pair files created
by this experiment, after checking their expected hashes. Leave the API key and
model files intact. Removing the marker restores the default on the **next**
manual restart; it does not resize the arena in a running process. Record any
cleanup that remains pending instead of silently leaving a validation profile.

CLOSE/INSTALL/LAUNCH/CLEAN remote operations remain quarantined. No BinLoader
payload has been sent. Raw logs and the API key remain in ignored build output;
no credential is included in this document or its receipt.

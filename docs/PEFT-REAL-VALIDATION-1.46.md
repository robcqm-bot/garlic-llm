# Real PEFT contracts and host validation in 1.46

2026-11-21. Supersedes the two host blockers recorded in
[the 1.45 validation](PEFT-REAL-VALIDATION-1.45.md). **Result: host import,
check, C staging/activation and reference deltas PASS with the original adapter.**
No PS4 access, deployment, GPU execution or quality evaluation occurred.
Detailed provenance, source/build hashes and results are retained in
[the validation receipt](validation/peft-real-1.46.json).

## Vocabulary: source and runtime are separate contracts

The runtime fingerprint remains exactly the one decoded from the real
`chat/assets_9b/model.idx`: vocab **248070**. `lora_check` still compares every
runtime fingerprint field with the independently loaded model before allocating.

The optional `--model-index` argument to `pc/import_lora.py` supplies independent
evidence for the source vocabulary: the same index's input embedding has
**248320** rows. Only the config's vocabulary comparison uses that source
dimension. Without an index the old strict vocabulary comparison remains; an
extra `source_vocab` field in a supplied fingerprint does not bypass it.

The importer checks the PMQ5 header, record count/layout, runtime dimensions,
per-layer matrix shapes, layer mask, head/embedding formats and byte sizes,
and the trimmed `ids` record's dimensions, size and placement. For the retained
q4s model this means flags 7 (output head, CPU embedding and vocabulary map),
a head padded to **248192** rows and a live ids count of **248070**. The index
also records a padded physical DeltaNet projection of **12416** rows; its logical
projection is 12352, rounded to a 128-row SWAR tile. Neither physical padding
changes the source vocabulary or relaxes the runtime fingerprint.

This is support for the project's concrete q4s/CPU-embedding trimmed layout,
not a complete index validator for every future PMQ5 layout. It does not inspect
the contents of the vocabulary map, establish tokenizer/template equality or
prove the revision of the original training weights. The manifest records
`source_model.index_sha256`, `source_vocab`, `runtime_vocab` and `trimmed_output`
as provenance; C continues to use the strict runtime fingerprint.

## Gated q_proj: preserve both outputs with the same rank

The actual HF q_proj B has shape `[8192,16]`: each of 16 heads stores 256 query
rows followed by 256 gate rows. The importer now maps both parts into Garlic's
physical **q|k|v|gate** projection (10240 rows):

| Output | Physical rows | Rank columns in this candidate |
|---|---|---|
| Query | [0,4096) | [0,16) |
| Key | [4096,5120) | [16,32) |
| Value | [5120,6144) | [32,48) |
| Output gate | [6144,10240) | [0,16), sharing query A |

Query and gate reuse the original q_proj A; the gate does not add another rank
or require duplicated A factors. The fused q/k/v rank is **48**, while wo has
rank **16**. Alpha/r=2 is folded into B before FP16 storage. No tensor or gate
row was stripped, and the original configs, fingerprint and weights were not
rewritten to obtain acceptance.

`lora_activate` accepts either the historical q|k|v prefix or the full physical
projection, and only when the view has the expected qkv geometry (including the
PMQ5 gate, when present). Partial gates and mismatching geometry are rejected
before publication. Products use 64-bit arithmetic. Existing prefix-only pairs
remain supported. The binary format stays version 2; this new full-gate pair
requires the updated **1.46 consumer**. A 1.45 consumer rejects its row range.
GPU kernels were not changed or validated on hardware.

## Candidate and independent evidence

Reused the original local public PEFT export
`manifesta/scientific-chart-qa-lora-qwen3.5-9b` at pinned revision
`053d68f4080a2473d169dba86e58bfc4f5a79370`. No new download was needed.
Its safetensors SHA256 remains
`a9bbed92a9377996a9852da8ddc1d3c3805ac798d69d7d995ea8a757ae9ce73d`.
The retained base config, adapter files, fingerprint and index hashes were checked
before and after the run. The local 4.64 GB base weights were hashed again and
still match the s055 receipt. This does not identify an installed PS4 artifact.

The converted binary is **13107360 bytes** (12.50015 MiB), SHA256
`0ce360a4c8dae63c6d92a05297b424d441e9d32aa4fc1f46c0d0b9a402ea6fcd`.
It has two targets, each with eight full-attention layer blocks. `--check`
compares binary and manifest in memory, and leaves their bytes and mtimes intact.

The opt-in driver `tests/validate_real_peft.py` compiles the real C consumer,
which independently decodes model.idx rather than trusting the converted
manifest. It calls actual `lora_stage`, `lora_activate` and `lora_delta_ref`.
The numerical oracle reads the original F32 PEFT tensors, computes the deltas in
HF order and scatters their output scalars per head; it does not call the
importer's mapper to produce expected results.

- **Exact factors:** all **6553600 FP16 coefficients**, across 16 blocks, match
  the independently reconstructed A/B factors and padded zeros byte for byte.
- **C math:** two input vectors (ones and a signed periodic pattern), 16 plan
  slots and 114688 values each; **229376 output values** compared. All pass at
  fixed rtol=2e-4/atol=1e-7. Maximum absolute C-versus-rounded-FP16 difference is
  **3.49246e-10**; relative L2 differences are 1.15e-7 and 1.82e-7.
- **Quantization separated:** rounded-FP16 versus original-F32 delta L2 error is
  approximately **0.02686%** and **0.02353%** for those vectors. This measures
  conversion error on the deltas, not model quality or full-model equivalence.
- **Negative controls:** substituting source vocab for runtime vocab is rejected
  before any staging allocation. Removing gate factors or swapping query heads,
  even with a matching binary hash and structurally valid pair, is detected by
  the numerical oracle in all eight adapted layers. Structural C acceptance of
  these intentionally wrong factors is not reported as numerical acceptance.

Independent read-only review checked the implementation and evidence. Synthetic
regressions also cover source vocabulary without index, mismatching index/config,
malformed ids/embedding geometry, a padded DeltaNet record, truncated query-only
q_proj on a gated model, legacy prefix activation and partial-gate rejection.

## Reproduce locally

From the repository root, using the retained s055 inputs:

```text
python tests/validate_real_peft.py --adapter build/peft-validation-s055/adapter --fingerprint build/peft-validation-s055/garlic-fingerprint.json --model-index chat/assets_9b/model.idx --input-receipt docs/validation/peft-real-1.45.json --weights models/qwen3.5-9b-q4s.bin --out build/peft-validation-s056/real
```

This is an opt-in real-data validator, not part of the ordinary fixture runner;
it needs the original inputs kept outside Git. It refuses optimized Python and
checks input hashes. It performs no network or console operation. Outputs,
mutated negative-control pairs, C executable, logs and the full receipt stay in
`build/peft-validation-s056/real/`. Only the compact receipt is committed.

For normal conversion and verification, supply the **same** index argument:

```text
python pc/import_lora.py build/peft-validation-s055/adapter --fingerprint build/peft-validation-s055/garlic-fingerprint.json --model-index chat/assets_9b/model.idx --out build/peft-validation-s056 --name chart-qa-real
python pc/import_lora.py --check build/peft-validation-s055/adapter chart-qa-real --fingerprint build/peft-validation-s055/garlic-fingerprint.json --model-index chat/assets_9b/model.idx --out build/peft-validation-s056
```

Host fixture runner: 26/27 PASS with a Permission denied lock on the canonical
api_run executable; the same final sources/flags compiled to a separate output
and passed all **987 checks**. Importer integration is seven tests PASS; LoRA
C suite is 153 checks PASS. Remote-update selftests passed with mocks only.
Local `python build_chat.py` produced 1.46 ELF/oelf/eboot/PKG successfully,
without upload. The PKG hash is recorded in the receipt.

## Gates and next work

No HF forward pass, image/text quality test, training-revision equality,
tokenizer/template equivalence, GPU execution or console memory measurement was
performed. The available arena is still a hardware Gate: being below the 64 MiB
policy ceiling does not prove that Garlic can reserve its arena in the current
9B-plus-voice profile. No close/install/launch/clean, FTP or payload was used.

The next useful validation is kernel/host equivalence and actual arena
availability when the existing PS4 Gates permit it; until then the adapter is
**host-validated only**. Keep the pinned originals and independent factor oracle.
The reusable lesson is to distinguish logical source dimensions, padded physical
matrices and runtime output dimensions, and to check both exact factors and
negative-control math. The importer and retained validator now encode that
distinction; another skill would duplicate those checks.

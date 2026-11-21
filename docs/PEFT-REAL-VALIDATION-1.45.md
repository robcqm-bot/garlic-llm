# Real PEFT adapter validation against Garlic 1.45

2026-11-21, host only. Baseline `b4fa016`. **Result: rejected; no deployable
pair produced.** This completes a negative compatibility validation with real
weights and a real adapter, not successful adapter integration or inference.
Machine-readable evidence: [validation receipt](validation/peft-real-1.45.json).

Follow-up: [1.46 host validation](PEFT-REAL-VALIDATION-1.46.md) resolves these two
contracts and validates the same unmodified adapter through C reference math.
This document and its receipt retain the original 1.45 negative result.

## Inputs and provenance

No owner-supplied Qwen adapter was available. A bounded search of the workspace,
G:/Dev/Projects and the local Hugging Face cache found no candidate for this base;
other-project ACE-Step adapters were not used. The wider project search reported
access-denied directories (primarily pytest caches); this is not an exhaustive
claim about all disks. No search or request was directed to the PS4.

Downloaded public files without credentials, remote code execution or additional
dependencies. The chosen candidate is a trained PEFT export, not the synthetic
fixture used by the importer selftest:

- Adapter: [manifesta/scientific-chart-qa-lora-qwen3.5-9b](https://huggingface.co/manifesta/scientific-chart-qa-lora-qwen3.5-9b/tree/053d68f4080a2473d169dba86e58bfc4f5a79370),
  pinned revision `053d68f4080a2473d169dba86e58bfc4f5a79370`.
  Safetensors: 15738176 bytes, SHA256
  `a9bbed92a9377996a9852da8ddc1d3c3805ac798d69d7d995ea8a757ae9ce73d`.
  The downloaded hash matches the Hub LFS hash. Its config declares
  `Qwen/Qwen3.5-9B`; it also preserves the original exporter label
  `togethercomputer/Qwen3.5-9B`. Neither label proves training-weight identity.
- Base config: [Qwen/Qwen3.5-9B](https://huggingface.co/Qwen/Qwen3.5-9B/blob/c202236235762e1c871ad0ccb60c8ee5ba337b9a/config.json),
  revision `c202236235762e1c871ad0ccb60c8ee5ba337b9a`, SHA256
  `d0883072e01861ed0b2d47be3c16c36a8e81c224c7ffaa310c6558fb3f932b05`.
  The adapter's shipped base config independently agrees on all seven dimensions
  checked by the importer. No base HF weights were downloaded.
- Actual local weights: `models/qwen3.5-9b-q4s.bin`, 4641752088 bytes, SHA256
  `3c06c19a93a00648c8032fa751324d6964ca84e4a19e08dcc62895391fef4bed`.
  Full-file hash matches the existing local manifest. These are the local weights
  recovered from the owner's earlier package; this run does not establish what
  binary is currently installed on PS4.
- Actual index: `chat/assets_9b/model.idx`, 11312 bytes, SHA256
  `a941bdaf4d031af36f8010aa5e56ab9f9991785401c64519f2f53f5d2d880295`.
  Identical to `build/chat/pkg/assets/model.idx`. All 308 records fit the local
  weights; the largest record end equals file size. The embedding has 248320
  rows; the final `ids` record has 248070 entries (992280 bytes).

## Fingerprint and observed rejection

The fingerprint was decoded from the actual PMQ5 header and per-layer records,
following `chat/engine.c:load_index` and `chat/main.c:lora_model_info`. It was
not inferred from the adapter manifest or substituted with synthetic dimensions:

```json
{
  "arch": "PMQ5", "base": "Qwen/Qwen3.5-9B",
  "tokenizer": "Qwen/Qwen3.5-9B", "chat_template": "qwen3.5",
  "layers": 32, "hidden": 4096, "inter": 12288,
  "heads": 16, "kv_heads": 4, "head_dim": 256,
  "vocab": 248070, "rope_dim": 64,
  "full_mask": 2290649224, "qkv": 10240, "delta_in": 12416
}
```

Base/tokenizer/template labels follow project conventions; they are not encoded
identities or cryptographic tokenizer evidence in model.idx. Numeric fields are
decoded from it. `qkv` is the physical q|k|v|gate row count; the importer currently
supports a q|k|v-only target of 6144 rows.

| Dimension | Base / adapter's base config | Actual Garlic index |
|---|---:|---:|
| Layers | 32 | 32 |
| Hidden | 4096 | 4096 |
| Intermediate | 12288 | 12288 |
| Heads / KV heads | 16 / 4 | 16 / 4 |
| Head dimension | 256 | 256 |
| Vocabulary | 248320 | 248070 |

The full-attention layers agree exactly: 3,7,11,15,19,23,27,31. Partial RoPE
also agrees (64). The real CLI, using the untouched downloaded base config and
adapter, returned **exit 1**:

```text
base config 'vocab_size' is missing or disagrees with fingerprint 'vocab'
```

This is a real interoperability blocker: Garlic's runtime fingerprint records
the trimmed output vocabulary, while the HF base config records the complete
vocabulary. It does not establish that the adapter was trained on a different
base. No files were generated in the empty output directory. Original input
hashes remained unchanged. The independent reviewer reproduced the rejection.

## Independent tensor inspection

The 64 original F32 tensors contain 3932160 parameters and cover exactly the
eight full-attention layers. Rank is 16, alpha is 32. A/B pairs, layer kinds,
finite values and FP16 representability after alpha/r=2 scaling all checked.
DoRA/rsLoRA are disabled, patterns are empty, bias is none and modules_to_save
is null. This is format inspection, not a quality evaluation.

| Member | A shape | B shape |
|---|---|---|
| q_proj | [16,4096] | [8192,16] |
| k_proj | [16,4096] | [1024,16] |
| v_proj | [16,4096] | [1024,16] |
| o_proj | [16,4096] | [4096,16] |

There is a second blocker even if the vocabulary distinction is addressed:
`pc/import_lora.py:map_targets` expects 4096 q_proj output rows, but the real
Qwen3.5 gated projection has 8192. `pc/modal_qwen35_9b.py` splits these as
`[heads,2,head_dim,...]` query/gate rows before storing q|k|v|gate. The current
LoRA importer deliberately leaves the output gate unchanged and cannot represent
this adapter faithfully. All 65536 gate B entries per adapted layer are nonzero;
discarding them would change the supplied adapter. We did not split, strip or
rewrite it to obtain a passing result. The q_proj mismatch was confirmed from
the tensor header and code independently; it is not a second observed CLI error,
because the real CLI stops at vocabulary validation first.

## Reproduction and limits

Local artifacts are in `build/peft-validation-s055/`: pinned download receipt,
original adapter/base configs, original safetensors, derived fingerprint,
`validate.py`, `validation.json`, `gate-diagnostics.json` and `import.log`.
Hashes for these evidence files are retained in the committed receipt. The
one-shot script uses assertions; the recorded execution used Python optimize=0.
It is not a new general-purpose tool or part of the synthetic test runner.

With the retained local inputs, from the repository root:

```text
python build/peft-validation-s055/validate.py
python pc/import_lora.py build/peft-validation-s055/adapter --fingerprint build/peft-validation-s055/garlic-fingerprint.json --out build/peft-validation-s055/converted --name chart-qa-real
```

The first command validates evidence and succeeds when the expected rejection
is confirmed; the second is the actual importer and must exit 1. Preserve an
empty converted directory. This distinction prevents a negative validation PASS
from being reported as an imported adapter PASS.

Baseline host runner: 26/27 suites PASS; the remaining api_run test could not
overwrite its locked canonical executable. Rebuilt with the same sources/flags
under `build/peft-validation-s055/api_run_test.exe`: 987 checks, zero failures.
Remote-update selftests also passed with mocks only. No production code changed,
so version remains 1.45 and no new PS4 build was performed.

No converted pair exists for C staging, activation or numerical delta comparison.
No HF forward pass, tokenizer/template equivalence, training revision identity,
quality, GPU execution or available 64 MiB arena was validated. The adapter does
not pin its training-base revision. No PS4 connection, FTP, payload, install,
launch, close or cleanup occurred; all hardware Gates remain unchanged.

## Next useful host work

Address the source-vocabulary versus runtime-vocabulary contract explicitly,
using the index's real embedding/ids evidence while preserving strict runtime
fingerprint checks. Separately, design and test the gated q_proj mapping with
the per-head permutation and the real C consumer before attempting this adapter
again. Both need a bounded implementation sprint; bypassing either check or
discarding gate weights is not validation. Only after host import and independent
C math agree should a console validation be considered under existing Gates.

Reusable finding: synthetic dimensions concealed two concrete real-model
contracts. Preserve this pinned negative candidate as a regression input outside
Git, with a small committed receipt rather than adding model weights or another
skill. Future work should use real source and runtime dimensions as separate
oracles instead of making one config imitate the other.

# Local Qwen3.5-4B backbone preparation (s073)

The coding4B candidate needs its exact base on PS4. The checked standard paths
contained no 4B backbone. This converter uses existing NumPy, no cloud rental,
PyTorch or new dependencies. It does not install or launch anything.

## Pinned source and budget

Base: Qwen/Qwen3.5-4B, Hugging Face revision
`851bf6e806efd8d0a36b00ddf55e13ccb7b8cd0a`.
Official ModelScope file revision for both shards:
`fcb1a040bb418b0b8add6f6f6c475386abc2cb97`.
Independent provider metadata agrees on sizes and SHA256:

| Shard | Bytes | SHA256 |
| --- | ---: | --- |
| 00001 | 5329398688 | 26a93f066e1916adb13453dae5a0c707c0fbc71299ed98779571a907b8e74c61 |
| 00002 | 3990429408 | cb544bd9bfae93dc59b0f22b292f5933573854a7f9b97835c67060d7d910e188 |

Source total: 9,319,828,096 B. Frozen native index: 306 records,
2,369,046,528 B output, Q4i. Start preflight: 93,486,022,656 B free disk,
25,721,151,488 B physical RAM. These are observed startup values, not reservations.
Metadata and download plan live under build/hardware-s073. Provider metadata
agreement is not a substitute for full payload hashing.

## Conversion contract

`pc/convert_qwen35_local.py` verifies complete shard size/SHA256, bounded
safetensors headers, non-overlapping spans and source shapes before output.
Config must match native index geometry, full-attention mask, tied embedding,
gates, convolution, RoPE and normalization. Inputs are mapped read-only;
matrices use 64-row tiles. Small FP32 tensors are capped at 1 MiB.

The conversion preserves the original Modal path's transforms: head-wise query
and gate reordering, Q/K/V/gate concatenation, DeltaNet QKV/Z/B/A concatenation,
1+w normalization and -exp(A_log). It writes existing native Q4i/scales offsets.
A fresh owned partial is fsynced and hashed before rename. Existing outputs,
partials and receipts are refused. This is a specific untrimmed native 4B
converter; compatibility with arbitrary checkpoints or hostile indices is not
claimed. It does not perform model-quality qualification.

```powershell
python pc/convert_qwen35_local.py --source models/qwen35-4b-source-851bf6e --plan build/hardware-s073/source-download-plan.json --index chat/assets_4b/model.idx --output models/qwen3.5-4b-q4i.bin --receipt build/hardware-s073/native-model-conversion.json
```

Six converter tests pass. A complete tiny BF16 checkpoint's output matches an
independent whole-matrix reference byte for byte, including multihead gating,
rectangular projections and tiles crossing concatenated parts. F16/F32 readers,
hash refusal, overlap rejection, no-clobber and failed-output cleanup are covered.
The full production model has not yet been converted or measured.

## Live pipeline and resumption

At checkpoint, downloader PID 15744/session 59932 and dependent queue PID 1572
were independently observed live. Paths:
- build/hardware-s073/source-download-status.json and source-download.log
- build/hardware-s073/conversion-queue-status.json and conversion-queue.log
- build/hardware-s073/native-model-conversion.json and native-model-conversion.log

The queue waits on the actual producer process and verified source completion,
then checks converter dependency hashes before running. It contains no remote
operation. A state file alone never proves liveness. Revalidate PID commandline
and process state on continuation; do not restart on a missing observation handle
or timeout. A terminal failed downloader can resume its owned partial by exact
HTTP range and eventual full SHA verification. Never run concurrent writers.
Do not edit captured converter dependencies while the queue is live without
handling that queue explicitly. Its shell observation handle was lost, but the
owned process was verified independently.

Pending: finish payload hashes, preserve source license, obtain actual complete
conversion receipt, independently inspect native output, transfer with complete
SHA readback, then manual package installation/start. Quality campaign must compare
4B base, 4B+adapter and the current 9B on the same held-out programming tasks.
A relative gain over 4B alone does not prove improvement over our existing 9B.

## Completed source/conversion/staging (s077)

Both source shards are now fully hash-verified. ModelScope ended two transfers
before the declared size; actual terminal processes/queue errors were preserved,
then exact partial offsets resumed. The final producer used the identical pinned
HF mirror with32MiB range caps, exact Content-Range checks, bounded retries and
response deadlines. No restart was triggered merely by an observation timeout.

Local conversion completed306tensors/2,369,046,528B, SHA256
`cbcc50caae9af1ac02cc6f4b3fbd797b8e08f0ae6407a3ba7bb16ab70cbd41a8`.
A separate real-output decoder checked961,536FP32values exactly and1,576Q4blocks
(50,432values) with independent scalar rounding/byte decoding. Tensor mapping
plan is shared with the converter, so this is not a completely independent
whole-model conversion proof. An in-memory changed embedding nibble was rejected;
no model bytes were altered. Native GPU/quality validation remains pending.

The model,4B1.19minimal package and coding4Bpair are staged on PS4 with complete
SHA256 readback. No installation/start occurred. Public receipts:
validation/model4b-local-conversion.json, model4b-native-sample-check.json and
model4b-staged-s077.json. This closes the asset-preparation dependency, not the
native4B hardware gate. Source/license/card files remain local and preserved.

## Native runtime gate (s078)

Owner manually installed and started4B1.19. The converted backbone now passes
native inference and100base/adapter/base lifecycle cycles. A61.5MiB zero fixture
also exercises the64MiB arena and refusal/recovery boundary. This supersedes the
previous pending runtime-load gate, not the remaining broad quality or FS gates.
Evidence: validation/native4b-119-runtime-validation.json.

# Quantization estimates must start from the packed index

PR-46 corrects the Phase 3 memory scenario planner. The tracked 9B
`chat/assets_9b/model.idx` declares all 32 `wgu` matrices as format 8 (`q3s`)
and all 32 `wdown` matrices as format 6 (`q4s`). The file's `q4s` name does not
mean every matrix is 4-bit. This is verified local index geometry; a model label
alone is not evidence about tensor formats.

The old planner assumed both MLP matrices were q4s and estimated 18 MiB saved
per converted DeltaNet layer. For the actual 9B index, `wgu` already receives the
3-bit saving. The additional opportunity is only `wdown`:

```
4096 * 12288 weights * (4.5 - 3.5) bits / 8 = 6,291,456 bytes = 6 MiB
```

The fp16 scale overhead is unchanged. Thus four selected layers save 24 MiB,
eight save 48 MiB, and all 24 DeltaNet layers save 144 MiB. Under the same rounded
4510 MiB baseline, a proposed 64 MiB arena needs eight such layers to retain a
calculated 2 MiB reserve; four do not fit. These are **calculations**, not a new
validated allocator profile or a recommendation to convert those layers.

`pc/quant_sensitivity_planner.py` schema 2 reads actual shapes, formats, byte
lengths and index SHA-256, computes savings per matrix, and records selected
layers. Unsupported packed layouts and inconsistent dimensions/ranges fail
closed. Scenario selection remains first-N DeltaNet layers, not a measured
sensitivity ranking. No scenario is labeled measured. The memory model remains
rounded and configuration-dependent; validate any proposed layout in hardware.

The 4B index starts with q4i MLP matrices. Its calculated additional saving is
8.4375 MiB per layer. This does not validate execution of 4B or its q3i speed.

## Local incremental distortion measurement

`pc/quant_weight_samples.py` reads only selected 128-row q4s tiles from the local
binary, decodes their little-endian SWAR layout, and measures re-quantization to
q3 using the existing quantizer. Already-q3 matrices are skipped. It never writes
the model and never downloads weights. It bounds layers, tiles, columns and
probe vectors before allocating; one tile is processed at a time.

Reproduction from the repository root:

```powershell
python pc/quant_sensitivity_planner.py --lora-mib 64 --out build/quant-budget.json
python pc/quant_weight_samples.py --out build/quant-local-samples.json
```

The 15 measured samples span early/middle/late DeltaNet layers 0/12/30 and
full-attention controls 3/31, three deterministic row tiles each. Their reference
is the **existing q4s reconstruction**, not original BF16 weights. Median
incremental SNR by layer is 15.008–15.508 dB; the lowest observed matvec cosine
among these probes is 0.974527. This small deterministic sample does not establish
a representative error distribution, task accuracy, or safe mixed-precision
policy. Sample byte hashes and index hash identify what was read; a full-file
model hash is not claimed.

An independent scalar packing oracle tests row halves, word runs, scales and
tile selection. Receipts:

- `docs/validation/quant-budget-index-aware-9b-64mib.json`
- `docs/validation/quant-wdown-local-incremental-samples.json`
- `docs/validation/quant-q4-vs-q3i-host-eval-index-aware.json`

The last receipt supersedes only the old synthetic evaluator's VRAM summary.
Its synthetic distortion experiment is unchanged. Historical receipts and s060
notes retain the old 18 MiB estimate as historical evidence, superseded here.
q3s kernels already exist in the baseline index; the pending performance gate
concerns **additional conversion of wdown**, not the mere presence of q3s.

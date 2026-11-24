# Offline SWAR weight codecs (PR-48)

`pc/swar_weights.py` separates q4s/q3s packing, decoding and the integer q3s SWAR
reference from conversion orchestration. Importing it reads no model metadata,
opens no weights and performs no network requests. NumPy was already a project
dependency. The converter imports the same public function names; the local
incremental-error sampler now shares its checked q4s decoder.

Both formats use 128-row tiles, 32-column blocks, paired row halves A/B and
little-endian fp16 scale pairs. q4s uses eight packed words per lane/block;
q3s uses six, with columns 30/31 split into high bits across three words each.
Public functions reject incomplete tiles, wrong lengths, invalid quantized
values and non-finite/unrepresentable fp16 scales. The q3s integer reference
checks vector geometry and the kernel's signed input bounds.

Validation combines:

- byte equality against an independent scalar wire oracle;
- SHA-256 fixtures recorded from pre-extraction routines at `0aebadc`;
- asymmetric row halves, word runs, column blocks, negative scales and explicit
  big-endian input arrays (the output stays little-endian);
- exact signed halfword products for positive/negative extremes, alternating,
  deterministic mixed and zero vectors, with a wrong-init negative control;
- a one-bit column-30 corruption control;
- execution of the converter's actual `check()` function against offline
  metadata/weight fixtures, including its default q3s gate/up branch and closed
  file handles.

The converter's old check treated `0.wgu` as q4s even when its default output was
q3s; it now chooses the matching decoder and zero point. A resource warning in
the offline test exposed unclosed input files, now scoped with context managers.
The conversion driver itself still needs its source metadata/weights for a full
conversion. No full conversion or BF16 download was run for this refactor. The optional q3i output check remains unsupported and now fails explicitly before a BF16 fetch.

Three actual local q3s gate/up tiles (layers 0/12/30) round-tripped byte-for-byte;
all their unscaled signed integer block products matched the independent dot
product. Receipt: `docs/validation/q3s-local-layout-verification.json`. This is
host evidence about layouts and integer arithmetic; the full 4,641,752,088-byte local model SHA-256 was also verified against its recovered manifest. It does not measure a GPU
dispatch, final float accumulation, throughput or task quality.

The 15-tile q4s incremental-error receipt was regenerated after sharing the
decoder and matched the previous receipt exactly except UTC. The historical
receipt is retained. Existing model binaries and package candidates were not
converted or replaced.

Reproduce the offline controls:

```powershell
python tests/swar_weights_test.py
python tests/quant_weight_samples_test.py
python pc/quant_weight_samples.py --out build/quant-samples-recheck.json
```

The converter file also normalizes legacy CRLF storage to LF during extraction;
use a diff ignoring end-of-line whitespace when reviewing semantic changes.

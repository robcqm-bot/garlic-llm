# PEFT census 2026-11-22 — PEFT adapters for Qwen/Qwen3.5-9B

Documentary census of public HF PEFT adapters declaring base `Qwen/Qwen3.5-9B`. Method: list endpoint filtered by tags `base_model:Qwen/Qwen3.5-9B`+`peft` (30 results), then per-repo metadata, `adapter_config.json` and README (3000-byte window) at immutable revisions. Coverage: 12 repos consulted (cap 30), **10 configs fetched — cap reached**, 10 READMEs, 4 file trees; no 429/403/401; HF only, no absence claimed outside it. Evidence file SHA256s are listed in `docs/validation/peft-census-2026-11-22.json`. Codex verification: 10/10 configs HTTP 200, dict-equal to saved copies, raw config SHA256s re-hashed locally; fingerprint bound to the real index `a941bdaf…80295` (248320→248070 trimmed); sizing formula reproduced, matching every CODEX-MEMORY-CHECK line.

## Results — all ten rejected for import as-is

| Repo | Rev | Config | Rejection | Bytes (Calc) |
|---|---|---|---|---|
| rlaope/Qwen3.5-9B-opencode-grpo-lora | `c386d81` | [pin](https://huggingface.co/rlaope/Qwen3.5-9B-opencode-grpo-lora/resolve/c386d81f61f9d3e84da3720d2907465e89b55780/adapter_config.json) | refused in_proj_a/b/qkv/z; fused wqkv 96>64 | 189,792,888 LB¹ |
| cometadata/funding-parsing-lora-…-GLM_4.5_Air | `214ba29` | [pin](https://huggingface.co/cometadata/funding-parsing-lora-Qwen3.5_9B-ep2-r16-a32-distill-GLM_4.5_Air/resolve/214ba29282747df5312b286b853492ee15c90664/adapter_config.json) | all members mappable; whole plan over both caps | 88,605,168 W² |
| bespokelabs/Bespoke-Nimble-9B | `bd792f4` | [pin](https://huggingface.co/bespokelabs/Bespoke-Nimble-9B/resolve/bd792f44ec8e265be861bfcdf4e05967ffe0e858/adapter_config.json) | refused in_proj_a/b/qkv/z; over both caps | 94,896,760 LB¹ |
| sthanika-ai/Sieve-9B | `2db4746` | [pin](https://huggingface.co/sthanika-ai/Sieve-9B/resolve/2db47467b00747e6a94db090b794e168a54b2bb8/adapter_config.json) | refused in_proj_a/b/qkv/z; fused wqkv 96 | 189,792,888 LB¹ |
| lion-ai/MedDecider-9B | `8c5bb5c` | [pin](https://huggingface.co/lion-ai/MedDecider-9B/resolve/8c5bb5c22a711ba25f7190ff184852035d92cf85/adapter_config.json) | r=64→fused 192/128; refused in_proj names | 379,585,144 LB¹ |
| SmuFypTeam5/GradingQlora | `a8d4260` | [pin](https://huggingface.co/SmuFypTeam5/GradingQlora/resolve/a8d4260bcb86997ceca0af577d75298c7c50c41a/adapter_config.json) | refused in_proj_qkv; fused 144/96 | 284,689,016 LB¹ |
| nvidia/Flora-TempSeg | `b6fa34c` | [pin](https://huggingface.co/nvidia/Flora-TempSeg/resolve/b6fa34c285da54b9c3e6550d93796a705e6faaf2/adapter_config.json) | every target a fully-qualified path — all refused | null³ |
| moondream/clef-lora | `fa67d07` | [pin](https://huggingface.co/moondream/clef-lora/resolve/fa67d07bf614582b7b798b41fab2c7852d63b34f/adapter_config.json) | base Qwen/Qwen3.8-27B mismatch (decisive); r=256 | null³ |
| jattokatarratto/EpiQwen3.5-9B | `2328085` | [pin](https://huggingface.co/jattokatarratto/EpiQwen3.5-9B/resolve/2328085b18331c71511bb08bf15978d23aa149ef/adapter_config.json) | refused in_proj_qkv/z; fused wqkv 96 | 189,792,888 LB¹ |
| kevinzhou21/…Flash-Lora-20261003 | `c7046a2` | [pin](https://huggingface.co/kevinzhou21/Qwen3.5-9B-Distill-Deepseek-V4.1-Flash-Lora-20261003/resolve/c7046a2505ea874b87b6d4218f2579b2f3a1162c/adapter_config.json) | target_modules is one regex string — refused | null³ |

Full 40-char revisions, pinned URLs and raw config SHA256s: JSON record. ¹ Lower bound: mapped part only, refused members excluded; conversion refuses before any total exists. ² Whole mapped set (wqkv 11,010,120 + wo 2,097,224 + wgu 58,720,424 + wdown 16,777,384 + header): exceeds the 64 MiB import cap and the 16 MiB arena. ³ null, not zero: nothing computable (no mappable members / base mismatch / regex expansion unknown). Licenses declared: apache-2.0 ×4, cc-by-nc-4.0, cc0-1.0, "other"; three declare none. Reference (not a candidate): `manifesta/…` @ `053d68f…79370` matches the local pin; locally validated reference fitting the 16 MiB arena (full-attention-only, r=16).

## Limits — not executed

No weights/binaries downloaded; no conversion/import/C staging; no GPU, generation or quality runs; no tensor-coverage inspection; no production recommendation. Documentary only; sample-scoped statement — no HF-wide absence and no future-compatibility claim.

## Learnings

- **Estimate geometry before downloading**: configuration contracts and geometry estimates against the pinned fingerprint rejected all ten as-is with zero weight downloads. Declared source sizes alone do not determine the fused FP16 layout: cometadata 116 MB source → 88.6 MB whole-mapped plan; rlaope 346 MB → 189.8 MB mapped-part lower bound.
- **64 MiB vs 16 MiB are different limits**: `LORA_MAX_BIN` (64 MiB) is the importer's conversion refusal threshold; the 16 MiB production arena is the operating budget. Importable-but-over-arena is still not production-viable; Every computable layout in this sample exceeds both; the other three fail a structural, base or regex contract.
- **HF labels are not contract**: base_model/library/task tags and card text never predicted member naming (four configs carry refused split in_proj names); one declared a different base; three lack licenses. A config at a pinned revision supports the initial filter; tensor and runtime contracts still require validation.

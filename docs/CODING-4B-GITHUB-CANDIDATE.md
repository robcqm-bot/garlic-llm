# GitHub coding4B candidate: host validation (PR-55)

The broader search found `ruvnet/ruvllm/weights/coding-4b`, an actual small PEFT
adapter for Qwen3.5-4B. It is a candidate for our 4B application, not an adapter for
the running 9B model and not yet a PS4-qualified programming expert.

## Exact source and conversion

- Repository: [RuVLLM](https://github.com/ruvnet/ruvllm/tree/f88f939c7af964d41cc0ce2dbe4caaec96b5db1f/weights/coding-4b).
- Commit: f88f939c7af964d41cc0ce2dbe4caaec96b5db1f.
- Separate tree: ca68c489027d27e0a3adceb8153f2f1135fc302b.
- Base revision: Qwen/Qwen3.5-4B at851bf6e806efd8d0a36b00ddf55e13ccb7b8cd0a.
- PEFT: rank8, alpha16, down_proj layers16..31, FP32 source6,033,952B.
- Source SHA256:729d235e0c70c545ad15d73afd371f36a84fe828328ff366f450dc2f0a69f674.
- Converted:3,014,776B, 16blocks, fp16, alpha/rank applied to B.
- Converted SHA256:280a5bd528a3645c193db1c60479ba9fc2ab18451d5577275d1839518001ce30.

Metadata sizing preceded the bounded download. Every source artifact was checked
against its immutable Git blob; manifest-listed files also matched their SHA256
and byte counts. LICENSE/NOTICE were retained with the local source. No remote
project code executed, no new dependency installed, no package or profile changed.

The existing native-C LoRA consumer loaded the converted pair against our actual
4B model.idx and reproduced all16 layer deltas against an independent fp16 oracle
(rtol1e-4, atol1e-5). Maximum relative L2 difference against source FP32 on this test
input:0.000651952 (approximately0.065%). This measures arithmetic conversion, not
coding quality or native GPU performance.

## Real compatibility fixes

Preflight previously ignored PEFT layers_to_transform. It now shares selector
validation with the importer, handles inactive module families and refuses source
tensors outside the selected layers. The previous32-layer6,029,496B estimate
becomes the exact16-layer3,014,776B converted file size.

The real4B index exposed another assumption hidden by9B: attention and DeltaNet
output projections have2,560 rows but4,096 input columns. Index validation, sizing
and conversion now use head products rather than assuming square hidden-width
matrices. Rectangular synthetic imports, actual4B index checks and an independent
C-consumer numerical case cover this. Old synthetic indices were corrected to
match their own declared DeltaNet head dimensions. Prior4B census estimates for
these output projections must be refreshed before admission.

The three existing9B adapters reconvert to their exact validated binary hashes.
Full host regression:76/76; importer13tests, census5tests and source watcher6tests.
Native runtime sources did not change; previous package link evidence is retained.

## Remaining physical and quality gates

The expected4B backbone `/data/qwen3.5-4b-q4i.bin` was absent at the two console
paths checked and the standard local models folders. Its absence was verified
with corrected absolute-path handling; the initial doubled-path probe was not
used as evidence. No4B installation/start was attempted. The public Garlic model
repository metadata did not list a4B release file in this check.

Obtain/convert the exact4B backbone and verify its index/layout/hash, then prepare
one concrete manual-install/start handoff under the deployment quarantine. Compare
base4B and adapter on identical held-out programming tasks, capability anchors,
latency/memory and lifecycle restoration. The creator's tool-use results and
production_qualified=false marker remain distinct from our eventual PS4 results.
The stronger programming battery and other expert areas remain active work.

Evidence: [source/conversion/C receipt](validation/coding-4b-github-host-validation.json).
Local artifacts: build/hardware-s072/ruvllm-coding-4b/{source,pair}; weights are not
tracked in Git or pushed. Reusable learning is shared native geometry and PEFT
selection, plus explicit commit/tree verification; no new skill is needed.

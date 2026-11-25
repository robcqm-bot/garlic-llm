# Expert qualification, sources and update tracking (s071)

The owner requested broader discovery beyond Hugging Face and continued tracking
of creators' improvements. Sources and competence are separate questions.

## What counts as an expert here

A LoRA is a weight adaptation, not proof of expertise. The current bank has native
compatibility and small paired evaluations, not broad qualification in coding,
general knowledge or visual generation. We distinguish:

1. Compatible candidate: verified base, geometry, license and memory envelope.
2. Hardware-tested specialist: runs/restores correctly; named task results exist.
3. Domain-qualified specialist: improves on the same base across independent
   held-out tasks, preserves capability anchors, and passes our PS4 protocol.

Our current three adapters do not earn the third label for the owner's new areas.
Terse is specifically a training-free rank1 weight-space brevity edit. The
creator documents broader math and coding regressions, so our six-item gain must
not become a general coding/math recommendation. Original source:
[Terse creator card](https://huggingface.co/glitch401/qwen3.5-9B-terse). ChainCheck and ChartQA retain
their own narrower scopes and measured limits.

## Broader discovery actually performed

- GitHub: `ruvnet/ruvllm` publishes `weights/coding-4b`, including PEFT config,
  manifest, hashes, model pin and reports. This is a concrete new candidate found
  outside the previous Hub search. BaseQwen3.5-4B, rank8, down_proj layers16..31.
  Source file is 6,033,952 B. In s072 it was hash-verified and converted to
  3,014,776 B; all 16 layers passed the host native-C consumer. The scanner now
  respects PEFT layer selectors. PS4 measurement and quality improvement remain
  pending; the 4B backbone was absent at the checked local/console paths.
  The creator explicitly marks it not production-qualified. Its second training
  round was rejected for arithmetic regression, demonstrating why a newer version
  is not automatically a better expert. Primary source:
  [coding-4b source](https://github.com/ruvnet/ruvllm/tree/main/weights/coding-4b).
- ModelScope: public Qwen3.5-9B revisions endpoint queried; master exists. Also
  inspected kev-9b as a lead: it is a different decision/head architecture and
  Qwen9B-Base lineage, not a drop-in coding LoRA for our9B. No independent compatible
  adapter was verified there in this pass. Source:
  [ModelScope Qwen](https://www.modelscope.cn/models/Qwen/Qwen3.5-9B).
- Kaggle Models: public API returned20 models on the first Qwen3.5 search page,
  including full models and alternative formats. This is neither an exhaustive
  search nor20 new experts. No independent compatible adapter verified yet.
  [Kaggle catalog](https://www.kaggle.com/models?searchQuery=Qwen3.5).
- Civitai: public API returned landscape LoRAs with author/version/file SHA256.
  These examples target SD1.5; they belong to a visual generation backend, not
  Garlic's Qwen language model. No image or weight payload downloaded. Official
  example: [Civitai landscape example](https://civitai.com/models/192605).

Evidence: validation/multi-platform-expert-discovery.json. Never count mirrors or
alternate quantizations of the same weights as independent expert improvements.
Distinguish publisher claims from locally reproduced results.

## Working update checker

`pc/expert_source_watch.py --out build/expert-source-check.json` checks the pinned
registry in docs/expert-source-watch.json without downloading or adopting weights.
Ten sources now have content-level checks: three current Hub adapters, the
GitHub coding4B scope, one Civitai visual-discovery example, the ModelScope
4B base model, three visual backbones and a scoped diffusion-engine source. ModelScope checks explicit scoped file SHA256 and per-file
revisions; missing files fail the check. Kaggle remains discovery-only. Run this check at the beginning of each expert-development sprint.

Changes are separated into weights, configuration, license, evaluation and other
documentation/code. GitHub now resolves the commit and its separate tree SHA, then
fetches that exact tree; both identifiers must agree. Civitai uses
version/file fingerprints. Errors, oversized/incomplete metadata and inconsistent
revision/content pairs never become a fresh 'unchanged' result. Baselines are
never silently advanced; the output cannot overwrite its registry.

Initial live check:5/5 unchanged. The three current upstream weight SHA256 values
also match the local source files used for their validation. This proves content
identity at the observed revisions, not a recovered historic download timestamp.
No upstream new weight revision was found for those three in this check.

## Adoption gate and continued work

A changed source means 'review', not 'quality improved'. Read the changelog and
new evaluations (including negative ones); compare exact base/tokenizer/template,
module/rank and memory; verify source/import hashes; run paired held-out quality,
regressions and hardware lifecycle tests; retain the prior artifact and receipts.
Changes solely to documentation can still change our recommendation, as Terse's
limitations demonstrate. Creator release cadence or maintenance is not guaranteed.

No scheduled automation or background notification was created. This is a local
sprint check with explicit reports. The small GitHub 4B candidate is now converted and checked in host C. Next:
obtain the matching 4B backbone and complete a paired native quality campaign;
keep the reusable coding battery and visual backend decision on the roadmap.


## Revision-identity correction and actual tensor check (s072)

The initial GitHub branch-tree endpoint returned the same identifier as the
commit endpoint. We had labeled that value a tree SHA. During source preparation,
a commit/tree cross-check refused the download before reading any weights. The
watcher now resolves the commit first and verifies the separately addressed tree.
The explicit registry correction proved every scoped file hash unchanged:
commit `f88f939c7af964d41cc0ce2dbe4caaec96b5db1f`, actual tree
`ca68c489027d27e0a3adceb8153f2f1135fc302b`. This corrects provenance metadata;
it does not adopt a new weight revision. The earlier receipt remains historical.

Actual conversion also exposed square output-projection assumptions hidden by
9B: 4B has 2,560 output rows and 4,096 input columns for both attention and DeltaNet
output projections. Index-aware import and sizing now use those head products.
The 4B down-projection candidate converts exactly to 3,014,776 B (SHA256
`280a5bd528a3645c193db1c60479ba9fc2ab18451d5577275d1839518001ce30`).
All16 layers passed the existing C consumer against an independent fp16 oracle;
maximum relative L2 error against the original fp32 source on the test input was
0.000651952. This is arithmetic evidence, not a quality score. Re-converting the
three validated 9B adapters preserved all three binary SHA256 values.

Evidence: [host receipt](validation/coding-4b-github-host-validation.json).
Earlier 4B census output-projection size estimates must be refreshed with the
corrected sizing before candidate admission; historical compatibility counts are
not a substitute for a new preflight.

## Local backbone preparation (s073)

ModelScope official 4B shard metadata matches the pinned Hugging Face base revision
used by the GitHub adapter. This is a verified mirror relationship, not a new
expert. Live watcher: validation/expert-source-watch-s073.json, 6/6 unchanged.
The source download and native conversion remain pending until their full receipts
say complete; see QWEN35-LOCAL-CONVERSION.md.

## Visual discovery scope (s076)

SD1.5, Tiny-SD and SD-Turbo now have whole-repository metadata baselines. The
stable-diffusion.cpp engine has a small explicit source scope; its GGML submodule
and backend internals are not covered by that scope. These four entries are
discovery candidates, not installed models or new experts. Initial live check
10/10 unchanged. See VISUAL-BACKEND-FEASIBILITY.md for measured/calculated limits.

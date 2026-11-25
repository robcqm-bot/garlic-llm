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
  Source file is6,033,952B; no payload downloaded yet. The current scanner's6,029,496B
  estimate assumes32layers; selected16-layer arithmetic gives3,014,776B. Both fit
  4B's64MiB, but exact tensor/import validation and PS4 measurement are pending.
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
Five sources currently have content-level checks: three current Hub adapters, the
GitHub coding4B scope and one Civitai visual-discovery example. ModelScope/Kaggle
remain discovery-only in this tool; do not report them as automated version
coverage. Run this check at the beginning of each expert-development sprint.

Changes are separated into weights, configuration, license, evaluation and other
documentation/code. GitHub pins are explicitly treeSHA, not commitSHA. Civitai uses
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
sprint check with explicit reports. Next: verify the small GitHub4B candidate's
actual tensors and fix the scanner's selected-layer estimate before conversion;
keep the reusable coding battery and the visual backend decision on the roadmap.

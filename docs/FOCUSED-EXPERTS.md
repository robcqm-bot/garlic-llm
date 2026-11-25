# Owner priorities: programming, visual creation, general knowledge

The owner redirected work on 2026-11-24 toward these areas. Existing chart/RAG
adapters remain available, but their validation is not evidence of coding or
visual-generation expertise. KV checkpoint work stays in the backlog; it is not
the next feature priority.

## Measured starting point: native PS4 1.54 / base 9B

Four newly generated Python functions passed 4,832 independent checks after
review of their exact SHA-256 sources: stable deduplication, first-match binary
search, run-length encoding and closed-interval merging. Cases include empty
inputs, duplicates, negatives, independent randomized oracles, input preservation
and a read-count check on a 10,000-element binary search input. Only those four
reviewed sources executed, in separate temporary Python subprocesses. Existing
`pc/coding_battery.py` remains a mock-only battery; this new hardware receipt does
not relabel its fixtures as real-model results.

Six basic Spanish multiple-choice questions passed 6/6. This is a small baseline,
not proof of broad factual reliability or a culture-general benchmark. A general
LoRA should be added only if paired measurements improve on the base without
regressions. Fresh/current facts require a source-connected retrieval path.

The base also produced a valid image-prompt JSON and a three-shot, 12-second
water-cycle video plan. Both passed their requested structural constraints.
No image or video was rendered. One narration contained U+FFFD; two targeted
accent-copy/JSON probes passed afterwards, so its cause remains unconfirmed.
Structured output and text integrity must be separate gates before rendering.

Receipt: [focused-experts-base-154.json](validation/focused-experts-base-154.json).
No adapter/configuration was changed; postflight idle, active=None and used=0.

## Candidate findings: pre-download geometry, not quality approval

- [blackshell69 coding/agentic](https://huggingface.co/blackshell69/Qwen3.5-9B-distilled-coding-agentic):
  calculated 177,209,840-byte import, fused rank96 exceeds64 and declared local-path
  base is not verified against our base. It exceeds the 16 MiB arena and64 MiB
  import cap. No weights downloaded or compatibility override applied.
- [deanoshuang agent SFT](https://huggingface.co/deanoshuang/qwen3.5-9b-agent-sft-lora)
  and its v5ep2 sibling: calculated291,242,752B; fused ranks96/128 exceed64. Not
  importable under current limits. Training claims alone do not override these.
- [QuantumCoder](https://huggingface.co/itsalissonsilva/QuantumCoder-9B) targets
  specified quantum circuits translated into Qiskit/Cirq/PennyLane; it is not
  general programming. Its20,021,472B import also exceeds the current arena.
- [CTFAgent](https://huggingface.co/itsalissonsilva/CTFAgent-9B-Offline-Labs):
  metadata preflight44,761,520B, above16 MiB; specialization must be evaluated on
  relevant offline programming tasks, not inferred from its name.
- [nynxz rewriters](https://huggingface.co/nynxz/Qwen3.5-9B) are ComfyUI-format
  prompt-rewriting LoRAs with no root PEFT config. They are not direct pixel/video
  generators or already compatible Garlic adapters.
- [yoiko image-prompt model](https://huggingface.co/yoikoarmor/Qwen3.5-9B-yoiko-img-prompt-gen-instruct-7-Q4_K_M-GGUF)
  is a full merged GGUF distribution; no root PEFT adapter config was found. It is
  not a small drop-in adapter for the currently loaded model.

Pinned metadata and calculated limits:
[focused-experts-preflight.json](validation/focused-experts-preflight.json).
No candidate here has gained a new PS4 quality-validation badge.

## Next implementation and acceptance

1. Preserve this baseline and build a reusable real-model paired coding battery,
   including harder debugging, C and SQL cases. Keep source review and executable
   independent tests; do not substitute syntax/format acceptance for correctness.
2. Select a coding adapter with verified base and geometry; if an arena profile
   change is necessary, measure it on PS4 before claiming availability. Do not
   silently prune/re-rank weights and call them the original adapter.
3. Define visual-job contracts: request -> structured prompt/storyboard -> actual
   renderer -> verified artifact. A text LoRA only covers the language stage.
   Choice of renderer and PS4/companion placement must remain explicit; no visual
   engine is installed or assumed by these tests. This PC currently reports an
   AMD Radeon HD6800 with1 GiB VRAM, not a measured modern diffusion/video backend.
4. Expand culture-general coverage and Spanish text integrity; retain the base
   as control and measure factual improvement before adding a general adapter.

Reusable learning: model names are insufficient for expert selection; exact base,
module geometry, memory and task scope precede downloads. A small live baseline
is already more useful than declaring a new expert from a model card. No skill
addition is needed for this sprint.

## Source breadth and continued qualification

The owner requested broader discovery and creator-update tracking in s071.
See [source tracking](EXPERT-SOURCE-TRACKING.md), its pinned registry and live
receipts. GitHub yielded a small coding4B candidate. ModelScope/Kaggle/Civitai were
also queried, with compatibility and mirror limits recorded. The current bank is
not broadly qualified for the three new areas; Terse is a brevity weight edit
with creator-documented regressions outside its narrow goal. Never recommend it
as a general coding expert based on our small math-terse sample.

## Harder native coding control (s077)

The reusable real coding harness is now implemented (REAL-CODING-CAMPAIGN.md).
Actual PS4 API/model/OpenAPI preflight confirms1.54,Qwen3.5-9B,adapterNone.
Three new deterministic first-pass tasks yielded1/3pass: SQL passed60independent
datasets; C compilation was refused for signed constant overflow (the accumulator
also lacks a pre-multiply bound); LRU failed as returned. The class-only wording
may explain its missing OrderedDict import, so that alone is not treated as proof
of weak logic. A separately reviewed diagnostic supplying only the allowed import
still reproduces capacity0KeyError and eviction of another key on an existing-key
update. No model logic was silently repaired and the primary score is unchanged.

Evidence: validation/focused-experts-base-154-hard-coding.json. These are different
questions from s070's4easyPython functions, not a measured regression of the same
suite. No new adapter was evaluated. The result makes the need for an independent
coding expert/verification workflow concrete; it does not qualify or disqualify
all tasks of the entire model. Keep the same prompt/evaluator hashes for4B/LoRA.

# Spanish knowledge campaign (s075)

Six elementary MCQs cannot qualify a general-knowledge expert. This campaign uses
all 57 subjects of the Spanish test split of Cohere Labs' Global-MMLU as a broader,
reproducible control. It does not claim to measure all cultural knowledge.

Primary sources: [dataset and card](https://huggingface.co/datasets/CohereLabs/Global-MMLU),
[authors' paper](https://aclanthology.org/2025.acl-long.919/). The card declares
Apache-2.0 and describes mixed translation/post-editing and cultural limitations.
This frozen dataset is not a current-events or factual-freshness test.
Benchmark familiarity, translation errors and cultural bias remain possible;
paired gains need error review and independent fresh tasks before qualification.

## Frozen data and plan

Dataset revision `0e619dbeb34206cd48705a1a0ea7fb21cae09993`, Spanish test parquet
4,327,396 B, SHA256 `efbcc4ce1cf14f2f43f7b05be49a9a1153b2893c59d2f660c3bb58679801dccb`.
All 14,042 rows/57 subjects were parsed and checked. The pinned source card's
Git blob and SHA256 were verified. Files/receipts/plans live in build/hardware-s075;
public provenance is validation/knowledge-campaign-preparation.json. No dataset
question payload is redistributed in the Git repository.

PyArrow was already installed; no dependencies were installed. Only preparation
needs it; collection/scoring use the standard library and existing API client.

```powershell
python pc/knowledge_campaign.py prepare --source build/hardware-s075/test-00000-of-00001.parquet --out build/hardware-s075/another-pilot-plan.json
```

Default: deterministic hash-ranked two questions per subject, 114 unique questions.
Each is asked in its original order and a reproducible nonidentity cyclic order:
228 requests. Option permutation also moves the expected answer correctly.
This is a pilot, not a full 14,042-question score. `--per-subject 0` produces the
full 28,084-request two-order campaign; it is prepared, not executed.

Pilot plan SHA: `6442e43ca9e6e0a13ec2411ad303f741195e67a05cf34a6c715fa8006479249b`.
Full plan SHA: `54f8b9a04190d5d7e9453d1827ffc97c913e5b2d36dc84ef43aae04fe72b1b76`.
Categories: STEM, humanities, social sciences, medical, business and other. These
are academic benchmark categories, not user-facing advice or specialist credentials.

## Native comparison protocol

```powershell
python pc/knowledge_campaign.py collect --plan build/hardware-s075/pilot-plan.json --key-file build/hardware-s057/api-key.txt --out build/hardware-s075/base9b --label ps4-154-base9b
python pc/knowledge_campaign.py compare --plan build/hardware-s075/pilot-plan.json --base PATH_TO_BASE_REPORT --candidate PATH_TO_CANDIDATE_REPORT --out NEW_COMPARISON_PATH
```

Requests include only the question/options and Spanish answer instruction; expected
answers and source annotations never go into model payloads. Temperature0, seed17,
max_tokens16, no retries/rephrasings. Accept exactly one stripped A/B/C/D and a
stop finish, with no U+FFFD. Format failures, actual length truncation and text
integrity failures are separate counters. Accuracy over all items counts invalid
responses as wrong. Category scores, subject macro accuracy, both-correct pairs
and answer consistency across option order are reported separately.

This generates a letter; it does not use official MMLU likelihood/logprob scoring.
Do not compare these scores directly with published leaderboard numbers. Two
orderings of the same question are correlated, not independent factual questions.

The collector verifies idle, exact adapter and stable reported model metadata,
and records OpenAPI info/profile. An operator label is not proof of model weights;
use native package/model source receipts as well. No adapter activation or remote
installation is performed. Errors persist incomplete reports; use fresh output
folders. Comparison requires complete reports with exactly the pinned item set,
recomputes grades from raw answers, and refuses plan mismatches and duplicates.
Stored summary/score booleans are not trusted. Same questions/plan must be used
for9B,4Bbase,4B+LoRA; winning only against4B is insufficient for deployment benefit.

## Evidence and next gate

Five host tests cover deterministic selection, option/answer remapping, full mode,
strict grading and consistency, duplicate/tampered plan rejection, no answer-field
leakage, adapter mismatch, recomputation and partial-report refusal. Simulated
client tests do not establish model accuracy. No new real responses were collected:
API8080 and FTP2121 timed out at the latest service probe. Native measurement
remains pending. The 4B source downloader and dependent conversion queue remain
separate live jobs; no complete backbone receipt exists yet.

Full-source integrity audit: two questions have an empty option and twelve have
duplicate option text; no U+FFFD was found. The fixed pilot includes one duplicate-
option question (business_ethics/test/2), whose expected D remains distinct from
the duplicated incorrect A/B choices. No source row or answer was silently
filtered or repaired. Exact IDs and duplicated-correct-answer cases are retained
in the public preparation receipt; review these before a full benchmark claim.

## Native9B baseline completed (s077)

Actual1.54/Qwen3.5-9B/adapterNone completed228/228requests:163correct(71.49%),
0format/integrity/truncation failures.70/114unique questions were correct in both
orders;28/114changed semantic answer after option rotation. Receipt:
validation/knowledge-base9b-154-pilot.json. This remains a pilot under generative
letter scoring, not official MMLU or broad expertise. No revised-prompt experiment
was run: the owner redirected effort to other LoRA candidates and then back to
backlog development. Preserve these controls for future comparisons.

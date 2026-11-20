# Contribution preparation (private working note)

The owner authorized future contribution to leonardo-alegria/garlic-llm using
robcqm-bot, after validation. Authentication is verified; no public write yet.

Privacy is an explicit release gate. Never push this local main branch or its
history: it contains continuity notes and console-specific evidence. Start a
new branch whose only ancestor is the verified public upstream. Apply reviewed
code changes as patches, then create fresh commits. Do not push all branches/tags.

Use an explicit path/hunk allowlist for each PR. Exclude todo+s*.md, local audit
notes, this plan, captures, logs, models, packages, toolchains, deployment receipts,
credentials, local configuration, console identifiers and personal paths. Inspect
all new file contents and the complete outgoing commit history, not only the last
diff. Test again from the clean branch. Prepare a concrete sanitized PR before
publication; never include private diagnostics as reproduction attachments.

Possible independent contributions, subject to hardware gates:

1. Portable keyboard/mouse mapping and tests.
2. Native Garlic keyboard/mouse integration, rebased carefully on upstream Neo
   changes. Device focus/layout/reconnect and coexistence must be measured first.
3. Bounded policy traces and host analysis after trace-perturbation measurement.

The adaptive profile failed its gate; do not describe it as a performance win.
The remote updater's UI deadlock and the unvalidated system-wide bridge are not
ready for contribution. Keep their code and raw evidence local during diagnosis.

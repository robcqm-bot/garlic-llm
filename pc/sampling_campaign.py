#!/usr/bin/env python3
"""Prepare and validate the preregistered categorical campaign manifest, entirely offline.

The manifest freezes the plan hash, the declared identity (app/firmware and blob hashes) and the
seed/interleaving policy before any collection, and validate_records validates a JSONL records
stream offline against that frozen plan (counts and screen exist only inside that report). The
CLI has two strictly exclusive modes: preparation (--identity/--manifest-out) and offline
validation (--manifest/--records/--report-out), which strict-reads the manifest, streams the
records and lands exactly one atomic report. The collector remains unimplemented: nothing here
collects records, runs a campaign or closes a gate, and declared metadata plus offline integrity
prove neither authenticity, independence nor GPU equivalence (provenance_verified and
gpu_gate_closed stay False in every report and every stdout summary). No function in this module
opens a network connection; the atomic-write helper is reused from the offline-validated driver
(import only).
"""
import argparse
import copy
import hashlib
import json
import math
import os
import re
import sys
import uuid
from pathlib import Path
from types import SimpleNamespace

import sampling_protocol as protocol
from validate_lora_generation import write_json_atomic


SCHEMA_VERSION = 1
KIND = "categorical_campaign_manifest"
INTERLEAVING = "round_robin_sorted_scenarios_then_modes_v1"
TEXT_FIELDS = ("app_version", "console_firmware")
HASH_FIELDS = ("app_pkg_sha256", "model_sha256", "tokenizer_sha256", "kernels_sha256", "config_sha256")
IDENTITY_FIELDS = TEXT_FIELDS + HASH_FIELDS
MANIFEST_FIELDS = ("schema_version", "kind", "campaign_id", "plan_sha256", "identity", "seed_policy", "interleaving")
SAMPLE_KIND = "categorical_campaign_sample"
RECORD_FIELDS = ("schema_version", "kind", "manifest_sha256", "scenario_sha256", "request_id",
                 "seed", "scenario", "mode", "text", "finish_reason", "error", "conditions")
CONDITION_FIELDS = ("temperature", "max_tokens", "context_reset")


def plan_sha256():
    """Hash of the one supported plan; any other plan is refused, n=12430/186450 and margins untouched."""
    return protocol.digest(protocol.make_plan())


def seed_policy():
    return protocol.make_plan()["seed_policy"]


def check_text_field(name, value):
    if not isinstance(value, str) or not value or len(value) > 64 \
            or not all(32 <= ord(c) <= 126 for c in value):
        raise ValueError(f"identity.{name} must be a non-empty printable ASCII string of at most 64 characters")


def check_hash_field(name, value, canonical):
    """canonical=False accepts any-case hex (make normalizes); canonical=True demands lowercase (validate)."""
    pattern = r"[0-9a-f]{64}" if canonical else r"[0-9A-Fa-f]{64}"
    if not isinstance(value, str) or not re.fullmatch(pattern, value):
        raise ValueError(f"identity.{name} must be the SHA256 of the blob bytes as "
                         + ("lowercase " if canonical else "") + "64-hex characters")


def check_campaign_id(value, canonical):
    """canonical=False accepts any-case 32-hex (make normalizes); canonical=True demands lowercase."""
    pattern = r"[0-9a-f]{32}" if canonical else r"[0-9A-Fa-f]{32}"
    if not isinstance(value, str) or not re.fullmatch(pattern, value):
        raise ValueError("campaign_id must be 32 hex characters (a uuid4 hex when generated here)")


def make_manifest(identity, campaign_id=None):
    """Build a v1 manifest from a declared identity; the input is copied, never mutated. The five
    hashes are SHA256 of the blob BYTES (normalized to lowercase here); a missing campaign_id gets
    a fresh uuid4. Distinct campaigns reuse this same v1 format; values never change the schema."""
    if not isinstance(identity, dict) or set(identity) != set(IDENTITY_FIELDS):
        raise ValueError(f"identity must be an object with exactly: {', '.join(IDENTITY_FIELDS)}")
    frozen = {}
    for name in TEXT_FIELDS:
        check_text_field(name, identity[name])
        frozen[name] = identity[name]
    for name in HASH_FIELDS:
        check_hash_field(name, identity[name], canonical=False)
        frozen[name] = identity[name].lower()
    cid = uuid.uuid4().hex if campaign_id is None else campaign_id
    check_campaign_id(cid, canonical=False)
    return dict(schema_version=SCHEMA_VERSION, kind=KIND,
                campaign_id=cid.lower(),
                plan_sha256=plan_sha256(), identity=frozen,
                seed_policy=seed_policy(), interleaving=INTERLEAVING)


def validate_manifest(manifest):
    """Reject any deviation from the frozen v1 format (extra/missing keys, bool-as-int version,
    wrong kind/plan/policy/interleaving, non-canonical ids or hashes, malformed identity) and
    return the canonical SHA256 of the exact JSON value."""
    if not isinstance(manifest, dict) or set(manifest) != set(MANIFEST_FIELDS):
        raise ValueError(f"manifest must be an object with exactly: {', '.join(MANIFEST_FIELDS)}")
    if type(manifest["schema_version"]) is not int or manifest["schema_version"] != SCHEMA_VERSION:
        raise ValueError("manifest schema_version must be the integer 1 (bool is not an int here)")
    if manifest["kind"] != KIND:
        raise ValueError(f"manifest kind must be {KIND!r}")
    check_campaign_id(manifest["campaign_id"], canonical=True)
    if manifest["plan_sha256"] != plan_sha256():
        raise ValueError("manifest plan_sha256 is not the digest of the one supported plan")
    if not isinstance(manifest["identity"], dict) or set(manifest["identity"]) != set(IDENTITY_FIELDS):
        raise ValueError(f"manifest identity must be an object with exactly: {', '.join(IDENTITY_FIELDS)}")
    for name in TEXT_FIELDS:
        check_text_field(name, manifest["identity"][name])
    for name in HASH_FIELDS:
        check_hash_field(name, manifest["identity"][name], canonical=True)
    if manifest["seed_policy"] != seed_policy():
        raise ValueError("manifest seed_policy must be the literal of the plan")
    if manifest["interleaving"] != INTERLEAVING:
        raise ValueError(f"manifest interleaving must be {INTERLEAVING!r}")
    return protocol.digest(manifest)


def manifest_digest(manifest):
    """Canonical SHA256 of a manifest: validate first, then protocol.digest over the exact value."""
    return validate_manifest(manifest)


def _validate_record(record, manifest_sha, scenario, mode, scenario_config, scenario_sha, seen_ids):
    """Validate typing and coherence of ONE record against the expected parameters handed in by a
    future caller (the manifest and plan are already validated there; nothing is recomputed and no
    file is read). Exact key sets, exact types (bool never passes as int), digests/scenario/mode
    coherence, unique printable-ASCII request_id, uint32 seed (collisions are valid), verbatim
    text, error-free finish and conditions equal to the scenario configuration. On success, and
    only then, request_id joins seen_ids and protocol.category(text, finish_reason) is returned;
    every refusal raises ValueError naming the field and leaves seen_ids untouched."""
    if not isinstance(record, dict) or set(record) != set(RECORD_FIELDS):
        raise ValueError(f"record must be an object with exactly: {', '.join(RECORD_FIELDS)}")
    if type(record["schema_version"]) is not int or record["schema_version"] != SCHEMA_VERSION:
        raise ValueError("record schema_version must be the integer 1 (bool is not an int here)")
    if record["kind"] != SAMPLE_KIND:
        raise ValueError(f"record kind must be {SAMPLE_KIND!r}")
    if record["manifest_sha256"] != manifest_sha:
        raise ValueError("record manifest_sha256 does not match the validated manifest digest")
    if record["scenario_sha256"] != scenario_sha:
        raise ValueError("record scenario_sha256 does not match the validated scenario digest")
    if record["scenario"] != scenario:
        raise ValueError(f"record scenario does not match the planned scenario {scenario!r}")
    if record["mode"] != mode:
        raise ValueError(f"record mode does not match the planned mode {mode!r}")
    request_id = record["request_id"]
    if not isinstance(request_id, str) or not 1 <= len(request_id) <= 128 \
            or not all(33 <= ord(c) <= 126 for c in request_id):
        raise ValueError("record request_id must be a printable ASCII (33..126) string of 1..128 characters")
    if request_id in seen_ids:
        raise ValueError(f"record request_id {request_id!r} was already consumed by a validated record")
    if type(record["seed"]) is not int or not 0 <= record["seed"] <= 2 ** 32 - 1:
        raise ValueError("record seed must be an integer in 0..4294967295 (bool is not an int here)")
    if not isinstance(record["text"], str):
        raise ValueError("record text must be a string kept verbatim (no strip, no normalization)")
    if record["finish_reason"] is not None and not isinstance(record["finish_reason"], str):
        raise ValueError("record finish_reason must be a string or None")
    if record["error"] is not None:
        raise ValueError("record error must be None for an accepted sample (False, '' and any other value refuse)")
    conditions = record["conditions"]
    if not isinstance(conditions, dict) or set(conditions) != set(CONDITION_FIELDS):
        raise ValueError(f"record conditions must be an object with exactly: {', '.join(CONDITION_FIELDS)}")
    temperature = conditions["temperature"]
    if isinstance(temperature, bool) or not isinstance(temperature, (int, float)) \
            or temperature != scenario_config.temperature or not math.isfinite(temperature):
        raise ValueError(f"record conditions.temperature must equal the finite scenario "
                         f"temperature {scenario_config.temperature!r}")
    if type(conditions["max_tokens"]) is not int or conditions["max_tokens"] != scenario_config.max_tokens:
        raise ValueError(f"record conditions.max_tokens must equal the exact scenario integer "
                         f"{scenario_config.max_tokens!r} (bool is not an int here)")
    if conditions["context_reset"] is not True:
        raise ValueError("record conditions.context_reset must be True")
    seen_ids.add(request_id)
    return protocol.category(record["text"], record["finish_reason"])


def strict_json_loads(text):
    """Strict JSON over text: duplicate keys (at any depth), NaN/Infinity literals and nesting
    beyond the decoder recursion limit (RecursionError) are refused as ValueError."""
    def reject_pairs(pairs):
        seen = set()
        for key, _ in pairs:
            if key in seen:
                raise ValueError(f"duplicate JSON key: {key!r}")
            seen.add(key)
        return dict(pairs)

    def reject_constant(name):
        raise ValueError(f"non-finite JSON constant not allowed: {name}")

    try:
        return json.loads(text, object_pairs_hook=reject_pairs, parse_constant=reject_constant)
    except RecursionError:
        raise ValueError("JSON nesting too deep: exceeds the decoder recursion limit") from None


def validate_records(manifest, records_path, expected_records_sha256=None):
    """Validate a JSONL records stream against the frozen v1 plan in one offline bounded pass.

    The manifest is validated once; scenario digests, SimpleNamespace configurations and the
    round-robin order (sorted scenario names, then the plan's modes) are precomputed and the
    plan is never modified. The file is consumed line by line with readline(1 MiB + 1): every
    line must be at most 1 MiB, end with LF, decode as strict UTF-8 and parse under
    strict_json_loads; record i takes scenario order[(i // len(modes)) % len(order)] and mode
    modes[i % len(modes)] and is checked by _validate_record against one shared request-id set
    (repeated seeds stay valid, repeated ids refuse). The SHA256 of the raw bytes accumulates in
    the same pass; an optional expected_records_sha256 must be 64 hex characters, compared
    case-insensitively at exact EOF before anything is accepted. An early EOF, a line past the
    plan's total_requests, any record refusal or a digest mismatch returns the report with
    complete=False and an error string, without counts, screen or digest; only after every line
    validates are the exact counts schema built, protocol.evaluate run (integrity can hold while
    categorical_bound_met is False) and complete=True published. provenance_verified and
    gpu_gate_closed stay False in every report: the digest anchors the exact bytes received but
    proves neither authenticity, independence nor GPU equivalence."""
    plan = protocol.make_plan()
    scenarios = plan["scenarios"]
    order = sorted(scenarios)
    modes = plan["modes"]
    report = dict(schema_version=1, kind="categorical_campaign_validation", complete=False,
                  provenance_verified=False, gpu_gate_closed=False, records_seen=0,
                  expected_records=plan["total_requests"])
    try:
        manifest_sha = validate_manifest(manifest)
        if expected_records_sha256 is not None and (
                not isinstance(expected_records_sha256, str)
                or not re.fullmatch(r"[0-9A-Fa-f]{64}", expected_records_sha256)):
            raise ValueError("expected_records_sha256 must be None or a string of 64 hex characters")
        scenario_sha = {name: protocol.digest(scenarios[name]) for name in order}
        scenario_config = {name: SimpleNamespace(**scenarios[name]) for name in order}
        seen_ids = set()
        counts_data = {name: {mode: dict.fromkeys(protocol.CATEGORIES, 0) for mode in modes}
                       for name in order}
        stream_digest = hashlib.sha256()
        total = plan["total_requests"]
        limit = 1024 * 1024
        with open(records_path, "rb") as stream:
            while report["records_seen"] < total:
                index = report["records_seen"]
                raw = stream.readline(limit + 1)
                if not raw:
                    raise ValueError(f"records file ended after {index} of {total} records (early EOF)")
                if len(raw) > limit:
                    raise ValueError(f"record line {index + 1} exceeds the {limit}-byte line limit")
                if not raw.endswith(b"\n"):
                    raise ValueError(f"record line {index + 1} does not end with a newline (LF)")
                stream_digest.update(raw)
                try:
                    line = raw.decode("utf-8")   # strict: any invalid byte sequence refuses
                except UnicodeDecodeError:
                    raise ValueError(f"record line {index + 1} is not valid UTF-8") from None
                try:
                    record = strict_json_loads(line)
                except ValueError as invalid:
                    raise ValueError(f"record line {index + 1} is not valid JSON: {invalid}") from None
                scenario = order[(index // len(modes)) % len(order)]
                mode = modes[index % len(modes)]
                counts_data[scenario][mode][_validate_record(
                    record, manifest_sha, scenario, mode, scenario_config[scenario],
                    scenario_sha[scenario], seen_ids)] += 1
                report["records_seen"] = index + 1
            if stream.readline(limit + 1):
                raise ValueError(f"records file holds more than the expected {total} records")
        records_sha256 = stream_digest.hexdigest()
        if expected_records_sha256 is not None and expected_records_sha256.lower() != records_sha256:
            raise ValueError("records digest does not match expected_records_sha256")
        counts = dict(schema_version=1, plan_sha256=protocol.digest(plan), counts=counts_data)
        screen = protocol.evaluate(plan, counts)
        report.update(manifest_sha256=manifest_sha, plan_sha256=protocol.digest(plan),
                      records_sha256=records_sha256, counts=counts, screen=screen, complete=True)
        return report
    except (OSError, ValueError) as error:
        report["error"] = str(error)
        return report


def load_identity_strict(path):
    """Strict JSON: duplicate keys and NaN/Infinity literals are refused anywhere in the document."""
    return strict_json_loads(path.read_text(encoding="utf-8"))


def same_file(left, right):
    """True when the two paths are the same file: equal resolved spellings (case-insensitive) or
    a filesystem alias (hard link / symlink) between two existing files."""
    if os.path.normcase(str(left.resolve())) == os.path.normcase(str(right.resolve())):
        return True
    return left.exists() and right.exists() and os.path.samefile(left, right)


def prepare(identity_path, out_path, campaign_id=None):
    """Validate the declared identity and land the manifest atomically; on any refusal nothing is
    written and the input file is never an output file (directly or through a resolvable alias),
    and the output never aliases this module source either."""
    if same_file(identity_path, out_path):
        raise ValueError("--manifest-out must not overwrite the --identity input file or an alias of it")
    if same_file(out_path, Path(__file__)):
        raise ValueError("--manifest-out must not overwrite the module source file or an alias of it")
    manifest = make_manifest(load_identity_strict(identity_path), campaign_id=campaign_id)
    manifest_digest(manifest)   # canonical re-check before anything is published
    write_json_atomic(out_path, manifest)
    return manifest


def refusal_report(message):
    """CLI-side refusal shape for inputs that never reach validate_records (a manifest that does
    not strict-read): the same keys as a validate_records refusal at zero records, with both flags
    False. The plan is fixed offline, so expected_records is still the real total."""
    return dict(schema_version=1, kind="categorical_campaign_validation", complete=False,
                provenance_verified=False, gpu_gate_closed=False, records_seen=0,
                expected_records=protocol.make_plan()["total_requests"], error=message)


def finish_validation(report, report_out):
    """Land the ONE atomic report and print the compact stdout summary; both provenance flags stay
    False on every path. The exit code reflects integrity only: 0 when complete, 2 when the data
    is invalid or incomplete — the preregistered screen result is informational and never changes
    it. A save failure exits nonzero without ever announcing the report."""
    try:
        write_json_atomic(report_out, report)
    except OSError as error:
        sys.exit(f"sampling campaign validation failed to save the report: {error}")
    if report["complete"]:
        print(f"records_seen={report['records_seen']}")
        print(f"expected_records={report['expected_records']}")
        print(f"manifest_sha256={report['manifest_sha256']}")
        print(f"plan_sha256={report['plan_sha256']}")
        print(f"records_sha256={report['records_sha256']}")
        print(f"categorical_bound_met={str(report['screen']['categorical_bound_met']).lower()}")
        print("provenance_verified=false")
        print("gpu_gate_closed=false")
        print(f"report={report_out}")
        print("offline validation complete; one atomic report; no counts file, no collection")
        return 0
    print("validation_failed=true")
    print(f"error={report['error']}")
    print("provenance_verified=false")
    print("gpu_gate_closed=false")
    print(f"report={report_out}")
    print("offline validation refused; one atomic error report; no counts, no collection")
    print(f"sampling campaign validation failed: {report['error']}", file=sys.stderr)
    return 2


def run_validation(manifest_path, records_path, report_out, records_sha256=None):
    """Alternate offline mode: strict-read the manifest, validate the records stream against it and
    land exactly one atomic report (no counts sidecar, no collector, no network). --report-out may
    not be an alias (resolve spelling, hard link or symlink) of the manifest, the records or this
    module source; that guard runs before any directory or output write, so the inputs are
    preserved and a rejected alias never overwrites anything."""
    for guarded, name in ((manifest_path, "manifest"), (records_path, "records"),
                          (Path(__file__), "module source")):
        if same_file(report_out, guarded):
            sys.exit(f"sampling campaign validation refused: --report-out must not overwrite "
                     f"the {name} file or an alias of it")
    try:
        manifest = load_identity_strict(manifest_path)
    except (OSError, ValueError) as error:
        return finish_validation(refusal_report(f"manifest is not usable: {error}"), report_out)
    return finish_validation(validate_records(manifest, records_path,
                                              expected_records_sha256=records_sha256), report_out)


def selftest():
    identity = dict(app_version="1.48", console_firmware="6.00", app_pkg_sha256="11" * 32,
                    model_sha256="22" * 32, tokenizer_sha256="33" * 32,
                    kernels_sha256="44" * 32, config_sha256="55" * 32)
    manifest = make_manifest(identity)
    assert set(manifest) == set(MANIFEST_FIELDS)
    assert manifest_digest(manifest) == protocol.digest(manifest)
    assert manifest["plan_sha256"] == plan_sha256()
    assert manifest["campaign_id"] != make_manifest(identity)["campaign_id"]   # fresh uuid4 per campaign
    other = make_manifest(identity, campaign_id="F" * 32)
    assert other["campaign_id"] == "f" * 32 and validate_manifest(other)   # make normalizes; v1 format holds
    for mutate in (lambda m: m.update(schema_version=True),
                   lambda m: m.update(kind="categorical_sampling_plan"),
                   lambda m: m.update(interleaving="round_robin_sorted_scenarios_then_modes_v2"),
                   lambda m: m.update(plan_sha256="0" * 64),
                   lambda m: m.update(provenance_verified=False),   # flags are stdout-only, not manifest keys
                   lambda m: m["identity"].update(model_sha256="g" * 32 * 2),
                   lambda m: m.pop("seed_policy")):
        bad = copy.deepcopy(manifest)
        mutate(bad)
        try:
            validate_manifest(bad)
        except ValueError:
            pass
        else:
            raise AssertionError("invalid manifest accepted")
    print("sampling campaign: manifest v1 format, canonical digest and negative cases PASS")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--selftest", action="store_true", help="run the local manifest contract checks")
    parser.add_argument("--identity", type=Path, help="preparation: declared identity JSON (app/firmware and blob hashes)")
    parser.add_argument("--manifest-out", type=Path, help="preparation: where the manifest lands (atomically)")
    parser.add_argument("--campaign-id", help="preparation: optional 32 hex characters; default is a fresh uuid4")
    parser.add_argument("--manifest", type=Path, help="validation: campaign manifest to strict-read")
    parser.add_argument("--records", type=Path, help="validation: JSONL records stream to validate offline")
    parser.add_argument("--report-out", type=Path, help="validation: the one atomic JSON report to write")
    parser.add_argument("--records-sha256", help="validation: optional expected SHA256 of the records bytes (64 hex)")
    args = parser.parse_args()
    validation = (args.manifest, args.records, args.report_out, args.records_sha256)
    preparation = (args.identity, args.manifest_out, args.campaign_id)
    # presence is 'is not None', never truthiness: an empty-string flag (--campaign-id ''
    # or --records-sha256 '') was given and must still trigger the mode/exclusivity checks
    validation_given = any(value is not None for value in validation)
    preparation_given = any(value is not None for value in preparation)
    if args.selftest:
        if validation_given or preparation_given:
            parser.error("--selftest runs alone and takes no other arguments")
        return selftest()
    if validation_given:
        if preparation_given:
            parser.error("validation mode (--manifest --records --report-out) is strictly mutually "
                         "exclusive with the preparation flags (--identity/--manifest-out/"
                         "--campaign-id) and with --selftest")
        if args.manifest is None or args.records is None or args.report_out is None:
            parser.error("validation mode needs exactly: --manifest FILE --records FILE "
                         "--report-out FILE [--records-sha256 HEX64]")
        return run_validation(args.manifest, args.records, args.report_out,
                              records_sha256=args.records_sha256)
    if not args.identity or not args.manifest_out:
        parser.error("use --selftest, or --identity FILE --manifest-out FILE [--campaign-id HEX32], "
                     "or --manifest FILE --records FILE --report-out FILE [--records-sha256 HEX64]")
    try:
        manifest = prepare(args.identity, args.manifest_out, campaign_id=args.campaign_id)
    except (OSError, ValueError) as error:
        sys.exit(f"sampling campaign preparation refused: {error}")
    print(f"manifest_sha256={protocol.digest(manifest)}")
    print(f"plan_sha256={manifest['plan_sha256']}")
    print(f"total_requests={protocol.make_plan()['total_requests']}")
    print("provenance_verified=false")
    print("gpu_gate_closed=false")
    print("preparation only; no collection performed and no counts produced")


if __name__ == "__main__":
    sys.exit(main())

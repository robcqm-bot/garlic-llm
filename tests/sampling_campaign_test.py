"""Contract tests for the offline categorical campaign manifest (M1), records validation (M2c)
and the CLI validation mode (M3).

Manifest preparation and single-record typing need no collection. The validate_records cases add
the streaming validation of a complete synthetic dataset at the real plan size (186450 records,
never reduced or patched): integrity, exact counts and the preregistered categorical screen, all
computed offline from temporary fixtures. The M3 cases run the alternate CLI validation mode end
to end (strict-read manifest, one atomic report, controlled refusals). Every case is offline (a
guard refuses any socket connect); the CLI cases run real subprocesses of pc/sampling_campaign.py
without network, credentials or consoles. Campaign execution against a console belongs to a
later, unimplemented phase.
"""
import copy
import hashlib
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pc"))
import sampling_campaign as campaign
import sampling_protocol as protocol


def canonical_identity(**overrides):
    identity = dict(app_version="1.48", console_firmware="6.00", app_pkg_sha256="11" * 32,
                    model_sha256="22" * 32, tokenizer_sha256="33" * 32,
                    kernels_sha256="44" * 32, config_sha256="55" * 32)
    identity.update(overrides)
    return identity


def valid_manifest():
    return campaign.make_manifest(canonical_identity(), campaign_id="ab" * 16)


def raises_value_error(callable_, *args, **kwargs):
    try:
        callable_(*args, **kwargs)
    except ValueError:
        return True
    except Exception as error:
        raise AssertionError(f"wrong exception {type(error).__name__}: {error}")
    return False


class OfflineTestCase(unittest.TestCase):
    """Any socket connect during a test means the offline contract is broken."""

    def setUp(self):
        def refuse(*args, **kwargs):
            raise AssertionError("network access attempted during an offline test")

        for target in ("socket.create_connection", "socket.socket.connect"):
            patcher = mock.patch(target, side_effect=refuse)
            patcher.start()
            self.addCleanup(patcher.stop)


class ManifestContractTest(OfflineTestCase):
    def test_make_and_validate_roundtrip(self):
        manifest = valid_manifest()
        self.assertEqual(set(manifest), set(campaign.MANIFEST_FIELDS))
        self.assertIs(type(manifest["schema_version"]), int)
        self.assertEqual(manifest["schema_version"], 1)
        self.assertEqual(manifest["kind"], "categorical_campaign_manifest")
        self.assertEqual(manifest["plan_sha256"], protocol.digest(protocol.make_plan()))
        self.assertEqual(manifest["seed_policy"], protocol.make_plan()["seed_policy"])
        self.assertEqual(manifest["interleaving"], "round_robin_sorted_scenarios_then_modes_v1")
        self.assertEqual(set(manifest["identity"]), set(campaign.IDENTITY_FIELDS))
        self.assertRegex(manifest["campaign_id"], r"^[0-9a-f]{32}$")
        self.assertNotIn("provenance_verified", manifest)   # flags are stdout-only, never manifest keys
        self.assertEqual(campaign.validate_manifest(manifest), protocol.digest(manifest))
        self.assertEqual(campaign.manifest_digest(manifest), protocol.digest(manifest))

    def test_plan_is_untouched(self):
        plan = protocol.make_plan()
        self.assertEqual(plan["samples_per_arm"], 12430)
        self.assertEqual(plan["total_requests"], 186450)
        self.assertEqual(valid_manifest()["plan_sha256"], protocol.digest(plan))

    def test_two_campaigns_share_schema_v1(self):
        first = campaign.make_manifest(canonical_identity())
        second = campaign.make_manifest(canonical_identity(app_version="1.49", console_firmware="6.50"),
                                        campaign_id="cd" * 16)
        self.assertEqual(set(first), set(second))
        self.assertEqual((first["schema_version"], first["kind"]), (second["schema_version"], second["kind"]))
        self.assertRegex(first["campaign_id"], r"^[0-9a-f]{32}$")   # fresh uuid4
        self.assertEqual(second["campaign_id"], "cd" * 16)
        self.assertNotEqual(first["campaign_id"], second["campaign_id"])
        for manifest in (first, second):
            campaign.validate_manifest(manifest)
        self.assertNotEqual(protocol.digest(first), protocol.digest(second))
        # same declared identity and id reproduce the same canonical digest
        again = campaign.make_manifest(canonical_identity(app_version="1.49", console_firmware="6.50"),
                                       campaign_id="cd" * 16)
        self.assertEqual(protocol.digest(second), protocol.digest(again))

    def test_make_does_not_mutate_input_identity(self):
        identity = canonical_identity(model_sha256="AB" * 32)
        snapshot = copy.deepcopy(identity)
        manifest = campaign.make_manifest(identity)
        self.assertEqual(identity, snapshot)   # input keeps its original spelling and keys
        self.assertEqual(manifest["identity"]["model_sha256"], "ab" * 32)

    def test_make_normalizes_case_and_validate_rejects_non_canonical(self):
        manifest = campaign.make_manifest(canonical_identity(config_sha256="AB" * 32), campaign_id="AB" * 16)
        self.assertEqual((manifest["campaign_id"], manifest["identity"]["config_sha256"]),
                         ("ab" * 16, "ab" * 32))
        campaign.validate_manifest(manifest)
        manifest = valid_manifest()
        manifest["identity"]["config_sha256"] = "AB" * 32   # uppercase is not canonical for validate
        self.assertTrue(raises_value_error(campaign.validate_manifest, manifest))
        manifest = valid_manifest()
        manifest["campaign_id"] = "AB" * 16
        self.assertTrue(raises_value_error(campaign.validate_manifest, manifest))

    def test_make_rejects_malformed_input(self):
        for identity in (None, [], canonical_identity(extra="field"),
                         {k: v for k, v in canonical_identity().items() if k != "app_version"},
                         canonical_identity(app_version=""), canonical_identity(app_version="a" * 65),
                         canonical_identity(console_firmware="6.00\n"),
                         canonical_identity(console_firmware="6.00\x1b"),
                         canonical_identity(app_version=148), canonical_identity(model_sha256="g" * 64),
                         canonical_identity(model_sha256="11" * 31), canonical_identity(kernels_sha256=44)):
            self.assertTrue(raises_value_error(campaign.make_manifest, identity),
                            f"accepted identity {identity!r}")
        for campaign_id in ("g" * 32, "ab" * 15, "ab" * 17, 5, "AB" * 16 + "x"):
            self.assertTrue(raises_value_error(campaign.make_manifest, canonical_identity(),
                                               campaign_id=campaign_id))


class ManifestNegativeTest(OfflineTestCase):
    def test_validate_rejects_structural_violations(self):
        base = valid_manifest()
        campaign.validate_manifest(base)
        mutations = [lambda m: m.update(schema_version=True), lambda m: m.update(schema_version=1.0),
                     lambda m: m.update(schema_version="1"), lambda m: m.update(schema_version=2),
                     lambda m: m.update(kind="categorical_sampling_plan"),
                     lambda m: m.update(plan_sha256="0" * 64),
                     lambda m: m.update(plan_sha256=protocol.digest(protocol.make_plan()).upper()),
                     lambda m: m.update(seed_policy="fixed seed=1 for every request"),
                     lambda m: m.update(seed_policy=protocol.make_plan()["seed_policy"] + "; edited"),
                     lambda m: m.update(interleaving="round_robin_sorted_scenarios_then_modes_v2"),
                     lambda m: m.update(extra="field"), lambda m: m.update(provenance_verified=False),
                     lambda m: m.update(gpu_gate_closed=False),
                     lambda m: m.update(campaign_id="AB" * 16),
                     lambda m: m.update(campaign_id="ab" * 15), lambda m: m.update(campaign_id="g" * 32),
                     lambda m: m.update(campaign_id=5),
                     lambda m: m["identity"].update(app_version=""),
                     lambda m: m["identity"].update(app_version="a" * 65),
                     lambda m: m["identity"].update(console_firmware="6.00\n"),
                     lambda m: m["identity"].update(console_firmware=None),
                     lambda m: m["identity"].update(app_pkg_sha256="AB" * 32),
                     lambda m: m["identity"].update(app_pkg_sha256="11" * 63),
                     lambda m: m["identity"].update(model_sha256="g" * 64),
                     lambda m: m["identity"].update(tokenizer_sha256=True),
                     lambda m: m["identity"].update(kernels_sha256=44),
                     lambda m: m["identity"].pop("config_sha256"),
                     lambda m: m["identity"].update(undeclared="value"),
                     lambda m: m.update(identity=[canonical_identity()])]
        for mutate in mutations:
            bad = copy.deepcopy(base)
            mutate(bad)
            self.assertTrue(raises_value_error(campaign.validate_manifest, bad),
                            f"accepted mutation {mutate}")

    def test_validate_rejects_missing_keys(self):
        for field in campaign.MANIFEST_FIELDS:
            bad = valid_manifest()
            bad.pop(field)
            self.assertTrue(raises_value_error(campaign.validate_manifest, bad), f"accepted without {field}")

    def test_validate_is_read_only(self):
        manifest = valid_manifest()
        snapshot = copy.deepcopy(manifest)
        campaign.validate_manifest(manifest)
        self.assertEqual(manifest, snapshot)


class RecordValidationTest(OfflineTestCase):
    """M2b scope: typing and coherence of a single record against caller-supplied expected
    parameters. No collection, no counts, no plan recomputation and no 186450 assertion here."""

    @classmethod
    def setUpClass(cls):
        cls.manifest_sha = protocol.digest(valid_manifest())
        cls.config = types.SimpleNamespace(temperature=0.7, max_tokens=64)

    def valid_record(self, **overrides):
        record = dict(schema_version=1, kind=campaign.SAMPLE_KIND,
                      manifest_sha256=self.manifest_sha, scenario_sha256="aa" * 32,
                      request_id="req-000001", seed=42, scenario="short", mode="stream",
                      text=" beta", finish_reason="stop", error=None,
                      conditions=dict(temperature=0.7, max_tokens=64, context_reset=True))
        record.update(overrides)
        return record

    def validate(self, record, seen_ids=None, **overrides):
        kwargs = dict(manifest_sha=self.manifest_sha, scenario="short", mode="stream",
                      scenario_config=self.config, scenario_sha="aa" * 32,
                      seen_ids=set() if seen_ids is None else seen_ids)
        kwargs.update(overrides)
        return campaign._validate_record(record, **kwargs)

    def assert_refused(self, record, field):
        with self.assertRaises(ValueError) as caught:
            self.validate(record)
        self.assertIn(field, str(caught.exception), f"refusal did not name {field}: {caught.exception}")

    def test_valid_sample_classifies_verbatim_text(self):
        seen = set()
        snapshot = copy.deepcopy(self.valid_record())
        self.assertEqual(self.validate(self.valid_record(), seen), "stop:other")   # leading space kept
        self.assertEqual(seen, {"req-000001"})
        self.assertEqual(self.validate(self.valid_record(text="Answer", finish_reason="length",
                                                         request_id="req-000002"), seen),
                         "length:ascii_alpha")
        self.assertEqual(self.validate(self.valid_record(text="42Answer", finish_reason=None,
                                                         request_id="req-000003"), seen),
                         "other:ascii_digit")
        self.assertEqual(self.valid_record(), snapshot)   # validation never edits the record

    def test_seed_bounds_and_collisions_are_valid(self):
        seen = set()
        for seed in (0, 2 ** 32 - 1):
            self.assertEqual(self.validate(self.valid_record(seed=seed, request_id=f"seed-{seed}"), seen),
                             "stop:other")
        self.assertEqual(self.validate(self.valid_record(seed=0, request_id="seed-reuse"), seen),
                         "stop:other")   # equal seeds with distinct ids stay valid

    def test_duplicate_request_id_refused(self):
        seen = set()
        self.validate(self.valid_record(), seen)
        duplicate = self.valid_record(request_id="req-000001", text="Different", seed=7)
        with self.assertRaises(ValueError) as caught:
            self.validate(duplicate, seen)
        self.assertIn("request_id", str(caught.exception))
        self.assertEqual(seen, {"req-000001"})

    def test_refused_records_never_consume_their_id(self):
        seen = set()
        for record in (self.valid_record(seed=-1, request_id="fresh-1"),
                       self.valid_record(error="boom", request_id="fresh-2")):
            with self.assertRaises(ValueError):
                self.validate(record, seen)
            self.assertEqual(seen, set())   # a refused record consumes no id
        self.assertEqual(self.validate(self.valid_record(request_id="fresh-1"), seen), "stop:other")
        self.assertEqual(seen, {"fresh-1"})

    def test_validate_rejects_structural_and_field_violations(self):
        def update(**changes):
            return lambda record: record.update(changes)
        def remove(key):
            return lambda record: record.pop(key)
        def condition(**changes):
            return lambda record: record["conditions"].update(changes)
        def remove_condition(key):
            return lambda record: record["conditions"].pop(key)
        cases = [
            (update(extra="field"), "schema_version"),   # exact key set names every expected field
            (remove("request_id"), "request_id"), (remove("error"), "error"),
            (update(schema_version=True), "schema_version"), (update(schema_version=2), "schema_version"),
            (update(schema_version="1"), "schema_version"), (update(schema_version=1.0), "schema_version"),
            (update(kind="categorical_campaign_manifest"), "kind"), (update(kind=None), "kind"),
            (update(manifest_sha256="0" * 64), "manifest_sha256"),
            (update(manifest_sha256=self.manifest_sha.upper()), "manifest_sha256"),
            (update(scenario_sha256="bb" * 32), "scenario_sha256"),
            (update(scenario="long"), "scenario"), (update(mode="batch"), "mode"),
            (update(request_id=5), "request_id"), (update(request_id=""), "request_id"),
            (update(request_id="a" * 129), "request_id"), (update(request_id="space id"), "request_id"),
            (update(request_id="tab\t"), "request_id"), (update(request_id="señal-id"), "request_id"),
            (update(request_id="del\x7f"), "request_id"),
            (update(seed=True), "seed"), (update(seed=-1), "seed"), (update(seed=2 ** 32), "seed"),
            (update(seed="42"), "seed"), (update(seed=42.0), "seed"),
            (update(text=None), "text"), (update(text=42), "text"), (update(text=b"bytes"), "text"),
            (update(finish_reason=5), "finish_reason"), (update(finish_reason=[]), "finish_reason"),
            (update(error=False), "error"), (update(error=""), "error"), (update(error="boom"), "error"),
            (update(conditions=None), "conditions"), (update(conditions=[1, 2]), "conditions"),
            (condition(extra="seed"), "temperature"),
            (remove_condition("temperature"), "temperature"), (remove_condition("max_tokens"), "max_tokens"),
            (remove_condition("context_reset"), "context_reset"),
            (condition(temperature=True), "temperature"), (condition(temperature=float("nan")), "temperature"),
            (condition(temperature=float("inf")), "temperature"), (condition(temperature=0.8), "temperature"),
            (condition(temperature="0.7"), "temperature"),
            (condition(temperature=10 ** 400), "temperature"),
            (condition(max_tokens=True), "max_tokens"), (condition(max_tokens=63), "max_tokens"),
            (condition(max_tokens=64.0), "max_tokens"),
            (condition(context_reset=1), "context_reset"), (condition(context_reset=False), "context_reset"),
            (condition(context_reset=None), "context_reset"),
        ]
        for mutate, field in cases:
            record = self.valid_record()
            mutate(record)
            self.assert_refused(record, field)
        for malformed in (None, [], "text"):
            self.assert_refused(malformed, "schema_version")


class StrictJsonTest(OfflineTestCase):
    def test_strict_loader_refuses_duplicate_keys_nan_infinity(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            good = json.dumps(canonical_identity())
            cases = [good.replace('"app_version": "1.48"', '"app_version": "1.48", "app_version": "1.48"', 1),
                     good.replace('"1.48"', "NaN", 1), good.replace('"1.48"', "Infinity", 1),
                     good.replace('"1.48"', "-Infinity", 1), good[:40]]
            for index, text in enumerate(cases):
                path = root / f"case{index}.json"
                path.write_text(text, encoding="utf-8")
                self.assertTrue(raises_value_error(campaign.load_identity_strict, path),
                                f"accepted {text[:60]!r}")
            path = root / "ok.json"
            path.write_text(good, encoding="utf-8")
            self.assertEqual(campaign.load_identity_strict(path), canonical_identity())

    def test_strict_json_loads_parser_direct(self):
        self.assertEqual(campaign.strict_json_loads('  {"label": "año ✓"}'), {"label": "año ✓"})
        nested = ['{"a": {"a": 1, "a": 2}}', '{"a": [{"b": 1, "b": 2}]}',
                  '{"x": NaN}', '{"x": Infinity}', '{"x": -Infinity}', '{"a": 1,', '{"a": 1,}']
        for text in nested:
            self.assertTrue(raises_value_error(campaign.strict_json_loads, text), f"accepted {text!r}")


class CampaignCliTest(OfflineTestCase):
    @classmethod
    def setUpClass(cls):
        cls.script = str(Path(campaign.__file__).resolve())

    def run_cli(self, *arguments):
        # 120 s headroom: the full selftest needs ~76 s on a quiet machine, and a
        # loaded host (gradle/overnight worker) pushed 60 s over the line.
        return subprocess.run([sys.executable, self.script, *arguments],
                              capture_output=True, text=True, timeout=120)

    def test_preparation_lands_valid_manifest(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            identity_path, out_path = root / "identity.json", root / "manifest.json"
            identity_path.write_text(json.dumps(canonical_identity(config_sha256="AB" * 32)), encoding="utf-8")
            result = self.run_cli("--identity", str(identity_path), "--manifest-out", str(out_path))
            self.assertEqual(result.returncode, 0, result.stderr)
            manifest = json.loads(out_path.read_text(encoding="utf-8"))
            digest = campaign.manifest_digest(manifest)
            self.assertEqual(manifest["identity"]["config_sha256"], "ab" * 32)
            for expected in (f"manifest_sha256={digest}", f"plan_sha256={manifest['plan_sha256']}",
                             "total_requests=186450", "provenance_verified=false", "gpu_gate_closed=false",
                             "no collection performed"):
                self.assertIn(expected, result.stdout)
            self.assertNotIn("categorical_sampling_screen", result.stdout)   # no screen/campaign announced

    def test_preparation_with_explicit_campaign_id(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            identity_path, out_path = root / "identity.json", root / "manifest.json"
            identity_path.write_text(json.dumps(canonical_identity()), encoding="utf-8")
            result = self.run_cli("--identity", str(identity_path), "--manifest-out", str(out_path),
                                  "--campaign-id", "AB" * 16)
            self.assertEqual(result.returncode, 0, result.stderr)
            manifest = json.loads(out_path.read_text(encoding="utf-8"))
            self.assertEqual(manifest["campaign_id"], "ab" * 16)
            campaign.validate_manifest(manifest)
            refused = self.run_cli("--identity", str(identity_path), "--manifest-out", str(out_path),
                                   "--campaign-id", "g" * 32)
            self.assertNotEqual(refused.returncode, 0)
            self.assertEqual(json.loads(out_path.read_text(encoding="utf-8"))["campaign_id"], "ab" * 16)

    def test_preparation_refuses_input_output_collision(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            identity_path = root / "identity.json"
            identity_path.write_text(json.dumps(canonical_identity()), encoding="utf-8")
            before = identity_path.read_bytes()
            result = self.run_cli("--identity", str(identity_path), "--manifest-out", str(identity_path))
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(identity_path.read_bytes(), before)   # input intact, nothing published
            alias = root / "sub" / ".." / "identity.json"
            result = self.run_cli("--identity", str(identity_path), "--manifest-out", str(alias))
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(identity_path.read_bytes(), before)

    def test_preparation_refuses_invalid_input_without_partial_output(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            identity_path, out_path = root / "identity.json", root / "manifest.json"
            good = json.dumps(canonical_identity())
            bad_inputs = [good.replace('"app_version": "1.48"',
                                       '"app_version": "1.48", "app_version": "1.48"', 1),   # duplicate key
                          good.replace('"1.48"', "NaN", 1),
                          "{not json", "{}",   # truncated, then empty object without the identity fields
                          good.replace('"app_version"', '"missing_field"')]
            for index, text in enumerate(bad_inputs):
                identity_path.write_text(text, encoding="utf-8")
                result = self.run_cli("--identity", str(identity_path), "--manifest-out", str(out_path))
                self.assertNotEqual(result.returncode, 0, f"accepted {text[:50]!r}")
                self.assertFalse(out_path.exists())   # failure never publishes a partial manifest
            missing = root / "absent.json"
            result = self.run_cli("--identity", str(missing), "--manifest-out", str(out_path))
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(out_path.exists())

    def test_module_selftest_runs_offline(self):
        result = self.run_cli("--selftest")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("PASS", result.stdout)

    def test_empty_string_flags_still_trigger_mode_exclusivity(self):
        """Regression: argument presence is detected by 'is not None', never truthiness — an
        empty-string flag (--campaign-id '' / --records-sha256 '') was invisible to the
        any() checks, so mixed arguments slipped past exclusivity and produced an error
        report instead of an argparse refusal. Each case must refuse BEFORE any report,
        directory or manifest write; the lone empty validation flag still demands the
        full --manifest/--records/--report-out trio. No full datasets are built here."""
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            identity_path = root / "identity.json"
            identity_path.write_text(json.dumps(canonical_identity()), encoding="utf-8")
            report_out = root / "report.json"   # parent exists: old bug landed an error report here
            manifest_out = root / "m.json"      # parent exists: old bug wrote the manifest here
            combos = [
                (("--selftest", "--campaign-id", ""), "runs alone"),          # empty id hides from exclusivity
                (("--manifest", "mm.json", "--records", "r.jsonl",
                  "--report-out", str(report_out), "--campaign-id", ""), "mutually exclusive"),
                (("--identity", str(identity_path), "--manifest-out", str(manifest_out),
                  "--records-sha256", ""), "mutually exclusive"),
                (("--records-sha256", ""), "needs exactly"),                  # lone empty flag: full trio required
            ]
            for combo, token in combos:
                result = self.run_cli(*combo)
                self.assertNotEqual(result.returncode, 0, f"accepted {combo}")
                self.assertNotIn("Traceback", result.stderr)
                self.assertNotIn("Traceback", result.stdout)
                self.assertIn(token, result.stderr, f"refusal {result.stderr!r} lacks {token!r}")
                self.assertNotIn("PASS", result.stdout)   # selftest never ran past the refusal
                self.assertFalse(report_out.exists())     # refused before any report write
                self.assertFalse(manifest_out.exists())   # refused before any manifest write/mkdir
            self.assertEqual(sorted(path.name for path in root.iterdir()),
                             ["identity.json"])   # nothing else ever lands


class ValidateRecordsTest(OfflineTestCase):
    """M2c scope: validate_records streams a records file against the validated manifest and the
    one supported plan. The complete synthetic dataset is built ONCE, streaming, at the real plan
    size (186450 records; n and the plan are never reduced or patched) and shared by every case;
    each line is written and hashed incrementally so the dataset never lives in memory. Negative
    cases use short files whose defect (wrong order, duplicate id, oversized line, missing LF,
    invalid UTF-8, duplicate JSON key, NaN) must be refused with its specific reason before any
    incompleteness can mask it; every refusal returns an error report without counts, screen or
    digest."""

    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.root = Path(temp.name)
        cls.manifest = valid_manifest()
        cls.manifest_sha = protocol.digest(cls.manifest)
        cls.plan = protocol.make_plan()
        cls.scenarios = sorted(cls.plan["scenarios"])
        cls.modes = cls.plan["modes"]
        cls.n = cls.plan["samples_per_arm"]
        cls.total = cls.plan["total_requests"]
        cls.configs = {name: types.SimpleNamespace(**cfg)
                       for name, cfg in cls.plan["scenarios"].items()}
        cls.scenario_sha = {name: protocol.digest(cfg)
                            for name, cfg in cls.plan["scenarios"].items()}
        (cls.records_path, cls.records_sha,
         cls.diff_path, cls.diff_sha) = cls._write_full_fixtures()
        cls.excess_path = cls._write_excess_fixture()

    @classmethod
    def expected_arm(cls, index):
        """The preregistered interleaving: scenarios in sorted key order, modes in plan order."""
        scenario = cls.scenarios[(index // len(cls.modes)) % len(cls.scenarios)]
        return scenario, cls.modes[index % len(cls.modes)]

    @classmethod
    def make_record(cls, index, **overrides):
        scenario, mode = cls.expected_arm(index)
        config = cls.configs[scenario]
        record = dict(schema_version=1, kind=campaign.SAMPLE_KIND, manifest_sha256=cls.manifest_sha,
                      scenario_sha256=cls.scenario_sha[scenario], request_id=f"req-{index:06d}",
                      seed=42 if index == 100 else index,   # one repeated seed stays valid
                      scenario=scenario, mode=mode, text=" A", finish_reason="stop", error=None,
                      conditions=dict(temperature=config.temperature, max_tokens=config.max_tokens,
                                      context_reset=True))
        record.update(overrides)
        return record

    @classmethod
    def line(cls, index, **overrides):
        return (json.dumps(cls.make_record(index, **overrides)) + "\n").encode("ascii")

    @classmethod
    def write_short(cls, name, chunks):
        path = cls.root / name
        path.write_bytes(b"".join(chunks))
        return path

    @classmethod
    def _write_full_fixtures(cls):
        """One streaming pass writes both complete datasets and hashes their exact BYTES:
        records_ok.jsonl (text ' A' in every arm, so the same categories everywhere, leading
        space preserved) and records_diff_arm.jsonl (the fixed arm of 'short' answers 'Answer')."""
        records_path, diff_path = cls.root / "records_ok.jsonl", cls.root / "records_diff_arm.jsonl"
        with open(records_path, "wb") as same_out, open(diff_path, "wb") as diff_out:
            same_sha, diff_sha = hashlib.sha256(), hashlib.sha256()
            for index in range(cls.total):
                data = cls.line(index)
                same_out.write(data)
                same_sha.update(data)
                if cls.expected_arm(index) == ("short", "fixed"):
                    data = cls.line(index, text="Answer")
                diff_out.write(data)
                diff_sha.update(data)
        return records_path, same_sha.hexdigest(), diff_path, diff_sha.hexdigest()

    @classmethod
    def _write_excess_fixture(cls):
        """The complete dataset plus one extra valid record for the position beyond the plan."""
        path = cls.root / "records_excess.jsonl"
        shutil.copyfile(cls.records_path, path)
        with open(path, "ab") as out:
            out.write(cls.line(cls.total, request_id="req-extra"))
        return path

    def validate(self, path, expected=None):
        return campaign.validate_records(self.manifest, path, expected_records_sha256=expected)

    def assert_integrity_flags(self, report):
        self.assertIs(type(report["schema_version"]), int)
        self.assertEqual(report["schema_version"], 1)
        self.assertEqual(report["kind"], "categorical_campaign_validation")
        self.assertIs(report["provenance_verified"], False)   # flags are never claimed, only reported
        self.assertIs(report["gpu_gate_closed"], False)

    def assert_refused(self, report, *tokens):
        self.assertIsInstance(report, dict)
        self.assertIs(report["complete"], False)
        self.assertIsInstance(report["error"], str)
        self.assertTrue(report["error"])
        normalized = report["error"].lower().replace(" ", "")
        self.assertTrue(any(token in normalized for token in tokens),
                        f"error {report['error']!r} does not name the specific reason {tokens}")
        for absent in ("counts", "screen", "records_sha256"):   # no counts, no screen, no partial digest
            self.assertNotIn(absent, report)
        self.assert_integrity_flags(report)

    def assert_arm_counts(self, report):
        counts = report["counts"]
        self.assertEqual(set(counts), {"schema_version", "plan_sha256", "counts"})
        self.assertIs(type(counts["schema_version"]), int)
        self.assertEqual(counts["schema_version"], 1)
        self.assertEqual(counts["plan_sha256"], protocol.digest(self.plan))
        data = counts["counts"]
        self.assertEqual(set(data), set(self.plan["scenarios"]))
        for arms in data.values():
            self.assertEqual(set(arms), set(self.modes))
            for values in arms.values():
                self.assertEqual(set(values), set(protocol.CATEGORIES))
                self.assertTrue(all(type(value) is int and value >= 0 for value in values.values()))
                self.assertEqual(sum(values.values()), self.n)
        return data

    def test_invalid_manifest_refused_before_any_records(self):
        bad = copy.deepcopy(self.manifest)
        bad["kind"] = "categorical_sampling_plan"
        path = self.write_short("bad_manifest.jsonl", [self.line(0)])
        report = campaign.validate_records(bad, path)
        self.assert_refused(report, "manifest")

    def test_full_dataset_same_categories_across_arms_is_complete(self):
        report = self.validate(self.records_path, expected=self.records_sha)   # exact bytes digest
        self.assertIs(report["complete"], True)
        for key in ("records_seen", "expected_records", "records_sha256", "manifest_sha256",
                    "plan_sha256", "counts", "screen"):
            self.assertIn(key, report)
        self.assertEqual((report["records_seen"], report["expected_records"]),
                         (self.total, self.total))
        self.assertEqual(report["records_sha256"], self.records_sha)
        self.assertEqual(report["manifest_sha256"], self.manifest_sha)
        self.assertEqual(report["plan_sha256"], protocol.digest(self.plan))
        data = self.assert_arm_counts(report)
        for arms in data.values():   # text ' A' keeps its leading space (stop:other everywhere)
            for values in arms.values():   # and the repeated seed at index 100 never refuses
                self.assertEqual(values["stop:other"], self.n)
        self.assertEqual(report["screen"], protocol.evaluate(self.plan, report["counts"]))
        self.assertIs(report["screen"]["categorical_bound_met"], True)
        self.assert_integrity_flags(report)

    def test_full_dataset_differing_fixed_arm_keeps_integrity_but_fails_screen(self):
        report = self.validate(self.diff_path)   # no external digest: None skips that check
        self.assertIs(report["complete"], True)
        self.assertEqual(report["records_seen"], self.total)
        self.assertEqual(report["expected_records"], self.total)
        self.assertEqual(report["records_sha256"], self.diff_sha)
        data = self.assert_arm_counts(report)
        self.assertEqual(data["short"]["fixed"]["stop:ascii_alpha"], self.n)   # 'Answer' arm
        self.assertEqual(data["short"]["normal"]["stop:other"], self.n)
        self.assertEqual(report["screen"], protocol.evaluate(self.plan, report["counts"]))
        self.assertIs(report["screen"]["categorical_bound_met"], False)   # integrity holds, screen not
        self.assert_integrity_flags(report)

    def test_external_digest_uppercase_is_accepted(self):
        report = self.validate(self.records_path, expected=self.records_sha.upper())
        self.assertIs(report["complete"], True)
        self.assertEqual(report["records_seen"], self.total)
        self.assert_integrity_flags(report)

    def test_wrong_external_digest_refused_after_full_validation(self):
        report = self.validate(self.records_path, expected="0" * 64)
        self.assert_refused(report, "sha256", "digest", "hash", "mismatch")

    def test_external_digest_with_invalid_format_refused(self):
        report = self.validate(self.records_path, expected="g" * 64)   # str, but not 64 hex
        self.assert_refused(report, "hex", "sha256", "digest", "format", "64")

    def test_excess_record_beyond_the_plan_is_refused(self):
        report = self.validate(self.excess_path)   # complete dataset plus one more record
        self.assert_refused(report, "excess", "extra", "unexpected", "beyond", "186450")

    def test_incomplete_file_refused_at_eof(self):
        report = self.validate(self.write_short("incomplete.jsonl",
                                                [self.line(index) for index in range(4)]))
        self.assert_refused(report, "incomplete", "186450", "eof", "fewer", "missing")

    def test_wrong_order_refused_with_the_mismatched_arm(self):
        path = self.write_short("order.jsonl", [self.line(1), self.line(0), self.line(2)])
        self.assert_refused(self.validate(path), "mode", "scenario")

    def test_duplicate_request_id_refused(self):
        path = self.write_short("duplicate_id.jsonl",
                                [self.line(0), self.line(1), self.line(2, request_id="req-000000")])
        self.assert_refused(self.validate(path), "request_id")

    def test_oversized_line_refused(self):
        path = self.write_short("oversized.jsonl", [self.line(0), self.line(1),
                                                    self.line(2, text="x" * (1 << 20))])
        self.assert_refused(self.validate(path),
                            "1mib", "1048576", "exceeds", "toolong", "toolarge", "size", "limit")

    def test_deep_nesting_under_the_line_limit_refused_without_counts(self):
        """Regression for the 1 MiB line limit: a line far BELOW the limit can still refuse via
        structural nesting beyond the decoder recursion limit (strict_json_loads turns the
        RecursionError into a ValueError); the report carries no counts, screen or digest."""
        depth = 60000   # 60000 x '{"a":' + closer: ~360 KiB, well under the 1 MiB line limit
        line = (b'{"a":' * depth + b'1' + b'}' * depth + b'\n')
        self.assertLess(len(line), 1024 * 1024)
        path = self.write_short("nested_under_limit.jsonl", [line])
        self.assert_refused(self.validate(path), "nesting", "recursion", "json")

    def test_line_without_final_lf_refused(self):
        path = self.write_short("no_lf.jsonl", [self.line(0), self.line(1), self.line(2)[:-1]])
        self.assert_refused(self.validate(path), "lf", "newline")

    def test_invalid_utf8_line_refused(self):
        path = self.write_short("invalid_utf8.jsonl",
                                [self.line(0), self.line(1).replace(b'" A"', b'"\xff"')])
        self.assert_refused(self.validate(path), "utf-8", "utf8", "decode", "codec")

    def test_duplicate_json_key_refused(self):
        path = self.write_short("duplicate_key.jsonl",
                                [self.line(0), self.line(1),
                                 self.line(2).replace(b'"seed": 2', b'"seed": 2, "seed": 3', 1)])
        self.assert_refused(self.validate(path), "duplicate")

    def test_nan_literal_refused(self):
        path = self.write_short("nan.jsonl", [self.line(0), self.line(1),
                                              self.line(2).replace(b'"seed": 2', b'"seed": NaN', 1)])
        self.assert_refused(self.validate(path), "nan", "finite", "constant")


class CampaignValidationCliTest(OfflineTestCase):
    """M3 scope: the alternate offline validation mode of the real CLI, end to end. It reuses the
    full-size ValidateRecordsTest fixtures (the manifest and the 186450-record datasets are never
    reduced); every case asserts the ONE atomic report, controlled errors (no traceback) and the
    refusal contract: aliases of the inputs or of the module source never overwrite anything."""

    @classmethod
    def setUpClass(cls):
        ValidateRecordsTest.setUpClass()   # builds the shared full-size fixtures
        cls.script = str(Path(campaign.__file__).resolve())
        cls.module_source = Path(campaign.__file__).resolve()

    def run_cli(self, *arguments):
        # Same headroom rationale as CampaignCliTest.run_cli: full selftest ~76 s.
        return subprocess.run([sys.executable, self.script, *arguments],
                              capture_output=True, text=True, timeout=120)

    def write_manifest_file(self, root):
        path = root / "manifest.json"
        path.write_text(json.dumps(ValidateRecordsTest.manifest), encoding="utf-8")
        return path

    def assert_no_traceback(self, result):
        self.assertNotIn("Traceback", result.stderr)
        self.assertNotIn("Traceback", result.stdout)

    def test_validation_success_writes_one_atomic_report(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            manifest_path = self.write_manifest_file(root)
            report_out = root / "report.json"
            result = self.run_cli("--manifest", str(manifest_path),
                                  "--records", str(ValidateRecordsTest.records_path),
                                  "--report-out", str(report_out),
                                  "--records-sha256", ValidateRecordsTest.records_sha)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assert_no_traceback(result)
            landed = json.loads(report_out.read_text(encoding="utf-8"))
            self.assertEqual(landed["kind"], "categorical_campaign_validation")
            self.assertIs(landed["complete"], True)
            self.assertIs(landed["screen"]["categorical_bound_met"], True)
            self.assertIs(landed["provenance_verified"], False)
            self.assertIs(landed["gpu_gate_closed"], False)
            self.assertEqual(landed["records_sha256"], ValidateRecordsTest.records_sha)
            for expected in ("records_seen=186450", "categorical_bound_met=true",
                             "provenance_verified=false", "gpu_gate_closed=false",
                             f"report={report_out}"):
                self.assertIn(expected, result.stdout)
            self.assertNotIn("stop:other", result.stdout)   # compact summary, never per-cell counts
            self.assertEqual(sorted(os.listdir(root)),
                             ["manifest.json", "report.json"])   # ONE report; no sidecar, no temp litter

    def test_validation_screen_not_met_still_exits_zero(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            manifest_path = self.write_manifest_file(root)
            report_out = root / "report.json"
            result = self.run_cli("--manifest", str(manifest_path),
                                  "--records", str(ValidateRecordsTest.diff_path),
                                  "--report-out", str(report_out))
            self.assertEqual(result.returncode, 0, result.stderr)   # integrity complete: screen is informational
            self.assert_no_traceback(result)
            landed = json.loads(report_out.read_text(encoding="utf-8"))
            self.assertIs(landed["complete"], True)
            self.assertIs(landed["screen"]["categorical_bound_met"], False)
            self.assertIn("categorical_bound_met=false", result.stdout)
            self.assertIn("provenance_verified=false", result.stdout)
            self.assertIn("gpu_gate_closed=false", result.stdout)
            self.assertNotIn("validation_failed", result.stdout)

    def test_validation_refusal_lands_error_report_and_exits_two(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            manifest_path = self.write_manifest_file(root)
            report_out = root / "report.json"
            result = self.run_cli("--manifest", str(manifest_path),
                                  "--records", str(ValidateRecordsTest.excess_path),
                                  "--report-out", str(report_out))
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assert_no_traceback(result)
            landed = json.loads(report_out.read_text(encoding="utf-8"))
            self.assertIs(landed["complete"], False)
            self.assertIn("186450", landed["error"])
            self.assertIs(landed["provenance_verified"], False)
            self.assertIs(landed["gpu_gate_closed"], False)
            for absent in ("counts", "screen", "records_sha256"):
                self.assertNotIn(absent, landed)
            self.assertIn("validation_failed=true", result.stdout)
            self.assertIn("provenance_verified=false", result.stdout)
            self.assertEqual(sorted(os.listdir(root)),
                             ["manifest.json", "report.json"])   # exactly one atomic error report

    def test_validation_hash_mismatch_refused_with_error_report(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            manifest_path = self.write_manifest_file(root)
            report_out = root / "report.json"
            result = self.run_cli("--manifest", str(manifest_path),
                                  "--records", str(ValidateRecordsTest.records_path),
                                  "--report-out", str(report_out),
                                  "--records-sha256", "0" * 64)
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assert_no_traceback(result)
            landed = json.loads(report_out.read_text(encoding="utf-8"))
            self.assertIs(landed["complete"], False)
            self.assertIn("digest", landed["error"])
            self.assertIs(landed["provenance_verified"], False)
            for absent in ("counts", "screen", "records_sha256"):
                self.assertNotIn(absent, landed)

    def test_validation_malformed_manifest_lands_error_report_and_exits_two(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            records_path = root / "records.jsonl"
            records_path.write_bytes(b"".join(ValidateRecordsTest.line(index) for index in range(2)))
            records_before = records_path.read_bytes()
            report_out = root / "report.json"
            cases = ['{"kind": "categorical_campaign_manifest", "kind": "x"}',   # duplicate key
                     '{"plan_sha256": NaN}',                                     # non-finite literal
                     "{not json"]                                                # truncated
            for index, text in enumerate(cases):
                manifest_path = root / f"bad{index}.json"
                manifest_path.write_text(text, encoding="utf-8")
                result = self.run_cli("--manifest", str(manifest_path), "--records", str(records_path),
                                      "--report-out", str(report_out))
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assert_no_traceback(result)
                landed = json.loads(report_out.read_text(encoding="utf-8"))
                self.assertIs(landed["complete"], False)
                self.assertTrue(landed["error"])
                self.assertIs(landed["provenance_verified"], False)
                self.assertIs(landed["gpu_gate_closed"], False)
                for absent in ("counts", "screen", "records_sha256"):
                    self.assertNotIn(absent, landed)
            self.assertEqual(records_path.read_bytes(), records_before)   # inputs preserved

    def test_validation_refuses_report_alias_of_inputs_and_module(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            manifest_path = self.write_manifest_file(root)
            manifest_before = manifest_path.read_bytes()
            records_path = root / "records.jsonl"
            records_path.write_bytes(b"".join(ValidateRecordsTest.line(index) for index in range(2)))
            records_before = records_path.read_bytes()
            source_before = self.module_source.read_bytes()
            alias = root / "records_alias.jsonl"
            os.link(records_path, alias)   # hard link: same inode, different spelling
            targets = [("exact manifest path", manifest_path), ("records hard link", alias),
                       ("module source path", self.module_source),
                       ("resolved spelling", root / "sub" / ".." / "manifest.json")]
            for name, target in targets:
                result = self.run_cli("--manifest", str(manifest_path), "--records", str(records_path),
                                      "--report-out", str(target))
                self.assertNotEqual(result.returncode, 0, f"accepted {name} alias")
                self.assert_no_traceback(result)
                self.assertIn("refused", result.stderr)
            self.assertEqual(manifest_path.read_bytes(), manifest_before)   # nothing overwritten
            self.assertEqual(records_path.read_bytes(), records_before)
            self.assertEqual(alias.read_bytes(), records_before)   # the alias keeps the records bytes
            self.assertEqual(self.module_source.read_bytes(), source_before)
            symlink = root / "manifest_symlink.json"
            try:
                os.symlink(manifest_path, symlink)
            except OSError:
                pass   # symlink creation needs privileges on some Windows setups; hard link covered above
            else:
                result = self.run_cli("--manifest", str(manifest_path), "--records", str(records_path),
                                      "--report-out", str(symlink))
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(manifest_path.read_bytes(), manifest_before)

    def test_preparation_refuses_module_source_alias_without_overwriting(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            identity_path = root / "identity.json"
            identity_path.write_text(json.dumps(canonical_identity()), encoding="utf-8")
            source_before = self.module_source.read_bytes()
            result = self.run_cli("--identity", str(identity_path),
                                  "--manifest-out", str(self.module_source))
            self.assertNotEqual(result.returncode, 0)
            self.assert_no_traceback(result)
            self.assertIn("refused", result.stderr)
            self.assertEqual(self.module_source.read_bytes(), source_before)
            alias = root / "module_alias.py"
            try:
                os.link(self.module_source, alias)
            except OSError:
                alias = None   # cross-volume temp; the exact-path case above already guards the source
            if alias is not None:
                result = self.run_cli("--identity", str(identity_path), "--manifest-out", str(alias))
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(self.module_source.read_bytes(), source_before)
                self.assertEqual(alias.read_bytes(), source_before)   # alias intact, not replaced by a manifest

    def test_validation_mixed_arguments_refused_without_writing(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            report_out = root / "report.json"
            combos = [
                ("--identity", "i.json", "--manifest-out", "m.json",
                 "--manifest", "mm.json", "--records", "r.jsonl", "--report-out", str(report_out)),
                ("--selftest", "--manifest", "mm.json", "--records", "r.jsonl", "--report-out", str(report_out)),
                ("--manifest", "mm.json", "--records", "r.jsonl", "--report-out", str(report_out),
                 "--campaign-id", "ab" * 16),
                ("--manifest", "mm.json", "--records", "r.jsonl"),            # incomplete validation set
                ("--manifest", "mm.json", "--report-out", str(report_out)),   # records missing
                ("--records", "r.jsonl", "--report-out", str(report_out)),    # manifest missing
            ]
            for combo in combos:
                result = self.run_cli(*combo)
                self.assertNotEqual(result.returncode, 0, f"accepted {combo[:3]}")
                self.assert_no_traceback(result)
                self.assertTrue(result.stderr.strip())   # controlled argparse/usage message
            self.assertFalse(report_out.exists())
            self.assertFalse(any(root.iterdir()))   # mixed use never writes anything

    def test_validation_save_failure_is_nonzero_and_claims_nothing(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            manifest_path = self.write_manifest_file(root)
            records_path = root / "records.jsonl"
            records_path.write_bytes(b"".join(ValidateRecordsTest.line(index) for index in range(4)))   # incomplete: reaches the save fast
            report_out = root / "missing-dir" / "report.json"
            result = self.run_cli("--manifest", str(manifest_path), "--records", str(records_path),
                                  "--report-out", str(report_out))
            self.assertNotEqual(result.returncode, 0)
            self.assert_no_traceback(result)
            self.assertIn("save", result.stderr.lower())
            self.assertEqual(result.stdout, "")   # never claims saved or complete
            self.assertFalse((root / "missing-dir").exists())


if __name__ == "__main__":
    sys.argv = [a for a in sys.argv if a != "--selftest"]   # runner's marker; not a unittest flag, drop only it
    unittest.main()

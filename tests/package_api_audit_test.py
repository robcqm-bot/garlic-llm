"""Export privacy, version and bundle regressions; writes only isolated local fixtures."""
import ast
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pc"))
import package_api_audit as package

BUILD_FIXTURE = '''raise AssertionError("the build must not execute")
if "--4b" in sys.argv:
    TITLE, VERSION, TITLE_ID, SUFFIX = "Other build", "1.17", "TEST00002", "02"
else:
    TITLE, VERSION, TITLE_ID, SUFFIX = "Fixture build", "9.87", "TEST00001", "01"
'''


class PackageTests(unittest.TestCase):
    def test_version_selected_statically_from_default_build(self):
        data = BUILD_FIXTURE.encode("utf-8")
        result = package.build_metadata(data)
        self.assertEqual(result["version"], "9.87")
        self.assertEqual(result["title"], "Fixture build")
        self.assertEqual(result["title_id"], "TEST00001")
        self.assertEqual(result["source_sha256"], package.sha(data))
        self.assertEqual(result["source"], "build_chat.py")

    def test_version_layout_and_dynamic_values_fail_closed(self):
        cases = ["VERSION = '1.43'", BUILD_FIXTURE.replace('"9.87"', 'str(9.87)'),
                 BUILD_FIXTURE.replace('"9.87"', '"not-a-version"'),
                 BUILD_FIXTURE + '\nVERSION = "9.99"\n',
                 BUILD_FIXTURE.replace('"--4b"', '"--other"'),
                 BUILD_FIXTURE.replace('"TEST00001"', '"invalid"')]
        for source in cases:
            with self.subTest(source=source), self.assertRaises(ValueError):
                package.build_metadata(source.encode("utf-8"))

    def test_bundle_version_hashes_verifier_and_source_freeze(self):
        with tempfile.TemporaryDirectory(prefix="audit-export-test-") as directory:
            root = Path(directory)
            for name in package.FILES + ["chat/main.c", "chat/main_api.inc", "chat/expert_library_api.inc"]:
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes((package.ROOT / name).read_bytes())
            build = root / "build_chat.py"
            build.write_text(BUILD_FIXTURE, encoding="utf-8")
            def git(args, **kwargs):
                return " M build_chat.py\n" if "status" in args else "a" * 40 + "\n"
            with mock.patch.object(package, "ROOT", root), mock.patch.object(package.subprocess, "check_output", side_effect=git):
                destination = package.export(root / "build/audit")
                original_zip = destination.read_bytes()
                with zipfile.ZipFile(destination) as archive:
                    manifest = json.loads(archive.read("MANIFEST.json"))
                    self.assertEqual(archive.read("MANIFEST.json"), (destination.parent / "MANIFEST.json").read_bytes())
                    self.assertEqual(manifest["format_version"], 2)
                    self.assertTrue(manifest["dirty_whitelist"])
                    self.assertEqual(manifest["build"], package.build_metadata(build.read_bytes()))
                    self.assertEqual(len(archive.namelist()), len(set(archive.namelist())))
                    self.assertEqual(set(archive.namelist()), {e["path"] for e in manifest["files"]} | {"MANIFEST.json"})
                    for entry in manifest["files"]:
                        self.assertEqual(package.sha(archive.read(entry["path"])), entry["exported_sha256"])
                        if "original_sha256" in entry:
                            # Most entries have one source/hash; the carved excerpt has two (one per
                            # file its markers are found in) -- check each pair, in both shapes.
                            sources = entry.get("source", entry["path"])
                            hashes = entry["original_sha256"]
                            if not isinstance(sources, list):
                                sources, hashes = [sources], [hashes]
                            for name, digest in zip(sources, hashes):
                                self.assertEqual(package.sha((root / name).read_bytes()), digest)
                    readme = archive.read("README_AUDITOR.md").decode("utf-8")
                    self.assertIn("Snapshot de producto: 9.87;", readme)
                    self.assertIn(f"selecciona {len(package.SUITES)} suites C", readme)
                    self.assertIn("tests/api_message_oom_test.c", archive.namelist())
                    self.assertNotIn("build_chat.py", archive.namelist())
                    extracted = root / "extracted"
                    archive.extractall(extracted)
                self.assertEqual((destination.parent / "garlic-api-audit.zip.sha256").read_text().split()[0], package.sha(original_zip))
                verified = subprocess.run([sys.executable, "verify_manifest.py"], cwd=extracted, capture_output=True, text=True)
                self.assertEqual(verified.returncode, 0, verified.stderr)
                (extracted / "README_AUDITOR.md").write_text("tampered", encoding="utf-8")
                verified = subprocess.run([sys.executable, "verify_manifest.py"], cwd=extracted, capture_output=True, text=True)
                self.assertNotEqual(verified.returncode, 0)
                self.assertIn("snapshot mismatch", verified.stderr)
                original_excerpt = package.main_excerpt
                def change_build(main_api_text, expert_lib_text):
                    build.write_text(BUILD_FIXTURE.replace("9.87", "9.88"), encoding="utf-8")
                    return original_excerpt(main_api_text, expert_lib_text)
                with mock.patch.object(package, "main_excerpt", side_effect=change_build), self.assertRaisesRegex(ValueError, "source changed"):
                    package.export(destination.parent)
                self.assertEqual(destination.read_bytes(), original_zip)

    def test_c_escapes_are_not_unc_paths(self):
        source = r'const char* s="line\r\nnext\\value";'
        self.assertEqual(package.sanitized(source), source)

    def test_private_paths_refused(self):
        for source in ("C:/Users/example/file", r"G:\Dev\secret", "/home/owner/file", r"\\host\share"):
            with self.subTest(source=source), self.assertRaises(ValueError):
                package.sanitized(source)

    def test_private_ip_example_redacted(self):
        self.assertEqual(package.sanitized("example 192.168.1.5"), "example 192.0.2.1")
        self.assertEqual(package.sanitized("127.0.0.1"), "127.0.0.1")

    def test_runner_scope_and_external_compiler(self):
        exported = package.runner((package.ROOT / "tests/run.py").read_text(encoding="utf-8"))
        tree = ast.parse(exported)
        values = {}
        for node in tree.body:
            if isinstance(node, ast.Assign):
                for name in node.targets:
                    if isinstance(name, ast.Name) and name.id in ("TESTS", "PYTHON_TESTS"):
                        values[name.id] = ast.literal_eval(node.value)
        self.assertEqual({t[0] for t in values["TESTS"]}, package.SUITES)
        self.assertEqual(values["PYTHON_TESTS"], ["tests/api_soak_test.py"])
        self.assertIn("GARLIC_AUDIT_CC", exported)
        self.assertIn('libraries.append("-lm")', exported)

    def test_output_restricted_and_excerpts_fail_closed(self):
        with self.assertRaises(ValueError):
            package.export(package.ROOT.parent / "not-an-export")
        with self.assertRaises(ValueError):
            package.main_excerpt("missing integration markers", "missing integration markers")


if __name__ == "__main__":
    unittest.main()

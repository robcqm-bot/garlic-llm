"""Export privacy/selection regressions; never sends data or creates a final bundle."""
import ast
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pc"))
import package_api_audit as package


class PackageTests(unittest.TestCase):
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
            package.main_excerpt("missing integration markers")


if __name__ == "__main__":
    unittest.main()

"""Failure injection for fixture ownership, prefix writes, and verified rollback."""
from pathlib import Path
import sys
import tempfile
import json
import unittest
from unittest import mock
ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "pc"))
import ftp_fixtures as fixtures
import lora_quality_eval as quality


class FakeFTP:
    def __init__(self):
        self.files = {}
        self.writes = []
        self.fail_second = False
        self.corrupt = False
        self.delete_fails = False
        self.closed = False
    def connect(self, *args, **kwargs):
        pass
    def login(self):
        pass
    def quit(self):
        raise OSError("injected QUIT acknowledgement failure")
    def close(self):
        self.closed = True
    def nlst(self, path):
        assert path == "/data"
        return list(self.files)
    def storbinary(self, command, stream, blocksize):
        path = command.removeprefix("STOR ")
        data = stream.read()
        self.writes.append(path)
        if self.fail_second and len(self.writes) == 2:
            self.files[path] = data[:2]
            raise OSError("injected interrupted upload")
        self.files[path] = data
    def size(self, path):
        return len(self.files[path])
    def retrbinary(self, command, callback, blocksize):
        path = command.removeprefix("RETR ")
        data = self.files[path]
        if self.corrupt:
            data = bytes([data[0] ^ 1]) + data[1:]
        callback(data)
    def delete(self, path):
        if self.delete_fails:
            raise OSError("injected rollback error")
        del self.files[path]


class FixtureTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.directory = Path(self.tmp.name)
        (self.directory / "test.lora.bin").write_bytes(b"weights" * 20)
        (self.directory / "test.lora.json").write_bytes(b'{"format":2}')
        self.ftp = FakeFTP()
    def tearDown(self):
        self.tmp.cleanup()
    def test_success_has_full_readback_and_retains_foreign_files(self):
        self.ftp.files["/data/other.lora.bin"] = b"keep"
        r = fixtures.stage_pair(self.ftp, self.directory, "test")
        self.assertEqual(r, {"/data/test.lora.bin": 140, "/data/test.lora.json": 12})
        self.assertEqual(self.ftp.files["/data/other.lora.bin"], b"keep")
    def test_disconnect_does_not_lose_verified_fixture_ownership(self):
        with mock.patch.object(fixtures.ftplib, "FTP", return_value=self.ftp):
            with fixtures.connection("mock", 2121) as ftp:
                owned = fixtures.stage_pair(ftp, self.directory, "test")
        self.assertEqual(len(owned), 2)
        self.assertTrue(self.ftp.closed)
    def test_failed_login_closes_without_writes(self):
        with mock.patch.object(fixtures.ftplib, "FTP", return_value=self.ftp), \
             mock.patch.object(self.ftp, "login", side_effect=OSError("login failed")):
            with self.assertRaises(OSError):
                with fixtures.connection("mock", 2121):
                    self.fail("must not enter fixture scope")
        self.assertTrue(self.ftp.closed)
        self.assertEqual(self.ftp.writes, [])
    def test_prefix_failure_rolls_back_both_attempted_files(self):
        self.ftp.fail_second = True
        with self.assertRaises(fixtures.StagingError) as caught:
            fixtures.stage_pair(self.ftp, self.directory, "test")
        self.assertEqual(len(caught.exception.attempted_paths), 2)
        self.assertEqual(caught.exception.cleanup_errors, ())
        self.assertEqual(self.ftp.files, {})
    def test_rollback_failure_remains_explicit(self):
        self.ftp.fail_second = self.ftp.delete_fails = True
        with self.assertRaises(fixtures.StagingError) as caught:
            fixtures.stage_pair(self.ftp, self.directory, "test")
        self.assertTrue(caught.exception.cleanup_errors)
        self.assertIn("rollback incomplete", str(caught.exception))
        self.assertEqual(len(self.ftp.files), 2)
    def test_same_length_corruption_is_not_a_size_pass(self):
        self.ftp.corrupt = True
        with self.assertRaises(fixtures.StagingError):
            fixtures.stage_pair(self.ftp, self.directory, "test")
        self.assertEqual(self.ftp.files, {})
    def test_collision_refuses_before_any_stor_or_delete(self):
        self.ftp.files["/data/test.lora.json"] = b"owner manifest"
        with self.assertRaises(FileExistsError):
            fixtures.stage_pair(self.ftp, self.directory, "test")
        self.assertEqual(self.ftp.writes, [])
        self.assertEqual(self.ftp.files, {"/data/test.lora.json": b"owner manifest"})
    def test_missing_or_oversized_local_pair_never_writes(self):
        manifest = self.directory / "test.lora.json"
        manifest.unlink()
        with self.assertRaises(FileNotFoundError):
            fixtures.stage_pair(self.ftp, self.directory, "test")
        manifest.write_bytes(b"x" * 65537)
        with self.assertRaises(ValueError):
            fixtures.stage_pair(self.ftp, self.directory, "test")
        self.assertEqual(self.ftp.writes, [])
    def test_native_name_contract(self):
        for name in (".hidden", "a..b", "../x", "a/b", "a\\b", "a\r\nb", "x"*64, "é", ""):
            with self.subTest(name=name), self.assertRaises(ValueError):
                fixtures.stage_pair(self.ftp, self.directory, name)
        self.assertEqual(self.ftp.writes, [])
    def test_quality_cleans_only_successfully_owned_pairs_on_later_collision(self):
        client = mock.Mock()
        client.get_json.side_effect = lambda path: {"api_job_state": "idle"} if path == "/health" else {"used": 0, "active": None}
        for chain in (False, True):
            with self.subTest(chain=chain), mock.patch.object(quality, "_ftp_stage_pair", side_effect=[["first.bin"], FileExistsError("owner fixture")]), \
                 mock.patch.object(quality, "_ftp_delete_pair", return_value={"deleted": [], "errors": []}) as delete, \
                 mock.patch.object(quality, "_run_pass") as run_pass:
                with self.assertRaises(FileExistsError):
                    if chain:
                        quality.evaluate_swap_chain(client, ["first", "second"], pair_dir=self.directory, ftp_host="mock")
                    else:
                        quality.evaluate_pair(client, "second", stage_dir=self.directory, swap_from="first",
                                              swap_from_dir=self.directory, ftp_host="mock")
                delete.assert_called_once_with("mock", 2121, "first")
                run_pass.assert_not_called()
    def test_quality_refuses_preexisting_active_state(self):
        client = mock.Mock()
        client.get_json.side_effect = lambda path: {"api_job_state": "idle"} if path == "/health" else {"used": 100, "active": "owner"}
        with mock.patch.object(quality, "_ftp_stage_pair") as stage:
            with self.assertRaisesRegex(RuntimeError, "empty LoRA"):
                quality.evaluate_pair(client, "test", stage_dir=self.directory, ftp_host="mock")
            stage.assert_not_called()
            client.post_json.assert_not_called()
    def test_secondary_cleanup_failure_preserves_primary_exception(self):
        client = mock.Mock()
        client.get_json.side_effect = lambda path: {"api_job_state": "idle"} if path == "/health" else {"used": 0, "active": None}
        with mock.patch.object(quality, "_ftp_stage_pair", side_effect=[["first.bin"], FileExistsError("owner")]), \
             mock.patch.object(quality, "_ftp_delete_pair", return_value={"deleted": [], "errors": ["injected delete failure"]}):
            with self.assertRaises(quality.EvaluationCleanupError) as caught:
                quality.evaluate_swap_chain(client, ["first", "second"], pair_dir=self.directory, ftp_host="mock")
        self.assertIsInstance(caught.exception.__cause__, FileExistsError)
        self.assertEqual(caught.exception.cleanup_errors, ("injected delete failure",))
    def test_incomplete_cleanup_is_nonzero_and_retained_in_receipt(self):
        key = self.directory / "key.txt"
        key.write_text("unit-test-key", encoding="utf-8")
        out = self.directory / "out.json"
        report = {"summary": {"ftp_cleanup": {"deleted": [], "errors": ["delete failed"]},
                              "bench_mode_restored": None},
                  "postflight": {"health": {"api_job_state": "idle"}, "lora": {"used": 0, "active": None}}}
        with mock.patch.object(quality, "evaluate_pair", return_value=report):
            self.assertEqual(quality.main(["--key-file", str(key), "--out", str(out)]), 1)
        self.assertFalse(json.loads(out.read_text(encoding="utf-8"))["complete"])


if __name__ == "__main__":
    unittest.main(verbosity=2)

import sys
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"pc"))
import coding_battery as battery


class CleanupTests(unittest.TestCase):
    def test_transient_windows_cleanup_lock_does_not_repeat_body(self):
        directory=Mock(name="owned temporary directory")
        directory.name="owned-fixture"
        directory.cleanup.side_effect=[PermissionError("locked"),None]
        with patch.object(battery.tempfile,"TemporaryDirectory",return_value=directory), \
             patch.object(battery,"WINDOWS",True),patch.object(battery.time,"sleep") as sleep:
            calls=0
            with battery.fixture_directory() as path:
                calls+=1;self.assertEqual(path,"owned-fixture")
            self.assertEqual(calls,1);self.assertEqual(directory.cleanup.call_count,2)
            sleep.assert_called_once_with(.05)

    def test_persistent_lock_is_bounded_and_reported(self):
        directory=Mock();directory.name="owned-fixture"
        directory.cleanup.side_effect=PermissionError("locked")
        with patch.object(battery.tempfile,"TemporaryDirectory",return_value=directory), \
             patch.object(battery,"WINDOWS",True),patch.object(battery.time,"sleep") as sleep:
            with self.assertRaises(PermissionError):
                with battery.fixture_directory():pass
            self.assertEqual(directory.cleanup.call_count,6)
            self.assertEqual(sleep.call_count,5)

    def test_nonwindows_and_other_errors_are_not_retried(self):
        for windows,error in [(False,PermissionError("denied")),(True,OSError("other"))]:
            directory=Mock();directory.name="owned-fixture";directory.cleanup.side_effect=error
            with patch.object(battery.tempfile,"TemporaryDirectory",return_value=directory), \
                 patch.object(battery,"WINDOWS",windows),patch.object(battery.time,"sleep") as sleep:
                with self.assertRaises(type(error)):
                    with battery.fixture_directory():pass
                self.assertEqual(directory.cleanup.call_count,1);sleep.assert_not_called()

    def test_body_failure_is_preserved_after_successful_cleanup_retry(self):
        directory=Mock();directory.name="owned-fixture"
        directory.cleanup.side_effect=[PermissionError("locked"),None]
        with patch.object(battery.tempfile,"TemporaryDirectory",return_value=directory), \
             patch.object(battery,"WINDOWS",True),patch.object(battery.time,"sleep"):
            with self.assertRaisesRegex(ValueError,"body failed"):
                with battery.fixture_directory():raise ValueError("body failed")


if __name__=="__main__":unittest.main()

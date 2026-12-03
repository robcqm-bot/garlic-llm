"""Host-tool regressions with fake FTP/HTTP; never contacts a console."""
import contextlib
import ftplib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'pc'))
import console_diagnostics as diagnostics
import upload_model

class HostToolTests(unittest.TestCase):
    def test_truncated_ftp_closes_without_quit(self):
        ftp=mock.Mock(); ftp.size.side_effect=ftplib.error_perm('550 SIZE not supported')
        def transfer(command,callback,rest=None): callback(b'abcdefgh')
        ftp.retrbinary.side_effect=transfer
        ftp.quit.side_effect=ftplib.error_proto('pending transfer')
        with mock.patch.object(diagnostics.ftplib,'FTP',return_value=ftp):
            data,entry=diagnostics.capture_ftp('fixture','/log',4)
        self.assertEqual(data,b'abcd'); self.assertTrue(entry['truncated']); self.assertNotIn('error',entry)
        ftp.quit.assert_not_called(); ftp.close.assert_called_once()

    def test_large_ftp_file_keeps_tail(self):
        ftp=mock.Mock(); ftp.size.return_value=10
        def transfer(command,callback,rest=None): callback(b'0123456789'[rest or 0:])
        ftp.retrbinary.side_effect=transfer
        with mock.patch.object(diagnostics.ftplib,'FTP',return_value=ftp):
            data,entry=diagnostics.capture_ftp('fixture','/log',4)
        self.assertEqual(data,b'6789'); self.assertEqual(entry['tail_from'],6); self.assertNotIn('truncated',entry)
        ftp.quit.assert_called_once()

    def test_http_auth_and_no_credential_in_report(self):
        with tempfile.TemporaryDirectory() as directory:
            root=Path(directory); key=root/'key'; key.write_text('unit-key\n')
            response=mock.MagicMock(); response.__enter__.return_value=response; response.status=200; response.read.return_value=b'{}'
            args=['console_diagnostics','--host','fixture','--output',str(root/'out'),'--key-file',str(key)]
            with mock.patch.object(sys,'argv',args),mock.patch.object(diagnostics,'capture_ftp',return_value=(b'',{})), \
                 mock.patch.object(diagnostics.urllib.request,'urlopen',return_value=response) as opened,contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(diagnostics.main(),0)
            self.assertEqual(opened.call_count,2)
            for call in opened.call_args_list: self.assertEqual(call.args[0].get_header('Authorization'),'Bearer unit-key')
            report=(root/'out/report.json').read_text(); self.assertNotIn('unit-key',report)
            with mock.patch.object(sys,'argv',args[:-2]),mock.patch.object(diagnostics,'capture_ftp',return_value=(b'',{})), \
                 mock.patch.object(diagnostics.urllib.request,'urlopen') as opened,contextlib.redirect_stdout(io.StringIO()): diagnostics.main()
            opened.assert_not_called()

    def test_upload_same_clock_tick(self):
        with tempfile.TemporaryDirectory() as directory:
            path=Path(directory)/'tiny.bin'; path.write_bytes(b'x'); ftp=mock.Mock()
            ftp.retrlines.side_effect=lambda command,callback: callback('-rw-r--r-- 1 u g 1 date tiny.bin.part')
            with mock.patch.object(upload_model.b,'ps4_ftp',return_value=ftp), \
                 mock.patch.object(upload_model.time,'perf_counter',return_value=1.0),contextlib.redirect_stdout(io.StringIO()) as captured:
                upload_model.upload(path)
            self.assertIn('MiB/s',captured.getvalue()); ftp.quit.assert_called_once()

if __name__=='__main__': unittest.main()

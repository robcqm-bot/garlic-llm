"""Observer phase/cleanup failures, using fake pipes/processes and bounded waits."""
import io
import json
from pathlib import Path
import sys
import threading
import time
import unittest
from unittest import mock

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'pc'))
import bench

class Output(io.StringIO):
    def __init__(self,process,mode): super().__init__(); self.process=process; self.mode=mode
    def readline(self,n=-1):
        if self.mode=='startup_timeout': self.process.dead.wait()
        if self.mode=='slow_startup': time.sleep(0.2)
        if self.mode=='bad_ready': return '{}\n'
        return '{"ready":true}\n'
    def read(self,n=-1):
        if self.mode=='read_error': raise OSError('synthetic pipe failure')
        if self.mode=='exchange_timeout': self.process.dead.wait()
        return json.dumps(dict(status='ok',api_job_state='idle',error=None))

class Process:
    def __init__(self,mode):
        self.mode=mode; self.stdin=io.StringIO(); self.stdout=Output(self,mode); self.dead=threading.Event(); self.returncode=None; self.killed=False
    def poll(self): return self.returncode
    def kill(self): self.killed=True; self.returncode=-1; self.dead.set()
    def wait(self,timeout=None):
        if self.returncode is None: self.returncode=3 if self.mode=='bad_exit' else 0
        return self.returncode

class ObserverTests(unittest.TestCase):
    def invoke(self,mode,timeout=0.02,startup=0.2):
        process=Process(mode)
        with mock.patch.object(bench.subprocess,'Popen',return_value=process):
            result=bench.read_health('http://fixture','fake-key',timeout=timeout,startup_timeout=startup)
        self.assertTrue(process.stdin.closed and process.stdout.closed)
        self.assertFalse(any(t.name=='health-observer' for t in threading.enumerate()))
        return process,result
    def test_cleanup_on_failures(self):
        for mode,error in [('read_error','OSError'),('bad_ready','ValueError'),('bad_exit','health_worker_failed'),
                           ('exchange_timeout','health_deadline_exceeded'),('startup_timeout','health_startup_exceeded')]:
            with self.subTest(mode=mode):
                process,result=self.invoke(mode,startup=0.03)
                self.assertEqual(result['error'],error)
                if mode!='bad_exit': self.assertTrue(process.killed)
    def test_startup_does_not_consume_exchange(self):
        _,result=self.invoke('slow_startup',timeout=0.1,startup=1)
        self.assertIsNone(result['error']); self.assertEqual(result['status'],'ok')
        self.assertGreater(result['observer_startup_seconds'],0.1)
    def test_failed_thread_start_still_reaps_process(self):
        process=Process('normal')
        with mock.patch.object(bench.subprocess,'Popen',return_value=process), mock.patch.object(bench.threading.Thread,'start',side_effect=RuntimeError('no thread')):
            result=bench.read_health('http://fixture')
        self.assertEqual(result['error'],'RuntimeError'); self.assertTrue(process.killed)
        self.assertTrue(process.stdin.closed and process.stdout.closed)

    def test_bad_timeout(self):
        with self.assertRaises(ValueError): bench.read_health('http://fixture',timeout=float('nan'))

if __name__=='__main__': unittest.main()

"""Host-mock tests for the opt-in LoRA generation driver (pc/validate_lora_generation.py). No network: Console's
FTP is an in-memory fake and run() sees a scripted server with the real API's refusal/telemetry semantics. The
real driver is never executed here; only its logic is."""
import ftplib
import hashlib
import io
import json
import os
import socket
import sys
import unittest
import urllib.error
import urllib.request
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'pc'))
import validate_lora_generation as v

BIN = b'FAKE-LORA-BINARY-' * 8
MAN = b'{"name":"chart-qa-real"}'
HBIN, HMAN = hashlib.sha256(BIN).hexdigest(), hashlib.sha256(MAN).hexdigest()
PKG = b'PSEUDO-PKG-BYTES' * 16
MODE_CONTENTS = {'normal': b'normal\n', 'fixed': b'fixed\n', 'adaptive': b'adaptive\n'}
BASE_ANSWERS = dict(zip(v.PROMPTS, ['5', 'It is blue.']))


class FakeFTP:
    def __init__(self, store, log):
        self.store, self.log = store, log
        self.connected = False; self.closed = False
        self.fail_rename = 0; self.fail_stor = 0; self.fail_retr_550 = None
        self.lose_rename_reply = 0; self.fail_retr_after_rename = 0; self.pending_retr_failure = 0
    def connect(self, host, port, timeout): self.connected = True; self.host = host
    def login(self): self.log.append('login')
    def close(self): self.closed = True
    def delete(self, path):
        if path not in self.store: raise ftplib.error_perm('550 Requested action not taken. File unavailable.')
        del self.store[path]
    def rename(self, source, target):
        if self.fail_rename: self.fail_rename -= 1; raise ftplib.error_temp('450 temporary failure')
        if source not in self.store: raise ftplib.error_perm('550 Requested action not taken. File unavailable.')
        self.store[target] = self.store.pop(source)
        if self.lose_rename_reply: self.lose_rename_reply -= 1; raise ftplib.error_temp('450 rename reply lost')
        if self.fail_retr_after_rename: self.fail_retr_after_rename -= 1; self.pending_retr_failure = 1
    def storbinary(self, cmd, source, blocksize):
        if self.fail_stor: self.fail_stor -= 1; raise ftplib.error_temp('450 temporary failure')
        self.store[cmd.split(' ', 1)[1]] = source.read()
    def retrbinary(self, cmd, receive, blocksize):
        path = cmd.split(' ', 1)[1]
        if self.pending_retr_failure:
            self.pending_retr_failure = 0   # (the readback right after a landed rename fails once)
            raise ftplib.error_perm('550 Requested action not taken. File unavailable.')
        if path not in self.store or path == self.fail_retr_550:
            raise ftplib.error_perm('550 Requested action not taken. File unavailable.')
        data = self.store[path]
        for i in range(0, len(data), blocksize): receive(data[i:i + blocksize])
    def nlst(self, parent):
        return [p for p in self.store if p.startswith(parent.rstrip('/') + '/')]


class FakeResponse:
    def __init__(self, code, body): self.code, self.body = code, io.BytesIO(body)
    def read(self, n=-1): return self.body.read(n)
    def __enter__(self): return self
    def __exit__(self, *exc): return False


class ScriptedConsole(v.Console):
    """Real Console filesystem behavior over a fake FTP, plus a scripted API with the server's semantics:
    the LoRA gate runs before generation, NORMAL is forced under an adapter, counters accumulate."""
    def __init__(self, store, fail=None):
        # (a direct v.run call inherits TestCase.fail from setUp; only a real dict may drive the script)
        self.fail = fail if isinstance(fail, dict) else {}
        self.registry = dict(active=None, used=0, budget=16 << 20, policy_budget=16 << 20, arena_high_water=v.PAIR_STAGED_BYTES, entries=[])
        self.metrics = {}; self.job_state = 'idle'; self.gen_index = 0
        self.health_running_polls = 0                        # (transient 'running' answers left before health reports idle)
        self.activate_calls = 0; self.deactivate_calls = 0   # (stage-2 fixture instrumentation)
        self.lora_gets = 0                                   # (counts v1/lora reads so a test can target the final one)
        self.on_chat = None
    def _metric(self, name, add=1): self.metrics[name] = self.metrics.get(name, 0) + add
    def _staged_entry(self, state, refs=0):
        return dict(name=v.NAME, state=state, refs=refs, reserved=v.PAIR_STAGED_BYTES)
    def _activate(self):
        self.activate_calls += 1
        if self.fail.get('budget_drift_on_activation') == self.activate_calls:
            self.registry['budget'] = (16 << 20) - 4096   # (a drift of either budget field is caught by the checkpoint)
        if self.fail.get('hw_growth_on_activation') == self.activate_calls:
            self.registry['arena_high_water'] += 4096     # (a real high-water mark only stays or grows: never reset)
        self.registry.update(active=v.NAME, used=v.PAIR_STAGED_BYTES, entries=[self._staged_entry('active')])
        self._metric('lora_activated')
    def _deactivate(self):
        self.deactivate_calls += 1
        if self.fail.get('residual_after_deactivate') == self.deactivate_calls:
            self.registry.update(active=None, used=1024, entries=[self._staged_entry('retired')])   # (refs=0: isolates the residue from the refs leak)
        elif self.fail.get('refs_leak_after_deactivate') == self.deactivate_calls:
            self.registry.update(active=None, used=0, entries=[self._staged_entry('retired', refs=2)])
        else:
            self.registry.update(active=None, used=0, entries=[])
        self._metric('lora_retired')
    def _mode(self):
        data = self.fetch(v.MODE)
        for name, content in MODE_CONTENTS.items():
            if data == content: return name
        return 'configured'
    def _chat(self, body, expected):
        active = self.registry['active'] == v.NAME
        mode = self._mode()   # (api_run.inc reads the real mode and refuses fixed/adaptive before forcing NORMAL)
        if active and mode in ('fixed', 'adaptive'):
            self._metric('api_rejected')
            error = dict(error=dict(message='LoRA requires normal decoding.', type='server_error', code='lora_spec_unvalidated'))
            if expected == 503: return error
            raise RuntimeError('HTTP 503: ' + json.dumps(error))
        if active and mode != 'normal': mode = 'normal'   # (configured decoding passes and is forced to NORMAL)
        index = self.gen_index
        if index == self.fail.get('chat_500_at'):
            if self.fail.get('busy_on_500'): self.job_state = 'generating'   # (the job is busy exactly as the fault lands)
            self.health_running_polls += self.fail.get('transient_running_on_500', 0)
            raise RuntimeError('HTTP 500: mock GPU fault')
        self._metric('bench_mode_' + mode); self._metric('api_prefill_attempts'); self._metric('api_finish_stop')
        dec, pre = self.fail.get('lora_dispatch', (3, 7)) if active else self.fail.get('base_dispatch', (0, 0))
        self._metric('api_lora_decode_dispatches', dec); self._metric('api_lora_prefill_dispatches', pre)
        if active: self._metric('lora_normal_requests')
        self.gen_index += 1
        if self.fail.get('busy_after') == index: self.job_state = 'generating'
        if self.on_chat: self.on_chat(index)
        base = BASE_ANSWERS[body['messages'][0]['content']]
        content = base + ' (adapter)' if (index % 3 == 1 and self.fail.get('adapter_differs', True)) else base
        if index % 3 == 2 and self.fail.get('base_changes'): content = 'changed after retirement!'
        finish = 'length' if index == self.fail.get('finish_length_at') else 'stop'
        if self.fail.get('transient_running_after_chat'): self.health_running_polls += self.fail['transient_running_after_chat']
        return dict(choices=[dict(message=dict(role='assistant', content=content), finish_reason=finish)],
                    usage=dict(prompt_tokens=20, completion_tokens=2 if active else 3, total_tokens=23), id='chatcmpl-1', created=1)
    def http(self, path, body=None, expected=200):
        if path == 'health':
            if self.job_state != 'idle': return dict(status='ok', api_job_state=self.job_state)
            if self.health_running_polls > 0:
                self.health_running_polls -= 1
                return dict(status='ok', api_job_state='running')   # (a 200 whose fsync/api_done is still draining)
            return dict(status='ok', api_job_state='idle')
        if path == 'v1/lora':
            self.lora_gets += 1
            if self.fail.get('drift_budget_on_lora_get') == self.lora_gets:
                self.registry['budget'] = (16 << 20) - 4096   # (count-targeted: a one-cycle run's read #8 is the final cleanup GET)
            if self.fail.get('drift_hw_on_lora_get') == self.lora_gets:
                self.registry['arena_high_water'] += 4096
            payload = json.loads(json.dumps(self.registry))
            if 'active_entries_override' in self.fail and payload['active'] == v.NAME:
                payload['entries'] = self.fail['active_entries_override']   # (fix B: shape-only malformed entries, injected while our adapter is active)
            return payload
        if path == 'v1/stats': return dict(metrics={k: dict(count=n) for k, n in self.metrics.items()})
        if path == 'openapi.json': return dict(info=dict(version=self.fail.get('openapi_version', '1.49')))
        if path == 'v1/lora/activate':
            if self.fail.get('activate') == 'refuse': raise RuntimeError('HTTP 409: {"ok":false,"error":"refused"}')
            if self.fail.get('activate') == 'refuse_after_stage':
                self.registry.update(active=None, used=v.PAIR_STAGED_BYTES, entries=[self._staged_entry('ready')])
                raise RuntimeError('HTTP 409: {"ok":false,"error":"the staged .bin disagrees"}')
            if self.fail.get('activate') == 'transport_after_accept':
                self._activate(); raise RuntimeError('connection dropped after the server accepted')
            self._activate(); return dict(ok=True, active=self.registry['active'])
        if path == 'v1/lora/deactivate':
            if self.fail.get('deactivate'): self.fail['deactivate'] -= 1; raise RuntimeError('connection dropped')
            self._deactivate()
            if self.fail.get('transient_running_after_deactivate'): self.health_running_polls += self.fail['transient_running_after_deactivate']
            return dict(ok=True, active=None)
        if path == 'v1/chat/completions': return self._chat(body, expected)
        raise AssertionError('unexpected path ' + path)


class NoNetwork:
    """Every fixture is in-memory: a real DNS/socket attempt fails the test immediately instead of hanging."""
    def setUp(self):
        for name in ('create_connection', 'getaddrinfo'):
            guard = mock.patch.object(socket, name, side_effect=AssertionError('test reached for the network via socket.' + name))
            guard.start(); self.addCleanup(guard.stop)
        super().setUp()


class DriverTests(NoNetwork, unittest.TestCase):
    def setUp(self):
        super().setUp()
        self.store = {v.MODE: None}
        self.store.pop(v.MODE)
        built = []
        def factory():
            ftp = FakeFTP(self.store, built); built.append(ftp); return ftp
        self.built = built
        self.pair = self._pair_dir()
        receipt = dict(binary_sha256=HBIN, manifest_sha256=HMAN)
        patch_ftp = mock.patch.object(v.ftplib, 'FTP', factory)
        with patch_ftp:
            self.client = ScriptedConsole(self.store, self.fail if hasattr(self, 'fail') else {})
            v.Console.__init__(self.client, 'http://fixture:8080', 'test-key-1', self.pair, receipt)
        self.out = self._work / 'report.json'

    def _pair_dir(self):
        self._work = Path(self.enterContext(self._tmp()))
        pair = self._work / 'pair'; pair.mkdir()
        (pair / (v.NAME + '.lora.bin')).write_bytes(BIN)
        (pair / (v.NAME + '.lora.json')).write_bytes(MAN)
        return pair

    def _tmp(self):
        import tempfile, shutil, contextlib
        return tempfile.TemporaryDirectory()

    def run_driver(self, fail=None, mode=None, extra=None, cycles=None):
        self.client.fail = fail or {}
        if mode: self.store[v.MODE] = MODE_CONTENTS[mode]
        if extra: extra(self.client, self.store)
        return v.run(self.client, v.PROMPTS, self.out, total_cycles=cycles)

    def remote_names(self):
        return sorted(self.store)

    def assert_restored(self, report, mode=None):
        self.assertEqual(report['restoration'], 'verified')
        self.assertEqual(report['cleanup_pending'], [])
        if not mode: self.assertNotIn(v.MODE, self.store)   # (absent original: the written mode file is removed again)
        else: self.assertEqual(self.store[v.MODE], MODE_CONTENTS[mode])   # (present original: restored to it)
        for path, _ in self.client.files: self.assertNotIn(path, self.store)
        self.assertFalse(any(v.TEMP_TAG in p for p in self.store))
        for path, _ in self.client.files: self.assertNotIn(path, self.store)
        self.assertFalse(any(v.TEMP_TAG in p for p in self.store))

    def test_full_success_two_prompts_six_natural_stops(self):
        report = self.run_driver()
        self.assertTrue(report['complete'])
        self.assertNotIn('error', report)
        self.assertTrue(report['generation_pass'])
        self.assertEqual(len(report['cycles']), 2)
        self.assertEqual(report['planned_cycles'], 2)      # (default: one cycle per original prompt)
        self.assertEqual(report['completed_cycles'], 2)
        phases = [p['phase'] for c in report['cycles'] for p in c['phases']]
        self.assertEqual(phases, ['base_before', 'adapter', 'base_after'] * 2)
        for cycle in report['cycles']:
            self.assertTrue(cycle['base_restored'])
            self.assertTrue(cycle['adapter_text_differs'])
            for p in cycle['phases']:
                self.assertEqual(p['response']['choices'][0]['finish_reason'], 'stop')
                self.assertEqual(p['counter_deltas'].get('spec_cycles', 0), 0)
        self.assertEqual(report['negative_speculative_request']['response']['error']['code'], 'lora_spec_unvalidated')
        self.assertEqual(report['negative_speculative_request']['counter_deltas'].get('api_prefill_attempts', 0), 0)
        self.assertEqual(report['negative_speculative_request']['counter_deltas'].get('bench_mode_fixed', 0), 0)
        self.assertEqual(report['preflight']['policy_budget'], 16 << 20)
        evidence = report['memory_evidence']
        self.assertEqual(evidence['scope'], 'LoRA adapter arena as reported by v1/lora; NOT the global process memory')
        self.assertEqual(evidence['baseline_arena_high_water'], v.PAIR_STAGED_BYTES)
        self.assertEqual(evidence['stable_arena_high_water'], v.PAIR_STAGED_BYTES)
        self.assertEqual(evidence['final_arena_high_water'], v.PAIR_STAGED_BYTES)
        self.assertEqual(evidence['final_used'], 0)
        self.assertIsNone(evidence['final_active'])
        self.assertEqual(evidence['checkpoints_verified'], 11)   # preflight + 5 (cycle 1 incl. the refused probe) + 4 + the final cleanup read
        self.assertEqual(evidence['state'], 'stable after first activation')
        self.assert_restored(report)
        self.assertEqual(self.client.registry['used'], 0)
        self.assertIsNone(self.client.registry['active'])

    def test_hundred_cycles_exact_300_phases_rotating_prompts(self):
        report = self.run_driver(cycles=100)
        self.assertTrue(report['complete'])
        self.assertNotIn('error', report)
        self.assertEqual(report['planned_cycles'], 100)
        self.assertEqual(report['completed_cycles'], 100)
        self.assertEqual(len(report['cycles']), 100)
        phases = [p['phase'] for c in report['cycles'] for p in c['phases']]
        self.assertEqual(phases, ['base_before', 'adapter', 'base_after'] * 100)
        self.assertEqual(sum(1 for c in report['cycles'] for p in c['phases']
                             if p['response']['choices'][0]['finish_reason'] == 'stop'), 300)
        self.assertEqual([c['prompt'] for c in report['cycles']],
                         [v.PROMPTS[i % len(v.PROMPTS)] for i in range(100)])
        for cycle in report['cycles']:
            self.assertTrue(cycle['base_restored'])
            self.assertTrue(cycle['adapter_text_differs'])
        # the speculative-conflict negative stays a first-cycle-only probe even across a long run
        self.assertEqual(report['negative_speculative_request']['response']['error']['code'], 'lora_spec_unvalidated')
        # fixture-instrumented count: exactly one activation and one deactivation per cycle
        self.assertEqual(self.client.activate_calls, 100)
        self.assertEqual(self.client.deactivate_calls, 100)
        evidence = report['memory_evidence']
        self.assertEqual(evidence['checkpoints_verified'], 403)   # preflight + 100*(activation + 3 phases) + the probe + the final cleanup read
        self.assertEqual(evidence['state'], 'stable after first activation')
        self.assert_restored(report)
        self.assertEqual(self.client.registry['used'], 0)
        self.assertIsNone(self.client.registry['active'])

    def test_invalid_total_cycles_refused_before_contact_or_persistence(self):
        touched = []
        class Guard:
            def __getattr__(self, name):
                touched.append(name); raise AssertionError('client touched: ' + name)
        out = self._work / 'report.json'
        for bad in (0, 101, -1, -100, 1 << 20, '5', 2.5, True):
            with self.assertRaisesRegex(RuntimeError, 'total_cycles must be an integer in 1..100'):
                v.run(Guard(), v.PROMPTS, out, total_cycles=bad)
        self.assertEqual(touched, [])            # not even reads: no client contact begins
        self.assertFalse(out.exists())           # and no report is started either
        self.assertEqual(list(self._work.glob('.s058-report-*')), [])

    def test_empty_prompts_refused_before_contact_or_persistence(self):
        touched = []
        class Guard:
            def __getattr__(self, name):
                touched.append(name); raise AssertionError('client touched: ' + name)
        out = self._work / 'report.json'
        for bad in ([], [''], [None], 'chart-qa-real', b'chart'):   # (a bare string/bytes is not a prompt list)
            with self.assertRaisesRegex(RuntimeError, 'prompts must be a non-empty list'):
                v.run(Guard(), bad, out)
        self.assertEqual(touched, [])
        self.assertFalse(out.exists())
        self.assertEqual(list(self._work.glob('.s058-report-*')), [])
        # the scripted server likewise sees zero requests when the real client object is handed over
        metrics = dict(self.client.metrics)
        with self.assertRaisesRegex(RuntimeError, 'prompts must be a non-empty list'):
            v.run(self.client, [], self.out)
        self.assertEqual(self.client.metrics, metrics)
        self.assertNotIn(v.MODE, self.store)

    def test_prompts_tuple_is_a_valid_contract_shape(self):
        self.client.fail = {}   # (direct v.run call: setUp leaves the TestCase.fail method until run_driver resets it)
        report = v.run(self.client, tuple(v.PROMPTS), self.out)
        self.assertTrue(report['complete'])
        self.assertEqual(report['completed_cycles'], 2)

    def test_budget_drift_on_second_activation_fails_the_run(self):
        report = self.run_driver(cycles=2, fail=dict(budget_drift_on_activation=2))
        self.assertFalse(report['complete'])
        self.assertIn('16 MiB arena not confirmed', report['error'])
        self.assertEqual(report['completed_cycles'], 1)   # (the drifted cycle started but never counted)
        self.assertEqual(len(report['cycles']), 2)
        # the drifted budget survives deactivation, so the final cleanup checkpoint refuses too: honest pending,
        # never claimed verified, and the evidence states the failure instead of stable
        self.assertTrue(any('final registry checkpoint' in p and '16 MiB arena not confirmed' in p
                            for p in report['cleanup_pending']))
        self.assertIn('pending:', report['restoration'])
        self.assertEqual(report['memory_evidence']['state'], 'not verified: validation or cleanup failed')

    def test_arena_high_water_growth_in_second_cycle_fails(self):
        report = self.run_driver(cycles=3, fail=dict(hw_growth_on_activation=2))
        self.assertFalse(report['complete'])
        self.assertIn('high water moved off its stable checkpoint value', report['error'])
        self.assertEqual(report['completed_cycles'], 1)
        # a high-water mark can only stay or grow: the grown value is history, left exactly as observed, so the
        # final cleanup checkpoint refuses it too (honest pending, never claimed verified or stable)
        self.assertEqual(self.client.registry['arena_high_water'], v.PAIR_STAGED_BYTES + 4096)
        self.assertTrue(any('final registry checkpoint' in p and 'stable checkpoint value' in p
                            for p in report['cleanup_pending']))
        self.assertIn('pending:', report['restoration'])
        self.assertEqual(report['memory_evidence']['state'], 'not verified: validation or cleanup failed')

    def test_first_activation_high_water_jump_is_refused_as_baseline_mismatch(self):
        # fix A-1: the baseline already folds in the preflight mark (max(preflight, staging)), so the first
        # activation must land exactly on it: a first-activation jump is refused with the expected-baseline
        # error, never absorbed as history
        report = self.run_driver(cycles=1, fail=dict(hw_growth_on_activation=1))
        self.assertFalse(report['complete'])
        self.assertIn('expected baseline', report['error'])
        evidence = report['memory_evidence']
        self.assertEqual(evidence['state'], 'not verified: validation or cleanup failed')
        self.assertIsNone(evidence['stable_arena_high_water'])   # (never pinned off-baseline)
        self.assert_restored(report)   # (the grown mark is history: cleanup itself verified, left as observed)

    def test_final_cleanup_get_budget_drift_blocks_completion_as_pending(self):
        # fix A-2: the final cleanup GET must pass checkpoint(end, False, 'final cleanup') before complete=true;
        # a drift visible only on that last read (one-cycle run: v1/lora read #8) rides as pending, not stable
        report = self.run_driver(cycles=1, fail=dict(drift_budget_on_lora_get=8))
        self.assertNotIn('error', report)   # (the run itself passed every in-loop checkpoint)
        self.assertFalse(report['complete'])
        self.assertTrue(any('final registry checkpoint' in p and '16 MiB arena not confirmed' in p
                            for p in report['cleanup_pending']))
        self.assertIn('pending:', report['restoration'])
        evidence = report['memory_evidence']
        self.assertEqual(evidence['state'], 'not verified: validation or cleanup failed')
        self.assertEqual(evidence['final_used'], 0)              # (final observations kept though the check failed)
        self.assertIsNone(evidence['final_active'])

    def test_final_cleanup_get_high_water_drift_blocks_completion_as_pending(self):
        report = self.run_driver(cycles=1, fail=dict(drift_hw_on_lora_get=8))
        self.assertNotIn('error', report)
        self.assertFalse(report['complete'])
        self.assertTrue(any('final registry checkpoint' in p and 'stable checkpoint value' in p
                            for p in report['cleanup_pending']))
        self.assertIn('pending:', report['restoration'])
        evidence = report['memory_evidence']
        self.assertEqual(evidence['state'], 'not verified: validation or cleanup failed')
        self.assertEqual(evidence['final_arena_high_water'], v.PAIR_STAGED_BYTES + 4096)   # (observed as found)

    def test_residual_entries_and_used_after_deactivate_fail(self):
        report = self.run_driver(cycles=2, fail=dict(residual_after_deactivate=2))
        self.assertFalse(report['complete'])
        self.assertIn('registry must be empty', report['error'])
        self.assertNotIn('generation_pass', report)
        self.assertEqual(report['completed_cycles'], 1)
        # honest cleanup: the residue is reported pending, never claimed restored
        self.assertTrue(any('staged factors' in p for p in report['cleanup_pending']))
        self.assertIn('pending:', report['restoration'])

    def test_refs_leak_after_deactivate_fails(self):
        report = self.run_driver(cycles=2, fail=dict(refs_leak_after_deactivate=2))
        self.assertFalse(report['complete'])
        self.assertIn('generation reference leaked', report['error'])
        self.assertEqual(report['completed_cycles'], 1)
        self.assertTrue(any('staged factors' in p for p in report['cleanup_pending']))

    # fix B: while the adapter is active the registry must hold exactly one well-formed active entry; every
    # malformed shape (injected only into v1/lora reads while active) refuses at the first checkpoint that
    # sees it ('after activation') and the run still cleans up honestly
    def _active_entry(self, **changes):
        entry = dict(name=v.NAME, state='active', refs=0, reserved=v.PAIR_STAGED_BYTES)
        entry.update(changes)
        return entry

    def assert_active_entry_refused(self, report, needle):
        self.assertFalse(report['complete'])
        self.assertIn('registry[after activation]', report['error'])
        self.assertIn(needle, report['error'])
        self.assertNotIn('generation_pass', report)
        self.assertEqual(report['completed_cycles'], 0)
        self.assertEqual(report['memory_evidence']['state'], 'not verified: validation or cleanup failed')
        self.assert_restored(report)
        self.assertEqual(self.client.registry['used'], 0)
        self.assertIsNone(self.client.registry['active'])
        self.assertEqual(self.client.registry['entries'], [])

    def test_active_empty_entries_list_refuses(self):
        report = self.run_driver(cycles=1, fail=dict(active_entries_override=[]))
        self.assert_active_entry_refused(report, 'exactly one staged entry')

    def test_active_two_entries_refuse(self):
        report = self.run_driver(cycles=1, fail=dict(active_entries_override=[self._active_entry(), self._active_entry()]))
        self.assert_active_entry_refused(report, 'exactly one staged entry')

    def test_active_entry_refs_bool_false_refuses(self):
        # (False == 0 in Python, so an isinstance-style check would accept it: the strict type refuses)
        report = self.run_driver(cycles=1, fail=dict(active_entries_override=[self._active_entry(refs=False)]))
        self.assert_active_entry_refused(report, 'generation reference leaked')

    def test_active_entry_reserved_bool_and_wrong_int_refuse(self):
        for override in (self._active_entry(reserved=True), self._active_entry(reserved=1024)):
            report = self.run_driver(cycles=1, fail=dict(active_entries_override=[override]))
            self.assert_active_entry_refused(report, 'staged entry reserved')

    def test_active_entry_foreign_name_refuses(self):
        report = self.run_driver(cycles=1, fail=dict(active_entries_override=[self._active_entry(name='other-adapter')]))
        self.assert_active_entry_refused(report, 'staged entry name must be chart-qa-real')

    def test_active_entry_wrong_state_refuses(self):
        report = self.run_driver(cycles=1, fail=dict(active_entries_override=[self._active_entry(state='ready')]))
        self.assert_active_entry_refused(report, 'staged entry state must be "active"')

    def test_mid_loop_failure_records_progress_and_cleans_up(self):
        report = self.run_driver(cycles=100, fail=dict(chat_500_at=150))
        self.assertFalse(report['complete'])
        self.assertNotIn('generation_pass', report)
        self.assertIn('mock GPU fault', report['error'])
        self.assertEqual(report['planned_cycles'], 100)
        self.assertEqual(report['completed_cycles'], 50)   # fifty cycles landed whole before the fault
        self.assertEqual(len(report['cycles']), 51)        # the failing cycle started but never completed
        self.assertEqual(len([p for c in report['cycles'] for p in c['phases']]), 150)
        saved = json.loads(self.out.read_text(encoding='utf-8'))   # (progress rides in the last atomic save)
        self.assertEqual(saved['completed_cycles'], 50)
        self.assertEqual(saved['planned_cycles'], 100)
        self.assertFalse(saved['complete'])
        self.assert_restored(report)

    def test_adapter_text_may_equal_base(self):
        report = self.run_driver(fail=dict(adapter_differs=False))
        self.assertTrue(report['complete'])
        self.assertFalse(report['cycles'][0]['adapter_text_differs'])

    def test_initial_persistence_failure_never_touches_client(self):
        touched = []
        class Guard:
            def __getattr__(self, name):
                touched.append(name); raise AssertionError('client touched: ' + name)
        out = self._work / 'missing-dir' / 'report.json'   # parent absent: the first save cannot land
        report = v.run(Guard(), v.PROMPTS, out)
        self.assertFalse(report['complete'])
        self.assertIn('persistence', report['error'])
        self.assertEqual(touched, [])                      # not even reads: no remote contact begins
        self.assertFalse(out.exists())
        self.assertEqual(list(self._work.glob('.s058-report-*')), [])

    def test_final_save_failure_returns_false_and_keeps_last_valid_report(self):
        real, calls = v.os.replace, []
        def flaky(src, dst):
            calls.append(dst)
            if len(calls) >= 3: raise OSError('final replace refused')   # initial + mode-write saves land; the rest fail
            return real(src, dst)
        with mock.patch.object(v.os, 'replace', flaky):
            report = v.run(self.client, [v.PROMPTS[0]], self.out)   # one cycle: would be complete=True if the save had landed
        self.assertFalse(report['complete'])
        self.assertIn('persistence', report.get('error', ''))
        self.assertEqual(report['restoration'], 'verified')   # cleanup finished; only persistence failed
        saved = json.loads(self.out.read_text(encoding='utf-8'))
        self.assertFalse(saved['complete'])                   # last valid JSON on disk never claims success
        self.assertNotIn('error', saved)
        self.assertEqual(list(self._work.glob('.s058-report-*')), [])

    def test_metadata_rides_along_but_control_fields_stay_with_run(self):
        metadata = dict(complete=True, cycles='spoofed', route='spoofed', restoration='spoofed',
                        cleanup_pending='spoofed', planned_cycles='spoofed', completed_cycles='spoofed',
                        installed_package_sha256='a' * 64, version='1.49')
        self.client.fail = dict(chat_500_at=0)   # (the run must fail on its own terms, not the metadata's)
        report = v.run(self.client, [v.PROMPTS[0]], self.out, metadata=metadata)
        self.assertFalse(report['complete'])                # (run alone decides complete)
        self.assertIn('mock GPU fault', report['error'])
        self.assertEqual(len(report['cycles']), 1)
        self.assertEqual(report['route'], 'API only; NORMAL K0 (LoRA forces NORMAL, speculation stays off)')
        self.assertEqual(report['restoration'], 'verified')
        self.assertEqual(report['cleanup_pending'], [])
        self.assertEqual(report['installed_package_sha256'], 'a' * 64)   # (provenance is carried verbatim)
        self.assertEqual(report['version'], '1.49')
        self.assertEqual(report['planned_cycles'], 1)     # (progress control fields also stay with run)
        self.assertEqual(report['completed_cycles'], 0)   # (the fault hit the first phase of the only cycle)

    def test_atomic_replace_preserves_hardlinked_input(self):
        precious = self._work / 'precious.json'
        precious.write_text('ORIGINAL-INPUT', encoding='utf-8')
        out = self._work / 'report.json'
        os.link(precious, out)   # same inode: an in-place write would corrupt the input through the link
        v.write_json_atomic(out, dict(complete=True))
        self.assertEqual(precious.read_text(encoding='utf-8'), 'ORIGINAL-INPUT')
        self.assertEqual(json.loads(out.read_text(encoding='utf-8')), dict(complete=True))

    def test_failed_replace_leaves_no_own_temporary(self):
        out = self._work / 'report.json'
        with mock.patch.object(v.os, 'replace', side_effect=OSError('replace refused')):
            with self.assertRaises(OSError):
                v.write_json_atomic(out, dict(complete=False))
        self.assertFalse(out.exists())
        self.assertEqual(list(self._work.glob('.s058-report-*')), [])

    def test_temporary_name_collision_never_removes_foreign_file(self):
        foreign = self._work / '.s058-report-collision.tmp'
        foreign.write_text('FOREIGN-KEEP', encoding='utf-8')
        out = self._work / 'report.json'
        with mock.patch.object(v.uuid, 'uuid4', return_value=mock.Mock(hex='collision')):
            with self.assertRaises(FileExistsError):   # O_EXCL open refuses: the name is already taken
                v.write_json_atomic(out, dict(complete=False))
        self.assertEqual(foreign.read_text(encoding='utf-8'), 'FOREIGN-KEEP')   # unowned file left intact
        self.assertFalse(out.exists())                                          # destination untouched

    def test_restore_mode_present_and_absent(self):
        report = self.run_driver(mode='fixed')
        self.assertTrue(report['complete'])
        self.assertEqual(report['original_mode_hex'], MODE_CONTENTS['fixed'].hex())
        self.assert_restored(report, mode='fixed')
        self.store.pop(v.MODE)   # (second run finds no mode file: the written one is removed again)
        report = self.run_driver()
        self.assertTrue(report['complete'])
        self.assert_restored(report)

    def test_base_final_must_match_base_before(self):
        report = self.run_driver(fail=dict(base_changes=True))
        self.assertFalse(report['complete'])
        self.assertIn('base response/tokens changed', report['error'])
        self.assertNotIn('generation_pass', report)   # (the pass gate is recorded only after every cycle's comparison)
        self.assert_restored(report)                 # (the failed comparison still cleans up)

    def test_finish_length_fails_the_gate(self):
        report = self.run_driver(fail=dict(finish_length_at=1))
        self.assertFalse(report['complete'])
        self.assertIn('natural stop', report['error'])
        self.assert_restored(report)

    def test_missing_adapter_dispatches_fail(self):
        report = self.run_driver(fail=dict(lora_dispatch=(0, 7)))
        self.assertFalse(report['complete'])
        self.assertIn('dispatch evidence disagrees', report['error'])
        self.assert_restored(report)

    def test_dispatches_in_base_phases_fail(self):
        report = self.run_driver(fail=dict(base_dispatch=(2, 1)))
        self.assertFalse(report['complete'])
        self.assertIn('dispatch evidence disagrees', report['error'])
        self.assert_restored(report)

    def test_request_failure_still_cleans_up(self):
        report = self.run_driver(fail=dict(chat_500_at=0))
        self.assertFalse(report['complete'])
        self.assertIn('mock GPU fault', report['error'])
        self.assertNotIn('generation_pass', report)
        self.assert_restored(report)

    def test_activation_refused(self):
        report = self.run_driver(fail=dict(activate='refuse'))
        self.assertFalse(report['complete'])
        self.assertIn('HTTP 409', report['error'])
        self.assertIn('"refused"', report['error'])
        self.assert_restored(report)

    def test_activation_refused_after_staging_reports_pending_factors(self):
        report = self.run_driver(fail=dict(activate='refuse_after_stage'))
        self.assertFalse(report['complete'])
        self.assertIn('HTTP 409', report['error'])
        self.assertIn('the staged .bin disagrees', report['error'])
        self.assertNotIn(v.MODE, self.store)                 # (the files are ours: removed even so)
        for path, _ in self.client.files: self.assertNotIn(path, self.store)
        self.assertTrue(any('staged factors' in p for p in report['cleanup_pending']))

    def test_ambiguous_activation_reply_is_recovered(self):
        report = self.run_driver(fail=dict(activate='transport_after_accept'))
        self.assertFalse(report['complete'])
        self.assertIn('connection dropped', report['error'])
        self.assert_restored(report)   # (the finally saw the accepted activation and retired it)
        self.assertEqual(self.client.registry['used'], 0)

    def test_deactivation_transport_failure_is_retried_in_cleanup(self):
        report = self.run_driver(fail=dict(deactivate=1))
        self.assertFalse(report['complete'])
        self.assertIn('connection dropped', report['error'])
        self.assert_restored(report)

    def test_busy_console_defers_all_cleanup(self):
        # a job that is still running when a base request fails: cleanup defers and preserves everything this run wrote
        # (busy_on_500, not busy_after: wait_until_idle now re-checks health right after each successful chat)
        with mock.patch.object(v, 'IDLE_WAIT_SECONDS', 0.01), mock.patch.object(v, 'IDLE_POLL_SECONDS', 0.001):
            report = self.run_driver(fail=dict(busy_on_500=True, chat_500_at=2))
        self.assertFalse(report['complete'])
        self.assertNotIn('generation_pass', report)
        self.assertIn('mock GPU fault', report['error'])
        self.assertIn('cleanup deferred', report['restoration'])
        self.assertEqual(self.store[v.MODE], MODE_CONTENTS['normal'])   # (left exactly as the run wrote it)
        for path, _ in self.client.files: self.assertIn(path, self.store)

    def test_transient_running_after_chat_and_deactivate_waits_for_idle(self):
        # 1.49 fsync/api_done can lag an HTTP-200: each chat/deactivate answers 'running' twice before health says idle
        with mock.patch.object(v, 'IDLE_POLL_SECONDS', 0.001):
            report = self.run_driver(fail=dict(transient_running_after_chat=2, transient_running_after_deactivate=2), cycles=1)
        self.assertTrue(report['complete'])
        self.assertEqual(report['completed_cycles'], 1)
        self.assertGreater(report['idle_wait_polls'], 0)
        self.assert_restored(report)
        self.assertNotIn('503', str(report.get('error', '')))   # (the only 503 is the scripted speculative refusal)

    def test_persistent_running_after_chat_exceeds_idle_wait(self):
        # a job stuck 'generating' after a 200 is an honest failure: bounded wait, real error, deferred cleanup
        with mock.patch.object(v, 'IDLE_WAIT_SECONDS', 0.01), mock.patch.object(v, 'IDLE_POLL_SECONDS', 0.001):
            report = self.run_driver(fail=dict(busy_after=0))
        self.assertFalse(report['complete'])
        self.assertIn('model busy', report['error'])
        self.assertIn('cleanup deferred', report['restoration'])

    def test_cleanup_recovers_after_transient_running_polls(self):
        # a 500 leaves the job draining for 2 polls: cleanup's precheck waits them out and still fully restores
        with mock.patch.object(v, 'IDLE_POLL_SECONDS', 0.001):
            report = self.run_driver(fail=dict(chat_500_at=0, transient_running_on_500=2))
        self.assertFalse(report['complete'])
        self.assert_restored(report)
        self.assertGreaterEqual(report['idle_wait_polls'], 2)

    def test_mode_changed_by_another_writer_is_left_alone(self):
        # mutate during the adapter generation: the failing base_after request follows with no driver mode write in between
        def tamper(client, store):
            client.on_chat = lambda index: store.__setitem__(v.MODE, b'adaptive\n') if index == 1 else None
        report = self.run_driver(fail=dict(chat_500_at=2), extra=tamper)
        self.assertFalse(report['complete'])
        self.assertEqual(self.store[v.MODE], b'adaptive\n')
        self.assertTrue(any('mode file was changed' in p for p in report['cleanup_pending']))

    def test_failed_write_leaves_a_tracked_temporary_that_cleanup_removes(self):
        def break_rename(client, store):
            client.ftp.fail_rename = 1
        report = self.run_driver(mode=None, extra=break_rename)
        self.assertFalse(report['complete'])
        self.assertIn('450 temporary failure', report['error'])
        self.assert_restored(report)   # (the nonce temporary was tracked and proven ours before removal)

    def test_rename_reply_lost_still_restores_mode(self):
        # the rename lands but its reply is lost: write() raises with the new value already in place
        def lose_reply(client, store):
            client.ftp.lose_rename_reply = 1
        report = self.run_driver(mode=None, extra=lose_reply)
        self.assertFalse(report['complete'])
        self.assertIn('rename reply lost', report['error'])
        self.assertNotIn('generation_pass', report)
        self.assert_restored(report)                       # (absent original: the landed write is removed again)
        report = self.run_driver(mode='fixed', extra=lose_reply)
        self.assertFalse(report['complete'])
        self.assertIn('rename reply lost', report['error'])
        self.assert_restored(report, mode='fixed')         # (present original: restored to it)

    def test_destination_readback_failure_still_restores_mode(self):
        # the rename lands but the destination readback right after it fails once: write() raises with the value in place
        def fail_readback(client, store):
            client.ftp.fail_retr_after_rename = 1
        report = self.run_driver(mode=None, extra=fail_readback)
        self.assertFalse(report['complete'])
        self.assertIn('550 Requested action not taken', report['error'])
        self.assert_restored(report)                       # (absent original: the landed write is removed again)
        report = self.run_driver(mode='fixed', extra=fail_readback)
        self.assertFalse(report['complete'])
        self.assertIn('550 Requested action not taken', report['error'])
        self.assert_restored(report, mode='fixed')         # (present original: restored to it)

    def test_failed_mode_restoration_still_sweeps_its_own_temporary(self):
        # the restoration itself stages a fresh temporary via write(); if its rename fails after the STOR, the
        # temporary sweep that runs after the restoration attempt still proves and removes it, with the failure
        # reported honestly (pending, not restored) and the mode file left exactly as the run last wrote it.
        def arm_last_chat(client, store):
            client.on_chat = lambda index: setattr(client.ftp, 'fail_rename', 1) if index == 5 else None
        report = self.run_driver(mode='fixed', extra=arm_last_chat)
        self.assertEqual(len([p for c in report['cycles'] for p in c['phases']]), 6)   # the flow itself ran fully
        self.assertFalse(report['complete'])
        self.assertIn('mode restoration deferred', report['restoration'])
        self.assertIn('450 temporary failure', report['restoration'])
        self.assertEqual(self.store[v.MODE], MODE_CONTENTS['normal'])   # (failed rename left the run's normal write)
        self.assertFalse(any(v.TEMP_TAG in p for p in self.store))      # (the restoration's own temporary was swept)


class OutPathGuardTests(NoNetwork, unittest.TestCase):
    """main() must refuse a --out that resolves onto any input (the key, the receipt, either pair file or the
    script itself) before any mkdir, key read, or FTP contact; a distinct out path passes the guard."""
    def setUp(self):
        super().setUp()
        self.work = Path(self.enterContext(self._tmp()))
        self.pair = self.work / 'pair'; self.pair.mkdir()
        self.bin_path = self.pair / (v.NAME + '.lora.bin'); self.bin_path.write_bytes(BIN)
        self.man_path = self.pair / (v.NAME + '.lora.json'); self.man_path.write_bytes(MAN)
        self.key_path = self.work / 'api.key'; self.key_path.write_text('test-key-1\n', encoding='utf-8')
        self.receipt_path = self.work / 'receipt.json'
        self.receipt_path.write_text(json.dumps(dict(binary_sha256=HBIN, manifest_sha256=HMAN)), encoding='utf-8')
        self.script_path = self.work / 'validator-stand-in.py'; self.script_path.write_bytes(b'# stand-in for __file__\n')
        self.store = {'/user/app/PSAI00001/app.pkg': PKG}
        self.ftps = []
        def factory():
            ftp = FakeFTP(self.store, []); self.ftps.append(ftp); return ftp
        self.factory = factory

    def _tmp(self):
        import tempfile
        return tempfile.TemporaryDirectory()

    def snapshot(self):
        state = {}
        for p in sorted(self.work.rglob('*')):
            state[p.relative_to(self.work).as_posix() + ('/' if p.is_dir() else '')] = p.read_bytes() if p.is_file() else None
        return state

    def run_main(self, out, live=False):
        argv = ['validate_lora_generation.py', '--base-url', 'http://fixture:8080',
                '--key-file', str(self.key_path), '--pair-dir', str(self.pair),
                '--input-receipt', str(self.receipt_path),
                '--package-sha256', hashlib.sha256(PKG).hexdigest(), '--out', str(out)]
        def forbidden_console(*a, **k): raise SystemExit('Console was constructed during a collision run')
        def forbidden_ftp(*a, **k): raise SystemExit('FTP was contacted during a collision run')
        patches = [mock.patch.object(sys, 'argv', argv), mock.patch.object(v, '__file__', str(self.script_path))]
        if live:
            real_console = v.Console
            store = self.store
            class MainConsole(ScriptedConsole):
                def __init__(self, url, key, pair, receipt):
                    ScriptedConsole.__init__(self, store)
                    real_console.__init__(self, url, key, pair, receipt)
            patches += [mock.patch.object(v, 'Console', MainConsole), mock.patch.object(v.ftplib, 'FTP', self.factory)]
        else:
            patches += [mock.patch.object(v, 'Console', forbidden_console), mock.patch.object(v.ftplib, 'FTP', forbidden_ftp)]
        for patch in patches: patch.start(); self.addCleanup(patch.stop)
        import contextlib
        with contextlib.redirect_stdout(io.StringIO()) as captured:
            return v.main(), captured.getvalue()

    def assert_refused(self, out, label):
        before = self.snapshot()
        code, printed = self.run_main(Path(out))
        self.assertEqual(code, 2)
        payload = json.loads(printed.strip())
        self.assertFalse(payload['complete'])
        self.assertIn('collision', payload['error']); self.assertIn(label, payload['error'])
        self.assertNotIn('test-key-1', printed)                       # (no key material or path is ever echoed)
        self.assertEqual(self.snapshot(), before)                     # (byte-identical inputs, nothing created)
        self.assertEqual(self.ftps, [])                               # (no FTP object was ever built)

    def test_out_equal_to_key_file(self):
        self.assert_refused(self.key_path, '--key-file')

    def test_out_equal_to_input_receipt(self):
        self.assert_refused(self.receipt_path, '--input-receipt')

    def test_out_equal_to_pair_bin(self):
        self.assert_refused(self.bin_path, '--pair-dir/' + v.NAME + '.lora.bin')

    def test_out_equal_to_pair_manifest(self):
        self.assert_refused(self.man_path, '--pair-dir/' + v.NAME + '.lora.json')

    def test_out_dotdot_alias_of_pair_bin(self):
        self.assert_refused(self.pair / '..' / 'pair' / (v.NAME + '.lora.bin'), '--pair-dir/' + v.NAME + '.lora.bin')

    def test_out_equal_to_the_validator_script(self):
        self.assert_refused(self.script_path, 'the validator script')

    @unittest.skipUnless(os.name == 'nt', 'only Windows misroutes a case-alias onto the same file')
    def test_out_case_alias_of_key_file(self):
        self.assert_refused(self.work / 'API.KEY', '--key-file')

    def test_distinct_out_path_passes_and_completes_in_memory(self):
        before = self.snapshot()
        code, printed = self.run_main(self.work / 'reports' / 'report.json', live=True)
        self.assertEqual(code, 0)
        self.assertEqual(json.loads(printed.strip())['complete'], True)
        report = json.loads((self.work / 'reports' / 'report.json').read_text(encoding='utf-8'))
        self.assertTrue(report['complete']); self.assertEqual(report['restoration'], 'verified')
        self.assertEqual(sorted(self.store), ['/user/app/PSAI00001/app.pkg'])   # (remote pair fully cleaned up)
        self.assertEqual([ftp.closed for ftp in self.ftps], [True])
        after = self.snapshot()
        for name in ('reports/', 'reports/report.json'): del after[name]
        self.assertEqual(after, before)   # (every input stayed byte-identical; only the report landed)


class MainProvenanceTests(NoNetwork, unittest.TestCase):
    """main()'s provenance contract: the report path is validated with a complete=false write before any client
    is built, run() carries the provenance metadata in every one of its saves, main never writes again after
    run() delivers, and an uppercase package sha256 is accepted once normalized to lowercase. main()'s preflight
    version gate lives here too: the held 1.48 is refused explicitly, before any mutation or FTP mode write, and
    the exact-version rejection of anything but 1.49 stays."""
    def setUp(self):
        super().setUp()
        self.work = Path(self.enterContext(self._tmp()))
        self.pair = self.work / 'pair'; self.pair.mkdir()
        (self.pair / (v.NAME + '.lora.bin')).write_bytes(BIN)
        (self.pair / (v.NAME + '.lora.json')).write_bytes(MAN)
        self.key_path = self.work / 'api.key'; self.key_path.write_text('test-key-1\n', encoding='utf-8')
        self.receipt_path = self.work / 'receipt.json'
        self.receipt_path.write_text(json.dumps(dict(binary_sha256=HBIN, manifest_sha256=HMAN)), encoding='utf-8')
        self.script_path = self.work / 'validator-stand-in.py'; self.script_path.write_bytes(b'# stand-in for __file__\n')
        self.script_sha = hashlib.sha256(b'# stand-in for __file__\n').hexdigest()
        self.receipt_sha = hashlib.sha256(self.receipt_path.read_bytes()).hexdigest()
        self.store = {'/user/app/PSAI00001/app.pkg': PKG}
        self.ftps = []
        def factory():
            ftp = FakeFTP(self.store, []); self.ftps.append(ftp); return ftp
        self.factory = factory

    def _tmp(self):
        import tempfile
        return tempfile.TemporaryDirectory()

    def run_main(self, out, pkg_sha=None, console=None, ftp=None, openapi=None, cycles=None, key_path=None):
        """Runs main() with the scripted fixtures; console/ftp override the live fixtures (a callable stub makes
        any construction fail loudly), openapi sets the version the scripted console reports, cycles adds the
        --cycles argument verbatim, and key_path replaces the key file location."""
        argv = ['validate_lora_generation.py', '--base-url', 'http://fixture:8080',
                '--key-file', str(self.key_path if key_path is None else key_path), '--pair-dir', str(self.pair),
                '--input-receipt', str(self.receipt_path),
                '--package-sha256', pkg_sha if pkg_sha is not None else hashlib.sha256(PKG).hexdigest(),
                '--out', str(out)]
        if cycles is not None: argv += ['--cycles', cycles]
        real_console = v.Console
        store = self.store
        class MainConsole(ScriptedConsole):
            def __init__(self, url, key, pair, receipt):
                ScriptedConsole.__init__(self, store, dict(openapi_version=openapi) if openapi else {})
                real_console.__init__(self, url, key, pair, receipt)
        patches = [mock.patch.object(sys, 'argv', argv), mock.patch.object(v, '__file__', str(self.script_path)),
                   mock.patch.object(v, 'Console', console if console is not None else MainConsole),
                   mock.patch.object(v.ftplib, 'FTP', ftp if ftp is not None else self.factory)]
        for patch in patches: patch.start(); self.addCleanup(patch.stop)
        import contextlib
        with contextlib.redirect_stdout(io.StringIO()) as captured:
            return v.main(), captured.getvalue()

    def test_success_carries_all_provenance_in_every_snapshot(self):
        out = self.work / 'reports' / 'report.json'
        payloads = []
        real_write = v.write_json_atomic
        def recording_write(path, payload):
            payloads.append(json.loads(json.dumps(payload))); real_write(path, payload)
        with mock.patch.object(v, 'write_json_atomic', recording_write):
            code, printed = self.run_main(out)
        self.assertEqual(code, 0)
        provenance = dict(installed_package_sha256=hashlib.sha256(PKG).hexdigest(), version='1.49',
                          validation_script_sha256=self.script_sha, input_receipt_sha256=self.receipt_sha,
                          binary_sha256=HBIN, manifest_sha256=HMAN)
        self.assertEqual(payloads[0].get('complete'), False)   # (main's pre-client validation write)
        self.assertNotIn('installed_package_sha256', payloads[0])
        for payload in payloads[1:]:                            # (every run save, complete or not, has it all)
            for key, expected in provenance.items():
                self.assertEqual(payload.get(key), expected)
        self.assertTrue(any(payload['complete'] for payload in payloads))
        for payload in payloads:                                # (no complete=true snapshot lacks provenance)
            if payload['complete']:
                for key, expected in provenance.items(): self.assertEqual(payload[key], expected)
        saved = json.loads(out.read_text(encoding='utf-8'))
        self.assertTrue(saved['complete'])
        self.assertEqual(saved['planned_cycles'], 2)      # (default: one cycle per original prompt)
        self.assertEqual(saved['completed_cycles'], 2)
        for key, expected in provenance.items(): self.assertEqual(saved[key], expected)

    def test_main_rejects_invalid_cycles_before_key_read_or_ftp(self):
        def forbidden_console(*a, **k): raise SystemExit('Console was constructed during an invalid --cycles run')
        def forbidden_ftp(*a, **k): raise SystemExit('FTP was contacted during an invalid --cycles run')
        out = self.work / 'reports' / 'report.json'
        # the 5000-digit runs must be refused without any int conversion (int() itself would raise a
        # ValueError past the platform digit limit): the refusal stays JSON, before key read or FTP
        for bad in ('0', '101', '-3', 'abc', '2.5', '1e2', '', '9' * 10, '9' * 5000, '1' * 5000):
            code, printed = self.run_main(out, cycles=bad, console=forbidden_console, ftp=forbidden_ftp)
            self.assertEqual(code, 2)
            payload = json.loads(printed.strip())
            self.assertFalse(payload['complete'])
            self.assertIn('--cycles', payload['error'])
            self.assertFalse(out.exists())               # (refused before even the placeholder report write)
            self.assertNotIn('test-key-1', printed)
        # the refusal also precedes the key read: with the key file absent, the same JSON refusal lands
        code, printed = self.run_main(out, cycles='101', console=forbidden_console, ftp=forbidden_ftp,
                                      key_path=self.work / 'absent.key')
        self.assertEqual(code, 2)
        self.assertIn('--cycles', json.loads(printed.strip())['error'])
        self.assertEqual(sorted(self.store), ['/user/app/PSAI00001/app.pkg'])   # (nothing staged, no FTP contact)
        self.assertEqual(self.ftps, [])

    def test_main_cycles_three_runs_nine_phases_and_reports_progress(self):
        out = self.work / 'reports' / 'report.json'
        code, printed = self.run_main(out, cycles='3')
        self.assertEqual(code, 0)
        payload = json.loads(printed.strip())
        self.assertTrue(payload['complete'])
        self.assertEqual(payload['planned_cycles'], 3)
        self.assertEqual(payload['completed_cycles'], 3)
        self.assertEqual(payload['cycles'], 3)
        saved = json.loads(out.read_text(encoding='utf-8'))
        self.assertEqual(saved['planned_cycles'], 3)
        self.assertEqual(saved['completed_cycles'], 3)
        self.assertEqual([p['phase'] for c in saved['cycles'] for p in c['phases']],
                         ['base_before', 'adapter', 'base_after'] * 3)
        self.assertEqual(saved['restoration'], 'verified')
        self.assertEqual(sorted(self.store), ['/user/app/PSAI00001/app.pkg'])   # (remote pair fully cleaned up)

    def test_failed_initial_write_never_builds_console_or_ftp(self):
        out = self.work / 'reports' / 'report.json'
        def forbidden_console(*a, **k): raise AssertionError('Console was built after the initial write failed')
        def forbidden_ftp(*a, **k): raise AssertionError('FTP was built after the initial write failed')
        with mock.patch.object(v, 'write_json_atomic', side_effect=OSError('disk refused')):
            code, printed = self.run_main(out, console=forbidden_console, ftp=forbidden_ftp)
        self.assertEqual(code, 2)
        payload = json.loads(printed.strip())
        self.assertFalse(payload['complete'])
        self.assertIn('persistence', payload['error'])
        self.assertFalse(out.exists())                          # (nothing landed: no client is ever built)
        self.assertEqual(list(out.parent.glob('.s058-report-*')), [])
        self.assertEqual(self.ftps, [])

    def test_main_never_writes_after_run_delivers(self):
        out = self.work / 'reports' / 'report.json'
        events = []
        real_write, real_run = v.write_json_atomic, v.run
        def recording_write(path, payload):
            events.append('write complete=%s' % payload.get('complete')); real_write(path, payload)
        def spying_run(*args, **kwargs):
            report = real_run(*args, **kwargs); events.append('run delivered'); return report
        with mock.patch.object(v, 'write_json_atomic', recording_write), \
             mock.patch.object(v, 'run', spying_run):
            code, printed = self.run_main(out)
        self.assertEqual(code, 0)
        self.assertEqual(events[0], 'write complete=False')     # (main's own validation write comes first)
        self.assertEqual(events.count('run delivered'), 1)
        self.assertEqual(events[-1], 'run delivered')           # (nothing follows run's delivery)
        self.assertTrue(events[-2].startswith('write complete=True'))   # (run's final save was the last write)

    def test_uppercase_package_sha256_is_accepted_normalized(self):
        out = self.work / 'reports' / 'report.json'
        code, printed = self.run_main(out, pkg_sha=hashlib.sha256(PKG).hexdigest().upper())
        self.assertEqual(code, 0)
        self.assertEqual(json.loads(printed.strip())['complete'], True)
        saved = json.loads(out.read_text(encoding='utf-8'))
        self.assertTrue(saved['complete'])
        self.assertEqual(saved['installed_package_sha256'], hashlib.sha256(PKG).hexdigest())   # lowercase
        self.assertEqual(saved['version'], '1.49')
        self.assertEqual(saved['validation_script_sha256'], self.script_sha)
        self.assertEqual(saved['input_receipt_sha256'], self.receipt_sha)

    def test_reported_148_is_refused_before_any_mutation_or_mode_write(self):
        # the held 1.48 gets its own explicit refusal, and it fires before run() could install the pair,
        # write the mode file, or stage anything through FTP (run() starting at all fails the test)
        out = self.work / 'reports' / 'report.json'
        def forbidden_run(*args, **kwargs): raise AssertionError('run() began after the 1.48 refusal')
        with mock.patch.object(v, 'run', forbidden_run):
            code, printed = self.run_main(out, openapi='1.48')
        self.assertEqual(code, 2)
        payload = json.loads(printed.strip())
        self.assertFalse(payload['complete'])
        self.assertIn('refusing held 1.48', payload['error'])
        self.assertIn('exactly 1.49', payload['error'])
        self.assertEqual(sorted(self.store), ['/user/app/PSAI00001/app.pkg'])   # no pair, no mode file, nothing staged
        self.assertFalse(any(v.TEMP_TAG in p for p in self.store))              # and no FTP temporary either

    def test_exact_version_rejection_stays_for_anything_but_149(self):
        out = self.work / 'reports' / 'report.json'
        def forbidden_run(*args, **kwargs): raise AssertionError('run() began after a version refusal')
        for reported in ('1.47', '1.50', '1.9'):
            with mock.patch.object(v, 'run', forbidden_run):
                code, printed = self.run_main(out, openapi=reported)
            self.assertEqual(code, 2)
            payload = json.loads(printed.strip())
            self.assertFalse(payload['complete'])
            self.assertIn('requires manually opened 1.49', payload['error'])
            self.assertEqual(sorted(self.store), ['/user/app/PSAI00001/app.pkg'])


class ConsoleUnitTests(NoNetwork, unittest.TestCase):
    def setUp(self):
        super().setUp()
        self.store = {}
        self.log = []
        def factory(): return FakeFTP(self.store, self.log)
        self.factory = factory
        self.work = Path(self.enterContext(self._tmp()))
        self.pair = self.work / 'pair'; self.pair.mkdir()
        (self.pair / (v.NAME + '.lora.bin')).write_bytes(BIN)
        (self.pair / (v.NAME + '.lora.json')).write_bytes(MAN)
        self.receipt = dict(binary_sha256=HBIN, manifest_sha256=HMAN)

    def _tmp(self):
        import tempfile, contextlib
        return tempfile.TemporaryDirectory()

    def make(self, url='http://fixture:8080', key='test-key-1', receipt=None, pair=None):
        with mock.patch.object(v.ftplib, 'FTP', self.factory):
            return v.Console(url, key, pair or self.pair, receipt or self.receipt)

    def test_local_inputs_are_validated_before_any_ftp_contact(self):
        bad = self.work / 'bad'; bad.mkdir()
        (bad / (v.NAME + '.lora.bin')).write_bytes(b'corrupted')
        with self.assertRaisesRegex(RuntimeError, 'local pair changed'):
            self.make(pair=bad)
        self.assertEqual(self.log, [])   # (no FTP connection was even attempted)

    def test_url_validation(self):
        for url in ('https://fixture:8080', 'http://user:pw@fixture:8080', 'http://fixture:8080/x',
                    'http://fixture:8080/?a=b', 'http://fixture:8080/#f'):
            with self.assertRaisesRegex(RuntimeError, 'invalid API base URL'):
                self.make(url=url)
            self.assertEqual(self.log, [])

    def test_receipt_shapes(self):
        flat = v.pair_hashes(self.receipt)
        self.assertEqual(flat, dict(binary_sha256=HBIN, manifest_sha256=HMAN))
        s057 = dict(prepared_1_47=dict(items=[
            dict(path='/data/pkg/Garlic-1.47.pkg', sha256='0' * 64),
            dict(path='/data/' + v.NAME + '.lora.bin', sha256=HBIN),
            dict(path='/data/' + v.NAME + '.lora.json', sha256=HMAN)]))
        self.assertEqual(v.pair_hashes(s057), flat)
        with self.assertRaisesRegex(RuntimeError, 'receipt has neither'):
            v.pair_hashes(dict())

    def test_key_rules(self):
        self.assertEqual(v.load_key(' a-b_C.9 \n'), 'a-b_C.9')
        for bad in ('', 'x' * 249, 'héllo', 'with space', 'tab\tinside'):
            with self.assertRaisesRegex(RuntimeError, 'invalid API key'): v.load_key(bad)

    def test_fetch_write_and_absence_semantics(self):
        client = self.make()
        self.assertIsNone(client.fetch('/data/absent.txt'))
        client.write('/data/one.txt', b'1')
        self.assertEqual(client.fetch('/data/one.txt'), b'1')
        self.assertEqual([p for p in self.store if v.TEMP_TAG in p], [])   # (renamed: no temporary remains)
        self.store['/data/one.txt'] = b'x'
        client.ftp.fail_retr_550 = '/data/one.txt'
        with self.assertRaises(ftplib.error_perm):
            client.fetch('/data/one.txt')   # (550 with the name in the listing is not an absence)
        with self.assertRaises(ftplib.error_temp):
            client.ftp.fail_rename = 1; client.write('/data/two.txt', b'2')
        temp_path = client.temps[-1][0]   # (the tracked temporary carries the run's UUID suffix)
        self.assertTrue(temp_path.startswith('/data/two.txt' + v.TEMP_TAG))
        self.assertIn(temp_path, self.store)   # (the tracked temporary is still there)
        client.cleanup_temps()
        self.assertNotIn(temp_path, self.store)

    def test_temporary_that_changed_is_reported_not_removed(self):
        client = self.make()
        client.temps.append(('/data/x' + v.TEMP_TAG + 'abc', b'ours'))
        self.store['/data/x' + v.TEMP_TAG + 'abc'] = b'someone else wrote here'
        with self.assertRaisesRegex(RuntimeError, 'cannot prove ownership'):
            client.cleanup_temps()
        self.assertIn('/data/x' + v.TEMP_TAG + 'abc', self.store)
        self.store['/data/x' + v.TEMP_TAG + 'abc'] = b'ours'
        client.cleanup_temps()
        self.assertNotIn('/data/x' + v.TEMP_TAG + 'abc', self.store)

    def test_pair_ownership(self):
        client = self.make()
        client.install_pair()
        self.assertEqual(sorted(p for p in self.store if p.startswith('/data/')),
                         sorted(p for p, _ in client.files))
        client.install_pair()   # (idempotent while present and identical)
        client.cleanup_pair()
        for path, _ in client.files: self.assertNotIn(path, self.store)
        # a pre-existing identical pair is never registered as ours, so cleanup never removes it
        client.install_pair()
        owned = [p for p, _ in client.owned]
        self.store.update(client.owned)
        client.owned = []
        client.install_pair()
        self.assertEqual([p for p, _ in client.owned], [])
        client.cleanup_pair()
        for path in owned: self.assertEqual(self.store[path], dict(client.files)[path])   # (still present and identical)
        # a pair that changed after our write is reported and kept
        client.owned = [(p, d) for p, d in client.files]
        for path, data in client.files: self.store[path] = data + b'-tampered'
        with self.assertRaisesRegex(RuntimeError, 'changed; cleanup deferred'):
            client.cleanup_pair()
        for path, data in client.files: self.assertEqual(self.store[path], data + b'-tampered')

    def test_restore_only_touches_what_this_run_wrote(self):
        client = self.make()
        client.mode_writes.append(MODE_CONTENTS['normal'])
        self.store[v.MODE] = b'adaptive\n'   # (another writer's value)
        self.assertFalse(client.restore(v.MODE, None))
        self.assertEqual(self.store[v.MODE], b'adaptive\n')
        self.store[v.MODE] = MODE_CONTENTS['normal']
        self.assertTrue(client.restore(v.MODE, None))
        self.assertNotIn(v.MODE, self.store)
        client.write(v.MODE, MODE_CONTENTS['normal'])
        self.assertTrue(client.restore(v.MODE, MODE_CONTENTS['fixed']))
        self.assertEqual(self.store[v.MODE], MODE_CONTENTS['fixed'])
        self.store[v.MODE] = MODE_CONTENTS['fixed']
        self.assertTrue(client.restore(v.MODE, MODE_CONTENTS['fixed']))   # (already as found)

    def test_http_client_has_no_proxy_no_redirect_and_sends_the_key_only_in_headers(self):
        built = []
        real_build_opener = urllib.request.build_opener
        def spy_build_opener(*handlers):
            built.append(handlers); return real_build_opener(*handlers)
        with mock.patch.object(urllib.request, 'build_opener', spy_build_opener):
            client = self.make()
        # (checked at construction: an empty ProxyHandler and NoRedirect are handed to build_opener)
        self.assertEqual(len(built), 1)
        proxy = [h for h in built[0] if isinstance(h, urllib.request.ProxyHandler)]
        self.assertTrue(proxy and proxy[0].proxies == {})
        self.assertTrue(any(isinstance(h, v.NoRedirect) for h in built[0]))
        sent = []
        class FakeOpener:
            def open(self, request, timeout):
                sent.append(request); return FakeResponse(200, b'{"ok":true}')
        client.opener = FakeOpener()
        self.assertEqual(client.get('health'), dict(ok=True))
        self.assertEqual(sent[0].full_url, 'http://fixture:8080/health')
        self.assertEqual(sent[0].get_header('Authorization'), 'Bearer test-key-1')
        class RejectingOpener:
            def open(self, request, timeout):   # (a fresh HTTPError per call: the body is consumed by `with response`)
                raise urllib.error.HTTPError('http://fixture:8080/v1/lora', 409, 'Conflict', None, io.BytesIO(b'{"ok":false}'))
        client.opener = RejectingOpener()
        with self.assertRaisesRegex(RuntimeError, 'HTTP 409'):
            client.get('v1/lora')
        self.assertEqual(client.post('v1/lora/activate', dict(name='x'), expected=409), dict(ok=False))

    def test_package_hash_streams_the_installed_pkg(self):
        client = self.make()
        self.store['/user/app/PSAI00001/app.pkg'] = PKG
        self.assertEqual(client.package_sha(), hashlib.sha256(PKG).hexdigest())

    def test_openapi_and_version_precondition_message(self):
        client = self.make()
        sent = []
        class FakeOpener:
            def open(self, request, timeout):
                sent.append(request); return FakeResponse(200, b'{"info":{"version":"1.49"}}')
        client.opener = FakeOpener()   # (explicit mock: the fixture hostname must never be resolved)
        self.assertEqual(client.get('openapi.json'), dict(info=dict(version='1.49')))
        self.assertEqual(sent[0].full_url, 'http://fixture:8080/openapi.json')


if __name__ == '__main__':
    sys.argv = [a for a in sys.argv if a != '--selftest']   # (runner's marker; not a unittest flag, so drop only it)
    unittest.main()

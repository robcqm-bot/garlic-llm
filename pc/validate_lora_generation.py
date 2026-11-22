"""Bounded same-launch base -> adapter -> base validation through the API. No process/install operations.

Opt-in driver, never run by tests or builds: Codex runs it by hand after the owner manually installs and opens
1.49 and the expected package hash is known (the held 1.48, with its GPU lifetime bug, is refused explicitly
before any mutation or FTP mode write). Requires exclusive API use and an empty LoRA registry (owner
adapters are preserved: the run refuses instead of touching them). The pinned pair is validated locally before
any FTP contact; only files this run created are removed, and a file that cannot be proven ours stays in place
and is reported as pending. The diagnostic-mode file is restored only when the console still holds a value this
run wrote. The API key is never printed and never leaves this process except in the Authorization header. Every
report save carries the provenance metadata (installed package, script, receipt and pair hashes) passed by main.
The run is bounded: --cycles takes an integer 1..100 (default: one cycle per prompt) and repeats the three-phase
cycle over them, rotating PROMPTS; planned_cycles/completed_cycles in every save report progress atomically. Every
registry checkpoint (each phase, each activation, and the final cleanup GET) re-checks the invariants: budget ==
policy_budget == 16 MiB, the exact 13,107,456-byte staging reservation while active, an empty base registry
(used=0, active=None, entries=[]), zero refs, and an arena high water that is a strict integer sitting between
used and the budget, lands exactly on the baseline at the first activation, and never moves again afterwards
(baseline = max(preflight mark, 13,107,456); the mark may carry history, so an initial 0 is never demanded). The
final cleanup GET must pass before complete=true; its failure is captured as pending and the memory evidence
reports 'not verified: validation or cleanup failed' instead of stable. The report's memory evidence summarizes
that adapter arena only - never the global process memory.
"""
import argparse
import ftplib
import hashlib
import io
import json
import os
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
from pathlib import Path

MODE = '/data/garlic_bench_mode.txt'
MARKER = '/data/garlic_lora_validate.txt'
PROFILE = '/data/garlic_lora_arena_mib.txt'   # observed for evidence; never written or removed here
NAME = 'chart-qa-real'
TEMP_TAG = '.s058-'
PAIR_STAGED_BYTES = 13107456    # s057 Medido: the pinned pair (13107360 bytes) rounds to this staging reservation
MAX_HTTP = 2 << 20
MAX_FETCH = 16 << 20
IDLE_WAIT_SECONDS = 5.0   # bounded wait for /health api_job_state == 'idle' after each POST
IDLE_POLL_SECONDS = 0.05
PROMPTS = ['What is 2 + 3? Reply with only the number.',
           'In one short sentence, what color is a clear daytime sky?']


def require(ok, message):
    if not ok: raise RuntimeError(message)


def counters(stats):
    return {k: v.get('count', 0) for k, v in stats.get('metrics', {}).items()}


def delta(before, after):
    return {k: after.get(k, 0) - before.get(k, 0) for k in set(before) | set(after)}


def wait_until_idle(client, label, timeout_s=None, poll_s=None, sleep=None, clock=None):
    """Bounded wait for the server's 'idle' frontier: health GETs only, never blind POST retries."""
    timeout_s = IDLE_WAIT_SECONDS if timeout_s is None else timeout_s
    poll_s = IDLE_POLL_SECONDS if poll_s is None else poll_s
    sleep = time.sleep if sleep is None else sleep
    clock = time.monotonic if clock is None else clock
    deadline = clock() + timeout_s; waited = 0
    while True:
        state = client.get('health').get('api_job_state')
        if state == 'idle': return waited
        if clock() >= deadline: raise RuntimeError('model busy (' + str(state) + ') after ' + label)
        waited += 1
        rem = deadline - clock()
        if rem > 0: sleep(min(poll_s, rem))


def load_key(text):
    key = text.strip()
    require(1 <= len(key) <= 248 and all(33 <= ord(c) <= 126 for c in key), 'invalid API key')   # never printed
    return key


def pair_hashes(receipt):
    """Accepts {"binary_sha256":..,"manifest_sha256":..} or a s057-style receipt whose prepared items carry them."""
    out = {k: receipt.get(k) for k in ('binary_sha256', 'manifest_sha256')}
    if all(out.values()): return out
    items = receipt.get('prepared_1_47', {}).get('items') or receipt.get('items') or []
    for item in items:
        base = str(item.get('path', '')).rsplit('/', 1)[-1]
        if base == NAME + '.lora.bin': out['binary_sha256'] = item.get('sha256')
        if base == NAME + '.lora.json': out['manifest_sha256'] = item.get('sha256')
    require(all(out.values()), 'receipt has neither the pair hashes nor prepared items with them')
    return out


def write_json_atomic(path, payload):
    """Land a report through a unique exclusive temporary in the destination directory + os.replace. On any
    failure only this call's own temporary is removed; the destination keeps its previous content intact."""
    data = json.dumps(payload, indent=2) + '\n'
    tmp = path.parent / ('.s058-report-' + uuid.uuid4().hex + '.tmp')
    fd = None; handle = None; created = False; replaced = False
    try:
        fd = os.open(str(tmp), os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600); created = True
        handle = os.fdopen(fd, 'w', encoding='utf-8', newline='\n'); fd = None
        handle.write(data); handle.flush(); os.fsync(handle.fileno())
        handle.close(); handle = None
        os.replace(str(tmp), str(path)); replaced = True
    finally:
        if fd is not None: os.close(fd)
        if handle is not None: handle.close()
        if created and not replaced and tmp.exists():
            try: tmp.unlink()
            except OSError: pass


def run(client, prompts, out, max_tokens=64, metadata=None, total_cycles=None):
    # stage-1 input gate: invalid prompts or cycles are refused before any persistence, contact, or mutation
    # (a bare string would iterate as single-character prompts: only a real list/tuple satisfies the contract)
    require(isinstance(prompts, (list, tuple)) and bool(prompts)
            and all(isinstance(p, str) and p for p in prompts),
            'prompts must be a non-empty list of non-empty strings')
    planned = len(prompts) if total_cycles is None else total_cycles
    require(isinstance(planned, int) and not isinstance(planned, bool) and 1 <= planned <= 100,
            'total_cycles must be an integer in 1..100')
    report = dict(metadata or {})   # (provenance rides in every save; the control fields below stay run's)
    report.update(complete=False, route='API only; NORMAL K0 (LoRA forces NORMAL, speculation stays off)',
                  cycles=[], restoration='pending', cleanup_pending=[],
                  planned_cycles=planned, completed_cycles=0, idle_wait_polls=0)
    original = None; snapshot = False; idle_wait_polls = 0
    memory = dict(baseline=None, stable_high_water=None, checkpoints_verified=0,
                  final_used=None, final_active=None, final_high_water=None)   # (bounded arena evidence, stage 2)

    def save(): write_json_atomic(out, report)
    try: save()   # the report must land complete=false before any client contact; if it cannot, stay local
    except Exception as error:
        report['error'] = 'persistence: ' + type(error).__name__ + ': ' + str(error)[:256]
        return report

    def check_registry(state, active, note):
        """Stage-2 invariants at every registry checkpoint (each phase and each activation): strict integers,
        budget == policy_budget == 16 MiB, high water between used and the budget, zero strict-integer refs
        everywhere (bools refused), the exact staging reservation and a single exact active entry while active,
        and an empty base registry (used=0, active=None, entries=[]) so owner state could never hide there."""
        where = 'registry[' + note + ']'
        used, hw = state['used'], state['arena_high_water']
        for label, value in (('used', used), ('budget', state['budget']),
                             ('policy_budget', state['policy_budget']), ('arena_high_water', hw)):
            require(isinstance(value, int) and not isinstance(value, bool),
                    where + ': ' + label + ' must be a strict integer')
        require(state['budget'] == 16 << 20 and state['policy_budget'] == 16 << 20,
                where + ': production 16 MiB arena not confirmed')
        require(used <= hw <= (16 << 20), where + ': arena high water must sit between used and the budget')
        entries = state['entries']
        require(isinstance(entries, list), where + ': entries must be a list')
        # (type(...) is int, not isinstance: False is an int instance in Python and must not pass as refs == 0)
        require(all(isinstance(e, dict) and type(e.get('refs')) is int and e.get('refs') == 0 for e in entries),
                where + ': generation reference leaked')
        if active:
            require(state['active'] == NAME, where + ': wrong active adapter after request')
            require(used == PAIR_STAGED_BYTES, where + ': staging reservation unconfirmed')
            # (the exact active entry: one row, our name, the server's 'active' state, strict-integer reservation)
            require(len(entries) == 1, where + ': exactly one staged entry expected while the adapter is active')
            entry = entries[0]
            require(entry.get('name') == NAME, where + ': staged entry name must be ' + NAME)
            require(entry.get('state') == 'active', where + ': staged entry state must be "active"')
            require(type(entry.get('reserved')) is int and entry.get('reserved') == PAIR_STAGED_BYTES,
                    where + ': staged entry reserved must be the exact strict integer staging reservation')
        else:
            require(state['active'] is None and used == 0 and not entries,
                    where + ': registry must be empty (used=0, active=None, entries=[]); preserve owner state')
        if memory['stable_high_water'] is not None:
            require(hw == memory['stable_high_water'],
                    where + ': arena high water moved off its stable checkpoint value')
        return hw

    def checkpoint(state, active, note):
        """One verified registry checkpoint: the invariants above; the first activation pins the stable high
        water exactly at the baseline (already max(preflight mark, staging), so a jump or drop there is a real
        arena change, never history to absorb); the bounded evidence is refreshed."""
        hw = check_registry(state, active, note)
        if active and memory['stable_high_water'] is None:
            require(hw == memory['baseline'],
                    'registry[' + note + ']: arena high water ' + str(hw) + ' does not match the expected baseline '
                    + str(memory['baseline']) + ' after the first activation')
            memory['stable_high_water'] = hw
        memory['checkpoints_verified'] += 1
        memory['final_used'], memory['final_active'], memory['final_high_water'] = state['used'], state['active'], hw
        return hw

    def phase(label, prompt, active):
        nonlocal idle_wait_polls
        before = counters(client.get('v1/stats')); start = time.perf_counter()
        result = client.post('v1/chat/completions', dict(messages=[dict(role='user', content=prompt)],
                             temperature=0, seed=17, max_tokens=max_tokens, stream=False))
        idle_wait_polls += wait_until_idle(client, label)
        elapsed = time.perf_counter() - start
        after = counters(client.get('v1/stats')); d = delta(before, after)
        require(len(result.get('choices', [])) == 1, 'unexpected completion count')
        choice = result['choices'][0]; require(choice['finish_reason'] == 'stop', 'generation did not reach a natural stop')
        require(isinstance(choice['message'].get('content'), str), 'missing response text')
        require(d.get('bench_mode_normal') == 1 and d.get('api_prefill_attempts') == 1, 'normal mode or exclusive request unconfirmed')
        require(d.get('spec_cycles', 0) == 0 and d.get('spec_proposed', 0) == 0, 'speculation ran during NORMAL control')
        dec, pre = d.get('api_lora_decode_dispatches', 0), d.get('api_lora_prefill_dispatches', 0)
        require((dec > 0 and pre > 0 and d.get('lora_normal_requests', 0) == 1) if active
                else (dec == 0 and pre == 0 and d.get('lora_normal_requests', 0) == 0),
                'LoRA dispatch evidence disagrees with phase')
        state = client.get('v1/lora')
        checkpoint(state, active, label)
        return dict(phase=label, response=result, wall_seconds=elapsed, counter_deltas=d, lora=state)

    try:
        report['preflight'] = client.get('v1/lora')
        require(client.get('health').get('api_job_state') == 'idle', 'API not idle')
        state = report['preflight']
        # (the preflight checkpoint validates the empty base registry, the strict ints and the 16 MiB budget;
        # the baseline folds in the mark's history, so an initial 0 is never demanded)
        memory['baseline'] = max(checkpoint(state, False, 'preflight'), PAIR_STAGED_BYTES)
        require(client.fetch(MARKER) is None, 'validation marker must be absent for production test')
        profile = client.fetch(PROFILE)   # (observed only: the profile file belongs to the owner)
        report['arena_profile_file_hex'] = None if profile is None else profile.hex()
        original = client.fetch(MODE); snapshot = True
        report['original_mode_hex'] = None if original is None else original.hex()
        client.write(MODE, b'normal\n'); save()
        for index in range(planned):
            prompt = prompts[index % len(prompts)]   # (a total beyond len(prompts) rotates the original prompts)
            cycle = dict(prompt=prompt, phases=[]); report['cycles'].append(cycle)
            cycle['phases'].append(phase('base_before', prompt, False)); save()
            client.install_pair()
            require(client.post('v1/lora/activate', dict(name=NAME)).get('ok') is True, 'activation failed')
            idle_wait_polls += wait_until_idle(client, 'activation')
            checkpoint(client.get('v1/lora'), True, 'after activation')
            if len(report['cycles']) == 1:
                # explicit negative: fixed speculative decoding plus an active adapter must stay refused
                client.write(MODE, b'fixed\n')
                bench0 = counters(client.get('v1/stats'))
                denied = client.post('v1/chat/completions', dict(messages=[dict(role='user', content=prompt)], temperature=0, max_tokens=1), expected=503)
                idle_wait_polls += wait_until_idle(client, 'refused speculative request')
                nd = delta(bench0, counters(client.get('v1/stats')))
                require(denied.get('error', {}).get('code') == 'lora_spec_unvalidated', 'speculative conflict not rejected')
                require(nd.get('api_prefill_attempts', 0) == 0 and nd.get('bench_mode_fixed', 0) == 0, 'refusal did not stay before generation')
                state = client.get('v1/lora')
                checkpoint(state, True, 'after refused request')
                report['negative_speculative_request'] = dict(response=denied, counter_deltas=nd)
                client.write(MODE, b'normal\n')
            cycle['phases'].append(phase('adapter', prompt, True)); save()
            require(client.post('v1/lora/deactivate', {}).get('ok') is True, 'deactivation failed')
            idle_wait_polls += wait_until_idle(client, 'deactivation')
            cycle['phases'].append(phase('base_after', prompt, False)); save()
            a, b = cycle['phases'][0]['response'], cycle['phases'][2]['response']
            require(a['choices'] == b['choices'] and a['usage'] == b['usage'], 'base response/tokens changed after adapter retirement')
            cycle['base_restored'] = True
            # recorded, never required: adapter quality is a separate Gate and equal text is a legitimate outcome
            cycle['adapter_text_differs'] = a['choices'][0]['message']['content'] != cycle['phases'][1]['response']['choices'][0]['message']['content']
            report['completed_cycles'] = index + 1   # (a cycle counts only after its base restoration compared equal)
            save()
        report['generation_pass'] = True
    except Exception as error:
        report['error'] = type(error).__name__ + ': ' + str(error)[:256]
    finally:
        pending = report['cleanup_pending']
        if not snapshot:
            report['restoration'] = 'no mutation started'
        else:
            busy = False
            try:
                idle_wait_polls += wait_until_idle(client, 'cleanup precheck')
            except Exception as error:
                pending.append('cleanup deferred: ' + type(error).__name__ + ': ' + str(error)[:160]); busy = True
            if not busy:
                try:
                    state = client.get('v1/lora')
                    if state['active'] == NAME:   # also catches an activation whose reply was lost after acceptance
                        require(client.post('v1/lora/deactivate', {}).get('ok') is True, 'cleanup deactivation failed')
                    elif state['active'] is not None: pending.append('another adapter is active; preserved')
                except Exception as error:
                    pending.append('registry cleanup deferred: ' + type(error).__name__ + ': ' + str(error)[:160])
                try: client.cleanup_pair()
                except Exception as error:
                    pending.append('pair files cleanup deferred: ' + type(error).__name__ + ': ' + str(error)[:160])
                try:
                    if not client.restore(MODE, original): pending.append('mode file was changed after our writes; left as found')
                except Exception as error:
                    pending.append('mode restoration deferred: ' + type(error).__name__ + ': ' + str(error)[:160])
                try: client.cleanup_temps()   # last: restore() itself stages a temporary whose rename may fail after the STOR
                except Exception as error:
                    pending.append('temporary files cleanup deferred: ' + type(error).__name__ + ': ' + str(error)[:160])
                try:
                    end = client.get('v1/lora')
                    memory['final_used'] = end['used']; memory['final_active'] = end['active']
                    memory['final_high_water'] = end.get('arena_high_water')   # (kept even if the checkpoint below refuses)
                    if end['active'] is not None or end['used'] != 0 or end.get('entries'):
                        pending.append('registry still holds staged factors (used=%d, active=%r, entries=%d); a manual restart reclaims them'
                                       % (end['used'], end['active'], len(end.get('entries') or [])))
                    checkpoint(end, False, 'final cleanup')   # (the last read passes every invariant before complete=true)
                except Exception as error:
                    pending.append('final registry checkpoint deferred: ' + type(error).__name__ + ': ' + str(error)[:160])
            report['memory_evidence'] = dict(   # (bounded summary: adapter-arena counters only, never the global process memory)
                scope='LoRA adapter arena as reported by v1/lora; NOT the global process memory',
                baseline_arena_high_water=memory['baseline'],
                stable_arena_high_water=memory['stable_high_water'],
                final_arena_high_water=memory['final_high_water'],
                final_used=memory['final_used'], final_active=memory['final_active'],
                checkpoints_verified=memory['checkpoints_verified'],
                state=('not verified: validation or cleanup failed' if report.get('error') or pending
                       else ('stable after first activation' if memory['stable_high_water'] is not None
                             else ('not observed (no confirmed post-activation checkpoint)' if memory['baseline'] is not None
                                   else 'not observed (run stopped before the arena preflight)'))))
            report['restoration'] = 'verified' if not pending else 'pending: ' + '; '.join(pending)
        report['idle_wait_polls'] = idle_wait_polls
        report['complete'] = report.get('generation_pass', False) and report['restoration'] == 'verified'
        try: save()
        except Exception as save_error:   # never report success for a report that did not land
            report['complete'] = False
            persistence = 'persistence: ' + type(save_error).__name__ + ': ' + str(save_error)[:256]
            report['error'] = (report['error'] + ' | ' + persistence) if 'error' in report else persistence
            print('warning: report not saved: %r' % (save_error,), file=sys.stderr)
    return report


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs): raise RuntimeError('redirect refused')


class Console:
    def __init__(self, url, key, pair, receipt):
        parsed = urllib.parse.urlsplit(url)
        require(parsed.scheme == 'http' and parsed.hostname and not parsed.username and not parsed.password
                and parsed.path in ('', '/') and not parsed.query and not parsed.fragment, 'invalid API base URL')
        self.url = url.rstrip('/'); self.key = key
        self.opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())
        self.temps = []; self.owned = []; self.mode_writes = []
        # the local pair is hashed and the receipt parsed before any network contact
        expected = pair_hashes(receipt)
        self.files = []
        for suffix, tag in (('.bin', 'binary'), ('.json', 'manifest')):
            data = (pair / (NAME + '.lora' + suffix)).read_bytes()
            require(hashlib.sha256(data).hexdigest() == expected[tag + '_sha256'], 'local pair changed')
            self.files.append(('/data/' + NAME + '.lora' + suffix, data))
        self.ftp = ftplib.FTP(); self.ftp.connect(parsed.hostname, 2121, timeout=10); self.ftp.login()

    def http(self, path, body=None, expected=200):
        data = None if body is None else json.dumps(body).encode()
        request = urllib.request.Request(self.url + '/' + path, data=data,
                                         headers={'Authorization': 'Bearer ' + self.key, 'Content-Type': 'application/json'})
        try: response = self.opener.open(request, timeout=240)
        except urllib.error.HTTPError as error: response = error
        with response:
            raw = response.read(MAX_HTTP + 1)
            require(len(raw) <= MAX_HTTP, 'response too large')
            obj = json.loads(raw)
            require(response.code == expected, 'HTTP ' + str(response.code) + ': ' + json.dumps(obj)[:200])
            return obj

    def get(self, path): return self.http(path)
    def post(self, path, body, expected=200): return self.http(path, body, expected)

    def fetch(self, path):
        data = bytearray()
        def receive(block):
            require(len(data) + len(block) <= MAX_FETCH, 'remote fixture too large')
            data.extend(block)
        try: self.ftp.retrbinary('RETR ' + path, receive, blocksize=128 * 1024)
        except ftplib.error_perm as error:
            if not str(error).startswith('550'): raise
            if '/' not in path: raise
            parent, name = path.rsplit('/', 1)
            if any(p.rstrip('/').rsplit('/', 1)[-1] == name for p in self.ftp.nlst(parent)): raise
            return None
        return bytes(data)

    def write(self, path, data):
        temporary = path + TEMP_TAG + uuid.uuid4().hex
        self.temps.append((temporary, data))   # tracked before the upload so cleanup can prove ownership
        self.ftp.storbinary('STOR ' + temporary, io.BytesIO(data), blocksize=128 * 1024)
        require(self.fetch(temporary) == data, 'temporary readback mismatch')
        if path == MODE: self.mode_writes.append(data)   # intent recorded before the rename: a landed rename with a lost reply or failed readback must still restore
        self.ftp.rename(temporary, path)
        require(self.fetch(path) == data, 'file readback mismatch')

    def restore(self, path, original):
        """Reverts only what this run wrote: a file another writer changed is left as found (reported pending)."""
        current = self.fetch(path)
        if current == original: return True   # (nothing of ours is in the way: absent or never changed)
        if current not in self.mode_writes: return False
        if original is None: self.ftp.delete(path)
        else: self.write(path, original)
        require(self.fetch(path) == original, 'mode restoration mismatch')
        return True

    def install_pair(self):
        for path, data in self.files:
            existing = self.fetch(path)
            if existing is not None: require(existing == data, 'refusing to overwrite owner pair'); continue
            if not any(p == path for p, _ in self.owned): self.owned.append((path, data))
            self.write(path, data)

    def cleanup_pair(self):
        problems = []
        for path, data in self.owned:
            current = self.fetch(path)
            if current is None: continue
            if current != data: problems.append(path + ' changed; cleanup deferred'); continue
            self.ftp.delete(path)
            if self.fetch(path) is not None: problems.append(path + ' removal unconfirmed')
        require(not problems, '; '.join(problems))

    def cleanup_temps(self):
        problems = []
        for path, data in self.temps:
            current = self.fetch(path)
            if current is None: continue   # (already renamed away, or the upload never landed)
            if current != data: problems.append(path + ' changed; cannot prove ownership'); continue
            self.ftp.delete(path)
            if self.fetch(path) is not None: problems.append(path + ' removal unconfirmed')
        require(not problems, '; '.join(problems))

    def package_sha(self):
        h = hashlib.sha256()
        self.ftp.retrbinary('RETR /user/app/PSAI00001/app.pkg', h.update, blocksize=128 * 1024)
        return h.hexdigest()


def out_collision(out, key_file, input_receipt, pair_dir, script):
    """First input path that --out resolves onto (symlinks and .. aliases included), or None. Compared
    case-insensitively too, so a Windows case-alias of an input cannot become the report file either."""
    def fingerprint(path): return os.path.normcase(str(Path(path).resolve()))
    target = fingerprint(out)
    for label, path in (('--key-file', key_file), ('--input-receipt', input_receipt),
                        ('--pair-dir/' + NAME + '.lora.bin', Path(pair_dir) / (NAME + '.lora.bin')),
                        ('--pair-dir/' + NAME + '.lora.json', Path(pair_dir) / (NAME + '.lora.json')),
                        ('the validator script', script)):
        if target == fingerprint(path): return label
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--base-url', default='http://192.168.137.2:8080')
    parser.add_argument('--cycles', default=None, help='total cycles, integer 1..100 (default: one cycle per prompt)')
    for name in ('key-file', 'pair-dir', 'input-receipt', 'package-sha256', 'out'): parser.add_argument('--' + name, required=True)
    args = parser.parse_args()
    total_cycles = None   # (validated here, before any collision walk, key read, or FTP contact)
    if args.cycles is not None:
        text = args.cycles.strip()
        if re.fullmatch(r'[+-]?[0-9]{1,4}', text):   # (bounded: an unlimited digit run is refused without any
            try: total_cycles = int(text)            #  conversion, since int() itself raises past the platform
            except ValueError: total_cycles = None   #  digit limit; the refusal below stays JSON, never a traceback)
        if total_cycles is None or not 1 <= total_cycles <= 100:
            print(json.dumps(dict(complete=False, error='--cycles must be an integer in 1..100, got: ' + text[:64])))
            return 2
    out = Path(args.out)
    collision = out_collision(out, Path(args.key_file), Path(args.input_receipt), Path(args.pair_dir), Path(__file__))
    if collision:   # (before any mkdir, key read, or FTP: the report must never land on an input)
        print(json.dumps(dict(complete=False, error='--out path collision: resolves onto ' + collision
                                      + '; nothing was read, written, or sent')))
        return 2
    out.parent.mkdir(parents=True, exist_ok=True)
    key = load_key(Path(args.key_file).read_text())
    require(bool(re.fullmatch('[0-9a-fA-F]{64}', args.package_sha256)), 'package sha256 must be 64 hex digits')
    expected_pkg = args.package_sha256.lower()   # (the installed hash is compared in lowercase)
    script_sha = hashlib.sha256(Path(__file__).read_bytes()).hexdigest()
    try:   # (the receipt is parsed once: its bytes are hashed for provenance before any network contact)
        receipt_bytes = Path(args.input_receipt).read_bytes()
        receipt_sha = hashlib.sha256(receipt_bytes).hexdigest()
        receipt = json.loads(receipt_bytes.decode('utf-8'))
    except Exception as error:
        print(json.dumps(dict(complete=False, error=type(error).__name__ + ': ' + str(error)[:256])))
        return 2
    try:   # (the report path must be writable before any client is built; if it is not, stay local)
        write_json_atomic(out, dict(complete=False, stage='report path validated; validation run has not started'))
    except Exception as error:
        print(json.dumps(dict(complete=False, error='persistence: ' + type(error).__name__ + ': ' + str(error)[:256])))
        return 2
    try:
        client = Console(args.base_url, key, Path(args.pair_dir), receipt)
    except Exception as error:
        print(json.dumps(dict(complete=False, error=type(error).__name__ + ': ' + str(error)[:256])))
        return 2
    try:
        reported = client.get('openapi.json')['info']['version']
        require(reported != '1.48', 'refusing held 1.48 (GPU lifetime bug): this run validates exactly 1.49')
        require(reported == '1.49', 'requires manually opened 1.49')
        actual = client.package_sha(); require(actual == expected_pkg, 'installed package hash mismatch')
        metadata = dict(installed_package_sha256=actual, version='1.49', validation_script_sha256=script_sha,
                        input_receipt_sha256=receipt_sha, **pair_hashes(receipt))
        # (every complete=true save carries provenance)
        report = run(client, PROMPTS, out, metadata=metadata, total_cycles=total_cycles)
        print(json.dumps(dict(complete=report['complete'], planned_cycles=report.get('planned_cycles'),
                              completed_cycles=report.get('completed_cycles'), cycles=len(report['cycles']),
                              restoration=report['restoration'], error=report.get('error'))))
        return 0 if report['complete'] else 1
    except Exception as error:
        print(json.dumps(dict(complete=False, error=type(error).__name__ + ': ' + str(error)[:256])))
        return 2
    finally: client.ftp.close()


if __name__ == '__main__': raise SystemExit(main())

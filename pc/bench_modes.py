#!/usr/bin/env python3
"""Interleave diagnostic modes within one Garlic launch (requires the diagnostic fixture).

Run with --adaptive-config FILE --out FILE; --prefill-only isolates the first token.
No application restart is performed. The original fixture files are restored on exit.
"""
import argparse
import ftplib
import io
import json
from pathlib import Path
import bench

MODE = "/data/garlic_bench_mode.txt"
CONFIG = "/data/garlic_bench_adaptive.txt"
MODES = ("fixed", "adaptive", "normal")
TRACE_MODES = ("adaptive", "adaptive_untraced")


def fetch(ftp, path):
    data = bytearray()
    try:
        ftp.retrbinary("RETR " + path, data.extend)
    except ftplib.error_perm as exc:
        # A 550 can also mean permission denied: confirm absence with a directory listing.
        if not str(exc).startswith("550"):
            raise
        parent, name = path.rsplit("/", 1)
        if any(item.rstrip("/").rsplit("/", 1)[-1] == name for item in ftp.nlst(parent)):
            raise
        return None
    return bytes(data)


def write(ftp, path, data):
    # Rename a complete upload so a concurrent API request never reads a partial fixture.
    temporary = path + ".bench-tmp"
    ftp.storbinary("STOR " + temporary, io.BytesIO(data))
    if fetch(ftp, temporary) != data:
        raise RuntimeError("FTP read-back failed: " + temporary)
    ftp.rename(temporary, path)
    if fetch(ftp, path) != data:
        raise RuntimeError("FTP read-back failed: " + path)


def restore(ftp, path, data):
    if data is None:
        if fetch(ftp, path) is not None:
            ftp.delete(path)
    else:
        write(ftp, path, data)


def run(ftp, base_url, config, out, runs=3, names=("long_context",), prefill_only=False,
        key=None, request_timeout=90, request=bench.run_once, trace_ab=False):
    modes = TRACE_MODES if trace_ab else MODES
    original = {path: fetch(ftp, path) for path in (MODE, CONFIG)}
    report = dict(schema_version=1, kind="same_launch_modes", complete=False,
                  prefill_only=prefill_only, runs=[], restoration="pending",
                  adaptive_config=config.decode("ascii"), modes=modes)
    report["original_fixtures_hex"] = {path: data.hex() if data is not None else None
                                       for path, data in original.items()}
    bench.save_report(report, out)
    try:
        write(ftp, CONFIG, config)
        for round_index in range(runs):
            offset = round_index % len(modes)
            order = modes[offset:] + modes[:offset]
            for name in names:
                for mode in order:
                    write(ftp, MODE, (mode + "\n").encode("ascii"))
                    scenario = dict(bench.SCENARIOS[name], seed=1)
                    if prefill_only:
                        scenario.update(max_tokens=1, temperature=0.0)
                    result = request(base_url, name, scenario, key, request_timeout=request_timeout)
                    result.update(mode=mode, round=round_index)
                    report["runs"].append(result)
                    bench.save_report(report, out)
                    if result.get("error"):
                        raise RuntimeError(str(result["error"]))
                    deltas = result.get("counter_deltas", {})
                    if any(deltas.get("bench_mode_" + other, deltas.get(("bench_mode_" + other)[:27], 0)) != (1 if other == mode else 0)
                           for other in (*MODES, "adaptive_untraced")):
                        raise RuntimeError("mode application unconfirmed: requires new Garlic binary and exclusive API use")
                    print(f"{round_index+1}/{runs} {name} {mode}: {result['text']!r}", flush=True)
        report["complete"] = True
    except BaseException as exc:
        report["error"] = str(exc) or type(exc).__name__
        raise
    finally:
        errors = []
        # Configuration first, selector last: never select adaptive with a half-restored configuration.
        for path in (CONFIG, MODE):
            try:
                restore(ftp, path, original[path])
            except Exception as exc:
                errors.append(path + ": " + str(exc))
        report["restoration"] = errors or "verified"
        if errors:
            report["complete"] = False
        bench.save_report(report, out)
        if errors:
            raise RuntimeError("fixture restoration failed: " + "; ".join(errors))
    return report


def selftest():
    import tempfile
    class FakeFTP:
        def __init__(self): self.files = {MODE: b"fixed\n", CONFIG: b"old config"}
        def retrbinary(self, command, callback):
            path = command[5:]
            if path not in self.files: raise ftplib.error_perm("550 missing")
            callback(self.files[path])
        def storbinary(self, command, stream): self.files[command[5:]] = stream.read()
        def rename(self, source, target): self.files[target] = self.files.pop(source)
        def delete(self, path): del self.files[path]
        def nlst(self, parent): return list(self.files)
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "result.json"
        ftp = FakeFTP(); original = dict(ftp.files); calls = []
        def request(url, name, scenario, key, request_timeout):
            mode = ftp.files[MODE].decode().strip(); calls.append(mode)
            assert scenario["max_tokens"] == 1 and scenario["temperature"] == 0
            return dict(text="3", error=None, counter_deltas={"bench_mode_" + mode: 1})
        report = run(ftp,"unused",b"test",path,runs=3,prefill_only=True,request=request)
        assert report["complete"] and ftp.files == original
        assert calls == ["fixed","adaptive","normal","adaptive","normal","fixed","normal","fixed","adaptive"]
        calls.clear()
        report = run(ftp,"unused",b"test",path,runs=2,prefill_only=True,request=request,trace_ab=True)
        assert report["complete"] and ftp.files == original
        assert calls == ["adaptive", "adaptive_untraced", "adaptive_untraced", "adaptive"]
        ftp.files.clear()
        def stale(*args, **kwargs): return dict(text="3",error=None,counter_deltas={})
        try: run(ftp,"unused",b"test",path,request=stale)
        except RuntimeError as exc: assert "unconfirmed" in str(exc)
        else: raise AssertionError("old binary accepted")
        assert ftp.files == {} and not json.loads(path.read_text())["complete"]
        def broken(*args, **kwargs): raise OSError("network down")
        try: run(ftp,"unused",b"test",path,request=broken)
        except OSError: pass
        else: raise AssertionError("network failure accepted")
        assert ftp.files == {} and json.loads(path.read_text())["restoration"] == "verified"
        class RenameFailure(FakeFTP):
            failed = False
            def rename(self, source, target):
                if target == MODE and not self.failed:
                    self.failed = True
                    raise OSError("rename failed")
                super().rename(source, target)
        ftp = RenameFailure(); original = dict(ftp.files)
        try: run(ftp,"unused",b"test",path,request=request)
        except OSError: pass
        else: raise AssertionError("rename failure accepted")
        assert all(ftp.files.get(p) == data for p,data in original.items())
        assert json.loads(path.read_text())["restoration"] == "verified"
        class RestoreFailure(FakeFTP):
            def delete(self, path): raise OSError("delete failed")
        ftp = RestoreFailure(); ftp.files.clear()
        try: run(ftp,"unused",b"test",path,runs=1,prefill_only=True,request=request)
        except RuntimeError as exc: assert "restoration failed" in str(exc)
        else: raise AssertionError("restoration failure accepted")
        saved = json.loads(path.read_text())
        assert not saved["complete"] and isinstance(saved["restoration"],list)
    print("bench_modes selftest passed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--selftest", action="store_true")
    parser.add_argument("--host", default="192.168.137.2")
    parser.add_argument("--ftp-port", type=int, default=2121)
    parser.add_argument("--base-url", default="http://192.168.137.2:8080")
    parser.add_argument("--adaptive-config", type=Path)
    parser.add_argument("--out", type=Path)
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--scenarios", default="long_context")
    parser.add_argument("--prefill-only", action="store_true")
    parser.add_argument("--trace-ab", action="store_true", help="alternate adaptive tracing on and off")
    parser.add_argument("--key")
    args = parser.parse_args()
    if args.selftest: return selftest()
    if not args.adaptive_config or not args.out: parser.error("--adaptive-config and --out are required")
    names = args.scenarios.split(",")
    if args.runs < 1 or any(name not in bench.SCENARIOS for name in names): parser.error("invalid runs or scenarios")
    config = args.adaptive_config.read_bytes()
    if not 0 < len(config) <= 4096 or b"\0" in config: parser.error("invalid configuration size or NUL")
    ftp = ftplib.FTP(timeout=30)
    try:
        ftp.connect(args.host,args.ftp_port); ftp.login()
        run(ftp,args.base_url,config,args.out,args.runs,names,args.prefill_only,args.key,trace_ab=args.trace_ab)
    finally:
        ftp.close()


if __name__ == "__main__":
    main()


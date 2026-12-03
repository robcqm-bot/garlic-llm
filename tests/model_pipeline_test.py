"""Tests for pc/model_pipeline.py: steps listing and the repro hash comparison (no clang, no network)."""
import contextlib, hashlib, io, json, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "pc"))
import model_pipeline as mp


def run(fn, *a):
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        rc = fn(*a)
    return rc, buf.getvalue()


def main():
    rc, out = run(mp.steps, mp.HF_DIR)
    assert rc == 0
    for st in mp.STEPS:
        assert any(l.startswith(st["id"] + " ") for l in out.splitlines()), st["id"]
    assert any(l.startswith("mix ") and "CLOUD" in l for l in out.splitlines()), out

    data = b"fake-output"
    fake = mp._step("fake", "fake", "local", "-", [], ["chat/assets/fake.bin"], lambda o, hf: (o / "fake.bin").write_bytes(data))
    old = mp.STEPS, mp.MANIFEST
    try:
        with tempfile.TemporaryDirectory() as td:
            mp.STEPS, mp.MANIFEST = [fake], Path(td) / "m.json"
            for digest, want_rc, want in ((hashlib.sha256(data).hexdigest(), 0, "SAME chat/assets/fake.bin"),
                                          ("0" * 64, 1, "DIFF chat/assets/fake.bin")):
                mp.MANIFEST.write_text(json.dumps({"assets": {"chat/assets/fake.bin": {"sha256": digest}}}))
                rc, out = run(mp.repro, "fake", mp.HF_DIR)
                assert rc == want_rc and want in out, (rc, out)
            assert run(mp.repro, "nope", mp.HF_DIR)[0] == 1
    finally:
        mp.STEPS, mp.MANIFEST = old
    print("model_pipeline_test OK")


if __name__ == "__main__":
    main()

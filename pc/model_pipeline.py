#!/usr/bin/env python3
"""Hashes of the 9B model route: pins the inputs/outputs so a rebuild can be compared byte for byte.

  python pc/model_pipeline.py record   # write pc/model_manifest.json (sha256 + size of chat/assets*, models/ weights present)
  python pc/model_pipeline.py verify   # compare against the manifest and models/SHA256SUMS; exit 0 ok, 1 mismatch
  python pc/model_pipeline.py steps [--hf-dir D]   # every step: kind and READY / BLOCKED / CLOUD / DOWNLOAD
  python pc/model_pipeline.py repro <id|all-local> [--hf-dir D]   # rebuild into a temp dir, compare sha256 to the manifest
Steps and known gaps: docs/MODEL-PIPELINE.md. Never touches the network or the console (cloud/download steps are only listed)."""
import hashlib, json, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MANIFEST = ROOT / "pc" / "model_manifest.json"
ASSET_DIRS = ("chat/assets", "chat/assets_9b")
EXTRA_INPUTS = ("pc/vocab_order.npy", "pc/hf_pin_qwen35_9b.json")   # versioned inputs of the 9B route
HF_DIR = "models/Qwen3.5-9B"
SKIP = ("chat/assets/py/", "chat/assets/rag/")   # py stdlib subset and RAG pack are versioned in git/other flow


def sha(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 22), b""):
            h.update(b)
    return h.hexdigest()


def asset_files():
    for x in EXTRA_INPUTS:
        yield x, ROOT / x
    for d in ASSET_DIRS:
        for p in sorted((ROOT / d).glob("*")):
            if p.is_file():
                yield p.relative_to(ROOT).as_posix(), p


def sums_file():
    out = {}
    f = ROOT / "models" / "SHA256SUMS"
    if f.exists():
        for line in f.read_text().splitlines():
            parts = line.split()
            if len(parts) >= 2:
                out[parts[-1].lstrip("*")] = parts[0]
    return out


def record():
    m = {"assets": {k: {"sha256": sha(p), "bytes": p.stat().st_size} for k, p in asset_files()}}
    m["weights_sha256sums"] = sums_file()
    MANIFEST.write_text(json.dumps(m, indent=1, sort_keys=True) + "\n")
    print(f"recorded {len(m['assets'])} assets + {len(m['weights_sha256sums'])} weights -> {MANIFEST.relative_to(ROOT)}")


def verify():
    if not MANIFEST.exists():
        print("no manifest: run `record` first"); return 2
    m = json.loads(MANIFEST.read_text()); bad = 0
    for k, v in m["assets"].items():
        p = ROOT / k
        if not p.exists():
            print("MISSING", k); bad += 1
        elif sha(p) != v["sha256"]:
            print("DIFF   ", k); bad += 1
    for name, want in m["weights_sha256sums"].items():
        p = ROOT / "models" / name
        if not p.exists():
            print("skip (not on this PC):", name)
        elif sha(p) != want:
            print("DIFF   models/" + name); bad += 1
    print("OK" if not bad else f"{bad} mismatches")
    return 1 if bad else 0


def _step(id, what, kind, cmd, requires=(), outputs=(), repro=None):
    return dict(id=id, what=what, kind=kind, cmd=cmd, requires=list(requires), outputs=list(outputs), repro=repro)


def _with_out(fn):
    """Repro helper: run an export_chat function with export_chat.OUT = out (restored afterwards)."""
    def run(out, hf):
        sys.path.insert(0, str(ROOT / "pc"))
        import export_chat as ec   # lazy: imports gpu (clang is only needed when kernels run)
        old, ec.OUT = ec.OUT, out
        try: fn(ec, hf)
        finally: ec.OUT = old
    return run


_IDX = ["models/qwen3.5-9b-mix.bin", HF_DIR + "/model.safetensors.index.json", "pc/vocab_order.npy"]
STEPS = [   # {hf} in requires = the --hf-dir
    _step("hf_source", "fetch Qwen/Qwen3.5-9B at the pinned revision", "download",
          "download Qwen/Qwen3.5-9B @ pc/hf_pin_qwen35_9b.json -> " + HF_DIR, [], [HF_DIR + "/model.safetensors.index.json"]),
    _step("mix", "mix in Modal", "cloud", "cd pc; python -m modal run modal_qwen35_9b.py::convert", [],
          ["models/qwen3.5-9b-mix.bin", "models/qwen3.5-9b-mix.json"]),
    _step("q4s", "q4s quantization", "local", "cd pc; python convert_9b_q4s.py", _IDX,
          ["models/qwen3.5-9b-q4s.bin", "models/qwen3.5-9b-q4s.json", "chat/assets_9b/model.idx"]),
    _step("mtp", "MTP head", "local", "python convert_9b_q4s.py --mtp", _IDX, ["models/qwen3.5-9b-mtp.bin", "chat/assets_9b/mtp.idx"]),
    _step("kernels9b", "GPU kernels 9B", "local", "cd pc; python export_kernels_9b.py", ["shaders/chat_lab.cl"],
          ["chat/assets_9b/kernels.bin"], _with_out(lambda ec, hf: ec.export_kernels("chat_lab"))),
    _step("kernels4b", "GPU kernels 4B", "local", "python pc/export_chat.py", ["shaders/chat.cl"],
          ["chat/assets/kernels.bin"], _with_out(lambda ec, hf: ec.export_kernels("chat"))),
    _step("tokenizer", "byte-level BPE tokenizer", "local", "export_chat.export_tokenizer(<hf-dir>)", ["{hf}/tokenizer.json"],
          ["chat/assets/tokenizer.bin"], _with_out(lambda ec, hf: ec.export_tokenizer(hf))),
    _step("voice_asr", "voice/ASR assets (manual)", "local",
          "convert_chatterbox_t3.py --assets, export_s3g_assets.py, export_ru_voice.py, convert_parakeet.py"),
    _step("parity", "parity/error evals (manual)", "local", "pc/mtp_parity_eval.py, pc/quant_error_eval.py"),
    _step("package", "package", "local", "python build_chat.py [--full]"),
]


def _hf(argv):
    return argv[argv.index("--hf-dir") + 1] if "--hf-dir" in argv else HF_DIR


def status(st, hf):
    if st["kind"] == "cloud": return "CLOUD (paid, owner decides)"
    if st["kind"] == "download": return "DOWNLOAD (network)"
    miss = [r.format(hf=hf) for r in st["requires"] if not (ROOT / r.format(hf=hf)).exists()]
    return "BLOCKED: missing " + miss[0] if miss else "READY"


def steps(hf):
    for st in STEPS:
        print(f"{st['id']:10} {st['kind']:8} {status(st, hf)}" + ("  [repro]" if st["repro"] else ""))
    return 0


def repro(which, hf):
    sel = [s for s in STEPS if s["repro"] and (which == "all-local" or s["id"] == which)]
    if not sel:
        print(f"no repro for step '{which}'"); return 1
    m = json.loads(MANIFEST.read_text())["assets"] if MANIFEST.exists() else {}; bad = 0
    for st in sel:
        why = status(st, hf)
        if why != "READY":
            print(f"skip {st['id']}: {why}")
            bad += which != "all-local"
            continue
        with tempfile.TemporaryDirectory(prefix="repro-") as td:
            st["repro"](Path(td), ROOT / hf)
            for o in st["outputs"]:
                f = Path(td) / Path(o).name
                if not f.exists():
                    print("MISSING " + o); bad += 1; continue
                same = o in m and sha(f) == m[o]["sha256"]
                print(("SAME " if same else "DIFF ") + o); bad += not same
    return 1 if bad else 0


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "record": record()
    elif cmd == "verify": sys.exit(verify())
    elif cmd == "steps": sys.exit(steps(_hf(sys.argv)))
    elif cmd == "repro" and len(sys.argv) > 2: sys.exit(repro(sys.argv[2], _hf(sys.argv)))
    else: sys.exit(__doc__)

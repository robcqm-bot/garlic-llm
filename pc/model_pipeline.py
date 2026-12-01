#!/usr/bin/env python3
"""Hashes of the 9B model route: pins the inputs/outputs so a rebuild can be compared byte for byte.

  python pc/model_pipeline.py record   # write pc/model_manifest.json (sha256 + size of chat/assets*, models/ weights present)
  python pc/model_pipeline.py verify   # compare against the manifest and models/SHA256SUMS; exit 0 ok, 1 mismatch
Steps and known gaps: docs/MODEL-PIPELINE.md. Only reads files; never touches the network or the console."""
import hashlib, json, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MANIFEST = ROOT / "pc" / "model_manifest.json"
ASSET_DIRS = ("chat/assets", "chat/assets_9b")
EXTRA_INPUTS = ("pc/vocab_order.npy", "pc/hf_pin_qwen35_9b.json")   # versioned inputs of the 9B route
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


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "record": record()
    elif cmd == "verify": sys.exit(verify())
    else: sys.exit(__doc__)

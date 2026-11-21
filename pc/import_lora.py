"""PEFT adapter -> Garlic LoRA (P1-01, PR-03): the pair the owner copies to /data (name.lora.bin + name.lora.json,
which chat/lora.c stages).

The adapter must be PEFT/safetensors trained on the base Garlic loads (Qwen/Qwen3.5-9B, the DeltaNet variant).
The importer is where compatibility is decided, before anything reaches the console:
  - the base's config.json (next to the adapter, as base_config.json) must match the Garlic fingerprint field by
    field; the same base name saying nothing about the weights is exactly the trap this check is for;
  - target_modules must be inside what Garlic materializes: wgu is the fused gate|up (2 x inter rows: gate is
    rows [0, inter), up is [inter, 2 x inter)), wqkv adapts only q|k|v; the output-gate remains base.
    Selected q/k/v members share one padded whole-row target, and the DeltaNet in-projection is one matrix (w_in), whose
    in_proj_* modules must come as the whole set and stack into one rank;
  - every PEFT module maps to whole layers of one kind: wo and wqkv to the full-attention layers, w_in and wout
    to the DeltaNet layers, gate/up/down to every layer (the kinds come from the fingerprint's full_mask);
  - lm_head, embeddings, norms and the DeltaNet scalars are refused (v1: lm_head is trimmed by frequency and the
    scalars are not matrices), and so is any tensor in the file outside the mapped modules;
  - rank <= 64 counting a fused set as one rank each (a set of 3 at rank r is stored as rank 3r), and B is stored
    already scaled by alpha/r in fp32 with a finiteness check (the console never re-scales).

The .bin (version 2): "LORA", u32 version, u32 ntargets, u32 nlayers, then per target: module name of 24 bytes,
u32 row0, u32 row1, u32 rank, u32 nblocks, then nblocks x (u32 layer index, A as rank x d_in fp16, B as
d_out x rank fp16). The manifest JSON carries the same targets with their block counts.

  python pc/import_lora.py <adapter-dir> --fingerprint models/garlic-fingerprint.json --out models/
  python pc/import_lora.py --check <adapter-dir> <pair-name> --fingerprint ... --out models/
                                     (re-converts and byte-compares against the pair already in out/)
  python pc/import_lora.py --selftest   (a synthetic adapter through the whole pipeline; no Hugging Face)

Shapes and row ranges come from the fingerprint (d_in/d_out of every Garlic matrix), so a mismatch is refused on
the PC, not on the console.
"""

import hashlib
import json
import re
import struct
import sys
import tempfile
from pathlib import Path

import numpy as np

LORA_MAX_RANK = 64
LORA_VERSION = 2
LORA_MAX_BIN = 64 * 1024 * 1024
# Garlic matrix -> (d_out key, d_in key) in the fingerprint; qkv/delta_in are explicit row counts there
MATRIX_DIMS = {
    "wgu": ("2inter", "hidden"),
    "wdown": ("hidden", "inter"),
    "wo": ("hidden", "hidden"),
    "wout": ("hidden", "hidden"),
    "wqkv": ("qkv", "hidden"),
    "w_in": ("delta_in", "hidden"),
}
FUSED_SETS = {"w_in": ["in_proj_qkvz", "in_proj_ba"]}
MATRIX_KIND = {"wo": "full", "wqkv": "full", "w_in": "delta", "wout": "delta"}
FP_KEYS = ("arch", "layers", "hidden", "inter", "heads", "kv_heads", "head_dim", "vocab", "rope_dim",
           "full_mask", "qkv", "delta_in")
FP16_MAX = 65504.0


def read_safetensors(path):
    """Minimal validated LoRA safetensors reader; malformed tensors are refused before indexing shapes."""
    raw = path.read_bytes()
    try:
        if len(raw) < 10: raise ValueError("truncated header")
        n = struct.unpack_from("<Q",raw,0)[0]
        if n < 2 or n > len(raw)-8: raise ValueError("invalid header length")
        header = json.loads(raw[8:8+n]); data = raw[8+n:]
        if not isinstance(header,dict): raise ValueError("header must be an object")
        out = {}
        sizes = {"F16":2,"BF16":2,"F32":4}
        for name, entry in header.items():
            if name == "__metadata__": continue
            dtype, shape = entry["dtype"], entry["shape"]
            start, end = entry["data_offsets"]
            if dtype not in sizes or not isinstance(shape,list) or not shape or any(type(d) is not int or d <= 0 for d in shape):
                raise ValueError(f"{name}: unsupported dtype or shape")
            want = sizes[dtype]
            for d in shape: want *= d
            if type(start) is not int or type(end) is not int or not 0 <= start <= end <= len(data) or end-start != want:
                raise ValueError(f"{name}: invalid data offsets")
            out[name] = (dtype,shape,data[start:end])
        return out
    except (KeyError,TypeError,ValueError,struct.error) as error:
        raise SystemExit(f"invalid safetensors: {error}") from error


def to_fp16(name, dtype, shape, raw, scale=1.0):
    """The tensor as fp16 bytes, scaled in fp32 (alpha/r and friends) and refused if it would saturate."""
    if dtype == "F16":
        arr = np.frombuffer(raw, dtype="<f2").astype(np.float32)
    elif dtype == "BF16":   # bf16 = the top 16 bits of an f32
        arr = (np.frombuffer(raw, dtype="<u2").astype(np.uint32) << 16).view(np.float32)
    elif dtype == "F32":
        arr = np.frombuffer(raw, dtype="<f4")
    else:
        raise SystemExit(f"{name}: dtype {dtype} is not fp16/bf16/fp32")
    with np.errstate(over="ignore", invalid="ignore"):
        arr = arr.reshape(shape).astype(np.float32) * np.float32(scale)
    if not np.isfinite(arr).all() or np.any(np.abs(arr) > FP16_MAX):
        raise SystemExit(f"{name}: scaling overflows fp16 (values beyond {int(FP16_MAX)})")
    return arr.astype("<f2").tobytes()


def matrix_rows(fingerprint, matrix):
    """The row count of a Garlic matrix, derived from the pinned fingerprint."""
    out_key, _ = MATRIX_DIMS[matrix]
    if out_key == "2inter":
        return 2 * fingerprint["inter"]
    if out_key == "qkv":   # q | k | v only; output-gate rows are deliberately left base by the consumer
        return (fingerprint["heads"] + 2 * fingerprint["kv_heads"]) * fingerprint["head_dim"]
    return fingerprint[out_key]


def map_targets(target_modules, fingerprint):
    """One complete supported matrix per target; members carry independent rank/row blocks."""
    if not isinstance(target_modules, list) or not target_modules or not all(isinstance(m, str) for m in target_modules):
        raise SystemExit("target_modules must be a nonempty list of module names")
    modules = set(target_modules)
    groups = {}
    hq = fingerprint["heads"] * fingerprint["head_dim"]
    hk = fingerprint["kv_heads"] * fingerprint["head_dim"]
    for member, offset, rows in (("q_proj", 0, hq), ("k_proj", hq, hk), ("v_proj", hq+hk, hk)):
        if member in modules:
            groups.setdefault("wqkv", []).append((member, offset, rows))
            modules.remove(member)
    in_proj = modules & set(FUSED_SETS["w_in"])
    if in_proj:
        if in_proj != set(FUSED_SETS["w_in"]):
            raise SystemExit("the DeltaNet in-projection needs both in_proj_qkvz and in_proj_ba")
        groups["w_in"] = [(m, None, None) for m in FUSED_SETS["w_in"]]
        modules -= in_proj
    simple = {"o_proj": "wo", "out_proj": "wout", "gate_proj": "wgu", "up_proj": "wgu", "down_proj": "wdown"}
    refused = []
    for member in sorted(modules):
        if member not in simple:
            refused.append(f"'{member}' is not supported (the output gate remains base)")
            continue
        matrix = simple[member]
        rows = matrix_rows(fingerprint, matrix)
        offset = 0
        if matrix == "wgu":
            rows //= 2
            offset = 0 if member == "gate_proj" else rows
        groups.setdefault(matrix, []).append((member, offset, rows))
    return [(matrix, 0, matrix_rows(fingerprint, matrix), members) for matrix, members in groups.items()], refused


def layer_kinds(fingerprint):
    """{kind: [layer indices]} from the fingerprint's full_mask (bit i set: layer i is full attention)."""
    mask = fingerprint["full_mask"]
    full = [i for i in range(fingerprint["layers"]) if mask >> i & 1]
    delta = [i for i in range(fingerprint["layers"]) if not (mask >> i & 1)]
    return {"full": full, "delta": delta, "all": list(range(fingerprint["layers"]))}


def alpha_of(config, rank):
    value = config.get("lora_alpha", rank)
    if type(value) not in (int,float) or not np.isfinite(value): raise SystemExit("lora_alpha must be finite")
    return value / rank


def build_pair(adapter_dir, fingerprint_path, name=None):
    """Pure conversion: validate everything and return name, binary, manifest without writing files."""
    adapter_dir = Path(adapter_dir)
    fingerprint = json.loads(Path(fingerprint_path).read_text())
    for key in FP_KEYS:
        if key not in fingerprint:
            raise SystemExit(f"the fingerprint is missing '{key}'")
    for key in FP_KEYS:
        if key != "arch" and (type(fingerprint[key]) is not int or fingerprint[key] < 0):
            raise SystemExit(f"invalid fingerprint dimension '{key}'")
    for key in ("layers","hidden","inter","heads","kv_heads","head_dim","vocab","rope_dim"):
        if not 0 < fingerprint[key] <= 1<<20: raise SystemExit(f"fingerprint '{key}' is outside the C contract")
    if fingerprint["layers"] > 64 or fingerprint["full_mask"] >= 1<<fingerprint["layers"] or not 0 < fingerprint["delta_in"] <= 1<<20:
        raise SystemExit("invalid fingerprint layer mask or delta_in")
    for key, limit in (("arch",8),("base",64),("tokenizer",64),("chat_template",64)):
        value = fingerprint.get(key, fingerprint.get("base") if key=="tokenizer" else "qwen3.5" if key=="chat_template" else None)
        if not isinstance(value,str) or not value or "\0" in value or len(value.encode("utf-8")) >= limit:
            raise SystemExit(f"invalid fingerprint identity '{key}'")
    base_config = adapter_dir / "base_config.json"
    if not base_config.exists(): base_config = adapter_dir.parent / "base_config.json"
    if not base_config.exists(): raise SystemExit("no base_config.json next to the adapter")
    cfg = json.loads(base_config.read_text())
    if not isinstance(cfg,dict): raise SystemExit("base config must be an object")
    cfg = cfg.get("text_config", cfg)
    if not isinstance(cfg, dict): raise SystemExit("base text_config must be an object")
    for cfg_key, fp_key in [("hidden_size", "hidden"), ("intermediate_size", "inter"),
                            ("num_attention_heads", "heads"), ("num_key_value_heads", "kv_heads"),
                            ("head_dim", "head_dim"), ("vocab_size", "vocab"), ("num_hidden_layers", "layers")]:
        if type(cfg.get(cfg_key)) is not int or cfg[cfg_key] <= 0 or cfg[cfg_key] != fingerprint[fp_key]:
            raise SystemExit(f"base config '{cfg_key}' is missing or disagrees with fingerprint '{fp_key}'")
    config = json.loads((adapter_dir / "adapter_config.json").read_text())
    if not isinstance(config,dict): raise SystemExit("adapter_config must be an object")
    if not isinstance(fingerprint.get("base"),str) or not fingerprint["base"]:
        raise SystemExit("fingerprint base is missing")
    if config.get("base_model_name_or_path") != fingerprint.get("base"):
        raise SystemExit("the adapter base disagrees with the fingerprint")
    rank = config.get("r", 8)
    if type(rank) is not int or not 1 <= rank <= LORA_MAX_RANK: raise SystemExit("rank is out of range")
    targets, refused = map_targets(config.get("target_modules"), fingerprint)
    if refused: raise SystemExit("the adapter has targets Garlic cannot apply: " + "; ".join(refused))
    tensors = read_safetensors(adapter_dir / "adapter_model.safetensors")
    wanted = set(config["target_modules"])
    kinds = layer_kinds(fingerprint)
    spell_matrix = {member: matrix for matrix, _, _, members in targets for member, _, _ in members}
    index = {}
    for tensor in tensors:
        match = re.search(r"(?:^|\.)layers\.(\d+)\.(?:.*\.)?([^.]+)\.lora_([AB])\.weight$", tensor)
        if not match or match[2] not in wanted:
            raise SystemExit("the adapter carries tensors outside the mapped modules: " + tensor)
        layer, member, half = int(match[1]), match[2], match[3]
        matrix = spell_matrix[member]
        if layer not in kinds[MATRIX_KIND.get(matrix, "all")]:
            raise SystemExit(f"{tensor}: wrong layer kind or layer index")
        key = (layer, member, half)
        if key in index: raise SystemExit(f"{tensor}: ambiguous tensor pair")
        index[key] = tensor
    name = name or adapter_dir.name
    if not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9._-]{0,62}", name) or ".." in name:
        raise SystemExit("invalid adapter pair name")
    estimated = 16
    for matrix, _, rows, members in targets:
        fused_rank = rank*len(members)
        count = len(kinds[MATRIX_KIND.get(matrix,"all")])
        estimated += 40+count*(4+2*fused_rank*(fingerprint[MATRIX_DIMS[matrix][1]]+rows))
    if estimated > LORA_MAX_BIN: raise SystemExit("converted adapter exceeds the console budget")
    body = bytearray()
    manifest_targets = []
    for matrix, row0, row1, members in targets:
        d_out, d_in = row1, fingerprint[MATRIX_DIMS[matrix][1]]
        fused_rank = rank * len(members)
        if fused_rank > LORA_MAX_RANK: raise SystemExit(f"{matrix}: fused rank exceeds {LORA_MAX_RANK}")
        layers = kinds[MATRIX_KIND.get(matrix, "all")]
        if not layers: raise SystemExit(f"{matrix}: no compatible layers")
        blocks = []
        for layer in layers:
            a_parts = []
            b_mat = np.zeros((d_out, fused_rank), dtype="<f2")
            sequential_offset = 0
            for column, (member, offset, expected_rows) in enumerate(members):
                names = [index.get((layer, member, half)) for half in ("A", "B")]
                if not all(names): raise SystemExit(f"{matrix} layer {layer}: missing A/B pair for {member}")
                a_name, b_name = names
                dtype, a_shape, a_raw = tensors[a_name]
                bdtype, b_shape, b_raw = tensors[b_name]
                if (len(a_shape) != 2 or len(b_shape) != 2 or a_shape != [rank, d_in] or
                        b_shape[1] != rank or b_shape[0] <= 0):
                    raise SystemExit(f"{member} layer {layer}: invalid 2D shapes/rank")
                if expected_rows is not None and b_shape[0] != expected_rows:
                    raise SystemExit(f"{member} layer {layer}: wrong output rows")
                offset = sequential_offset if offset is None else offset
                if offset + b_shape[0] > d_out: raise SystemExit(f"{matrix}: member rows exceed the matrix")
                a_parts.append(to_fp16(a_name, dtype, a_shape, a_raw))
                b = to_fp16(b_name, bdtype, b_shape, b_raw, scale=alpha_of(config, rank))
                b_mat[offset:offset+b_shape[0], column*rank:(column+1)*rank] = np.frombuffer(b,dtype="<f2").reshape(b_shape)
                sequential_offset = offset + b_shape[0]
            if matrix == "w_in" and sequential_offset != d_out:
                raise SystemExit("DeltaNet member outputs do not cover delta_in")
            blocks.append((layer, b"".join(a_parts), b_mat.tobytes()))
        manifest_targets.append(dict(module=matrix,row0=0,row1=row1,rank=fused_rank,blocks=len(blocks)))
        body += matrix.encode("ascii").ljust(24,b"\0") + struct.pack("<IIII",0,row1,fused_rank,len(blocks))
        for layer, a, b in blocks: body += struct.pack("<I",layer)+a+b
    out_bin = b"LORA"+struct.pack("<III",LORA_VERSION,len(targets),fingerprint["layers"])+body
    if len(out_bin) > LORA_MAX_BIN: raise SystemExit("the converted adapter exceeds the console budget")
    manifest = dict(name=name,base=fingerprint.get("base"),
                    fingerprint={k:fingerprint[k] for k in ("arch","layers","hidden","inter","heads","kv_heads","head_dim","vocab","rope_dim")},
                    tokenizer=fingerprint.get("tokenizer",fingerprint.get("base")),
                    chat_template=fingerprint.get("chat_template","qwen3.5"),targets=manifest_targets,
                    size_bytes=len(out_bin),sha256=hashlib.sha256(out_bin).hexdigest())
    return name, bytes(out_bin), manifest


def convert(adapter_dir, fingerprint_path, out_dir, name=None):
    name, binary, manifest = build_pair(adapter_dir, fingerprint_path, name)
    out = Path(out_dir)
    (out/f"{name}.lora.bin").write_bytes(binary)
    (out/f"{name}.lora.json").write_text(json.dumps(manifest,indent=1),encoding="utf-8")
    print(f"written {name}: {len(binary)} bytes, sha256 {manifest['sha256']}")
    return name, binary


def do_check(adapter_dir, pair_name, fingerprint_path, out_dir):
    """Compare both existing artifacts without creating or replacing either one."""
    if not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9._-]{0,62}",pair_name) or ".." in pair_name:
        raise SystemExit("invalid adapter pair name")
    old = (Path(out_dir)/f"{pair_name}.lora.bin").read_bytes()
    old_manifest = json.loads((Path(out_dir)/f"{pair_name}.lora.json").read_text())
    _, fresh, manifest = build_pair(adapter_dir,fingerprint_path,pair_name)
    passed = fresh == old and manifest == old_manifest
    print(f"check: {pair_name}: " + ("matches" if passed else "DIFFERS"))
    return passed


def selftest():
    """Run the import/consumer regressions; uses only synthetic local adapters."""
    import subprocess
    return subprocess.run([sys.executable, str(Path(__file__).resolve().parents[1]/"tests/import_lora_test.py")]).returncode


def main():
    args = sys.argv[1:]
    if args and args[0] == "--selftest":
        sys.exit(selftest())
    if args and args[0] == "--check":
        if len(args) < 3:
            print(__doc__)
            sys.exit(2)
        adapter, pair = args[1], args[2]
        fp, out = "models/garlic-fingerprint.json", "models"
        rest = args[3:]
        for i, a in enumerate(rest):
            if a == "--fingerprint":
                fp = rest[i + 1]
            elif a == "--out":
                out = rest[i + 1]
        sys.exit(0 if do_check(adapter, pair, fp, out) else 1)
    if not args:
        print(__doc__)
        sys.exit(2)
    adapter = args[0]
    fp = "models/garlic-fingerprint.json"
    out = "models"
    name = None
    rest = args[1:]
    for i, a in enumerate(rest):
        if a == "--fingerprint":
            fp = rest[i + 1]
        elif a == "--out":
            out = rest[i + 1]
        elif a == "--name":
            name = rest[i + 1]
    convert(adapter, fp, out, name)


if __name__ == "__main__":
    main()

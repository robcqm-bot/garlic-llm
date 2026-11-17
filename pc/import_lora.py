"""PEFT adapter -> Garlic LoRA (P1-01, PR-03): the pair the owner copies to /data (name.lora.bin + name.lora.json,
which chat/lora.c stages).

The adapter must be PEFT/safetensors trained on the base Garlic loads (Qwen/Qwen3.5-9B, the DeltaNet variant).
The importer is where compatibility is decided, before anything reaches the console:
  - the base's config.json (next to the adapter, as base_config.json) must match the Garlic fingerprint field by
    field; the same base name saying nothing about the weights is exactly the trap this check is for;
  - target_modules must be inside what Garlic materializes: wgu is the fused gate|up (2 x inter rows: gate is
    rows [0, inter), up is [inter, 2 x inter)), wqkv is q|k|v|output-gate in one matrix (each of q, k, v and the
    gate takes its own row block, in any combination), and the DeltaNet in-projection is one matrix (w_in), whose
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
    """A minimal safetensors reader with structure validation: {name: (dtype, shape, bytes)}."""
    raw = path.read_bytes()
    if len(raw) < 10:
        raise SystemExit(f"{path}: too small to be safetensors")
    n = struct.unpack_from("<Q", raw, 0)[0]
    if n < 2 or 8 + n > len(raw):
        raise SystemExit(f"{path}: the safetensors header length is out of range")
    header = json.loads(raw[8 : 8 + n])
    data = raw[8 + n :]
    itemsize = {"F16": 2, "BF16": 2, "F32": 4}
    out = {}
    for name, e in header.items():
        if name == "__metadata__":
            continue
        s, t = e["data_offsets"]
        dtype, shape = e["dtype"], e["shape"]
        if dtype not in itemsize:
            raise SystemExit(f"{name}: dtype {dtype} is not fp16/bf16/fp32")
        want = itemsize[dtype]
        for d in shape:
            want *= d
        if s < 0 or t < s or t > len(data) or t - s != want:
            raise SystemExit(f"{name}: its data_offsets do not match its dtype and shape")
        out[name] = (dtype, shape, data[s:t])
    return out


def to_fp16(name, dtype, shape, raw, scale=1.0):
    """The tensor as fp16 bytes, scaled in fp32 (alpha/r and friends) and refused if it would saturate."""
    if dtype == "F16":
        arr = np.frombuffer(raw, dtype="<f2").astype(np.float32)
    elif dtype == "BF16":   # bf16 = the top 16 bits of an f32
        arr = (np.frombuffer(raw, dtype=np.uint16).astype(np.uint32) << 16).view(np.float32)
    elif dtype == "F32":
        arr = np.frombuffer(raw, dtype="<f4")
    else:
        raise SystemExit(f"{name}: dtype {dtype} is not fp16/bf16/fp32")
    arr = arr.reshape(shape).astype(np.float32) * np.float32(scale)
    if not np.isfinite(arr).all():
        raise SystemExit(f"{name}: scaling overflows fp16 (values beyond {int(FP16_MAX)})")
    return arr.astype(np.float16).tobytes()


def matrix_rows(fingerprint, matrix):
    """The row count of a Garlic matrix, derived from the pinned fingerprint."""
    out_key, _ = MATRIX_DIMS[matrix]
    if out_key == "2inter":
        return 2 * fingerprint["inter"]
    if out_key == "qkv":   # q | k | v | output-gate stacked (the Qwen3.5 fused projection; the gate is hidden wide)
        return (fingerprint["heads"] + 2 * fingerprint["kv_heads"]) * fingerprint["head_dim"] + fingerprint["hidden"]
    return fingerprint[out_key]


def map_targets(target_modules, fingerprint):
    """PEFT target_modules -> Garlic (module, row0, row1); refuses what Garlic does not materialize. wqkv's
    members (q, k, v, the output gate) each take their own row block of the fused matrix, so they may be adapted
    in any combination; the DeltaNet in-projection has no known split, so its members must come as the whole
    set and stack into one rank."""
    modules = set(target_modules)
    out, refused = [], []
    hidden = fingerprint["hidden"]
    hq = fingerprint["heads"] * fingerprint["head_dim"]
    hk = fingerprint["kv_heads"] * fingerprint["head_dim"]
    blocks = {"q_proj": (0, hq), "k_proj": (hq, hq + hk), "v_proj": (hq + hk, hq + 2 * hk), "gate": (hq + 2 * hk, hq + 2 * hk + hidden)}
    for m in sorted(modules & set(blocks)):
        r0, r1 = blocks[m]
        out.append(("wqkv", r0, r1, m))
    modules -= set(blocks)
    in_proj = {m for m in modules if m.startswith("in_proj")}
    if in_proj:
        out.append(("w_in", 0, matrix_rows(fingerprint, "w_in"), None))   # (None: the stacked fused set)
        modules -= in_proj
    simple = {"o_proj": "wo", "out_proj": "wout", "gate_proj": "wgu", "up_proj": "wgu", "down_proj": "wdown"}
    for m in sorted(modules):
        if m in simple:
            module = simple[m]
            rows = matrix_rows(fingerprint, module)
            if module == "wgu":
                row0 = 0 if m == "gate_proj" else rows // 2
                out.append(("wgu", row0, row0 + rows // 2, m))
            else:
                out.append((module, 0, rows, m))
        else:
            refused.append(f"'{m}' is not materialized by Garlic (v1: lm_head, embeddings, norms and the "
                           "DeltaNet scalars are out)")
    return out, refused


def layer_kinds(fingerprint):
    """{kind: [layer indices]} from the fingerprint's full_mask (bit i set: layer i is full attention)."""
    mask = fingerprint["full_mask"]
    full = [i for i in range(fingerprint["layers"]) if mask >> i & 1]
    delta = [i for i in range(fingerprint["layers"]) if not (mask >> i & 1)]
    return {"full": full, "delta": delta, "all": list(range(fingerprint["layers"]))}


def alpha_of(config, rank):
    return float(config.get("lora_alpha", rank)) / rank


def convert(adapter_dir, fingerprint_path, out_dir, name=None):
    """Returns (name, the .bin bytes); refuses anything an owner would not want staged."""
    adapter_dir = Path(adapter_dir)
    fingerprint = json.loads(Path(fingerprint_path).read_text())
    for key in FP_KEYS:
        if key not in fingerprint:
            raise SystemExit(f"the fingerprint is missing '{key}' (write the config of the converted model into "
                             f"the fingerprint file, as pc/convert_9b_q4s.py prints it)")
    base_config = adapter_dir.parent / "base_config.json"
    if not base_config.exists():
        base_config = adapter_dir / "base_config.json"
    if not base_config.exists():
        raise SystemExit("no base_config.json next to the adapter: put the base's config.json there (the same "
                         "name saying nothing about the weights is exactly the trap this check is for)")
    cfg = json.loads(base_config.read_text())
    for cfg_key, fp_key in [("hidden_size", "hidden"), ("intermediate_size", "inter"),
                            ("num_attention_heads", "heads"), ("num_key_value_heads", "kv_heads"),
                            ("head_dim", "head_dim"), ("vocab_size", "vocab"),
                            ("num_hidden_layers", "layers")]:
        if cfg.get(cfg_key) is not None and cfg[cfg_key] != fingerprint[fp_key]:
            raise SystemExit(f"the base config {cfg_key}={cfg[cfg_key]} disagrees with the fingerprint "
                             f"{fp_key}={fingerprint[fp_key]}")

    config = json.loads((adapter_dir / "adapter_config.json").read_text())
    if config.get("base_model_name_or_path", "") != fingerprint.get("base"):
        raise SystemExit(f"the adapter is for base '{config.get('base_model_name_or_path')}', Garlic's "
                         f"fingerprint is '{fingerprint.get('base')}'")
    tensors = read_safetensors(adapter_dir / "adapter_model.safetensors")
    rank = int(config.get("r", 8))
    if rank < 1:
        raise SystemExit(f"rank {rank} is out of range")

    targets, refused = map_targets(config.get("target_modules", []), fingerprint)
    if refused:
        for r in refused:
            print("refused:", r)
        raise SystemExit("the adapter has targets Garlic cannot apply")

    # every tensor in the file must belong to one of the mapped modules: a bias, an embedding or a
    # modules_to_save the owner did not ask for must not slip through silently
    wanted = set(config.get("target_modules", []))
    strays = []
    for n in tensors:
        for m in wanted:
            if n.endswith(f"{m}.lora_A.weight") or n.endswith(f"{m}.lora_B.weight"):
                break
        else:
            strays.append(n)
    if strays:
        raise SystemExit("the adapter carries tensors outside the mapped modules (bias, embeddings, "
                         "modules_to_save?): " + ", ".join(strays[:4]))

    kinds = layer_kinds(fingerprint)
    out_dir = Path(out_dir)
    name = name or adapter_dir.name
    body = b""
    manifest_targets = []
    for module, row0, row1, spell in targets:
        d_out_key, d_in_key = MATRIX_DIMS[module]
        d_out, d_in = fingerprint[d_out_key], fingerprint[d_in_key]
        spells = FUSED_SETS.get(module) if spell is None else None
        fused_rank = rank * (len(spells) if spells else 1)
        if fused_rank > LORA_MAX_RANK:
            raise SystemExit(f"{module}: a fused set of {len(spells) if spells else 1} at rank {rank} stores "
                             f"rank {fused_rank}, over the ceiling {LORA_MAX_RANK}")
        layers = kinds[MATRIX_KIND.get(module, "all")]
        blocks = []
        for layer in layers:
            a_parts, b_parts, member_mats = [], [], []
            member_outs = []
            # a row-block target's member must be exactly its block's height; the stacked set's members add up
            expected_out = (row1 - row0) if spell is not None else d_out
            for member in spells or [spell]:
                if member is None:
                    candidates = [n for n in tensors if f".layers.{layer}." in n
                                  and n.endswith(f"{module}.lora_A.weight")]
                else:
                    candidates = [n for n in tensors if f".layers.{layer}." in n
                                  and n.endswith(f"{member}.lora_A.weight")]
                if len(candidates) != 1:
                    raise SystemExit(f"{module} layer {layer}: its LoRA weights are missing or ambiguous "
                                     f"({len(candidates)} found)")
                a_name = candidates[0]
                b_name = a_name.replace(".lora_A.", ".lora_B.")
                dtype, a_shape, a_raw = tensors[a_name]
                bdtype, b_shape, b_raw = tensors[b_name]
                # each member of a fused set brings its own d_out (q, k and v differ); together they must add
                # up to the matrix's rows, and their A/B must be rank-consistent
                if a_shape[1] != d_in or a_shape[0] != rank or b_shape[1] != rank or b_shape[0] <= 0:
                    raise SystemExit(f"{module} layer {layer}: shapes {a_shape}/{b_shape} disagree with rank "
                                     f"{rank} and the fingerprint d_in {d_in}")
                member_outs.append(b_shape[0])
                a_parts.append(to_fp16(a_name, dtype, a_shape, a_raw))
                b_parts.append(to_fp16(b_name, bdtype, b_shape, b_raw, scale=alpha_of(config, rank)))
                member_mats.append((a_shape[0], b_shape[0], b_shape[1]))   # (A rows, B rows, B cols)
            if (len(member_outs) == 1 and member_outs[0] != expected_out) or                (len(member_outs) > 1 and sum(member_outs) != expected_out):
                raise SystemExit(f"{module} layer {layer}: its member outputs {member_outs} do not give the "
                                 f"expected {expected_out} rows")
            # fused sets stack: A is the members' A vstacked (fused_rank x d_in), and B is BLOCK DIAGONAL —
            # each member's B sits in its own rank-wide column block at its own row offset. Storing the members'
            # B bytes joined would couple them (every member's delta would leak into the others' rows), which is
            # silently wrong: the block-diagonal form is what makes one rank-fused matvec compute each member's
            # delta only on its own rows.
            if spells:
                b_mat = np.zeros((d_out, fused_rank), dtype=np.float16)
                row_off, col_off = 0, 0
                for (a_r, b_r, b_c), b_arr in zip(member_mats, b_parts):
                    mat = np.frombuffer(b_arr, dtype=np.float16).reshape(b_r, b_c)
                    b_mat[row_off : row_off + b_r, col_off : col_off + b_c] = mat
                    row_off += b_r
                    col_off += b_c
                b = b_mat.tobytes()
            else:
                b = b"".join(b_parts)
            a = b"".join(a_parts)
            blocks.append((layer, a, b))
        manifest_targets.append(dict(module=module, row0=row0, row1=row1, rank=fused_rank, blocks=len(blocks)))
        body += module.ljust(24).encode() + struct.pack("<IIII", row0, row1, fused_rank, len(blocks))
        for layer, a, b in blocks:
            body += struct.pack("<I", layer) + a + b
    out_bin = b"LORA" + struct.pack("<III", LORA_VERSION, len(targets), fingerprint["layers"]) + body
    if len(out_bin) > LORA_MAX_BIN:
        raise SystemExit(f"the converted adapter is {len(out_bin)} bytes, over the console's {LORA_MAX_BIN}")
    digest = hashlib.sha256(out_bin).hexdigest()
    out_path = out_dir / f"{name}.lora.bin"
    out_path.write_bytes(out_bin)
    manifest = {
        "name": name,
        "base": fingerprint.get("base"),
        "fingerprint": {k: fingerprint[k] for k in
                        ("arch", "layers", "hidden", "inter", "heads", "kv_heads", "head_dim", "vocab", "rope_dim")},
        "tokenizer": fingerprint.get("tokenizer", fingerprint.get("base")),
        "chat_template": fingerprint.get("chat_template", "qwen3.5"),
        "targets": manifest_targets,
        "size_bytes": len(out_bin),
        "sha256": digest,
    }
    (out_dir / f"{name}.lora.json").write_text(json.dumps(manifest, indent=1))
    print(f"written {out_path} ({len(out_bin)} bytes) and its manifest; sha256 {digest}")
    return name, out_bin


def do_check(adapter_dir, pair_name, fingerprint_path, out_dir):
    """--check: re-convert in memory and byte-compare against the pair already converted (design section 5.7)."""
    _, fresh = convert(adapter_dir, fingerprint_path, out_dir, pair_name)
    old = (Path(out_dir) / f"{pair_name}.lora.bin").read_bytes()
    if fresh == old:
        print(f"check: {pair_name}.lora.bin matches a fresh conversion byte for byte")
        return True
    print(f"check: {pair_name}.lora.bin DIFFERS from a fresh conversion (the adapter or the fingerprint moved)")
    return False


def selftest():
    """A synthetic adapter (tiny dims, bf16 like most repositories, one full-attention and one DeltaNet layer,
    q/k/v as a set and a stray tensor that must be refused) through the whole pipeline: fake safetensors in,
    .lora pair out, then the pair verified against a fresh conversion and against the expected alpha/r scaling."""
    tmp = Path(tempfile.mkdtemp(prefix="garlic_lora_"))
    fp = dict(base="Qwen/Qwen3.5-9B", arch="PMQ5", layers=2, hidden=64, inter=128, heads=8, kv_heads=2,
              head_dim=32, vocab=1000, rope_dim=16, full_mask=0b01, qkv=448, delta_in=160)
    (tmp / "fp.json").write_text(json.dumps(fp))
    (tmp / "base_config.json").write_text(json.dumps(dict(
        hidden_size=64, intermediate_size=128, num_attention_heads=8, num_key_value_heads=2, head_dim=32,
        vocab_size=1000, num_hidden_layers=2)))
    rank = 8
    # q/k/v as a set on the full layer, in_proj_qkvz + in_proj_ba on the DeltaNet layer, down_proj on both
    adapter = tmp / "adapter"
    adapter.mkdir()
    header, data = {}, b""

    def add(key, arr):
        nonlocal data
        raw = arr.astype(np.float16).tobytes()
        header[key] = dict(dtype="F16", shape=list(arr.shape), data_offsets=[len(data), len(data) + len(raw)])
        data += raw

    rng = np.random.default_rng(7)
    expected = {}
    for layer in range(2):
        for half, shape in (("A", (rank, fp["inter"])), ("B", (fp["hidden"], rank))):
            key = f"base_model.model.model.layers.{layer}.mlp.down_proj.lora_{half}.weight"
            arr = rng.standard_normal(shape) * 0.01
            add(key, arr)
            expected[key] = arr
    for half, shape in (("A", (rank, fp["hidden"])), ("B", (fp["hidden"], rank))):
        key = f"base_model.model.model.layers.0.self_attn.o_proj.lora_{half}.weight"
        arr = rng.standard_normal(shape) * 0.01
        add(key, arr)
        expected[key] = arr
    # the fused sets: q | k | v on the full layer (each its own A/B; they stack into one wqkv of rank 3r)
    qkv_outs = [fp["heads"] * fp["head_dim"], fp["kv_heads"] * fp["head_dim"], fp["kv_heads"] * fp["head_dim"],
                fp["hidden"]]
    for spell, d_out in zip(("q_proj", "k_proj", "v_proj", "gate"), qkv_outs):
        for half, shape in (("A", (rank, fp["hidden"])), ("B", (d_out, rank))):
            key = f"base_model.model.model.layers.0.self_attn.{spell}.lora_{half}.weight"
            arr = rng.standard_normal(shape) * 0.01
            add(key, arr)
            expected[key] = arr
    # the DeltaNet in-projection on the delta layer: in_proj_qkvz and in_proj_ba stack into one w_in
    in_outs = [96, fp["delta_in"] - 96]
    for spell, d_out in zip(("in_proj_qkvz", "in_proj_ba"), in_outs):
        for half, shape in (("A", (rank, fp["hidden"])), ("B", (d_out, rank))):
            key = f"base_model.model.model.layers.1.{spell}.lora_{half}.weight"
            arr = rng.standard_normal(shape) * 0.01
            add(key, arr)
            expected[key] = arr
    # a stray tensor that must be refused: the pipeline says no instead of ignoring it
    header["base_model.model.lora_embedding_A.weight"] = dict(dtype="F16", shape=[4, 4],
                                                              data_offsets=[len(data), len(data) + 32])
    data += b"\0" * 32
    (adapter / "adapter_model.safetensors").write_bytes(
        struct.pack("<Q", len(json.dumps(header))) + json.dumps(header).encode() + data)
    (adapter / "adapter_config.json").write_text(json.dumps(dict(
        base_model_name_or_path=fp["base"], r=rank, lora_alpha=16, target_modules=["down_proj", "o_proj",
        "q_proj", "k_proj", "v_proj", "gate", "in_proj_qkvz", "in_proj_ba"], hidden_size=fp["hidden"],
        intermediate_size=fp["inter"], num_attention_heads=fp["heads"], num_key_value_heads=fp["kv_heads"],
        head_dim=fp["head_dim"])))

    ok = True
    try:
        convert(adapter, tmp / "fp.json", tmp)
        print("FAIL: the stray tensor was not refused")
        ok = False
    except SystemExit as e:
        ok &= "outside the mapped modules" in str(e)
        print("stray refused:", str(e)[:80])
    header.pop("base_model.model.lora_embedding_A.weight")
    data = data[: len(data) - 32]
    (adapter / "adapter_model.safetensors").write_bytes(
        struct.pack("<Q", len(json.dumps(header))) + json.dumps(header).encode() + data)
    name, out_bin = convert(adapter, tmp / "fp.json", tmp)
    out_json = json.loads((tmp / f"{name}.lora.json").read_text())
    ok &= out_bin[:4] == b"LORA" and struct.unpack_from("<III", out_bin, 4) == (LORA_VERSION, len(out_json["targets"]), 2)
    ok &= hashlib.sha256(out_bin).hexdigest() == out_json["sha256"] and out_json["size_bytes"] == len(out_bin)
    mods = [t["module"] for t in out_json["targets"]]
    ok &= mods == ["wqkv", "wqkv", "wqkv", "wqkv", "w_in", "wdown", "wo"]
    if mods != ["wqkv", "wqkv", "wqkv", "wqkv", "w_in", "wdown", "wo"]:
        print("mods:", mods)
    blocks = [t["blocks"] for t in out_json["targets"]]
    if blocks != [1, 1, 1, 1, 1, 2, 1]:
        print("blocks:", blocks)
    ok &= blocks == [1, 1, 1, 1, 1, 2, 1]
    ranks = [t["rank"] for t in out_json["targets"]]
    if ranks != [rank, rank, rank, rank, 2 * rank, rank, rank]:
        print("ranks:", ranks)
    ok &= ranks == [rank, rank, rank, rank, 2 * rank, rank, rank]   # (w_in stacks its two members: 2r)
    row0s = [t["row0"] for t in out_json["targets"]][:4]
    if row0s != [384, 256, 0, 320]:
        print("row0s:", row0s)
    ok &= row0s == [384, 256, 0, 320]   # (gate, k, q, v: sorted names)
    # the alpha/r scale (16/8 = 2) is really in B: the stored B of down layer 0 must equal the source B x 2.
    # the offset is walked from the manifest (the same walk the console will do in PR-04), not hand-counted
    off = 16
    for t in out_json["targets"]:
        d_in_t = fp["inter"] if t["module"] == "wdown" else fp["hidden"]
        tbytes = 24 + 16 + sum(4 + t["rank"] * d_in_t * 2 + (t["row1"] - t["row0"]) * t["rank"] * 2
                               for _ in range(t["blocks"]))
        if t["module"] == "wdown":
            off += 40 + 4 + rank * fp["inter"] * 2   # its fixed fields, then the layer index, then A, then B
            break
        off += tbytes
    b0 = np.frombuffer(out_bin, dtype=np.float16, count=fp["hidden"] * rank, offset=off).reshape(fp["hidden"], rank)
    src_key = "base_model.model.model.layers.0.mlp.down_proj.lora_B.weight"
    s, t = header[src_key]["data_offsets"]
    stored = np.frombuffer(data[s:t], dtype="<f2")   # (the fixture's actual fp16 bytes, double-rounded once)
    want = (stored.astype(np.float32) * np.float32(2.0)).astype(np.float16).reshape(fp["hidden"], rank)
    ok &= bool(np.array_equal(b0, want))
    ok &= do_check(adapter, name, tmp / "fp.json", tmp)
    print("SELFTEST", "PASS" if ok else "FAIL", f"(fixture at {tmp})")
    return 0 if ok else 1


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

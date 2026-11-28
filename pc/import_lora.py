"""PEFT adapter -> Garlic LoRA (P1-01, PR-03): the pair the owner copies to /data (name.lora.bin + name.lora.json,
which chat/lora.c stages).

The adapter must be PEFT/safetensors trained on the base Garlic loads (Qwen/Qwen3.5-9B, the DeltaNet variant).
The importer is where compatibility is decided, before anything reaches the console:
  - the base's config.json (next to the adapter, as base_config.json) must match the Garlic fingerprint field by
    field; --model-index supplies the source embedding vocabulary when the runtime output vocabulary is trimmed;
  - target_modules must be inside what Garlic materializes: wgu is the fused gate|up (2 x inter rows: gate is
    rows [0, inter), up is [inter, 2 x inter)), wqkv includes the gated q_proj's query and output gate.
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

  python pc/import_lora.py <adapter-dir> --fingerprint models/garlic-fingerprint.json --model-index chat/assets_9b/model.idx --out models/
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
# Default symbolic dimensions; matrix_cols resolves rectangular head products.
MATRIX_DIMS = {
    "wgu": ("2inter", "hidden"),
    "wdown": ("hidden", "inter"),
    "wo": ("hidden", "hidden"),
    "wout": ("hidden", "hidden"),
    "wqkv": ("qkv", "hidden"),
    "w_in": ("delta_in", "hidden"),
}
FUSED_SETS = {"w_in": ["in_proj_qkvz", "in_proj_ba"]}
SPLIT_IN_PROJ = ("in_proj_qkv", "in_proj_z", "in_proj_b", "in_proj_a")
DELTA_FP_KEYS = ("linear_num_key_heads", "linear_num_value_heads", "linear_key_head_dim", "linear_value_head_dim")
QUALIFIED_TARGET_RE = re.compile(
    r"^(?:base_model\.model\.)?(?:model\.)?(?:language_model\.)?layers\.(\d+)\.(?:self_attn|linear_attn|mlp)\.([^.]+)$"
)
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
    return fingerprint[out_key]


def matrix_cols(fingerprint, matrix):
    """Output projections consume head products, not necessarily hidden size."""
    if matrix == 'wo':
        return fingerprint['heads'] * fingerprint['head_dim']
    if matrix == 'wout' and all(k in fingerprint for k in DELTA_FP_KEYS):
        return fingerprint['linear_num_value_heads'] * fingerprint['linear_value_head_dim']
    # Legacy square-layout fingerprints remain usable; index-aware conversion
    # enriches this with independently checked DeltaNet geometry below.
    return fingerprint[MATRIX_DIMS[matrix][1]]


def peft_selected_layers(config, fingerprint):
    selector = config.get('layers_to_transform')
    if selector is None:
        return None
    values = [selector] if type(selector) is int else selector
    if (not isinstance(values,list) or not values or
        any(type(v) is not int or not 0 <= v < fingerprint['layers'] for v in values) or
        len(set(values)) != len(values) or config.get('layers_pattern') not in (None,'layers',['layers'])):
        raise SystemExit('invalid/unsupported PEFT layer selector or layers_pattern')
    return set(values)


def gated_q(fingerprint):
    query = fingerprint['heads'] * fingerprint['head_dim']
    prefix = query + 2 * fingerprint['kv_heads'] * fingerprint['head_dim']
    if fingerprint['qkv'] == prefix:
        return False
    if fingerprint['arch'] == 'PMQ5' and fingerprint['qkv'] == prefix + query:
        return True
    raise SystemExit('fingerprint qkv is neither q|k|v nor PMQ5 q|k|v|gate')


def index_source(path, fingerprint):
    """Bind source vocabulary to an independently supplied index, never to adapter metadata."""
    path = Path(path)
    if path.stat().st_size > 1 << 20:
        raise SystemExit('model index is too large')
    raw = path.read_bytes()
    if len(raw) < 224 or raw[:4] != b'PMQ5':
        raise SystemExit('model index must be a complete PMQ5 index')
    header = struct.unpack_from('<10I', raw, 4)
    layers, hidden, inter, heads, kv, hd, vocab = header[:7]
    nkh, nvh, dk, dv, rope, mask, _, flags = struct.unpack_from('<8I', raw, 192)
    gpu_size, count = struct.unpack_from('<QI', raw, 180)
    if not 0 < layers <= 32 or mask >> layers or flags & ~7 or not gpu_size:
        raise SystemExit('invalid model index layer mask, flags or GPU region')
    if len(raw) != 224 + 36 * count:
        raise SystemExit('model index record count/length mismatch')
    records = [struct.unpack_from('<QQIIQI', raw, 224+36*i) for i in range(count)]
    expected_count = 2 + sum(8 if mask >> i & 1 else 10 for i in range(layers)) + bool(flags & 1) + bool(flags & 4)
    if count != expected_count:
        raise SystemExit('model index tensor layout mismatch')
    decoded = dict(arch='PMQ5', layers=layers, hidden=hidden, inter=inter, heads=heads,
                   kv_heads=kv, head_dim=hd, vocab=vocab, rope_dim=rope, full_mask=mask)
    for key, value in decoded.items():
        if fingerprint[key] != value:
            raise SystemExit(f'model index disagrees with fingerprint {key}')
    base = 2
    qkv = fingerprint['qkv']
    delta = fingerprint['delta_in']
    for layer in range(layers):
        full = bool(mask >> layer & 1)
        shapes = {4:(qkv,hidden),5:(hidden,heads*hd),6:(2*inter,hidden),7:(hidden,inter)} if full else {
            2:(delta,hidden),7:(hidden,nvh*dv),8:(2*inter,hidden),9:(hidden,inter)}
        for offset, shape in shapes.items():
            if records[base+offset][2:4] != shape:
                raise SystemExit(f'model index matrix shape mismatch at layer {layer}')
        base += 8 if full else 10
    logical_delta = 2*nkh*dk + 2*nvh*dv + 2*nvh
    # The SWAR converter pads projection rows to 128; the index records that physical shape.
    if delta not in (logical_delta, (logical_delta+127)//128*128):
        raise SystemExit('model index DeltaNet dimensions disagree with fingerprint delta_in')
    source_vocab = records[0][2]
    if records[0][3] != hidden or not vocab <= source_vocab <= 1 << 20:
        raise SystemExit('invalid model index embedding vocabulary')
    if flags & 4:
        if flags != 7 or records[-1][2:] != (vocab,1,0,7) or records[-1][1] != 4*vocab:
            raise SystemExit('trimmed model index needs head, CPU embedding and matching ids record')
        if records[0][0] != gpu_size or records[-1][0] != records[0][0]+records[0][1]:
            raise SystemExit('trimmed model index embedding/ids ranges disagree')
        # q4s pads the output head to complete 128-row tiles; ids lists only the live rows.
        head = records[-2]
        row_bytes = hidden//2 + 2*(hidden//32)
        if (head[2:4] != ((vocab+127)//128*128, hidden) or head[5] != 6 or
                records[0][5] != 4 or records[0][1] != source_vocab*row_bytes or
                head[1] != head[2]*row_bytes):
            raise SystemExit('trimmed model index head/embedding shape mismatch')
    elif source_vocab != vocab:
        raise SystemExit('source/runtime vocabulary differs without a trimmed ids record')
    for i, record in enumerate(records):
        if i == 0 and flags & 2 or i == count-1 and flags & 4:
            continue
        if record[0]+record[1] > gpu_size:
            raise SystemExit('model index tensor exceeds the GPU region')
    return dict(index_sha256=hashlib.sha256(raw).hexdigest(), source_vocab=source_vocab,
                runtime_vocab=vocab, trimmed_output=bool(flags & 4),
                nkh=nkh, nvh=nvh, dk=dk, dv=dv)


def delta_split_layout(fingerprint, source=None, base_cfg=None):
    """Exact (row_offset, rows) inside Garlic's fused w_in for split Qwen3.5 linear_attn in_proj_*."""
    src_vals = (source["nkh"], source["nvh"], source["dk"], source["dv"]) if source is not None else None
    cfg_vals = None
    if base_cfg is not None and any(k in base_cfg for k in DELTA_FP_KEYS):
        if not all(k in base_cfg for k in DELTA_FP_KEYS):
            raise SystemExit("base config is missing one or more DeltaNet linear_* head dimensions")
        cfg_vals = tuple(base_cfg[k] for k in DELTA_FP_KEYS)
    if src_vals is not None and cfg_vals is not None and src_vals != cfg_vals:
        raise SystemExit("base config DeltaNet dimensions disagree with model index")

    if src_vals is not None:
        nkh, nvh, dk, dv = src_vals
    elif all(k in fingerprint for k in DELTA_FP_KEYS):
        nkh, nvh, dk, dv = tuple(fingerprint[k] for k in DELTA_FP_KEYS)
    elif cfg_vals is not None:
        nkh, nvh, dk, dv = cfg_vals
    else:
        raise SystemExit("split DeltaNet in_proj_* requires DeltaNet head geometry from --model-index or fingerprint")

    for label, val in zip(DELTA_FP_KEYS, (nkh, nvh, dk, dv)):
        if type(val) is not int or val <= 0:
            raise SystemExit(f"invalid DeltaNet dimension '{label}'")
    kd = nkh * dk
    vd = nvh * dv
    logical_delta = 2 * kd + 2 * vd + 2 * nvh
    if fingerprint["delta_in"] not in (logical_delta, (logical_delta + 127) // 128 * 128):
        raise SystemExit("DeltaNet head geometry disagrees with fingerprint delta_in")
    return {
        "in_proj_qkv": (0, 2 * kd + vd),
        "in_proj_z": (2 * kd + vd, vd),
        "in_proj_b": (2 * kd + 2 * vd, nvh),
        "in_proj_a": (2 * kd + 2 * vd + nvh, nvh),
    }


def normalize_target_modules(target_modules):
    """Normalize bare module names or strictly validated layer-qualified language-model paths."""
    if not isinstance(target_modules, list) or not target_modules or not all(isinstance(m, str) for m in target_modules):
        raise SystemExit("target_modules must be a nonempty list of module strings")
    if any("." in m for m in target_modules):
        bare = []
        seen = set()
        layer_map = {}
        for entry in target_modules:
            match = QUALIFIED_TARGET_RE.match(entry)
            if not match:
                raise SystemExit(f"unsupported qualified target_modules entry: '{entry}'")
            layer = int(match.group(1))
            leaf = match.group(2)
            if leaf not in seen:
                seen.add(leaf)
                bare.append(leaf)
            layer_map.setdefault(leaf, set()).add(layer)
        return bare, {leaf: sorted(layers) for leaf, layers in layer_map.items()}
    return list(target_modules), None


def map_targets(target_modules, fingerprint, delta_layout=None):
    """One complete supported matrix per target; members carry independent rank/row blocks."""
    bare_mods, _ = normalize_target_modules(target_modules)
    modules = set(bare_mods)
    groups = {}
    hq = fingerprint["heads"] * fingerprint["head_dim"]
    hk = fingerprint["kv_heads"] * fingerprint["head_dim"]
    for member, offset, rows in (("q_proj", 0, hq*(2 if gated_q(fingerprint) else 1)), ("k_proj", hq, hk), ("v_proj", hq+hk, hk)):
        if member in modules:
            groups.setdefault("wqkv", []).append((member, offset, rows))
            modules.remove(member)
    legacy_in = modules & set(FUSED_SETS["w_in"])
    split_in = modules & set(SPLIT_IN_PROJ)
    if legacy_in and split_in:
        raise SystemExit("cannot mix legacy fused in_proj_qkvz/ba with split in_proj_* modules")
    if legacy_in:
        if legacy_in != set(FUSED_SETS["w_in"]):
            raise SystemExit("the DeltaNet in-projection needs both in_proj_qkvz and in_proj_ba")
        groups["w_in"] = [(m, None, None) for m in FUSED_SETS["w_in"]]
        modules -= legacy_in
    elif split_in:
        if delta_layout is None:
            delta_layout = delta_split_layout(fingerprint)
        groups["w_in"] = [(m, delta_layout[m][0], delta_layout[m][1]) for m in SPLIT_IN_PROJ if m in split_in]
        modules -= split_in
    simple = {"o_proj": "wo", "out_proj": "wout", "gate_proj": "wgu", "up_proj": "wgu", "down_proj": "wdown"}
    refused = []
    for member in sorted(modules):
        if member not in simple:
            refused.append(f"'{member}' is not supported")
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


def build_pair(adapter_dir, fingerprint_path, name=None, model_index=None, allow_sparse_layers=False):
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
    if not 0 < fingerprint['qkv'] <= 1 << 20:
        raise SystemExit('invalid fingerprint qkv')
    gated_q(fingerprint)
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
    source = index_source(model_index, fingerprint) if model_index is not None else None
    for cfg_key, fp_key in [("hidden_size", "hidden"), ("intermediate_size", "inter"),
                            ("num_attention_heads", "heads"), ("num_key_value_heads", "kv_heads"),
                            ("head_dim", "head_dim"), ("vocab_size", "vocab"), ("num_hidden_layers", "layers")]:
        expected = source['source_vocab'] if source and fp_key == 'vocab' else fingerprint[fp_key]
        if type(cfg.get(cfg_key)) is not int or cfg[cfg_key] <= 0 or cfg[cfg_key] != expected:
            raise SystemExit(f"base config '{cfg_key}' is missing or disagrees with fingerprint '{fp_key}'")
    if 'attn_output_gate' in cfg and (type(cfg['attn_output_gate']) is not bool or cfg['attn_output_gate'] != gated_q(fingerprint)):
        raise SystemExit('base config attn_output_gate disagrees with fingerprint qkv')
    config = json.loads((adapter_dir / "adapter_config.json").read_text())
    if not isinstance(config,dict): raise SystemExit("adapter_config must be an object")
    if not isinstance(fingerprint.get("base"),str) or not fingerprint["base"]:
        raise SystemExit("fingerprint base is missing")
    if config.get("base_model_name_or_path") != fingerprint.get("base"):
        raise SystemExit("the adapter base disagrees with the fingerprint")
    rank = config.get("r", 8)
    if type(rank) is not int or not 1 <= rank <= LORA_MAX_RANK: raise SystemExit("rank is out of range")
    selected_layers = peft_selected_layers(config,fingerprint)
    bare_mods, explicit_layer_map = normalize_target_modules(config.get("target_modules"))
    delta_layout = delta_split_layout(fingerprint, source=source, base_cfg=cfg) if any(m in SPLIT_IN_PROJ for m in bare_mods) else None
    targets, refused = map_targets(bare_mods, fingerprint, delta_layout=delta_layout)
    if refused: raise SystemExit("the adapter has targets Garlic cannot apply: " + "; ".join(refused))
    geometry = dict(fingerprint)
    if source is not None:
        geometry.update(zip(DELTA_FP_KEYS, (source['nkh'],source['nvh'],source['dk'],source['dv'])))
    elif any(k in cfg for k in DELTA_FP_KEYS):
        delta_split_layout(fingerprint, base_cfg=cfg)  # validate before consuming dimensions
        geometry.update({k:cfg[k] for k in DELTA_FP_KEYS})
    tensors = read_safetensors(adapter_dir / "adapter_model.safetensors")
    wanted = set(bare_mods)
    kinds = layer_kinds(fingerprint)
    spell_matrix = {member: matrix for matrix, _, _, members in targets for member, _, _ in members}
    if explicit_layer_map is not None:
        for member, decl_layers in explicit_layer_map.items():
            kind_layers = kinds[MATRIX_KIND.get(spell_matrix[member], "all")]
            for layer in decl_layers:
                if layer not in kind_layers:
                    raise SystemExit(f"{member}: target_modules names wrong layer kind or layer index {layer}")
    index = {}
    for tensor in tensors:
        match = re.search(r"(?:^|\.)layers\.(\d+)\.(?:.*\.)?([^.]+)\.lora_([AB])\.weight$", tensor)
        if not match or match[2] not in wanted:
            raise SystemExit("the adapter carries tensors outside the mapped modules: " + tensor)
        layer, member, half = int(match[1]), match[2], match[3]
        if selected_layers is not None and layer not in selected_layers:
            raise SystemExit(f"{tensor}: layer outside PEFT layer selector")
        matrix = spell_matrix[member]
        if layer not in kinds[MATRIX_KIND.get(matrix, "all")]:
            raise SystemExit(f"{tensor}: wrong layer kind or layer index")
        if explicit_layer_map is not None and layer not in explicit_layer_map.get(member, ()):
            raise SystemExit(f"{tensor}: layer {layer} not declared for {member} in target_modules")
        key = (layer, member, half)
        if key in index: raise SystemExit(f"{tensor}: ambiguous tensor pair")
        index[key] = tensor
    name = name or adapter_dir.name
    if not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9._-]{0,62}", name) or ".." in name:
        raise SystemExit("invalid adapter pair name")
    estimated = 16
    target_layers = {}
    for matrix, _, rows, members in targets:
        fused_rank = rank*len(members)
        if explicit_layer_map is not None:
            member_layer_sets = [tuple(explicit_layer_map.get(m[0], ())) for m in members]
            if len(members) > 1 and not allow_sparse_layers and len(set(member_layer_sets)) != 1:
                raise SystemExit(f"{matrix}: members disagree on declared layers without --allow-sparse-layers")
            layers = sorted(set().union(*member_layer_sets))
        else:
            layers = kinds[MATRIX_KIND.get(matrix, "all")]
        if selected_layers is not None:
            layers = [l for l in layers if l in selected_layers]
            if not layers:
                continue
        if allow_sparse_layers:
            layers = [l for l in layers if any((l, m, h) in index for m, _, _ in members for h in ("A", "B"))]
            if not layers: raise SystemExit(f"{matrix}: no tensors for any compatible layer")
        elif not layers:
            raise SystemExit(f"{matrix}: no compatible layers")
        target_layers[matrix] = layers
        estimated += 40+len(layers)*(4+2*fused_rank*(matrix_cols(geometry,matrix)+rows))
    if not target_layers: raise SystemExit('PEFT layer selector has no compatible targets')
    if estimated > LORA_MAX_BIN: raise SystemExit("converted adapter exceeds the console budget")
    body = bytearray()
    manifest_targets = []
    for matrix, row0, row1, members in targets:
        if matrix not in target_layers:
            continue
        d_out, d_in = row1, matrix_cols(geometry,matrix)
        fused_rank = rank * len(members)
        if fused_rank > LORA_MAX_RANK: raise SystemExit(f"{matrix}: fused rank exceeds {LORA_MAX_RANK}")
        layers = target_layers[matrix]
        sequential_in = members[0][1] is None
        blocks = []
        for layer in layers:
            a_parts = []
            b_mat = np.zeros((d_out, fused_rank), dtype="<f2")
            sequential_offset = 0
            for column, (member, offset, expected_rows) in enumerate(members):
                names = [index.get((layer, member, half)) for half in ("A", "B")]
                if (names[0] is None) != (names[1] is None):
                    raise SystemExit(f"{matrix} layer {layer}: missing A/B pair for {member}")
                if names[0] is None:
                    if not allow_sparse_layers:
                        raise SystemExit(f"{matrix} layer {layer}: missing A/B pair for {member}")
                    a_parts.append(np.zeros((rank, d_in), dtype="<f2").tobytes())
                    sequential_offset = (sequential_offset if offset is None else offset) + (expected_rows or 0)
                    continue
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
                b = np.frombuffer(b,dtype='<f2').reshape(b_shape)
                columns = slice(column*rank,(column+1)*rank)
                if member == 'q_proj' and gated_q(fingerprint):
                    # HF stores [query, gate] inside each head; Garlic stores q|k|v|gate.
                    # Both outputs reuse the same A columns, so the gate adds no rank.
                    by_head = b.reshape(fingerprint['heads'],2,fingerprint['head_dim'],rank)
                    query = fingerprint['heads']*fingerprint['head_dim']
                    gate0 = query+2*fingerprint['kv_heads']*fingerprint['head_dim']
                    b_mat[:query,columns] = by_head[:,0].reshape(query,rank)
                    b_mat[gate0:gate0+query,columns] = by_head[:,1].reshape(query,rank)
                else:
                    b_mat[offset:offset+b_shape[0], columns] = b
                sequential_offset = offset + b_shape[0]
            if matrix == "w_in" and sequential_in and sequential_offset != d_out:
                raise SystemExit("DeltaNet member outputs do not cover delta_in")
            blocks.append((layer, b"".join(a_parts), b_mat.tobytes()))
        manifest_targets.append(dict(module=matrix,row0=0,row1=row1,rank=fused_rank,blocks=len(blocks)))
        body += matrix.encode("ascii").ljust(24,b"\0") + struct.pack("<IIII",0,row1,fused_rank,len(blocks))
        for layer, a, b in blocks: body += struct.pack("<I",layer)+a+b
    out_bin = b"LORA"+struct.pack("<III",LORA_VERSION,len(manifest_targets),fingerprint["layers"])+body
    if len(out_bin) > LORA_MAX_BIN: raise SystemExit("the converted adapter exceeds the console budget")
    manifest = dict(name=name,base=fingerprint.get("base"),
                    fingerprint={k:fingerprint[k] for k in ("arch","layers","hidden","inter","heads","kv_heads","head_dim","vocab","rope_dim")},
                    tokenizer=fingerprint.get("tokenizer",fingerprint.get("base")),
                    chat_template=fingerprint.get("chat_template","qwen3.5"),targets=manifest_targets,
                    size_bytes=len(out_bin),sha256=hashlib.sha256(out_bin).hexdigest())
    if source is not None:
        manifest['source_model'] = source
    return name, bytes(out_bin), manifest


def convert(adapter_dir, fingerprint_path, out_dir, name=None, model_index=None, allow_sparse_layers=False):
    name, binary, manifest = build_pair(adapter_dir, fingerprint_path, name, model_index, allow_sparse_layers=allow_sparse_layers)
    out = Path(out_dir)
    (out/f"{name}.lora.bin").write_bytes(binary)
    (out/f"{name}.lora.json").write_text(json.dumps(manifest,indent=1),encoding="utf-8")
    print(f"written {name}: {len(binary)} bytes, sha256 {manifest['sha256']}")
    return name, binary


def do_check(adapter_dir, pair_name, fingerprint_path, out_dir, model_index=None, allow_sparse_layers=False):
    """Compare both existing artifacts without creating or replacing either one."""
    if not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9._-]{0,62}",pair_name) or ".." in pair_name:
        raise SystemExit("invalid adapter pair name")
    old = (Path(out_dir)/f"{pair_name}.lora.bin").read_bytes()
    old_manifest = json.loads((Path(out_dir)/f"{pair_name}.lora.json").read_text())
    _, fresh, manifest = build_pair(adapter_dir,fingerprint_path,pair_name,model_index,allow_sparse_layers=allow_sparse_layers)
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
    allow_sparse = "--allow-sparse-layers" in args
    args = [a for a in args if a != "--allow-sparse-layers"]
    if args and args[0] == "--check":
        if len(args) < 3:
            print(__doc__)
            sys.exit(2)
        adapter, pair = args[1], args[2]
        fp, out = "models/garlic-fingerprint.json", "models"
        model_index = None
        rest = args[3:]
        for i, a in enumerate(rest):
            if a == "--fingerprint":
                fp = rest[i + 1]
            elif a == "--out":
                out = rest[i + 1]
            elif a == '--model-index':
                model_index = rest[i + 1]
        sys.exit(0 if do_check(adapter, pair, fp, out, model_index, allow_sparse_layers=allow_sparse) else 1)
    if not args:
        print(__doc__)
        sys.exit(2)
    adapter = args[0]
    fp = "models/garlic-fingerprint.json"
    out = "models"
    name = None
    model_index = None
    rest = args[1:]
    for i, a in enumerate(rest):
        if a == "--fingerprint":
            fp = rest[i + 1]
        elif a == "--out":
            out = rest[i + 1]
        elif a == "--name":
            name = rest[i + 1]
        elif a == '--model-index':
            model_index = rest[i + 1]
    convert(adapter, fp, out, name, model_index, allow_sparse_layers=allow_sparse)


if __name__ == "__main__":
    main()

"""Opt-in host validation of the pinned real attention adapter; no network or console access.

Not part of the fixture runner: requires the original local adapter, base config, model index
and s055 provenance receipt. The C consumer decodes the index separately; the numerical oracle
reads the original PEFT tensors and never derives expected deltas from the converted pair.
"""
import argparse
import copy
from datetime import datetime, timedelta, timezone
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tests'))
import run as host


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def command(args, log, expected=0):
    result = subprocess.run([str(a) for a in args], cwd=ROOT, capture_output=True, text=True, timeout=120)
    log.write_text(result.stdout+result.stderr, encoding='utf-8')
    require(result.returncode == expected, f'{log.name}: exit {result.returncode}, wanted {expected}: {result.stderr}')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('adapter','fingerprint','model-index','input-receipt','out'):
        parser.add_argument('--'+key, type=Path, required=True)
    parser.add_argument('--weights', type=Path)
    args = parser.parse_args()
    require(not sys.flags.optimize, 'run without -O; validation evidence requires an unoptimized interpreter')
    adapter, index, out = args.adapter.resolve(), args.model_index.resolve(), args.out.resolve()
    for source in (adapter, index, args.fingerprint.resolve(), args.input_receipt.resolve()):
        require(not source.is_relative_to(out), 'output must not contain any input')
    out.mkdir(parents=True, exist_ok=True)
    receipt = json.loads(args.input_receipt.read_text())
    source_receipt = receipt['provenance']
    inputs = {adapter/name: data['sha256'] for name,data in source_receipt['adapter']['files'].items()}
    base_config = adapter/'base_config.json'
    if not base_config.exists(): base_config = adapter.parent/'base_config.json'
    inputs[base_config] = source_receipt['base']['files']['config.json']['sha256']
    inputs[index] = receipt['model']['index_sha256']
    inputs[args.fingerprint.resolve()] = receipt['local_evidence']['garlic-fingerprint.json']
    for path, expected in inputs.items(): require(digest(path) == expected, f'input hash mismatch: {path.name}')
    weights_info = None
    if args.weights:
        weights_info = dict(bytes=args.weights.stat().st_size, sha256=digest(args.weights))
        require(weights_info['sha256'] == receipt['model']['weights_sha256'], 'local weights hash mismatch')

    raw_index = index.read_bytes()
    layers, hidden, _, heads, kv_heads, head_dim, runtime_vocab = struct.unpack_from('<7I', raw_index, 4)
    mask = struct.unpack_from('<I', raw_index, 212)[0]
    full_layers = [i for i in range(layers) if mask >> i & 1]
    query = heads*head_dim; key = kv_heads*head_dim; gate0 = query+2*key
    output_rows = gate0+query
    config = json.loads((adapter/'adapter_config.json').read_text())
    require(set(config['target_modules']) == {'q_proj','k_proj','v_proj','o_proj'}, 'driver supports the pinned attention-only candidate')
    rank = config['r']; scale = np.float32(config['lora_alpha']/rank)
    raw = (adapter/'adapter_model.safetensors').read_bytes()
    header_len = struct.unpack_from('<Q',raw)[0]
    header = json.loads(raw[8:8+header_len]); data = memoryview(raw)[8+header_len:]
    tensors = {}
    for name, item in header.items():
        if name == '__metadata__': continue
        match = re.fullmatch(r'base_model\.model\.model\.language_model\.layers\.(\d+)\.self_attn\.([^.]+)\.lora_([AB])\.weight',name)
        require(match and item['dtype']=='F32', 'driver expects original pinned F32 attention tensors')
        layer, member, half = int(match[1]), match[2], match[3]
        start,end = item['data_offsets']
        tensors[layer,member,half] = np.frombuffer(data[start:end],dtype='<f4').reshape(item['shape'])
    require(len(tensors)==8*len(full_layers), 'unexpected source tensor count')

    pair = out/'pair'; pair.mkdir(exist_ok=True); name='chart-qa-real'
    common=['--fingerprint',args.fingerprint,'--model-index',index,'--out',pair]
    command([sys.executable,ROOT/'pc/import_lora.py',adapter,*common,'--name',name],out/'import.log')
    binary, manifest = pair/f'{name}.lora.bin', pair/f'{name}.lora.json'
    before = [(digest(p),p.stat().st_mtime_ns) for p in (binary,manifest)]
    command([sys.executable,ROOT/'pc/import_lora.py','--check',adapter,name,*common],out/'check.log')
    require(before == [(digest(p),p.stat().st_mtime_ns) for p in (binary,manifest)], '--check changed a file')
    converted = json.loads(manifest.read_text())
    require(converted['fingerprint']['vocab']==runtime_vocab, 'runtime fingerprint was rewritten')
    require(converted['source_model']['source_vocab']==receipt['model']['embedding_rows'], 'source vocabulary evidence missing')

    # Pin every factor and padded zero, not just the two matrix/vector probes below.
    raw_pair=binary.read_bytes(); version,targets,depth=struct.unpack_from('<III',raw_pair,4)
    require(raw_pair[:4]==b'LORA' and (version,targets,depth)==(2,2,layers), 'unexpected pair header')
    off=16; coefficients=blocks_checked=0; modules_seen=set()
    for _ in range(targets):
        module=raw_pair[off:off+24].rstrip(b'\0').decode('ascii')
        require(module in ('wqkv','wo') and module not in modules_seen,'unexpected/duplicate pair target')
        modules_seen.add(module)
        row0,rows,r,blocks=struct.unpack_from('<IIII',raw_pair,off+24); off+=40
        members=('q_proj','k_proj','v_proj') if module=='wqkv' else ('o_proj',)
        require((row0,rows,r,blocks)==(0,output_rows if module=='wqkv' else hidden,rank*len(members),len(full_layers)), 'pair geometry disagrees with source')
        layers_seen=set()
        for _ in range(blocks):
            layer=struct.unpack_from('<I',raw_pair,off)[0]; off+=4
            require(layer in full_layers and layer not in layers_seen,'unexpected/duplicate source layer'); layers_seen.add(layer)
            a=np.vstack([tensors[layer,m,'A'].astype('<f2') for m in members])
            b=np.zeros((rows,r),dtype='<f2')
            for column,member in enumerate(members):
                original=(tensors[layer,member,'B']*scale).astype('<f2')
                for source_row in range(len(original)):
                    if member=='q_proj':
                        head,within=divmod(source_row,2*head_dim)
                        destination=head*head_dim+within if within<head_dim else gate0+head*head_dim+within-head_dim
                    else:
                        destination=source_row+(query if member=='k_proj' else query+key if member=='v_proj' else 0)
                    b[destination,column*rank:(column+1)*rank]=original[source_row]
            for expected in (a,b):
                payload=expected.tobytes()
                require(raw_pair[off:off+len(payload)]==payload,'converted factor bytes differ from independent source oracle')
                off+=len(payload); coefficients+=expected.size
            blocks_checked+=1
    require(off==len(raw_pair),'trailing/truncated pair data')

    cc=host.find_compiler(None); compile_args=[cc,'cc'] if host.is_zig(cc) else [cc]
    sources=['tests/import_lora_consumer.c','chat/lora.c','chat/sha256.c','chat/api_proto.c']
    exe=out/('consumer.exe' if os.name=='nt' else 'consumer')
    compile_args += ['-std=c99','-Wall','-Wextra','-I',ROOT/'chat',*[ROOT/p for p in sources]]
    if os.name!='nt': compile_args.append('-lm')
    command([*compile_args,'-o',exe],out/'compile.log')

    def consume(j, b, pattern, log, expected=0):
        args=[exe,j,b,'--index',index]
        if pattern: args.append('pattern')
        return command(args,log,expected)

    def expected_values(layer, cls, pattern, rounded=True):
        x=np.ones(hidden,dtype=np.float32) if not pattern else (np.arange(hidden,dtype=np.int32)%17-8).astype(np.float32)/8
        value=np.zeros(output_rows if cls==4 else hidden,dtype=np.float32)
        members=('q_proj','k_proj','v_proj') if cls==4 else ('o_proj',)
        for member in members:
            a=tensors[layer,member,'A']; b=tensors[layer,member,'B']*scale
            if rounded: a=a.astype(np.float16).astype(np.float32); b=b.astype(np.float16).astype(np.float32)
            delta=b@(a@x)
            if member=='q_proj':
                # Project in HF order first; scatter the resulting scalars per head, independently of importer B layout.
                for head in range(heads):
                    start=2*head*head_dim; destination=head*head_dim
                    value[destination:destination+head_dim]+=delta[start:start+head_dim]
                    value[gate0+destination:gate0+destination+head_dim]+=delta[start+head_dim:start+2*head_dim]
            else:
                offset=query if member=='k_proj' else query+key if member=='v_proj' else 0
                value[offset:offset+len(delta)]+=delta
        return value

    numerical=[]
    for pattern in (False,True):
        items=json.loads(consume(manifest,binary,pattern,out/f'consumer-{int(pattern)}.json').stdout)
        wanted={(layer,cls) for layer in full_layers for cls in (2,4)}
        require(len(items)==len(wanted) and {(i['layer'],i['class']) for i in items}==wanted, 'missing/duplicate C plan slot')
        max_abs=0.; diff2=norm2=quant2=original2=0.; quant_max=0.; values=0
        gate_nonzero=0
        for item in items:
            layer,cls=item['layer'],item['class']
            expected=expected_values(layer,cls,pattern)
            observed=np.array(item['values'],dtype=np.float32)
            require(observed.shape==expected.shape and np.isfinite(observed).all(), 'invalid C output shape/value')
            np.testing.assert_allclose(observed,expected,rtol=2e-4,atol=1e-7)
            original=expected_values(layer,cls,pattern,rounded=False)
            diff=observed.astype(np.float64)-expected; quant=expected.astype(np.float64)-original
            max_abs=max(max_abs,float(np.max(np.abs(diff)))); diff2+=float(diff@diff)
            norm2+=float(expected.astype(np.float64)@expected.astype(np.float64))
            quant2+=float(quant@quant); original2+=float(original.astype(np.float64)@original.astype(np.float64))
            quant_max=max(quant_max,float(np.max(np.abs(quant)))); values+=len(expected)
            if cls==4: gate_nonzero+=int(np.count_nonzero(expected[gate0:]))
        numerical.append(dict(input='periodic signed' if pattern else 'ones',slots=len(items),values=values,
                              max_abs_C_vs_fp16=max_abs,relative_l2_C_vs_fp16=float(np.sqrt(diff2/max(norm2,1e-30))),
                              max_abs_fp16_vs_source=quant_max,relative_l2_fp16_vs_source=float(np.sqrt(quant2/max(original2,1e-30))),
                              nonzero_gate_outputs=gate_nonzero,rtol=2e-4,atol=1e-7))

    negative=out/'negative'; negative.mkdir(exist_ok=True)
    def write_negative(label, raw_binary, obj):
        obj=copy.deepcopy(obj); obj['name']=label; obj['sha256']=hashlib.sha256(raw_binary).hexdigest()
        j=negative/f'{label}.lora.json'; b=negative/f'{label}.lora.bin'
        j.write_text(json.dumps(obj),encoding='utf-8'); b.write_bytes(raw_binary)
        return j,b

    bad=copy.deepcopy(converted); bad['fingerprint']['vocab']=converted['source_model']['source_vocab']
    j,b=write_negative('wrong-runtime-vocab',binary.read_bytes(),bad)
    result=consume(j,b,False,out/'negative-runtime.log',4)
    require('fingerprint mismatch on vocab' in result.stderr and 'allocations=0' in result.stderr, 'wrong runtime vocab reached allocation')

    raw_binary=bytearray(binary.read_bytes()); swapped=bytearray(raw_binary); off=16
    for target in converted['targets']:
        _,rows,r,blocks=struct.unpack_from('<IIII',raw_binary,off+24)
        off+=40
        for _ in range(blocks):
            if target['module']=='wqkv':
                start=off+4+2*r*hidden+2*gate0*r
                raw_binary[start:start+2*query*r]=bytes(2*query*r)
                start=off+4+2*r*hidden; head_bytes=2*head_dim*r
                first=bytes(swapped[start:start+head_bytes])
                swapped[start:start+head_bytes]=swapped[start+head_bytes:start+2*head_bytes]
                swapped[start+head_bytes:start+2*head_bytes]=first
            off+=4+2*r*hidden+2*rows*r
    require(off==len(raw_binary), 'negative control parser disagrees with pair size')
    j,b=write_negative('gate-omitted',raw_binary,converted)
    items=json.loads(consume(j,b,True,out/'negative-gate.json').stdout)
    gate_mismatches=sum(int(not np.allclose(item['values'],expected_values(item['layer'],item['class'],True),rtol=2e-4,atol=1e-7))
                        for item in items if item['class']==4)
    require(gate_mismatches==len(full_layers), 'numerical oracle failed to detect omitted gate')
    j,b=write_negative('wrong-head-order',swapped,converted)
    items=json.loads(consume(j,b,True,out/'negative-head-order.json').stdout)
    head_mismatches=sum(int(not np.allclose(item['values'],expected_values(item['layer'],item['class'],True),rtol=2e-4,atol=1e-7))
                        for item in items if item['class']==4)
    require(head_mismatches==len(full_layers), 'numerical oracle failed to detect incorrect head order')

    for path,expected in inputs.items(): require(digest(path)==expected, f'input changed: {path.name}')
    report=dict(date=datetime.now(timezone(timedelta(hours=-7))).isoformat(),
                baseline_head=subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip(),
                outcome='host import/check/C staging/activation/reference delta PASS',
                input_provenance=source_receipt,inputs_unchanged=True,weights=weights_info,
                model_index_sha256=digest(index),manifest=converted,binary_sha256=digest(binary),manifest_sha256=digest(manifest),
                exact_factors=dict(blocks=blocks_checked,coefficients=coefficients,all_bytes_equal=True),
                source_hashes={p:digest(ROOT/p) for p in [*sources,'pc/import_lora.py','tests/validate_real_peft.py']},
                consumer_sha256=digest(exe),numerical=numerical,
                negative_controls=dict(wrong_runtime_vocab='rejected before allocation',
                                       gate_omitted=dict(c_activation='accepted structurally',oracle_mismatches=gate_mismatches),
                                       wrong_head_order=dict(c_activation='accepted structurally',oracle_mismatches=head_mismatches)),
                limits=['host reference only; no HF forward/quality or GPU equivalence',
                        'no training-weight revision or tokenizer/template equality proven',
                        'no console access/deployment; PS4 Gates unchanged',
                        '64 MiB budget is a host policy; available console arena not measured'])
    (out/'validation.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print(json.dumps(dict(outcome=report['outcome'],bytes=converted['size_bytes'],sha256=report['binary_sha256'],exact_factors=report['exact_factors'],numerical=numerical,
                          negative_controls=report['negative_controls']),indent=2))


if __name__=='__main__':
    main()

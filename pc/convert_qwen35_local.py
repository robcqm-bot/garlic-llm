#!/usr/bin/env python3
"""Bounded NumPy-only Qwen3.5 -> existing native Q4i index. No cloud calls."""
from __future__ import annotations
import argparse
import hashlib
import json
import math
import mmap
import os
from pathlib import Path
import struct

import numpy as np
from q4 import quantize_q4, interleave_q4
from lora_census_scanner import fingerprint_from_index
from import_lora import index_source

HEADER_CAP = 4 << 20
FLOAT_DTYPES = {"BF16": ("<u2",2), "F16": ("<f2",2), "F32": ("<f4",4)}


def file_sha(path):
    h=hashlib.sha256()
    with Path(path).open("rb") as f:
        for block in iter(lambda:f.read(4<<20),b""):
            h.update(block)
    return h.hexdigest()


def unique(pairs):
    result={}
    for key,value in pairs:
        if key in result:
            raise ValueError("duplicate JSON field")
        result[key]=value
    return result


class TensorSource:
    def __init__(self, folder, expected_files):
        self.folder=Path(folder)
        self.files={}
        self.tensors={}
        self.verified=[]
        try:
            for item in expected_files:
                name=item["path"]
                if Path(name).name!=name or not name.endswith(".safetensors"):
                    raise ValueError("invalid source filename")
                path=self.folder/name
                if path.stat().st_size!=item["bytes"] or file_sha(path)!=item["sha256"]:
                    raise ValueError("source size/hash mismatch: "+name)
                f=path.open("rb")
                try:
                    raw=f.read(8)
                    if len(raw)!=8:
                        raise ValueError("truncated safetensors prefix")
                    n=struct.unpack("<Q",raw)[0]
                    if not 1<=n<=HEADER_CAP or n>item["bytes"]-8:
                        raise ValueError("safetensors header cap")
                    header=json.loads(f.read(n),object_pairs_hook=unique)
                    start=8+n
                    intervals=[]
                    entries={}
                    for key,t in header.items():
                        if key=="__metadata__":
                            continue
                        shape=t["shape"];lo,hi=t["data_offsets"]
                        if (not isinstance(shape,list) or any(type(d) is not int or d<0 for d in shape) or
                            type(lo) is not int or type(hi) is not int or not 0<=lo<=hi<=item["bytes"]-start):
                            raise ValueError("invalid tensor span")
                        if t["dtype"] not in FLOAT_DTYPES:
                            raise ValueError("unsupported source dtype")
                        if math.prod(shape)*FLOAT_DTYPES[t["dtype"]][1]!=hi-lo:
                            raise ValueError("tensor shape/byte mismatch")
                        if key in self.tensors:
                            raise ValueError("duplicate tensor across shards")
                        entries[key]=(t["dtype"],tuple(shape),start+lo)
                        if hi>lo:
                            intervals.append((lo,hi))
                    intervals.sort()
                    if any(intervals[i][0]<intervals[i-1][1] for i in range(1,len(intervals))):
                        raise ValueError("overlapping tensor spans")
                    mm=mmap.mmap(f.fileno(),0,access=mmap.ACCESS_READ)
                    self.files[name]=(f,mm)
                    for key,info in entries.items():
                        self.tensors[key]=(name,*info)
                    self.verified.append(dict(item))
                except BaseException:
                    f.close()
                    raise
        except BaseException:
            self.close()
            raise

    def close(self):
        for f,mm in self.files.values():
            mm.close();f.close()
        self.files.clear()

    def shape(self,name):
        return self.tensors[name][2]

    def _array(self,name):
        filename,dtype,shape,offset=self.tensors[name]
        return np.frombuffer(self.files[filename][1],dtype=FLOAT_DTYPES[dtype][0],
                             count=math.prod(shape),offset=offset).reshape(shape)

    def _float(self,name,value):
        if self.tensors[name][1]=="BF16":
            result=(value.astype(np.uint32)<<16).view(np.float32)
        else:
            result=value.astype(np.float32,copy=True)
        if not np.isfinite(result).all():
            raise ValueError("nonfinite source tensor")
        return result

    def rows(self,name,indices):
        # Advanced indexing copies only this tile, never the embedding matrix.
        return self._float(name,self._array(name)[indices])

    def small(self,name):
        if math.prod(self.shape(name))*4>1<<20:
            raise ValueError("non-matrix tensor exceeds bounded buffer")
        return self._float(name,self._array(name))


def make_plan(config,index_path):
    cfg=config.get("text_config",config)
    fp=fingerprint_from_index(Path(index_path),base="Qwen/Qwen3.5-4B",arena_budget_bytes=64<<20,variant="4b")
    index_source(index_path,fp)
    for key,field in [("num_hidden_layers","layers"),("hidden_size","hidden"),("intermediate_size","inter"),
                      ("num_attention_heads","heads"),("num_key_value_heads","kv_heads"),("head_dim","head_dim"),
                      ("vocab_size","vocab"),*( (k,k) for k in ("linear_num_key_heads","linear_num_value_heads","linear_key_head_dim","linear_value_head_dim"))]:
        if cfg.get(key)!=fp[field]:
            raise ValueError("config/index mismatch: "+key)
    if (cfg.get("tie_word_embeddings") is not True or cfg.get("attn_output_gate") is not True or
        cfg.get("linear_conv_kernel_dim")!=4 or cfg.get("hidden_act")!="silu" or cfg.get("attention_bias") is not False):
        raise ValueError("unsupported embedding/gate/convolution policy")
    raw=Path(index_path).read_bytes()
    if struct.unpack_from("<I",raw,220)[0]!=0:
        raise ValueError("only untrimmed native 4B index supported")
    rope=cfg.get("rope_parameters",{})
    if (rope.get("rope_type")!="default" or fp["head_dim"]*rope.get("partial_rotary_factor",0)!=fp["rope_dim"] or
        np.float32(rope.get("rope_theta",0))!=struct.unpack_from("<f",raw,48)[0] or
        np.float32(cfg.get("rms_norm_eps",0))!=struct.unpack_from("<f",raw,44)[0]):
        raise ValueError("RoPE or normalization mismatch")
    count=struct.unpack_from("<I",raw,188)[0]
    records=[struct.unpack_from("<QQIIQI",raw,224+i*36) for i in range(count)]
    h=fp["hidden"];inter=fp["inter"];hd=fp["head_dim"];hq=fp["heads"]*hd;hk=fp["kv_heads"]*hd
    kd=cfg["linear_num_key_heads"]*cfg["linear_key_head_dim"]
    vd=cfg["linear_num_value_heads"]*cfg["linear_value_head_dim"];nv=cfg["linear_num_value_heads"]
    jobs=[];prefix="model.language_model."

    def part(name,shape,mode="plain"):
        return {"name":name,"shape":tuple(shape),"mode":mode,"rows":hq if mode!="plain" else shape[0]}

    def add(key,parts,transform=None):
        record=records[len(jobs)];off,size,rows,cols,scales,fmt=record
        if off%256:
            raise ValueError("unaligned native tensor")
        if transform is None:
            if fmt!=3 or rows%64 or cols%32 or sum(p["rows"] for p in parts)!=rows:
                raise ValueError("unsupported native Q4i shape: "+key)
            if any(p["shape"][1:]!=(cols,) for p in parts) or scales!=rows*cols//2 or size!=scales+rows*(cols//32)*2:
                raise ValueError("native Q4i byte geometry mismatch")
        else:
            if fmt or len(parts)!=1 or math.prod(parts[0]["shape"])*4!=size or rows or cols or scales:
                raise ValueError("native FP32 shape mismatch: "+key)
        jobs.append({"key":key,"record":record,"parts":parts,"transform":transform})

    add("embed",[part(prefix+"embed_tokens.weight",(fp["vocab"],h))])
    add("final_norm",[part(prefix+"norm.weight",(h,))],"one_plus")
    types=cfg.get("layer_types")
    if not isinstance(types,list) or len(types)!=fp["layers"]:
        raise ValueError("layer_types missing")
    for i,kind in enumerate(types):
        full=bool(fp["full_mask"]>>i&1)
        if kind!=("full_attention" if full else "linear_attention"):
            raise ValueError("layer kind disagrees with native mask")
        p=prefix+f"layers.{i}."
        add(f"{i}.attn_norm",[part(p+"input_layernorm.weight",(h,))],"one_plus")
        add(f"{i}.mlp_norm",[part(p+"post_attention_layernorm.weight",(h,))],"one_plus")
        if full:
            a=p+"self_attn."
            add(f"{i}.q_norm",[part(a+"q_norm.weight",(hd,))],"one_plus")
            add(f"{i}.k_norm",[part(a+"k_norm.weight",(hd,))],"one_plus")
            q=part(a+"q_proj.weight",(2*hq,h),"query")
            gate=part(a+"q_proj.weight",(2*hq,h),"gate")
            add(f"{i}.wqkv",[q,part(a+"k_proj.weight",(hk,h)),part(a+"v_proj.weight",(hk,h)),gate])
            add(f"{i}.wo",[part(a+"o_proj.weight",(h,hq))])
        else:
            a=p+"linear_attn."
            add(f"{i}.w_in",[part(a+"in_proj_qkv.weight",(2*kd+vd,h)),part(a+"in_proj_z.weight",(vd,h)),
                                 part(a+"in_proj_b.weight",(nv,h)),part(a+"in_proj_a.weight",(nv,h))])
            add(f"{i}.conv",[part(a+"conv1d.weight",(2*kd+vd,1,4))],"copy")
            add(f"{i}.A",[part(a+"A_log",(nv,))],"negative_exp")
            add(f"{i}.dt_bias",[part(a+"dt_bias",(nv,))],"copy")
            add(f"{i}.gnorm",[part(a+"norm.weight",(cfg["linear_value_head_dim"],))],"copy")
            add(f"{i}.wout",[part(a+"out_proj.weight",(h,vd))])
        add(f"{i}.wgu",[part(p+"mlp.gate_proj.weight",(inter,h)),part(p+"mlp.up_proj.weight",(inter,h))])
        add(f"{i}.wdown",[part(p+"mlp.down_proj.weight",(h,inter))])
    if len(jobs)!=len(records):
        raise ValueError("native tensor count mismatch")
    return jobs,struct.unpack_from("<Q",raw,180)[0],hd


def tile(source,parts,start,count,hd):
    arrays=[];offset=0;remaining=count
    for p in parts:
        available=p["rows"]
        if start>=offset+available:
            offset+=available;continue
        local=max(0,start-offset);take=min(available-local,remaining)
        indices=np.arange(local,local+take)
        if p["mode"] in ("query","gate"):
            indices=(indices//hd)*(2*hd)+indices%hd+(hd if p["mode"]=="gate" else 0)
        arrays.append(source.rows(p["name"],indices));remaining-=take
        if not remaining:
            break
        offset+=available;start=offset
    if remaining:
        raise ValueError("incomplete source row tile")
    return np.concatenate(arrays,axis=0) if len(arrays)>1 else arrays[0]


def convert(source,config,index_path,output,progress=lambda _:None):
    output=Path(output);partial=output.with_name(output.name+".part")
    if output.exists() or partial.exists():
        raise FileExistsError("output or temporary artifact already exists")
    jobs,total,hd=make_plan(config,index_path)
    for job in jobs:
        for p in job["parts"]:
            if source.shape(p["name"])!=p["shape"]:
                raise ValueError("source tensor shape mismatch: "+p["name"])
    output.parent.mkdir(parents=True,exist_ok=True)
    created=False
    try:
        with partial.open("xb") as f:
            created=True;f.truncate(total)
            for job in jobs:
                off,size,rows,cols,scales,fmt=job["record"]
                if fmt==3:
                    for row in range(0,rows,64):
                        values=tile(source,job["parts"],row,64,hd)
                        packed,d=quantize_q4(values)
                        if not np.isfinite(d).all():
                            raise ValueError("quantization scale overflow")
                        nib,sc=interleave_q4(packed,d)
                        f.seek(off+row*cols//2);f.write(nib)
                        f.seek(off+scales+row*(cols//32)*2);f.write(sc)
                else:
                    values=source.small(job["parts"][0]["name"])
                    if job["transform"]=="one_plus":values=np.float32(1)+values
                    if job["transform"]=="negative_exp":
                        with np.errstate(over="ignore"):values=-np.exp(values)
                    if not np.isfinite(values).all():raise ValueError("nonfinite FP32 transform")
                    data=np.ascontiguousarray(values,dtype="<f4").tobytes()
                    if len(data)!=size:raise ValueError("transformed byte length mismatch")
                    f.seek(off);f.write(data)
                progress(job["key"])
            f.flush();os.fsync(f.fileno())
        if partial.stat().st_size!=total:raise ValueError("output length mismatch")
        result={"bytes":total,"sha256":file_sha(partial),"tensors":len(jobs),
                "index_sha256":file_sha(index_path),"source_files":source.verified,"row_tile":64,"complete":True}
        if output.exists():raise FileExistsError("output appeared during conversion")
        partial.rename(output)
        return result
    except BaseException:
        if created and partial.exists():partial.unlink()
        raise


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source",type=Path,required=True)
    parser.add_argument("--plan",type=Path,required=True,help="pinned source file bytes/SHA256 manifest")
    parser.add_argument("--index",type=Path,required=True)
    parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--receipt",type=Path,required=True)
    args=parser.parse_args()
    if args.receipt.resolve() in {args.output.resolve(),args.output.with_name(args.output.name+".part").resolve()}:
        parser.error("receipt and model paths must be distinct")
    if args.receipt.exists():
        parser.error("use a fresh receipt path; existing evidence is preserved")
    plan=json.loads(args.plan.read_text(encoding="utf-8"))
    config=json.loads((args.source/"config.json").read_text(encoding="utf-8"))
    args.receipt.parent.mkdir(parents=True,exist_ok=True)
    source=None
    try:
        args.receipt.write_text(json.dumps({"complete":False,"stage":"source_verification"})+"\n",encoding="utf-8")
        source=TensorSource(args.source,plan["files"])
        result=convert(source,config,args.index,args.output,lambda key:print("converted",key,flush=True))
    except BaseException as exc:
        args.receipt.write_text(json.dumps({"complete":False,"error":type(exc).__name__})+"\n",encoding="utf-8")
        raise
    finally:
        if source is not None:source.close()
    args.receipt.write_text(json.dumps(result,indent=2)+"\n",encoding="utf-8")
    print(json.dumps(result))
    return 0


if __name__=="__main__":
    raise SystemExit(main())

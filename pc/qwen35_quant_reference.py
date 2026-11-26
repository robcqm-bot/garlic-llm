"""Independent Transformers CPU forward over existing PS4 quantized weights, streamed by rows.

This checks a dequantized FP32 path, not exact GPU Q8-activation/TurboQuant arithmetic.
It downloads nothing and never allocates all dequantized 9B weights at once.
"""
import argparse
import json
import math
from pathlib import Path
import struct
import sys
import time
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
import numpy as np
from pc.swar_weights import from_q4s,from_q3s


class Weights:
    def __init__(self,index,weights):
        raw=Path(index).read_bytes()
        if raw[:4]!=b'PMQ5':raise ValueError('PMQ5 required')
        h=struct.unpack_from('<10I',raw,4);self.layers,self.hidden,self.inter,self.heads,self.kv,self.hd,self.vocab=h[:7]
        self.mask=struct.unpack_from('<I',raw,212)[0]
        count=struct.unpack_from('<I',raw,188)[0]
        if len(raw)!=224+36*count:raise ValueError('record size mismatch')
        records=[struct.unpack_from('<QQIIQI',raw,224+36*i) for i in range(count)]
        names=['embed','final_norm']
        for i in range(self.layers):
            middle=['q_norm','k_norm','wqkv','wo'] if self.mask>>i&1 else ['w_in','conv','A','dt_bias','gnorm','wout']
            names += [str(i)+'.'+x for x in ['attn_norm','mlp_norm']+middle+['wgu','wdown']]
        names+=['lm_head','ids']
        if len(names)!=len(records):raise ValueError('untied trimmed9B layout required')
        self.t=dict(zip(names,records));self.blob=np.memmap(weights,dtype=np.uint8,mode='r')
        for offset,size,*rest in records:
            if offset+size>self.blob.size:raise ValueError('tensor outside file')

    def small(self,name):
        o,n,*_=self.t[name];return np.frombuffer(self.blob[o:o+n],dtype='<f4').copy()

    def rows(self,name,first,last):
        o,size,rows,cols,sc,fmt=self.t[name]
        if not 0<=first<last<=rows:raise ValueError('row range')
        if fmt==4:
            stride=cols//2+cols//16;b=self.blob[o+first*stride:o+last*stride].reshape(last-first,stride)
            packed=b[:,:cols//2].reshape(last-first,cols//32,16)
            q=np.concatenate([packed&15,packed>>4],axis=2)
            d=np.ascontiguousarray(b[:,cols//2:]).view('<f2').reshape(last-first,cols//32)
            return ((q.astype(np.float32)-8)*d[:,:,None]).reshape(last-first,cols)
        if fmt not in (6,8):raise ValueError('unsupported quantization')
        a=first//128*128;z=(last+127)//128*128;bits=4 if fmt==6 else 3
        start=o+a*cols*bits//8;end=o+z*cols*bits//8
        scales=self.blob[o+sc+a*cols//16:o+sc+z*cols//16]
        q,d=(from_q4s if fmt==6 else from_q3s)(self.blob[start:end],scales,z-a,cols)
        return ((q.astype(np.float32)-(8 if fmt==6 else 4)).reshape(z-a,cols//32,32)*d.astype(np.float32)[:,:,None]).reshape(z-a,cols)[first-a:last-a]


def build_reference(w,cfg):
    import torch
    from torch import nn
    from transformers.models.qwen3_5 import modeling_qwen3_5 as hf
    from transformers.models.qwen3_5.configuration_qwen3_5 import Qwen3_5TextConfig
    cfg=Qwen3_5TextConfig(**cfg);cfg._attn_implementation='eager';cfg.tie_word_embeddings=False
    if (cfg.hidden_size,cfg.num_hidden_layers,cfg.intermediate_size)!=(w.hidden,w.layers,w.inter):raise ValueError('config/index mismatch')
    with torch.device('meta'):model=hf.Qwen3_5ForCausalLM(cfg)
    class Linear(nn.Module):
        def __init__(self,name,start=0,end=None):
            super().__init__();self.name=name;self.start=start;self.end=end or w.t[name][2];self.out_features=self.end-start;self.in_features=w.t[name][3]
        def forward(self,x):
            result=torch.empty(*x.shape[:-1],self.out_features,dtype=torch.float32,device='cpu')
            for first in range(self.start,self.end,256):
                last=min(first+256,self.end);weight=torch.from_numpy(w.rows(self.name,first,last))
                result[...,first-self.start:last-self.start]=torch.nn.functional.linear(x.float(),weight)
            return result
    class Embed(nn.Module):
        def forward(self,ids):return torch.from_numpy(np.stack([w.rows('embed',int(i),int(i)+1)[0] for i in ids.reshape(-1).tolist()])).reshape(*ids.shape,w.hidden)
    class QueryGate(nn.Module):
        def __init__(self,name):super().__init__();self.query=Linear(name,0,w.heads*w.hd);self.gate=Linear(name,w.heads*w.hd+2*w.kv*w.hd)
        def forward(self,x):
            q=self.query(x).reshape(*x.shape[:-1],w.heads,w.hd);g=self.gate(x).reshape_as(q)
            return torch.cat([q,g],dim=-1).reshape(*x.shape[:-1],2*w.heads*w.hd)
    class Head(nn.Module):
        def __init__(self):
            super().__init__();self.linear=Linear('lm_head',0,w.vocab)
            o,n,*_=w.t['ids'];self.ids=torch.from_numpy(np.frombuffer(w.blob[o:o+n],dtype='<u4').astype(np.int64))
        def forward(self,x):
            y=self.linear(x);out=torch.full((*x.shape[:-1],cfg.vocab_size),float('-inf'))
            out[...,self.ids]=y;return out
    def parameter(module,key,value):setattr(module,key,nn.Parameter(torch.from_numpy(np.asarray(value,dtype=np.float32).copy()),requires_grad=False))
    model.model.embed_tokens=Embed();parameter(model.model.norm,'weight',w.small('final_norm')-1)
    model.model.rotary_emb=hf.Qwen3_5TextRotaryEmbedding(cfg)
    for i,layer in enumerate(model.model.layers):
        prefix=str(i)+'.';parameter(layer.input_layernorm,'weight',w.small(prefix+'attn_norm')-1);parameter(layer.post_attention_layernorm,'weight',w.small(prefix+'mlp_norm')-1)
        layer.mlp.gate_proj=Linear(prefix+'wgu',0,w.inter);layer.mlp.up_proj=Linear(prefix+'wgu',w.inter,2*w.inter);layer.mlp.down_proj=Linear(prefix+'wdown')
        if w.mask>>i&1:
            a=layer.self_attn;parameter(a.q_norm,'weight',w.small(prefix+'q_norm')-1);parameter(a.k_norm,'weight',w.small(prefix+'k_norm')-1)
            q=w.heads*w.hd;k=w.kv*w.hd;a.q_proj=QueryGate(prefix+'wqkv');a.k_proj=Linear(prefix+'wqkv',q,q+k);a.v_proj=Linear(prefix+'wqkv',q+k,q+2*k);a.o_proj=Linear(prefix+'wo')
        else:
            a=layer.linear_attn;k=cfg.linear_num_key_heads*cfg.linear_key_head_dim;v=cfg.linear_num_value_heads*cfg.linear_value_head_dim;end=2*k+v
            a.in_proj_qkv=Linear(prefix+'w_in',0,end);a.in_proj_z=Linear(prefix+'w_in',end,end+v)
            a.in_proj_b=Linear(prefix+'w_in',end+v,end+v+cfg.linear_num_value_heads);a.in_proj_a=Linear(prefix+'w_in',end+v+cfg.linear_num_value_heads,end+v+2*cfg.linear_num_value_heads)
            parameter(a.conv1d,'weight',w.small(prefix+'conv').reshape(end,1,cfg.linear_conv_kernel_dim));parameter(a,'A_log',np.log(-w.small(prefix+'A')));parameter(a,'dt_bias',w.small(prefix+'dt_bias'));parameter(a.norm,'weight',w.small(prefix+'gnorm'));a.out_proj=Linear(prefix+'wout')
    model.lm_head=Head();model.eval()
    if any(p.device.type=='meta' for p in model.parameters()):raise ValueError('unbound meta parameter')
    return model


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ['index','weights','config','ids','out']:p.add_argument('--'+k,type=Path,required=True)
    a=p.parse_args()
    if a.out.exists():raise FileExistsError('preserve reference evidence')
    import torch
    torch.set_num_threads(4);started=time.monotonic();w=Weights(a.index,a.weights);cfg=json.loads(a.config.read_text(encoding='utf-8'))['text_config'];model=build_reference(w,cfg)
    ids=json.loads(a.ids.read_text(encoding='utf-8'))
    for i,layer in enumerate(model.model.layers):layer.register_forward_hook(lambda m,x,y,i=i:print('layer',i,flush=True))
    with torch.inference_mode():out=model(torch.tensor([ids]),use_cache=False,logits_to_keep=1).logits[0,-1]
    values,indices=out.topk(20)
    result={'kind':'streamed_transformers_dequantized_fp32_reference','ids':ids,'top_ids':indices.tolist(),'top_logits':values.tolist(),'wall_seconds':time.monotonic()-started,'limits':['Same recovered quantized weights, not originalBF16','Does not reproduce GPU activationQ8 or TurboQuant arithmetic','A newly implemented loader needs independent validation before blaming a parity mismatch']}
    a.out.write_text(json.dumps(result,indent=2),encoding='utf-8');print(json.dumps(result))


if __name__=='__main__':main()

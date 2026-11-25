import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import numpy as np

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"pc"))
import convert_qwen35_local as c
from q4 import quantize_q4,interleave_q4


class ConverterTests(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory();self.addCleanup(self.tmp.cleanup)
        self.root=Path(self.tmp.name);self.source=self.root/"source";self.source.mkdir()
        self.cfg={"num_hidden_layers":2,"hidden_size":64,"intermediate_size":64,
                  "num_attention_heads":2,"num_key_value_heads":1,"head_dim":64,"vocab_size":128,
                  "linear_num_key_heads":1,"linear_num_value_heads":16,
                  "linear_key_head_dim":16,"linear_value_head_dim":2,
                  "linear_conv_kernel_dim":4,"attn_output_gate":True,"tie_word_embeddings":True,
                  "hidden_act":"silu","attention_bias":False,"rms_norm_eps":1e-6,
                  "rope_parameters":{"rope_type":"default","rope_theta":10000,"partial_rotary_factor":.25},
                  "layer_types":["linear_attention","full_attention"]}
        self.weights={};rng=np.random.default_rng(73);P="model.language_model."
        def add(name,shape):
            x=(rng.standard_normal(shape)*.1).astype("<f4")
            # Source BF16 roundtrip, independent of the mmap reader.
            bits=(x.view("<u4")>>16).astype("<u2")
            self.weights[name]=(bits.astype("<u4")<<16).view("<f4")
        add(P+"embed_tokens.weight",(128,64));self.weights[P+"embed_tokens.weight"][0]=0
        add(P+"norm.weight",(64,))
        for i in range(2):
            p=P+f"layers.{i}.";add(p+"input_layernorm.weight",(64,));add(p+"post_attention_layernorm.weight",(64,))
            if i==0:
                a=p+"linear_attn."
                for key,shape in [("in_proj_qkv.weight",(64,64)),("in_proj_z.weight",(32,64)),
                                  ("in_proj_b.weight",(16,64)),("in_proj_a.weight",(16,64)),
                                  ("conv1d.weight",(64,1,4)),("A_log",(16,)),("dt_bias",(16,)),
                                  ("norm.weight",(2,)),("out_proj.weight",(64,32))]:add(a+key,shape)
            else:
                a=p+"self_attn."
                for key,shape in [("q_norm.weight",(64,)),("k_norm.weight",(64,)),("q_proj.weight",(256,64)),
                                  ("k_proj.weight",(64,64)),("v_proj.weight",(64,64)),("o_proj.weight",(64,128))]:add(a+key,shape)
            for key,shape in [("gate_proj.weight",(64,64)),("up_proj.weight",(64,64)),("down_proj.weight",(64,64))]:add(p+"mlp."+key,shape)
        # Independent whole-matrix reference, matching the documented Modal route.
        jobs=[]
        def q(key,value):jobs.append((key,value,True))
        def f(key,value):jobs.append((key,value,False))
        w=self.weights;q("embed",w[P+"embed_tokens.weight"]);f("final_norm",1+w[P+"norm.weight"])
        for i in range(2):
            p=P+f"layers.{i}.";f(f"{i}.attn_norm",1+w[p+"input_layernorm.weight"]);f(f"{i}.mlp_norm",1+w[p+"post_attention_layernorm.weight"])
            if i==0:
                a=p+"linear_attn."
                q("0.w_in",np.concatenate([w[a+k] for k in ("in_proj_qkv.weight","in_proj_z.weight","in_proj_b.weight","in_proj_a.weight")]))
                f("0.conv",w[a+"conv1d.weight"]);f("0.A",-np.exp(w[a+"A_log"]))
                f("0.dt_bias",w[a+"dt_bias"]);f("0.gnorm",w[a+"norm.weight"]);q("0.wout",w[a+"out_proj.weight"])
            else:
                a=p+"self_attn.";f("1.q_norm",1+w[a+"q_norm.weight"]);f("1.k_norm",1+w[a+"k_norm.weight"])
                qg=w[a+"q_proj.weight"].reshape(2,2,64,64)
                q("1.wqkv",np.concatenate([qg[:,0].reshape(128,64),w[a+"k_proj.weight"],w[a+"v_proj.weight"],qg[:,1].reshape(128,64)]))
                q("1.wo",w[a+"o_proj.weight"])
            q(f"{i}.wgu",np.concatenate([w[p+"mlp.gate_proj.weight"],w[p+"mlp.up_proj.weight"]]));q(f"{i}.wdown",w[p+"mlp.down_proj.weight"])
        records=[];expected=bytearray()
        for key,value,quantized in jobs:
            expected.extend(bytes((-len(expected))%256));off=len(expected)
            if quantized:
                packed,scales=quantize_q4(value);nib,sc=interleave_q4(packed,scales);data=nib+sc
                rows,cols=value.shape;record=(off,len(data),rows,cols,len(nib),3)
            else:
                data=np.ascontiguousarray(value,dtype="<f4").tobytes();record=(off,len(data),0,0,0,0)
            expected.extend(data);records.append(record)
        header=struct.pack("<4s10I2f128sQI",b"PMQ5",2,64,64,2,1,64,128,8192,1,2,1e-6,10000,b"fixture.bin",len(expected),len(records))
        ext=struct.pack("<8I",1,16,16,2,16,2,3,0)
        self.index=self.root/"model.idx";self.index.write_bytes(header+ext+b"".join(struct.pack("<QQIIQI",*r) for r in records))
        self.expected=bytes(expected);self.write_source()

    def write_source(self):
        header={};payload=bytearray()
        for key,x in sorted(self.weights.items()):
            data=(x.view("<u4")>>16).astype("<u2").tobytes()
            header[key]={"dtype":"BF16","shape":list(x.shape),"data_offsets":[len(payload),len(payload)+len(data)]};payload.extend(data)
        encoded=json.dumps(header).encode();data=struct.pack("<Q",len(encoded))+encoded+payload
        path=self.source/"weights.safetensors";path.write_bytes(data)
        self.manifest=[{"path":path.name,"bytes":len(data),"sha256":hashlib.sha256(data).hexdigest()}]

    def test_streaming_matches_whole_matrix_reference(self):
        source=c.TensorSource(self.source,self.manifest)
        try:
            result=c.convert(source,self.cfg,self.index,self.root/"model.bin")
        finally:source.close()
        self.assertEqual((self.root/"model.bin").read_bytes(),self.expected)
        self.assertEqual(result["sha256"],hashlib.sha256(self.expected).hexdigest())
        self.assertEqual(result["tensors"],20)
        self.assertEqual(result["row_tile"],64)

    def test_refusals_before_output_and_no_clobber(self):
        source=c.TensorSource(self.source,self.manifest)
        try:
            out=self.root/"existing.bin";out.write_bytes(b"keep")
            with self.assertRaises(FileExistsError):c.convert(source,self.cfg,self.index,out)
            self.assertEqual(out.read_bytes(),b"keep")
            self.cfg["hidden_act"]="gelu"
            with self.assertRaises(ValueError):c.convert(source,self.cfg,self.index,self.root/"bad.bin")
            self.assertFalse((self.root/"bad.bin.part").exists())
        finally:source.close()
        self.manifest[0]["sha256"]="0"*64
        with self.assertRaises(ValueError):c.TensorSource(self.source,self.manifest)

    def test_late_failure_cleans_only_owned_partial(self):
        source=c.TensorSource(self.source,self.manifest)
        def fail(_):raise RuntimeError("injected post-write failure")
        try:
            with self.assertRaises(RuntimeError):c.convert(source,self.cfg,self.index,self.root/"failed.bin",fail)
            self.assertFalse((self.root/"failed.bin").exists())
            self.assertFalse((self.root/"failed.bin.part").exists())
        finally:source.close()

    def test_invalid_source_header(self):
        p=self.source/"weights.safetensors"
        # Hash-valid malicious source cannot bypass span checks.
        header={"a":{"dtype":"F32","shape":[1],"data_offsets":[0,4]},
                "b":{"dtype":"F32","shape":[1],"data_offsets":[0,4]}}
        raw=json.dumps(header).encode();p.write_bytes(struct.pack("<Q",len(raw))+raw+b"0000")
        manifest=[{"path":p.name,"bytes":p.stat().st_size,"sha256":c.file_sha(p)}]
        with self.assertRaises(ValueError):c.TensorSource(self.source,manifest)

    def test_f32_and_f16_readers(self):
        for dtype in ("F32","F16"):
            values=np.array([[1.25,-2],[3,.125]],dtype="<f4" if dtype=="F32" else "<f2")
            header={"x":{"dtype":dtype,"shape":[2,2],"data_offsets":[0,values.nbytes]}}
            raw=json.dumps(header).encode();p=self.source/(dtype+".safetensors")
            p.write_bytes(struct.pack("<Q",len(raw))+raw+values.tobytes())
            source=c.TensorSource(self.source,[{"path":p.name,"bytes":p.stat().st_size,"sha256":c.file_sha(p)}])
            try:np.testing.assert_array_equal(source.rows("x",[1,0]),values[[1,0]].astype(np.float32))
            finally:source.close()

    def test_cli_failure_receipt_and_preserved_evidence(self):
        (self.source/"config.json").write_text(json.dumps(self.cfg),encoding="utf-8")
        self.manifest[0]["sha256"]="0"*64
        plan=self.root/"plan.json";plan.write_text(json.dumps({"files":self.manifest}),encoding="utf-8")
        receipt=self.root/"receipt.json";out=self.root/"model.bin"
        cmd=[sys.executable,str(ROOT/"pc/convert_qwen35_local.py"),"--source",str(self.source),
             "--plan",str(plan),"--index",str(self.index),"--output",str(out),"--receipt",str(receipt)]
        result=subprocess.run(cmd,capture_output=True,timeout=15)
        self.assertNotEqual(result.returncode,0)
        self.assertFalse(json.loads(receipt.read_text())["complete"])
        self.assertFalse(out.exists())
        before=receipt.read_bytes()
        result=subprocess.run(cmd,capture_output=True,timeout=15)
        self.assertNotEqual(result.returncode,0)
        self.assertEqual(receipt.read_bytes(),before)


if __name__=="__main__":unittest.main()

"""Synthetic adapter -> real C consumer and numerical delta; never contacts a model service."""
import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import numpy as np

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'pc'))
import import_lora as importer
sys.path.insert(0,str(ROOT/'tests'))
import run as host

class ImportTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        (ROOT/'build').mkdir(exist_ok=True)
        cls.directory=tempfile.TemporaryDirectory(prefix='import-consumer-',dir=ROOT/'build'); cls.addClassCleanup(cls.directory.cleanup)
        cls.build=Path(cls.directory.name)
        cls.exe=cls.build/('consumer.exe' if os.name=='nt' else 'consumer')
        cc=host.find_compiler(None); command=[cc,'cc'] if host.is_zig(cc) else [cc]
        command += ['-std=c99','-Wall','-Wextra','-I',str(ROOT/'chat'),str(ROOT/'tests/import_lora_consumer.c'),
                    *[str(ROOT/p) for p in ('chat/lora.c','chat/sha256.c','chat/api_proto.c')]]
        if os.name!='nt': command+=['-lm']
        subprocess.run(command+['-o',str(cls.exe)],check=True,capture_output=True)

    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory(prefix='garlic-import-test-'); self.addCleanup(self.tmp.cleanup)
        self.root=Path(self.tmp.name); self.adapter=self.root/'adapter'; self.adapter.mkdir()
        self.fp=dict(base='fixture/base',arch='PMQ5',layers=2,hidden=8,inter=12,heads=2,kv_heads=1,
                     head_dim=4,vocab=32,rope_dim=4,full_mask=1,qkv=24,delta_in=16)
        self.cfg=dict(hidden_size=8,intermediate_size=12,num_attention_heads=2,num_key_value_heads=1,
                      head_dim=4,vocab_size=32,num_hidden_layers=2)
        self.fp_path=self.root/'fp.json'; self.fp_path.write_text(json.dumps(self.fp))
        (self.adapter/'base_config.json').write_text(json.dumps(self.cfg)); self.tensors={}

    def fixture(self,members):
        self.members=list(members); rank=2; rng=np.random.default_rng(17)
        self.config=dict(base_model_name_or_path=self.fp['base'],r=rank,lora_alpha=4,target_modules=self.members)
        for member in members:
            layers=[0] if member in ('q_proj','k_proj','v_proj','o_proj') else [1] if member in ('in_proj_qkvz','in_proj_ba','out_proj') else [0,1]
            rows={'q_proj':8,'k_proj':4,'v_proj':4,'gate_proj':12,'up_proj':12,'down_proj':8,
                  'o_proj':8,'out_proj':8,'in_proj_qkvz':10,'in_proj_ba':6}.get(member,8)
            cols=12 if member=='down_proj' else 8
            for layer in layers:
                for half,shape in (('A',(rank,cols)),('B',(rows,rank))):
                    name=f'base.model.layers.{layer}.projection.{member}.lora_{half}.weight'
                    self.tensors[name]=(rng.standard_normal(shape)*0.03).astype('<f2')
        self.write()

    def write(self):
        header={}; data=bytearray()
        for name,arr in self.tensors.items():
            raw=arr.tobytes(); header[name]=dict(dtype='F16',shape=list(arr.shape),data_offsets=[len(data),len(data)+len(raw)]); data+=raw
        raw=json.dumps(header).encode()
        (self.adapter/'adapter_model.safetensors').write_bytes(struct.pack('<Q',len(raw))+raw+data)
        (self.adapter/'adapter_config.json').write_text(json.dumps(self.config))

    def convert(self):
        with contextlib.redirect_stdout(io.StringIO()): return importer.convert(self.adapter,self.fp_path,self.root)

    def consumer(self):
        result=subprocess.run([str(self.exe),str(self.root/'adapter.lora.json'),str(self.root/'adapter.lora.bin'),str(self.fp['full_mask']),str(self.fp['delta_in'])],capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stderr)
        return json.loads(result.stdout)

    def test_fused_partial_and_whole_targets_match_c_math(self):
        groups=[['q_proj'],['k_proj','v_proj'],['gate_proj'],['up_proj'],
                ['q_proj','k_proj','v_proj','gate_proj','up_proj','down_proj','o_proj','out_proj','in_proj_qkvz','in_proj_ba']]
        for members in groups:
            with self.subTest(members=members):
                self.tensors={}; self.fixture(members); self.convert()
                manifest=json.loads((self.root/'adapter.lora.json').read_text()); mods=[t['module'] for t in manifest['targets']]
                self.assertEqual(len(mods),len(set(mods)))
                outputs=self.consumer()
                expected_slots=set()
                mapping={'q_proj':4,'k_proj':4,'v_proj':4,'gate_proj':0,'up_proj':0,'down_proj':1,'o_proj':2,'out_proj':3,'in_proj_qkvz':5,'in_proj_ba':5}
                for member in members:
                    layers=[0] if mapping[member] in (2,4) else [1] if mapping[member] in (3,5) else [0,1]
                    expected_slots.update((layer,mapping[member]) for layer in layers)
                self.assertEqual({(o['layer'],o['class']) for o in outputs},expected_slots)
                for item in outputs:
                    matrix=['wgu','wdown','wo','wout','wqkv','w_in'][item['class']]; layer=item['layer']
                    expected=np.zeros(len(item['values']),dtype=np.float32)
                    offsets={'q_proj':0,'k_proj':8,'v_proj':12,'gate_proj':0,'up_proj':12,'in_proj_qkvz':0,'in_proj_ba':10}
                    mapping={'q_proj':'wqkv','k_proj':'wqkv','v_proj':'wqkv','gate_proj':'wgu','up_proj':'wgu',
                             'down_proj':'wdown','o_proj':'wo','out_proj':'wout','in_proj_qkvz':'w_in','in_proj_ba':'w_in'}
                    for member in members:
                        if mapping[member]!=matrix: continue
                        prefix=f'base.model.layers.{layer}.projection.{member}.lora_'
                        if prefix+'A.weight' not in self.tensors: continue
                        a=self.tensors[prefix+'A.weight'].astype(np.float32)
                        b=(self.tensors[prefix+'B.weight'].astype(np.float32)*np.float32(2)).astype(np.float16).astype(np.float32)
                        value=b@(a@np.ones(a.shape[1],dtype=np.float32)); offset=offsets.get(member,0)
                        expected[offset:offset+len(value)]+=value
                    np.testing.assert_allclose(item['values'],expected,rtol=1e-5,atol=1e-7)

    def test_check_never_rewrites_binary_or_manifest(self):
        self.fixture(['down_proj']); self.convert()
        paths=[self.root/'adapter.lora.bin',self.root/'adapter.lora.json']
        for which in range(2):
            self.convert()
            if which==0: paths[0].write_bytes(paths[0].read_bytes()+b'corrupt')
            else:
                obj=json.loads(paths[1].read_text()); obj['sha256']='0'*64; paths[1].write_text(json.dumps(obj))
            before=[(p.read_bytes(),p.stat().st_mtime_ns) for p in paths]
            with contextlib.redirect_stdout(io.StringIO()): self.assertFalse(importer.do_check(self.adapter,'adapter',self.fp_path,self.root))
            self.assertEqual(before,[(p.read_bytes(),p.stat().st_mtime_ns) for p in paths])

    def test_fp16_limits(self):
        for value in (70000.,-70000.,float('nan'),float('inf')):
            with self.subTest(value=value),self.assertRaises(SystemExit): importer.to_fp16('x','F32',[1],struct.pack('<f',value))
        self.assertTrue(np.isfinite(np.frombuffer(importer.to_fp16('x','F32',[1],struct.pack('<f',65504.)),dtype='<f2')).all())

    def test_c_oracle_rejects_bad_padding_and_fingerprint(self):
        self.fixture(['down_proj'])
        for mutation in ('spaces','fingerprint'):
            self.convert(); binary=self.root/'adapter.lora.bin'; manifest=self.root/'adapter.lora.json'
            obj=json.loads(manifest.read_text())
            if mutation=='spaces':
                raw=bytearray(binary.read_bytes()); raw[16:40]=b'wdown'.ljust(24,b' '); binary.write_bytes(raw)
                obj['sha256']=hashlib.sha256(raw).hexdigest()
            else: obj['fingerprint']['hidden']=16
            manifest.write_text(json.dumps(obj))
            result=subprocess.run([str(self.exe),str(manifest),str(binary),'1','16'],capture_output=True,text=True)
            self.assertNotEqual(result.returncode,0,result.stdout)

    def test_config_and_tensor_rejections(self):
        self.fixture(['gate_proj']); path=self.adapter/'base_config.json'
        path.write_text('{}')
        with self.assertRaises(SystemExit): self.convert()
        path.write_text(json.dumps({'text_config':self.cfg})); self.convert(); self.consumer()
        for mutation in ('missing_b','one_dimensional','wrong_layer','bad_suffix','orphan_b'):
            self.tensors={}; self.fixture(['gate_proj']); names=list(self.tensors)
            if mutation=='missing_b': del self.tensors[names[1]]
            if mutation=='one_dimensional': self.tensors[names[0]]=self.tensors[names[0]].reshape(-1)
            if mutation=='wrong_layer': self.tensors[names[0].replace('layers.0.','layers.3.')]=self.tensors.pop(names[0])
            if mutation=='bad_suffix': self.tensors[names[0].replace('gate_proj.','foo_gate_proj.')]=self.tensors.pop(names[0])
            if mutation=='orphan_b': self.tensors[names[1].replace('layers.0.','layers.3.')]=self.tensors[names[1]]
            self.write()
            with self.subTest(mutation=mutation),self.assertRaises(SystemExit): self.convert()
        self.tensors={}; self.fixture(['o_proj']); name=next(iter(self.tensors)); self.tensors[name.replace('layers.0.','layers.1.')]=self.tensors.pop(name); self.write()
        with self.assertRaises(SystemExit): self.convert()
        self.tensors={}; self.fixture(['gate_proj'])
        for key,value in (('rope_dim',0),('layers',65),('full_mask',4),('delta_in',0)):
            original=dict(self.fp); self.fp[key]=value; self.fp_path.write_text(json.dumps(self.fp))
            cfg=dict(self.cfg); cfg['num_hidden_layers']=self.fp['layers']; (self.adapter/'base_config.json').write_text(json.dumps(cfg))
            with self.subTest(key=key),self.assertRaisesRegex(SystemExit,'fingerprint'): self.convert()
            self.fp=original; self.fp_path.write_text(json.dumps(self.fp)); (self.adapter/'base_config.json').write_text(json.dumps(self.cfg))
        (self.adapter/'adapter_config.json').write_text('[]')
        with self.assertRaises(SystemExit): self.convert()
        for modules in (['gate'],['in_proj_qkvz'],['in_proj_unknown']):
            with self.subTest(modules=modules),self.assertRaises(SystemExit):
                targets,refused=importer.map_targets(modules,self.fp)
                if refused: raise SystemExit(refused)

if __name__=='__main__': unittest.main()

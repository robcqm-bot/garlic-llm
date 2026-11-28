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
    def test_peft_selector_rejects_extra_tensors_and_skips_inactive_families(self):
        self.fixture(['o_proj','down_proj']);self.config['layers_to_transform']=[1]
        self.write()
        with self.assertRaisesRegex(SystemExit,'outside PEFT layer selector'):
            importer.build_pair(self.adapter,self.fp_path)
        self.tensors={k:v for k,v in self.tensors.items() if '.layers.1.' in k};self.write()
        _,binary,manifest=importer.build_pair(self.adapter,self.fp_path)
        self.assertEqual(struct.unpack_from('<I',binary,8)[0],1)
        self.assertEqual(manifest['targets'],[dict(module='wdown',row0=0,row1=8,rank=2,blocks=1)])
        self.config['layers_to_transform']=[True];self.write()
        with self.assertRaisesRegex(SystemExit,'PEFT layer selector'):
            importer.build_pair(self.adapter,self.fp_path)
    def test_real_4b_index_rectangular_output_projections(self):
        import lora_census_scanner as scanner
        fp=scanner.load_profiles()['4b']
        source=importer.index_source(ROOT/'chat/assets_4b/model.idx',fp)
        self.assertEqual(source['nvh']*source['dv'],4096)
        self.assertEqual(importer.matrix_cols(fp,'wo'),4096)
        self.assertEqual(importer.matrix_cols(fp,'wout'),4096)

    def test_rectangular_projection_import_shapes(self):
        self.fp.update(heads=3,qkv=32,delta_in=20,linear_num_key_heads=1,
                       linear_num_value_heads=2,linear_key_head_dim=2,linear_value_head_dim=3)
        self.cfg.update(num_attention_heads=3,linear_num_key_heads=1,
                        linear_num_value_heads=2,linear_key_head_dim=2,linear_value_head_dim=3)
        self.fp_path.write_text(json.dumps(self.fp))
        (self.adapter/'base_config.json').write_text(json.dumps(self.cfg))
        self.fixture(['o_proj','out_proj'])
        for key,value in list(self.tensors.items()):
            if '.lora_A.' in key:
                cols=12 if '.o_proj.' in key else 6
                self.tensors[key]=np.arange(2*cols,dtype='<f2').reshape(2,cols)/32
        self.write()
        _,binary,_=importer.build_pair(self.adapter,self.fp_path)
        off=16
        for expected,cols in [('wo',12),('wout',6)]:
            module,row0,rows,rank,count=struct.unpack_from('<24s4I',binary,off);off+=40
            self.assertEqual(module.rstrip(b'\0').decode(),expected)
            self.assertEqual((row0,rows,rank,count),(0,8,2,1))
            off+=4
            a=np.frombuffer(binary,dtype='<f2',count=2*cols,offset=off).reshape(2,cols);off+=4*cols
            self.assertTrue(np.array_equal(a,np.arange(2*cols,dtype='<f2').reshape(2,cols)/32))
            off+=8*2*2
        self.assertEqual(off,len(binary))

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
            rows={'q_proj':16,'k_proj':4,'v_proj':4,'gate_proj':12,'up_proj':12,'down_proj':8,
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

    def consumer(self,pattern=False):
        args=[str(self.exe),str(self.root/'adapter.lora.json'),str(self.root/'adapter.lora.bin'),str(self.fp['full_mask']),str(self.fp['delta_in'])]
        if pattern: args.append('pattern')
        result=subprocess.run(args,capture_output=True,text=True)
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
                outputs=self.consumer(pattern=True)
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
                        x=(np.arange(a.shape[1],dtype=np.int32)%17-8).astype(np.float32)/8
                        value=b@(a@x); offset=offsets.get(member,0)
                        if member=='q_proj':
                            # Independent per-row oracle: the second half of each head is the gate.
                            for row,delta in enumerate(value):
                                head,within=divmod(row,8)
                                destination=head*4+within if within<4 else 16+head*4+within-4
                                expected[destination]+=delta
                        else:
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
        for mutation in ('spaces','fingerprint','source_vocab_as_runtime'):
            self.convert(); binary=self.root/'adapter.lora.bin'; manifest=self.root/'adapter.lora.json'
            obj=json.loads(manifest.read_text())
            if mutation=='spaces':
                raw=bytearray(binary.read_bytes()); raw[16:40]=b'wdown'.ljust(24,b' '); binary.write_bytes(raw)
                obj['sha256']=hashlib.sha256(raw).hexdigest()
            elif mutation=='fingerprint': obj['fingerprint']['hidden']=16
            else: obj['fingerprint']['vocab']=40
            manifest.write_text(json.dumps(obj))
            result=subprocess.run([str(self.exe),str(manifest),str(binary),'1','16'],capture_output=True,text=True)
            self.assertNotEqual(result.returncode,0,result.stdout)
            if mutation!='spaces': self.assertIn('allocations=0',result.stderr)

    def make_index(self):
        # Two real-shaped layer kinds and a padded output head; the source vocab differs from live ids.
        records=[]; gpu=1<<20
        records.append((gpu,160,40,8,0,4)); records.append((0,32,0,0,0,0))
        for full in (True,False):
            shapes=[(0,0),(0,0),(0,0),(0,0),(24,8),(8,8),(24,8),(8,12)] if full else [
                (0,0),(0,0),(16,8),(0,0),(0,0),(0,0),(0,0),(8,4),(24,8),(8,12)]
            for rows,cols in shapes: records.append((len(records)*4096,256,rows,cols,0,6))
        records.extend([(gpu-4096,512,128,8,0,6),(gpu+160,128,32,1,0,7)])
        header=struct.pack('<4s10I2f128sQI',b'PMQ5',2,8,12,2,1,4,32,8192,1,2,1e-6,10000,b'fixture.bin',gpu,len(records))
        extension=struct.pack('<8I',1,2,2,2,4,1,3,7)
        return header+extension+b''.join(struct.pack('<QQIIQI',*r) for r in records)

    def test_source_vocabulary_is_bound_to_index_not_runtime_or_adapter(self):
        self.fixture(['down_proj']); self.cfg['vocab_size']=40
        (self.adapter/'base_config.json').write_text(json.dumps(self.cfg))
        path=self.root/'model.idx'; path.write_bytes(self.make_index())
        # Even a claimed source_vocab in the fingerprint cannot bypass the explicit index requirement.
        self.fp['source_vocab']=40; self.fp_path.write_text(json.dumps(self.fp))
        with self.assertRaisesRegex(SystemExit,'vocab'): importer.build_pair(self.adapter,self.fp_path)
        with contextlib.redirect_stdout(io.StringIO()):
            importer.convert(self.adapter,self.fp_path,self.root,model_index=path)
        manifest=json.loads((self.root/'adapter.lora.json').read_text())
        self.assertEqual(manifest['fingerprint']['vocab'],32)
        self.assertEqual(manifest['source_model']['source_vocab'],40)
        self.assertEqual(manifest['source_model']['index_sha256'],hashlib.sha256(path.read_bytes()).hexdigest())
        self.consumer()
        result=subprocess.run([str(self.exe),str(self.root/'adapter.lora.json'),str(self.root/'adapter.lora.bin'),'--index',str(path),'pattern'],capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stderr)
        with contextlib.redirect_stdout(io.StringIO()): self.assertTrue(importer.do_check(self.adapter,'adapter',self.fp_path,self.root,model_index=path))
        self.cfg['vocab_size']=39; (self.adapter/'base_config.json').write_text(json.dumps(self.cfg))
        with self.assertRaisesRegex(SystemExit,'vocab'): importer.build_pair(self.adapter,self.fp_path,model_index=path)
        padded=bytearray(self.make_index()); struct.pack_into('<I',padded,224+36*12+16,128)
        path.write_bytes(padded)
        self.assertEqual(importer.index_source(path,dict(self.fp,delta_in=128))['source_vocab'],40)

    def test_index_and_gated_shape_rejections(self):
        original=self.make_index(); path=self.root/'model.idx'
        # Header, layout, ids format, source embedding and physical matrix geometry are independent guards.
        for offset,value in ((28,31),(188,23),(220,3),(224+16,31),(224+16,41),(224+20,7),(224+36*6+16,23),
                             (len(original)-4,6),(len(original)-20,31)):
            raw=bytearray(original); struct.pack_into('<I',raw,offset,value); path.write_bytes(raw)
            with self.subTest(offset=offset),self.assertRaisesRegex(SystemExit,'model index'):
                importer.index_source(path,self.fp)
        path.write_bytes(original[:-1])
        with self.assertRaises(SystemExit): importer.index_source(path,self.fp)
        self.fixture(['q_proj'])
        name=next(n for n in self.tensors if '.lora_B.' in n)
        self.tensors[name]=self.tensors[name][:8]; self.write()
        with self.assertRaisesRegex(SystemExit,'wrong output rows'): self.convert()
        for width in (23,25):
            wrong=dict(self.fp,qkv=width)
            with self.assertRaisesRegex(SystemExit,'fingerprint qkv'): importer.map_targets(['q_proj'],wrong)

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

    def test_opt_in_sparse_layers_matches_c_consumer(self):
        # Default dense import must continue refusing omitted layer 0; --allow-sparse-layers admits layer 1 alone.
        self.tensors={}; self.fixture(['down_proj'])
        for half in ('A','B'): del self.tensors[f'base.model.layers.0.projection.down_proj.lora_{half}.weight']
        self.write()
        with self.assertRaisesRegex(SystemExit,'missing A/B pair'): self.convert()
        with contextlib.redirect_stdout(io.StringIO()):
            importer.convert(self.adapter,self.fp_path,self.root,allow_sparse_layers=True)
        manifest=json.loads((self.root/'adapter.lora.json').read_text())
        self.assertEqual(manifest['targets'][0]['blocks'],1)
        outputs=self.consumer(pattern=True)
        self.assertEqual([(o['layer'],o['class']) for o in outputs],[(1,1)])
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertTrue(importer.do_check(self.adapter,'adapter',self.fp_path,self.root,allow_sparse_layers=True))
        # Half-missing B on the active sparse layer stays strictly refused even with allow_sparse_layers=True.
        del self.tensors['base.model.layers.1.projection.down_proj.lora_B.weight']
        self.write()
        with self.assertRaisesRegex(SystemExit,'missing A/B pair'):
            importer.build_pair(self.adapter,self.fp_path,allow_sparse_layers=True)

    def _write_split_in_proj(self,members,*,delta_in=16,use_index=False,qualified=False,bad_cfg=False):
        self.fp=dict(self.fp,delta_in=delta_in)
        if not use_index:
            self.fp.update(linear_num_key_heads=1,linear_num_value_heads=1,linear_key_head_dim=3,linear_value_head_dim=4)
        self.fp_path.write_text(json.dumps(self.fp))
        cfg=dict(self.cfg)
        if use_index:
            cfg['vocab_size']=40
            if bad_cfg:
                cfg.update(linear_num_key_heads=2,linear_num_value_heads=2,linear_key_head_dim=2,linear_value_head_dim=2)
            else:
                cfg.update(linear_num_key_heads=1,linear_num_value_heads=2,linear_key_head_dim=2,linear_value_head_dim=2)
        (self.adapter/'base_config.json').write_text(json.dumps(cfg))
        rank=2; rng=np.random.default_rng(29)
        rows_map={'in_proj_qkv':8,'in_proj_z':4,'in_proj_b':2,'in_proj_a':2,'out_proj':8,'down_proj':8} if use_index else {'in_proj_qkv':10,'in_proj_z':4,'in_proj_b':1,'in_proj_a':1,'out_proj':8,'down_proj':8}
        tm=[]
        self.tensors={}
        for member in members:
            layers=[0,1] if member=='down_proj' else [1]
            sub='mlp' if member=='down_proj' else 'linear_attn'
            for layer in layers:
                if qualified: tm.append(f'model.language_model.layers.{layer}.{sub}.{member}')
                cols=12 if member=='down_proj' else 4 if member=='out_proj' else 8
                for half,shape in (('A',(rank,cols)),('B',(rows_map[member],rank))):
                    name=f'model.language_model.layers.{layer}.{sub}.{member}.lora_{half}.weight'
                    self.tensors[name]=(rng.standard_normal(shape)*0.05).astype('<f2')
            if not qualified: tm.append(member)
        self.config=dict(base_model_name_or_path=self.fp['base'],r=rank,lora_alpha=4,target_modules=tm)
        self.write()

    def test_split_in_proj_and_tile_padding_match_c_math(self):
        for delta_in,use_index,offsets in (
            (16,False,{'in_proj_qkv':0,'in_proj_z':10,'in_proj_b':14,'in_proj_a':15}),
            (128,True,{'in_proj_qkv':0,'in_proj_z':8,'in_proj_b':12,'in_proj_a':14}),
        ):
            idx_path=None
            if use_index:
                padded=bytearray(self.make_index()); struct.pack_into('<I',padded,224+36*12+16,128)
                idx_path=self.root/'model_split.idx'; idx_path.write_bytes(padded)
            for members in (['in_proj_qkv'],['in_proj_b','in_proj_a'],['in_proj_qkv','in_proj_z','in_proj_b','in_proj_a']):
                with self.subTest(delta_in=delta_in,members=members):
                    self._write_split_in_proj(members,delta_in=delta_in,use_index=use_index)
                    with contextlib.redirect_stdout(io.StringIO()):
                        importer.convert(self.adapter,self.fp_path,self.root,model_index=idx_path)
                    args=[str(self.exe),str(self.root/'adapter.lora.json'),str(self.root/'adapter.lora.bin')]
                    args += ['--index',str(idx_path),'pattern'] if use_index else [str(self.fp['full_mask']),str(delta_in),'pattern']
                    res=subprocess.run(args,capture_output=True,text=True)
                    self.assertEqual(res.returncode,0,res.stderr)
                    outputs=json.loads(res.stdout)
                    self.assertEqual([(o['layer'],o['class']) for o in outputs],[(1,5)])
                    expected=np.zeros(delta_in,dtype=np.float32)
                    x=(np.arange(8,dtype=np.int32)%17-8).astype(np.float32)/8
                    for member in members:
                        p=f'model.language_model.layers.1.linear_attn.{member}.lora_'
                        a=self.tensors[p+'A.weight'].astype(np.float32)
                        b=(self.tensors[p+'B.weight'].astype(np.float32)*np.float32(2)).astype(np.float16).astype(np.float32)
                        val=b@(a@x)
                        off=offsets[member]
                        expected[off:off+len(val)]+=val
                    np.testing.assert_allclose(outputs[0]['values'],expected,rtol=1e-5,atol=1e-7)

    def test_split_in_proj_and_qualified_target_guards(self):
        # Mixing legacy fused w_in with split in_proj_* is refused.
        with self.assertRaisesRegex(SystemExit,'cannot mix'):
            importer.map_targets(['in_proj_qkvz','in_proj_ba','in_proj_qkv'],dict(self.fp,linear_num_key_heads=1,linear_num_value_heads=1,linear_key_head_dim=3,linear_value_head_dim=4))
        # Missing DeltaNet head geometry is refused fail-closed.
        with self.assertRaisesRegex(SystemExit,'DeltaNet head geometry'):
            importer.map_targets(['in_proj_qkv'],self.fp)
        # Disagreement between model.idx and base_config DeltaNet geometry is refused.
        idx_path=self.root/'bad_idx.idx'; idx_path.write_bytes(self.make_index())
        self._write_split_in_proj(['in_proj_qkv'],delta_in=16,use_index=True,bad_cfg=True)
        with self.assertRaisesRegex(SystemExit,'disagree'):
            importer.build_pair(self.adapter,self.fp_path,model_index=idx_path)
        # Vision or mixed qualified/bare paths are refused.
        for bad in (['model.visual.blocks.0.attn.qkv'],['q_proj','model.layers.0.self_attn.q_proj']):
            with self.subTest(bad=bad),self.assertRaisesRegex(SystemExit,'unsupported qualified'):
                importer.normalize_target_modules(bad)
        # Layer-qualified targets match the C consumer end-to-end.
        self._write_split_in_proj(['out_proj','down_proj'],delta_in=16,use_index=True,qualified=True)
        with contextlib.redirect_stdout(io.StringIO()):
            importer.convert(self.adapter,self.fp_path,self.root,model_index=idx_path)
        result=subprocess.run([str(self.exe),str(self.root/'adapter.lora.json'),str(self.root/'adapter.lora.bin'),
                               '--index',str(idx_path),'pattern'],capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stderr)
        outputs=json.loads(result.stdout)
        self.assertEqual({(o['layer'],o['class']) for o in outputs},{(0,1),(1,1),(1,3)})
        a=self.tensors['model.language_model.layers.1.linear_attn.out_proj.lora_A.weight'].astype(np.float32)
        b=(self.tensors['model.language_model.layers.1.linear_attn.out_proj.lora_B.weight'].astype(np.float32)*2).astype(np.float16).astype(np.float32)
        expected=b@(a@((np.arange(4,dtype=np.int32)%17-8).astype(np.float32)/8))
        np.testing.assert_allclose(next(o['values'] for o in outputs if o['class']==3),expected,rtol=1e-5,atol=1e-7)
        # Tensor present in safetensors for an undeclared layer in qualified target_modules is refused.
        self.tensors['model.language_model.layers.0.mlp.down_proj.lora_A.weight'] # present
        self.config['target_modules']=['model.language_model.layers.1.linear_attn.out_proj','model.language_model.layers.1.mlp.down_proj']
        self.write()
        with self.assertRaisesRegex(SystemExit,'not declared'):
            importer.build_pair(self.adapter,self.fp_path,model_index=idx_path)

if __name__=='__main__': unittest.main()

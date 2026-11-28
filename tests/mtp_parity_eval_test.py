import copy
import json
from pathlib import Path
import sys
import tempfile
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from pc.mtp_parity_eval import evaluate,probe_result,operations_result,speed_result


PROBE=[{'kind':'swar_target_parity','rows':4},
       {'tensor':2,'fmt':6,'out':128,'in':64,'tokens':4,'canonical':0,'mismatches':2,'max_abs':0.001},
       {'tensor':2,'fmt':6,'out':128,'in':64,'tokens':4,'canonical':1,'mismatches':0,'max_abs':0},
       {'complete':True,'shapes':1,'legacy_mismatches':2,'canonical_mismatches':0}]
def text(rows):return '\n'.join(json.dumps(x) for x in rows)


class Tests(unittest.TestCase):
    def speed_cases(self):
        return {'q':{m:{'sampling':{'max_tokens':512},'usage':{'completion_tokens':100},'wall_seconds':t}
                         for m,t in [('normal',10.),('fixed',7.),('fixed_serial',12.)]}}
    def test_speed_matched_and_faster(self):self.assertTrue(speed_result(self.speed_cases())['passes'])
    def test_serial_recovery_without_normal_gain_fails(self):
        cases=self.speed_cases();cases['q']['fixed']['wall_seconds']=10.5
        self.assertFalse(speed_result(cases)['passes'])
    def test_tiny_gain_fails(self):
        cases=self.speed_cases();cases['q']['fixed']['wall_seconds']=9.9
        self.assertFalse(speed_result(cases)['passes'])
    def test_shorter_output_not_a_speed_gain(self):
        cases=self.speed_cases();cases['q']['fixed']['usage']['completion_tokens']=50
        with self.assertRaises(ValueError):speed_result(cases)
    def ops(self):
        rows=[{'kind':'target_operation_parity','layer':0}]
        for op in ['conv','delta']:
            for shared in [0,1]:
                for count in [1,3]:rows.append({'op':op,'shared':shared,'rows':count,'output_mismatches':1-shared,
                    'state_mismatches':0,'output_max_abs':0.01*(1-shared),'state_max_abs':0})
        for separate in [0,1]:rows.append({'op':'residual','separate':separate,'mismatches':0,'max_abs':0})
        return rows+[{'complete':True}]
    def test_operation_probe(self):
        r=operations_result(text(self.ops()));self.assertTrue(r['canonical_bit_equal']);self.assertEqual(r['legacy_mismatches'],4)
    def test_operation_failure_preserved(self):
        rows=self.ops();rows[4]['state_mismatches']=1
        self.assertFalse(operations_result(text(rows))['canonical_bit_equal'])
    def test_operation_incomplete_rejected(self):
        with self.assertRaises(ValueError):operations_result(text(self.ops()[:-1]))
    def collect(self,change=None,plan=None,version='1.57'):
        with tempfile.TemporaryDirectory() as tmp:
            folder=Path(tmp);items=[]
            names=['normal','fixed','fixed_serial' if version in ('1.59','1.60') else 'fixed_legacy']
            for mode in names:
                row={'case_id':'case','mode':mode,'messages':[{'role':'user','content':'same input'}],
                     'sampling':{'max_tokens':512,'temperature':0,'seed':17},'mode_observed':True,
                     'answer':'same' if mode!='fixed_legacy' else 'changed','finish_reason':'stop',
                     'spec_proposed_delta':0 if mode=='normal' else 4,'spec_kept_delta':0 if mode=='normal' else 2}
                if version in ('1.59','1.60'):
                    row.update(wall_seconds={'normal':10.,'fixed':7.,'fixed_serial':12.}[mode],usage={'completion_tokens':100})
                if change:change(mode,row)
                name='case-'+mode+'.json';(folder/name).write_text(json.dumps(row),encoding='utf-8')
                items.append({'file':name,'case':'case','mode':mode})
            (folder/'collection.json').write_text(json.dumps({'complete':True,'restoration':'verified','expected_version':version,
                'modes':names,'items':items}),encoding='utf-8')
            return evaluate(folder,text(PROBE),plan,text(self.ops()) if version in ('1.59','1.60') else None)
    def test_complete_speed_gate(self):self.assertEqual(self.collect(version='1.59')['status'],'PASS')
    def test_160_same_launch_gate(self):self.assertEqual(self.collect(version='1.60')['status'],'PASS')
    def test_speed_cannot_replace_parity(self):
        def change(mode,row):
            if mode=='fixed':row['answer']='different'
        self.assertEqual(self.collect(change,version='1.59')['status'],'NOT_VALIDATED')
    def test_control_must_speculate(self):
        def change(mode,row):
            if mode=='fixed_serial':row['spec_proposed_delta']=row['spec_kept_delta']=0
        self.assertEqual(self.collect(change,version='1.59')['status'],'NOT_VALIDATED')
    def test_different_draft_counts_rejected(self):
        def change(mode,row):
            if mode=='fixed_serial':row['spec_proposed_delta']+=1
        self.assertEqual(self.collect(change,version='1.59')['status'],'NOT_VALIDATED')
    def test_complete_evidence_passes(self):self.assertEqual(self.collect()['status'],'PASS')
    def test_no_speculation_does_not_pass(self):
        def change(mode,row):
            if mode=='fixed':row['spec_proposed_delta']=row['spec_kept_delta']=0
        self.assertEqual(self.collect(change)['status'],'NOT_VALIDATED')
    def test_changed_payload_rejected(self):
        def change(mode,row):
            if mode=='fixed':row['messages'][0]['content']='different question'
        with self.assertRaises(ValueError):self.collect(change)
    def test_truncated_answer_rejected(self):
        def change(mode,row):
            if mode=='fixed':row['finish_reason']='length'
        with self.assertRaises(ValueError):self.collect(change)
    def test_residual_divergence_retained(self):
        def change(mode,row):
            if mode=='fixed':row['answer']='still different'
        self.assertEqual(self.collect(change)['status'],'NOT_VALIDATED')
    def test_incomplete_probe_rejected(self):
        with self.assertRaises(ValueError):probe_result(text(PROBE[:-1]))
    def test_forged_summary_rejected(self):
        rows=copy.deepcopy(PROBE);rows[-1]['canonical_mismatches']=4
        with self.assertRaises(ValueError):probe_result(text(rows))
    def test_nonfinite_probe_rejected(self):
        rows=copy.deepcopy(PROBE);rows[1]['max_abs']=float('nan')
        with self.assertRaises(ValueError):probe_result(text(rows))
    def test_missing_frozen_case_rejected(self):
        with self.assertRaises(ValueError):self.collect(plan={'cases':[{'file':'absent-rag.json','messages_sha256':'bad'}]})
    def test_changed_frozen_input_rejected(self):
        with self.assertRaises(ValueError):self.collect(plan={'cases':[{'file':'case-rag.json','messages_sha256':'bad'}]})


if __name__=='__main__':unittest.main()

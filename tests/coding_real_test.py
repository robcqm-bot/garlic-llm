import json
import os
import sqlite3
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"pc"))
import coding_real_collect as collect
import coding_real_eval as evaluate
from coding_real_tasks import TASKS
from owned_temp import cleanup_directory

GOOD_C='''#include <limits.h>
int parse_i32(const char *s,int *out) {
 int negative=0; unsigned int value=0,limit=INT_MAX;
 if(*s=='+' || *s=='-') {negative=*s=='-';s++;}
 if(negative) limit++;
 if(!*s) return 0;
 for(;*s;s++) {
  if(*s<'0' || *s>'9') return 0;
  unsigned int d=(unsigned int)(*s-'0');
  if(value>limit/10 || (value==limit/10 && d>limit%10)) return 0;
  value=value*10+d;
 }
 *out=negative ? (value==(unsigned int)INT_MAX+1 ? INT_MIN : -(int)value) : (int)value;
 return 1;
}
'''
GOOD_SQL='''WITH totals AS (
 SELECT c.region,c.id AS customer_id,COALESCE(SUM(CASE WHEN o.status='paid' THEN o.amount ELSE 0 END),0) AS total
 FROM customers c LEFT JOIN orders o ON c.id=o.customer_id GROUP BY c.region,c.id
), ranked AS (SELECT *, RANK() OVER(PARTITION BY region ORDER BY total DESC) AS r FROM totals)
SELECT region,customer_id,total FROM ranked WHERE r=1 ORDER BY region,customer_id;
'''
GOOD_PY='''from collections import OrderedDict
class LRU:
 def __init__(self,capacity): self.cap=capacity; self.d=OrderedDict()
 def get(self,key):
  if key not in self.d: return -1
  self.d.move_to_end(key);return self.d[key]
 def put(self,key,value):
  if self.cap==0:return
  self.d[key]=value;self.d.move_to_end(key)
  if len(self.d)>self.cap:self.d.popitem(last=False)
'''


class Client:
    active=None
    def wait_idle(self):pass
    def get_json(self,path):
        return {"/v1/lora":{"active":self.active},"/health":{"status":"ok","api_job_state":"idle"},
                "/v1/models":{"data":[{"id":"fixture-only"}]},"/openapi.json":{"info":{"version":"fixture"}},"/v1/stats":{}}[path]
    def post_json(self,path,payload):
        self.last_payload=payload
        source=next(v for t,v in zip(TASKS,[GOOD_C,GOOD_SQL,GOOD_PY]) if t["prompt"]==payload["messages"][0]["content"])
        return {"model":"fixture-only","choices":[{"finish_reason":"stop","message":{"content":source}}]}


class RealCodingTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(cleanup_directory,self.temp)
        self.root=Path(self.temp.name)
        os.environ.setdefault("ZIG_GLOBAL_CACHE_DIR",str(ROOT/"build/zig-cache"))
        os.environ.setdefault("ZIG_LOCAL_CACHE_DIR",str(ROOT/"build/zig-local"))

    def test_independent_evaluators_accept_references_and_reject_known_bugs(self):
        for language,source in [("c",GOOD_C),("sql",GOOD_SQL),("python",GOOD_PY)]:
            with self.subTest(language=language):
                self.assertGreater(evaluate.evaluate_source(language,source,self.root),50)
        # Losing ties and negative totals, losing a zero-valued hit, and clobbering
        # output on parse failure must all be detected by the independent cases.
        for language,source in [("sql",GOOD_SQL.replace('RANK()', 'ROW_NUMBER()')),
                                ("python",GOOD_PY.replace('key not in self.d','not self.d.get(key)')),
                                ("c",GOOD_C.replace('if(!*s) return 0;','if(!*s) {*out=0;return 0;}'))]:
            with self.subTest(bug=language),self.assertRaises((AssertionError,RuntimeError)):
                evaluate.evaluate_source(language,source,self.root)
        with self.assertRaises(sqlite3.DatabaseError):
            evaluate.eval_sql('DELETE FROM customers;')

    def test_review_all_sources_before_execution_and_preserve_evidence(self):
        folder=self.root/'collection';data=collect.collect(Client(),folder,None,'fixture')
        review={r['id']:r['source_sha256'] for r in data['items']}
        review[TASKS[-1]['id']]='0'*64
        with patch.object(evaluate,'evaluate_source') as run:
            with self.assertRaises(ValueError):evaluate.evaluate(folder,review,self.root/'result.json')
            run.assert_not_called()
        review[TASKS[-1]['id']]=data['items'][-1]['source_sha256']
        result=evaluate.evaluate(folder,review,self.root/'result.json')
        self.assertEqual(result['passed'],3)
        before=(self.root/'result.json').read_bytes()
        with self.assertRaises(FileExistsError):evaluate.evaluate(folder,review,self.root/'result.json')
        self.assertEqual((self.root/'result.json').read_bytes(),before)

    def test_failed_identity_stays_incomplete_and_collect_never_executes(self):
        client=Client();client.active='unexpected'
        with self.assertRaises(ValueError):collect.collect(client,self.root/'failed',None,'fixture')
        data=json.loads((self.root/'failed/collection.json').read_text())
        self.assertFalse(data['complete']);self.assertFalse(data['executed'])
        self.assertEqual(data['items'],[])

    def test_truncation_or_changed_source_cannot_execute(self):
        folder=self.root/'collection';data=collect.collect(Client(),folder,None,'fixture')
        review={r['id']:r['source_sha256'] for r in data['items']}
        data['items'][0]['finish_reason']='length'
        (folder/'collection.json').write_text(json.dumps(data),encoding='utf-8')
        with self.assertRaises(ValueError):evaluate.evaluate(folder,review,self.root/'result.json')
        data['items'][0]['finish_reason']='stop'
        (folder/'collection.json').write_text(json.dumps(data),encoding='utf-8')
        p=folder/data['items'][0]['file'];p.write_text(p.read_text()+'\n/*changed*/',encoding='utf-8')
        with self.assertRaises(ValueError):evaluate.evaluate(folder,review,self.root/'result.json')


if __name__=='__main__':unittest.main()

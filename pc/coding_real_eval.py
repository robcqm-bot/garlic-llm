#!/usr/bin/env python3
"""Evaluate exact source hashes after human/agent source review; not a sandbox."""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import random
import sqlite3
import subprocess
import sys
import tempfile

from coding_real_tasks import TASKS
from coding_real_collect import digest, source_text
try:
    from .owned_temp import owned_directory
except ImportError:
    from owned_temp import owned_directory

ROOT = Path(__file__).resolve().parents[1]

LRU_TEST = '''
import random
rng=random.Random(7401)
checks=0
for capacity in range(7):
 cache=LRU(capacity); reference=[]
 for step in range(1000):
  key=rng.randrange(12)
  at=next((i for i,p in enumerate(reference) if p[0]==key),None)
  if rng.random()<.55:
   value=rng.choice([0,-1,1,7,-9])
   if at is not None: reference.pop(at)
   if capacity:
    reference.append((key,value))
    if len(reference)>capacity: reference.pop(0)
   cache.put(key,value)
  else:
   expected=-1
   if at is not None:
    pair=reference.pop(at);reference.append(pair);expected=pair[1]
   assert cache.get(key)==expected, (capacity,step,key)
   checks+=1
 # Probe all keys: compare and update reference order too.
 for key in range(12):
  at=next((i for i,p in enumerate(reference) if p[0]==key),None)
  expected=-1
  if at is not None:
   pair=reference.pop(at);reference.append(pair);expected=pair[1]
  assert cache.get(key)==expected
  checks+=1
print(checks)
'''

C_DRIVER = r'''
#include <stdio.h>
#include <string.h>
#include "solution.c"
static int digit(char c) { return c>='0' && c<='9' ? c-'0' : c-'a'+10; }
int main(void) {
    char line[2048], text[1024];
    while(fgets(line,sizeof(line),stdin)) {
        size_t n=strcspn(line,"\r\n");
        if(n%2 || n/2>=sizeof(text)) return 2;
        for(size_t i=0;i<n/2;i++) text[i]=(char)(digit(line[2*i])*16+digit(line[2*i+1]));
        text[n/2]=0;
        int out=123456789, ok=parse_i32(text,&out);
        printf("%d %d\n",ok,out);
    }
    return 0;
}
'''


def command(cmd, timeout=30, **kwargs):
    result = subprocess.run(cmd, capture_output=True, timeout=timeout, **kwargs)
    if result.returncode:
        raise RuntimeError("execution failed: " + result.stderr.decode("utf-8", errors="replace")[:1000])
    return result.stdout


def c_cases():
    cases = ["", "+", "-", "0", "-0", "+0", "2147483647", "2147483648",
             "-2147483648", "-2147483649", "0000000000000000000000000001",
             " 1", "1 ", "1\n", "\t1", "1x", "--1", "+-1", "1.0", "9"*300, "-"+"9"*300]
    rng = random.Random(7402)
    for _ in range(400):
        value = rng.randrange(-2**33, 2**33)
        cases.append(str(value))
        cases.append(("+" if value>=0 else "-") + "0"*rng.randrange(10) + str(abs(value)))
    return cases


def eval_c(source, work):
    (work/"solution.c").write_text(source, encoding="utf-8")
    (work/"driver.c").write_text(C_DRIVER, encoding="utf-8")
    exe = work/("case.exe" if os.name=="nt" else "case")
    compiler = ROOT/"toolchain/zig/zig.exe"
    command([str(compiler), "cc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-O1",
             str(work/"driver.c"), "-o", str(exe)], cwd=work, timeout=300)
    cases = c_cases()
    data = "\n".join(s.encode().hex() for s in cases)+"\n"
    output = command([str(exe)], input=data.encode(), cwd=work).decode().splitlines()
    if len(output)!=len(cases):
        raise AssertionError("wrong number of C results")
    for text,row in zip(cases,output):
        digits = text[1:] if text.startswith(("+","-")) else text
        valid = bool(digits) and all("0"<=c<="9" for c in digits)
        number = int(text) if valid else 0
        valid = valid and -2**31<=number<2**31
        expected = (1,number) if valid else (0,123456789)
        if tuple(map(int,row.split()))!=expected:
            raise AssertionError("C mismatch for "+repr(text))
    return len(cases)


def eval_sql(source):
    rng=random.Random(7403)
    checks=0
    for case in range(60):
        customers=[(1,"a"),(2,"a"),(3,"b"),(4,"b"),(5,"empty")]
        orders=[(1,1,3,"paid"),(2,1,-3,"paid"),(3,2,0,"paid"),
                (4,3,-5,"paid"),(5,4,100,"unpaid")]
        if case:
            customers=[(i,rng.choice(["north","south","zero"])) for i in range(1,rng.randrange(2,18))]
            orders=[(i,rng.choice(customers)[0],rng.randrange(-8,9),rng.choice(["paid","unpaid","cancelled"]))
                    for i in range(1,rng.randrange(1,70))]
        totals={i:sum(o[2] for o in orders if o[1]==i and o[3]=="paid") for i,r in customers}
        best={r:max(totals[i] for i,rr in customers if rr==r) for _,r in customers}
        expected=sorted((r,i,totals[i]) for i,r in customers if totals[i]==best[r])
        with sqlite3.connect(":memory:") as db:
            db.executescript("CREATE TABLE customers(id INTEGER PRIMARY KEY,region TEXT NOT NULL);"
                             "CREATE TABLE orders(id INTEGER PRIMARY KEY,customer_id INTEGER NOT NULL,amount INTEGER NOT NULL,status TEXT NOT NULL);")
            db.executemany("INSERT INTO customers VALUES (?,?)",customers)
            db.executemany("INSERT INTO orders VALUES (?,?,?,?)",orders)
            allowed={sqlite3.SQLITE_SELECT,sqlite3.SQLITE_READ,sqlite3.SQLITE_FUNCTION,sqlite3.SQLITE_RECURSIVE}
            db.set_authorizer(lambda action,*_:sqlite3.SQLITE_OK if action in allowed else sqlite3.SQLITE_DENY)
            budget=[0]
            def progress():
                budget[0]+=1
                return int(budget[0]>10000)
            db.set_progress_handler(progress,1000)
            try:
                got=db.execute(source).fetchall()
            finally:
                db.set_authorizer(None)
                db.set_progress_handler(None,0)
        if got!=expected:
            raise AssertionError("SQL mismatch case "+str(case))
        checks+=1
    return checks


def evaluate_source(language, source, work):
    if language=="c":return eval_c(source,work)
    if language=="sql":return eval_sql(source)
    if language=="python":
        path=work/"case.py"
        path.write_text(source+"\n"+LRU_TEST,encoding="utf-8")
        return int(command([sys.executable,"-I",str(path)],cwd=work).decode().strip())
    raise ValueError("unknown language")


def evaluate(folder, review, output):
    folder=Path(folder);output=Path(output)
    if output.exists():raise FileExistsError("preserve existing evaluation")
    data=json.loads((folder/"collection.json").read_text(encoding="utf-8"))
    if not data.get("complete") or data.get("task_sha256")!=digest(TASKS):
        raise ValueError("collection incomplete or task definition differs")
    expected={t["id"]:t for t in TASKS}
    items=data["items"]
    if len(items)!=len(expected) or {i["id"] for i in items}!=set(expected):
        raise ValueError("task set mismatch")
    # Validate every reviewed byte before any candidate is executed.
    sources=[]
    for item in items:
        task=expected[item["id"]];ext={"c":"c","sql":"sql","python":"py"}[task["language"]]
        filename=task["id"]+"."+ext
        if item["file"]!=filename or item["language"]!=task["language"]:
            raise ValueError("task source identity mismatch")
        raw=(folder/filename).read_bytes();sha=hashlib.sha256(raw).hexdigest()
        if source_text(item["raw_response"]).encode("utf-8")!=raw:
            raise ValueError("source differs from collected response")
        if review.get(task["id"])!=sha or item["source_sha256"]!=sha:
            raise ValueError("reviewed source hash mismatch")
        if item.get("finish_reason")!="stop" or "\ufffd" in raw.decode("utf-8"):
            raise ValueError("truncated or damaged response")
        sources.append((item,raw.decode("utf-8")))
    results=[]
    for item,source in sources:
        with owned_directory(prefix="garlic-reviewed-real-") as tmp:
            try:
                checks=evaluate_source(item["language"],source,Path(tmp))
                row={"id":item["id"],"passed":True,"checks":checks}
            except (RuntimeError,AssertionError,subprocess.TimeoutExpired,sqlite3.Error,ValueError) as exc:
                row={"id":item["id"],"passed":False,"error":str(exc)[:1200]}
            row["source_sha256"]=item["source_sha256"];results.append(row)
    report={"kind":"reviewed_real_coding_evaluation","complete":True,"executed":True,
            "task_sha256":data["task_sha256"],"collection_sha256":hashlib.sha256((folder/"collection.json").read_bytes()).hexdigest(),
            "evaluator_sha256":hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
            "python_version":sys.version,"sqlite_version":sqlite3.sqlite_version,
            "label":data["label"],"cases":results,"passed":sum(r["passed"] for r in results),"tasks":len(results)}
    output.parent.mkdir(parents=True,exist_ok=True)
    with output.open("x",encoding="utf-8") as f:json.dump(report,f,indent=2)
    return report


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--collection",type=Path,required=True)
    p.add_argument("--review",type=Path,required=True,help="JSON task-ID to exact SHA256; source must already be reviewed")
    p.add_argument("--out",type=Path,required=True)
    args=p.parse_args()
    os.environ.setdefault("ZIG_GLOBAL_CACHE_DIR",str(ROOT/"build/zig-cache"))
    os.environ.setdefault("ZIG_LOCAL_CACHE_DIR",str(ROOT/"build/zig-local"))
    print(json.dumps(evaluate(args.collection,json.loads(args.review.read_text(encoding="utf-8")),args.out)))


if __name__=="__main__":main()

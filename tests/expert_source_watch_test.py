import copy
import importlib.util
import json
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("watch", ROOT / "pc/expert_source_watch.py")
w = importlib.util.module_from_spec(spec)
spec.loader.exec_module(w)


class WatchTests(unittest.TestCase):
    def source(self):
        return {"id": "test", "provider": "huggingface", "repo": "author/adapter", "source_url": "https://huggingface.co/author/adapter"}

    def metadata(self):
        return {"sha": "a"*40, "cardData": {"license": "apache-2.0"}, "siblings": [
            {"rfilename": "adapter_model.safetensors", "blobId": "b"*40, "lfs": {"sha256": "c"*64}},
            {"rfilename": "adapter_config.json", "blobId": "d"*40},
            {"rfilename": "README.md", "blobId": "e"*40}]}

    def test_unchanged_and_no_mutation(self):
        src = self.source();meta = self.metadata()
        src["baseline"] = w.snapshot(src, lambda _: meta)
        registry = {"schema_version":1,"tracked_sources": [src]};before = json.dumps(registry, sort_keys=True)
        report = w.check(registry, lambda _: meta)
        self.assertTrue(report["complete"])
        self.assertEqual(report["sources"][0]["state"], "unchanged")
        self.assertEqual(before, json.dumps(registry, sort_keys=True))
        self.assertFalse(report["quality_improvement_proven"])
        self.assertFalse(report["weights_downloaded"])

    def test_docs_weights_config_license_and_revision_only(self):
        src = self.source();meta = self.metadata();base = w.snapshot(src, lambda _: meta)
        for index, role in [(0,"weights"),(1,"configuration"),(2,"documentation_or_code")]:
            newer = copy.deepcopy(meta);newer["sha"]="f"*40
            if index == 0:newer["siblings"][0]["lfs"]["sha256"]="1"*64
            else:newer["siblings"][index]["blobId"]="1"*40
            result = w.compare(base,w.snapshot(src,lambda _:newer))
            self.assertEqual(result["change_roles"],[role])
        newer = copy.deepcopy(meta);newer["sha"]="f"*40;newer["cardData"]["license"]="other"
        self.assertEqual(w.compare(base,w.snapshot(src,lambda _:newer))["change_roles"],["license"])
        newer = copy.deepcopy(meta);newer["sha"]="f"*40
        self.assertEqual(w.compare(base,w.snapshot(src,lambda _:newer))["state"],"revision_only")

    def test_deletion_and_inconsistent_revision(self):
        src=self.source();meta=self.metadata();base=w.snapshot(src,lambda _:meta)
        newer=copy.deepcopy(meta);newer["siblings"].pop(0)
        with self.assertRaises(ValueError):w.compare(base,w.snapshot(src,lambda _:newer))
        newer["sha"]="f"*40
        changes=w.compare(base,w.snapshot(src,lambda _:newer))["changes"]
        self.assertEqual(changes,[{"path":"adapter_model.safetensors","change":"removed","role":"weights"}])

    def test_github_tree_scope_and_truncation(self):
        src={"provider":"github","repo":"author/project","paths":["weights/chosen/","README.md"]}
        meta={"sha":"a"*40,"truncated":False,"tree":[
            {"path":"weights/chosen/a.safetensors","sha":"b"*40,"type":"blob"},
            {"path":"unrelated.bin","sha":"c"*40,"type":"blob"}]}
        commit={"sha":"f"*40,"commit":{"tree":{"sha":"a"*40}}}
        def fetch(url):
            if "/commits/" in url:return commit
            self.assertIn("/git/trees/"+"a"*40,url)
            return meta
        snap=w.snapshot(src,fetch)
        self.assertEqual(snap["revision_kind"],"git_commit")
        self.assertEqual(snap["revision"],"f"*40)
        self.assertEqual(snap["tree_sha"],"a"*40)
        self.assertEqual(list(snap["files"]),["weights/chosen/a.safetensors"])
        meta["truncated"]=True
        with self.assertRaises(ValueError):w.snapshot(src,fetch)
        meta["truncated"]=False;meta["sha"]="f"*40
        with self.assertRaises(ValueError):w.snapshot(src,fetch)

    def test_civitai_version_hash_and_license(self):
        src={"provider":"civitai","model_id":123}
        meta={"id":123,"description":"landscapes","modelVersions":[{"id":45,"name":"v1","baseModel":"SD 1.5","files":[{"id":67,"hashes":{"SHA256":"A"*64}}]}]}
        first=w.snapshot(src,lambda _:meta);meta["modelVersions"][0]["files"][0]["hashes"]["SHA256"]="B"*64
        result=w.compare(first,w.snapshot(src,lambda _:meta))
        self.assertEqual(result["change_roles"],["weights"])
        meta["modelVersions"][0]["files"][0]["hashes"]={}
        with self.assertRaises(ValueError):w.snapshot(src,lambda _:meta)

    def test_modelscope_file_hashes_revisions_and_partial_metadata(self):
        src={"provider":"modelscope","repo":"Qwen/model","paths":["weights.safetensors","README.md"]}
        meta={"Code":200,"Success":True,"Data":{"Files":[
            {"Path":"weights.safetensors","Type":"blob","Sha256":"a"*64,"Revision":"b"*40},
            {"Path":"README.md","Type":"blob","Sha256":"c"*64,"Revision":"d"*40}]}}
        base=w.snapshot(src,lambda _:meta)
        meta["Data"]["Files"][0]["Sha256"]="e"*64
        self.assertEqual(w.compare(base,w.snapshot(src,lambda _:meta))["change_roles"],["weights"])
        meta["Data"]["Files"][0]["Sha256"]="a"*64
        meta["Data"]["Files"][0]["Revision"]="f"*40
        self.assertEqual(w.compare(base,w.snapshot(src,lambda _:meta))["state"],"revision_only")
        meta["Data"]["Files"].pop()
        with self.assertRaises(ValueError):w.snapshot(src,lambda _:meta)

    def test_errors_never_report_fresh_unchanged(self):
        src=self.source();src["baseline"]=w.snapshot(src,lambda _:self.metadata())
        def failed(_):raise OSError("offline")
        result=w.check({"schema_version":1,"tracked_sources":[src]},failed)
        self.assertFalse(result["complete"])
        self.assertEqual(result["sources"][0]["state"],"error")
        with self.assertRaises(ValueError):w.check({"schema_version":1,"tracked_sources":[src,src]},failed)
        with self.assertRaises(ValueError):w.check({"schema_version":1,"tracked_sources":[]},failed)
        for invalid in ["../x","author/../../x","https://example.com/a","a/b?token=x"]:
            with self.assertRaises(ValueError):w.repo_id(invalid)


if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
"""Read-only upstream revision/file tracking. Never downloads or adopts weights."""
from __future__ import annotations
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
CAP = 2 << 20


def get_json(url):
    req = urllib.request.Request(url, headers={"User-Agent": "Garlic-expert-watch", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=20) as response:
        raw = response.read(CAP + 1)
    if len(raw) > CAP:
        raise ValueError("metadata exceeds cap")
    return json.loads(raw)


def digest(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True, ensure_ascii=True).encode()).hexdigest()


def role(path):
    low = path.lower()
    if "license" in low or low.endswith("notice"):
        return "license"
    if low.endswith((".safetensors", ".gguf", ".bin", ".pt", ".pth")):
        return "weights"
    if any(x in low for x in ("eval", "benchmark", "results/")):
        return "evaluation"
    if low.endswith((".json", ".yaml", ".yml")):
        return "configuration"
    return "documentation_or_code"


def repo_id(value):
    if not isinstance(value, str) or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*/[A-Za-z0-9][A-Za-z0-9_.-]*", value):
        raise ValueError("invalid repository")
    return value


def sha(value, length):
    if not isinstance(value, str) or not re.fullmatch(r"[a-fA-F0-9]{" + str(length) + r"}", value):
        raise ValueError("missing or invalid content identifier")
    return value.lower()


def snapshot(source, fetch=get_json):
    provider = source["provider"]
    files = {}
    extra = {}
    if provider == "huggingface":
        repo = repo_id(source["repo"])
        data = fetch("https://huggingface.co/api/models/" + repo + "?blobs=true")
        revision = sha(data["sha"], 40)
        for item in data["siblings"]:
            name = item["rfilename"]
            content = item.get("lfs", {}).get("sha256")
            content = sha(content, 64) if content else sha(item.get("blobId"), 40)
            files[name] = {"content_id": content, "role": role(name)}
        files["@license"] = {"content_id": digest(data.get("cardData", {}).get("license")), "role": "license"}
        kind = "git_commit"
    elif provider == "github":
        repo = repo_id(source["repo"])
        branch = source.get("branch", "main")
        if not re.fullmatch(r"[A-Za-z0-9_.-]+", branch):
            raise ValueError("invalid branch")
        commit = fetch("https://api.github.com/repos/" + repo + "/commits/" + branch)
        revision = sha(commit["sha"], 40)
        tree_sha = sha(commit["commit"]["tree"]["sha"], 40)
        data = fetch("https://api.github.com/repos/" + repo + "/git/trees/" + tree_sha + "?recursive=1")
        if data.get("truncated") is not False:
            raise ValueError("incomplete Git tree")
        if sha(data["sha"],40) != tree_sha:
            raise ValueError("tree response disagrees with resolved commit")
        prefixes = source.get("paths", [])
        if not prefixes or not all(isinstance(p, str) and p for p in prefixes):
            raise ValueError("GitHub scope must be explicit")
        for item in data["tree"]:
            name = item["path"]
            if item["type"] == "blob" and any(name == p or (p.endswith("/") and name.startswith(p)) for p in prefixes):
                files[name] = {"content_id": sha(item["sha"], 40), "role": role(name)}
        if not files:
            raise ValueError("tracked GitHub scope is empty")
        kind = "git_commit"
        extra["tree_sha"] = tree_sha
    elif provider == "modelscope":
        repo=repo_id(source["repo"])
        branch=source.get("branch","master")
        if not re.fullmatch(r"[A-Za-z0-9_.-]+",branch):
            raise ValueError("invalid branch")
        wanted=source.get("paths")
        if not isinstance(wanted,list) or not wanted or not all(isinstance(p,str) for p in wanted):
            raise ValueError("ModelScope file scope must be explicit")
        data=fetch("https://modelscope.cn/api/v1/models/"+repo+"/repo/files?Revision="+branch+"&Recursive=true")
        if data.get("Code")!=200 or data.get("Success") is not True:
            raise ValueError("ModelScope metadata request failed")
        revisions={}
        for item in data["Data"]["Files"]:
            path=item["Path"]
            if item.get("Type")=="blob" and path in wanted:
                if path in files:raise ValueError("duplicate scoped ModelScope file")
                files[path]={"content_id":sha(item["Sha256"],64),"role":role(path)}
                revisions[path]=sha(item["Revision"],40)
        if set(files)!=set(wanted):
            raise ValueError("incomplete scoped ModelScope file metadata")
        revision=digest({"files":files,"file_revisions":revisions})
        kind="scoped_file_and_revision_fingerprint"
        extra["file_revisions"]=revisions
    elif provider == "civitai":
        ident = source["model_id"]
        if type(ident) is not int or ident <= 0:
            raise ValueError("invalid model id")
        data = fetch("https://civitai.com/api/v1/models/" + str(ident))
        if data["id"] != ident or not data.get("modelVersions"):
            raise ValueError("missing model versions")
        for version in data["modelVersions"]:
            prefix = "versions/" + str(version["id"]) + "/"
            files[prefix + "@config"] = {"content_id": digest({k: version.get(k) for k in ("name", "baseModel", "trainedWords")}), "role": "configuration"}
            for item in version.get("files", []):
                files[prefix + str(item["id"])] = {"content_id": sha(item.get("hashes", {}).get("SHA256"), 64), "role": "weights"}
        files["@description"] = {"content_id": digest(data.get("description")), "role": "documentation_or_code"}
        files["@license"] = {"content_id": digest({k: data.get(k) for k in ("allowCommercialUse", "allowDerivatives", "allowDifferentLicense", "allowNoCredit")}), "role": "license"}
        revision = digest(files)
        kind = "version_and_file_fingerprint"
    else:
        raise ValueError("unsupported tracker provider")
    return {"revision": revision, "revision_kind": kind, "files": files, **extra}


def compare(baseline, current):
    if baseline["revision_kind"] != current["revision_kind"]:
        raise ValueError("revision kinds differ")
    before, after = baseline["files"], current["files"]
    changes = []
    for name in sorted(before.keys() | after.keys()):
        if before.get(name) != after.get(name):
            changes.append({"path": name, "change": "added" if name not in before else "removed" if name not in after else "modified",
                            "role": (after.get(name) or before[name])["role"]})
    if changes and baseline["revision"] == current["revision"]:
        raise ValueError("content changed under an unchanged revision")
    return {"state": "files_changed" if changes else "revision_only" if baseline["revision"] != current["revision"] else "unchanged",
            "change_roles": sorted({c["role"] for c in changes}), "changes": changes}


def check(registry, fetch=get_json):
    if registry.get("schema_version") != 1 or not isinstance(registry.get("tracked_sources"), list) or not registry["tracked_sources"]:
        raise ValueError("a nonempty versioned source registry is required")
    rows = []
    ids = set()
    for source in registry["tracked_sources"]:
        if source["id"] in ids:
            raise ValueError("duplicate source id")
        ids.add(source["id"])
        row = {"id": source["id"], "provider": source["provider"], "source_url": source["source_url"]}
        try:
            current = snapshot(source, fetch)
            row.update(compare(source["baseline"], current))
            row["observed_revision"] = current["revision"]
            if "tree_sha" in current:
                row["observed_tree_sha"] = current["tree_sha"]
            row["next_action"] = "retain pin" if row["state"] == "unchanged" else "review changes; requalify before adoption"
        except Exception as exc:
            row.update(state="error", error=type(exc).__name__)
        rows.append(row)
    return {"schema_version": 1, "kind": "expert_source_update_check",
            "checked_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
            "complete": all(r["state"] != "error" for r in rows), "sources": rows,
            "quality_improvement_proven": False, "weights_downloaded": False, "baseline_modified": False,
            "discovery_only_sources": registry.get("discovery_only_sources", [])}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--registry", type=Path, default=ROOT / "docs/expert-source-watch.json")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.out.resolve() == args.registry.resolve():
        parser.error("report cannot overwrite the pinned registry")
    report = check(json.loads(args.registry.read_text(encoding="utf-8")))
    args.out.parent.mkdir(parents=True, exist_ok=True)
    temp = args.out.with_name("." + args.out.name + "." + str(os.getpid()) + ".tmp")
    try:
        temp.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8", newline="\n")
        os.replace(temp, args.out)
    finally:
        if temp.exists():
            temp.unlink()
    print(json.dumps({"complete": report["complete"], "sources": [{"id": r["id"], "state": r["state"]} for r in report["sources"]]}))
    return 0 if report["complete"] else 1


if __name__ == "__main__":
    raise SystemExit(main())

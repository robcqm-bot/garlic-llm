#!/usr/bin/env python3
"""Ask a loopback model API for an isolated patch; applying requires its reviewed hash.

This version deliberately has no remote transport, test runner or shell-command field.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import urllib.request
from urllib.parse import urlsplit


LIMIT = 65536


def sha(data):
    return hashlib.sha256(data).hexdigest()


def git(repo, *args, data=None):
    return subprocess.run(["git", "-C", str(repo), *args], input=data, capture_output=True,
                          check=True, timeout=30).stdout


def safe_path(repo, name):
    # a narrow portable path grammar also refuses Windows drives, ADS and quoted git paths.
    if not isinstance(name, str) or not re.fullmatch(r"[A-Za-z0-9_./-]+", name):
        raise ValueError("unsupported path")
    parts = name.split("/")
    if any(p in ("", ".", "..") or p.startswith(".") or p.endswith(".") for p in parts):
        raise ValueError("hidden, empty or traversal path")
    if any(p.split(".")[0].upper() in {"CON", "PRN", "AUX", "NUL", *(
            f"{kind}{i}" for kind in ("COM", "LPT") for i in range(1, 10))} for p in parts):
        raise ValueError("reserved Windows path")
    path = repo / name
    for ancestor in (path, *path.parents):
        if ancestor == repo:
            break
        if ancestor.is_symlink() or (hasattr(ancestor, "is_junction") and ancestor.is_junction()):
            raise ValueError("linked path")
    if not path.resolve().is_relative_to(repo):
        raise ValueError("path escapes repository")
    return path


def snapshot(repo, paths, context_limit=True):
    result = {}
    for name in paths:
        p = safe_path(repo, name)
        if p.exists() and not p.is_file():
            raise ValueError("not a regular file")
        if context_limit and p.exists() and p.stat().st_size > LIMIT:
            raise ValueError("file exceeds context limit")
        if p.exists():
            with p.open("rb") as stream:
                result[name] = hashlib.file_digest(stream, "sha256").hexdigest()
        else:
            result[name] = None
    return result


def patch_paths(repo, patch, allowed):
    if not patch or len(patch) > LIMIT or b"\0" in patch:
        raise ValueError("empty, binary or oversized patch")
    text = patch.decode("utf-8")
    if not text.startswith("diff --git "):
        raise ValueError("expected a plain git unified diff")
    paths = []
    in_hunk = False
    for line in text.splitlines():
        if line.startswith("diff --git "):
            in_hunk = False
            m = re.fullmatch(r"diff --git a/(\S+) b/(\S+)", line)
            if not m or m[1] != m[2] or m[1] in paths:
                raise ValueError("renames or repeated paths refused")
            safe_path(repo, m[1])
            if m[1] not in allowed:
                raise ValueError("patch touches a path outside the task")
            paths.append(m[1])
        elif line.startswith("@@ "):
            in_hunk = True
        elif in_hunk:
            continue
        elif line.startswith(("old mode ", "new mode ", "deleted file mode ", "rename ",
                              "copy ", "GIT binary patch", "Binary files ")):
            raise ValueError("only additions and edits of regular text files are supported")
        elif line.startswith("new file mode ") and line != "new file mode 100644":
            raise ValueError("only regular non-executable files are supported")
        elif line.startswith(("--- ", "+++ ")):
            target = line[4:]
            if target == "/dev/null" and line.startswith("--- "):
                continue
            prefix = "a/" if line.startswith("--- ") else "b/"
            if not target.startswith(prefix) or target[2:] not in allowed:
                raise ValueError("patch header path outside the task")
    if not paths:
        raise ValueError("no patch files")
    # use git's parser too: a hand-written header check alone is not authoritative.
    stats = git(repo, "apply", "--numstat", "-z", data=patch).split(b"\0")
    actual = []
    for record in filter(None, stats):
        added, removed, name = record.split(b"\t", 2)
        if not added.isdigit() or not removed.isdigit():
            raise ValueError("binary diff refused")
        actual.append(name.decode("utf-8"))
    if set(actual) != set(paths):
        raise ValueError("git paths differ from patch headers")
    summary = git(repo, "apply", "--summary", data=patch).decode("utf-8")
    if any(not line.startswith(" create mode 100644 ") for line in summary.splitlines()):
        raise ValueError("git reports a deletion or mode change")
    git(repo, "apply", "--check", "--whitespace=error", data=patch)
    return paths


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs):
        raise ValueError("model API redirects are refused")


def propose(repo, task, endpoint, bundle):
    repo = repo.resolve()
    if Path(git(repo, "rev-parse", "--show-toplevel").decode().strip()).resolve() != repo:
        raise ValueError("--repo must name the repository root")
    url = urlsplit(endpoint)
    if (url.scheme != "http" or url.hostname != "127.0.0.1" or url.username or url.password
            or url.path not in ("", "/") or url.query or url.fragment):
        raise ValueError("simulation phase accepts only http://127.0.0.1:PORT")
    if set(task) != {"task", "allowed_paths", "context_paths"} or not isinstance(task["task"], str):
        raise ValueError("task requires task, allowed_paths and context_paths")
    allowed, context = task["allowed_paths"], task["context_paths"]
    if (not isinstance(allowed, list) or not allowed or not isinstance(context, list)
            or any(not isinstance(n, str) for n in allowed + context)
            or len(set(allowed)) != len(allowed) or len(set(context)) != len(context)
            or len(allowed) + len(context) > 16):
        raise ValueError("invalid explicit path lists")
    paths = sorted(set(allowed + context))
    before = snapshot(repo, paths)
    head = git(repo, "rev-parse", "HEAD").decode().strip()
    if any(before[n] is None for n in context):
        raise ValueError("explicit context file is missing")
    files = {n: safe_path(repo, n).read_text(encoding="utf-8") for n in context}
    prompt = json.dumps(dict(task=task, files=files), ensure_ascii=False)
    if len(prompt.encode()) > 12000:
        raise ValueError("task context exceeds the bounded Garlic prompt budget")
    body = dict(model="garlic", stream=False, temperature=0.0, max_tokens=2048, seed=1,
                messages=[dict(role="system", content='Return only JSON with keys summary and patch. '
                    'patch must be a git unified diff adding or editing only allowed_paths, including tests. '
                    'No commands, deletions, renames, binary files or mode changes.'),
                          dict(role="user", content=prompt)])
    bundle = bundle.resolve()
    if bundle.exists() or bundle == repo:
        raise ValueError("bundle must be a new directory")
    if any(safe_path(repo, n).resolve().is_relative_to(bundle) for n in paths):
        raise ValueError("bundle overlaps task files")
    bundle.mkdir(parents=True)
    (bundle / "request.json").write_text(json.dumps(body, indent=2), encoding="utf-8")
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())
    req = urllib.request.Request(endpoint.rstrip("/") + "/v1/chat/completions",
                                 data=json.dumps(body).encode(), headers={"Content-Type": "application/json"})
    with opener.open(req, timeout=30) as response:
        raw = response.read(LIMIT + 1)
    if len(raw) > LIMIT:
        raise ValueError("model response exceeds limit")
    (bundle / "response.json").write_bytes(raw)
    result = json.loads(raw)
    choices = result["choices"]
    if len(choices) != 1 or choices[0]["finish_reason"] != "stop":
        raise ValueError("incomplete or ambiguous model response")
    answer = json.loads(choices[0]["message"]["content"])
    if set(answer) != {"summary", "patch"} or not all(isinstance(v, str) for v in answer.values()):
        raise ValueError("invalid patch response schema")
    patch = answer["patch"].encode("utf-8")
    changed = patch_paths(repo, patch, allowed)
    if snapshot(repo, paths) != before or git(repo, "rev-parse", "HEAD").decode().strip() != head:
        raise ValueError("repository changed while awaiting model")
    (bundle / "proposal.patch").write_bytes(patch)
    manifest = dict(schema_version=1, repo=str(repo), head=head, task=task, before=before,
                    patch_sha256=sha(patch), response_sha256=sha(raw), files=changed,
                    summary=answer["summary"], model=result.get("model"), usage=result.get("usage"),
                    status="awaiting_orchestrator_review", tests_executed=False)
    (bundle / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    return manifest


def check(bundle, approved_sha256=None):
    manifest = json.loads((bundle / "manifest.json").read_text(encoding="utf-8"))
    repo = Path(manifest["repo"]).resolve()
    patch = (bundle / "proposal.patch").read_bytes()
    if sha(patch) != manifest["patch_sha256"]:
        raise ValueError("patch was changed after generation")
    if sha((bundle / "response.json").read_bytes()) != manifest["response_sha256"]:
        raise ValueError("recorded model response was changed")
    if approved_sha256 is not None and approved_sha256 != sha(patch):
        raise ValueError("approval does not match reviewed patch bytes")
    if (git(repo, "rev-parse", "HEAD").decode().strip() != manifest["head"]
            or snapshot(repo, manifest["before"]) != manifest["before"]):
        raise ValueError("stale proposal: regenerate against current files")
    patch_paths(repo, patch, manifest["task"]["allowed_paths"])
    if approved_sha256 is not None:
        git(repo, "apply", "--whitespace=error", data=patch)
        receipt = dict(patch_sha256=sha(patch), status="applied_by_orchestrator",
                       after=snapshot(repo, manifest["files"], context_limit=False), tests_executed=False)
        (bundle / "integration.json").write_text(json.dumps(receipt, indent=2), encoding="utf-8")
    return sha(patch)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("propose")
    p.add_argument("--repo", type=Path, required=True)
    p.add_argument("--task", type=Path, required=True)
    p.add_argument("--endpoint", required=True)
    p.add_argument("--bundle", type=Path, required=True)
    for name in ("check", "apply"):
        p = sub.add_parser(name)
        p.add_argument("--bundle", type=Path, required=True)
        if name == "apply":
            p.add_argument("--approved-sha256", required=True)
    args = parser.parse_args()
    if args.command == "propose":
        print(json.dumps(propose(args.repo, json.loads(args.task.read_text(encoding="utf-8")),
                                 args.endpoint, args.bundle), indent=2))
    else:
        print(check(args.bundle, getattr(args, "approved_sha256", None)))


if __name__ == "__main__":
    main()

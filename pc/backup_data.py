#!/usr/bin/env python3
"""Backup / restore of the console's user state in /data over FTP (plan s121, F4.3).

  PS4_IP=<console> python pc/backup_data.py backup  [--dest DIR]        # default: ../backups/data-<date>, outside the repo
  PS4_IP=<console> python pc/backup_data.py verify  --from DIR          # re-download and compare sha256 with the manifest
  PS4_IP=<console> python pc/backup_data.py restore --from DIR [--remote-dir /data]   # upload + verify each file

Saves what cannot be rebuilt: LoRA adapters, expert catalog, garlic_* config/state and the API key (copied, never printed).
Does NOT save: model weights (rebuildable, pinned by models/SHA256SUMS), logs, GoldHEN, other apps' folders.
The destination must be outside the repository (the key is in it)."""
import argparse, datetime, fnmatch, hashlib, io, json, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
KEEP = ["*.lora.bin", "*.lora.json", "garlic_experts.json", "garlic_*.txt", "garlic_*.json", "garlic_*.jsonl",
        "garlic_loader.*"]
SKIP = ["ps4ai_log*", "*.bmp"]


def sha_bytes(b):
    return hashlib.sha256(b).hexdigest()


def want(name):
    return any(fnmatch.fnmatch(name, p) for p in KEEP) and not any(fnmatch.fnmatch(name, p) for p in SKIP)


def list_files(ftp, remote):
    """[(name, size)] of the regular files in `remote` (no recursion)."""
    out = []
    ftp.retrlines("LIST " + remote, out.append)
    res = []
    for line in out:
        parts = line.split(None, 8)
        if len(parts) == 9 and line[0] == "-":
            res.append((parts[8], int(parts[4])))
    return res


def download(ftp, path):
    buf = io.BytesIO()
    ftp.retrbinary("RETR " + path, buf.write)
    return buf.getvalue()


def backup(ftp, dest, remote="/data"):
    dest.mkdir(parents=True, exist_ok=True)
    man = {"created": datetime.datetime.now().isoformat(timespec="seconds"), "remote": remote, "files": {}}
    for name, size in list_files(ftp, remote):
        if not want(name):
            continue
        data = download(ftp, f"{remote}/{name}")
        if len(data) != size:
            sys.exit(f"{name}: got {len(data)} bytes, listing says {size}")
        (dest / name).write_bytes(data)
        man["files"][name] = {"sha256": sha_bytes(data), "bytes": len(data)}
    (dest / "manifest.json").write_text(json.dumps(man, indent=1, sort_keys=True) + "\n")
    print(f"backed up {len(man['files'])} files, {sum(v['bytes'] for v in man['files'].values())} bytes -> {dest}")
    return man


def verify(ftp, src, remote=None):
    man = json.loads((src / "manifest.json").read_text())
    remote = remote or man["remote"]
    bad = 0
    for name, v in man["files"].items():
        local = (src / name).read_bytes()
        if sha_bytes(local) != v["sha256"]:
            print("LOCAL DIFF ", name); bad += 1; continue
        try:
            if sha_bytes(download(ftp, f"{remote}/{name}")) != v["sha256"]:
                print("REMOTE DIFF", name); bad += 1
        except Exception as e:
            print("REMOTE MISSING", name, type(e).__name__); bad += 1
    print("OK" if not bad else f"{bad} mismatches")
    return 1 if bad else 0


def restore(ftp, src, remote):
    man = json.loads((src / "manifest.json").read_text())
    try:
        ftp.mkd(remote)
    except Exception:
        pass
    for name, v in man["files"].items():
        data = (src / name).read_bytes()
        if sha_bytes(data) != v["sha256"]:
            sys.exit(f"{name}: backup file is corrupt, aborting")
        ftp.storbinary(f"STOR {remote}/{name}", io.BytesIO(data), blocksize=1 << 20)
    print(f"uploaded {len(man['files'])} files to {remote}")
    return verify(ftp, src, remote)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["backup", "verify", "restore"])
    ap.add_argument("--dest"); ap.add_argument("--from", dest="src"); ap.add_argument("--remote-dir")
    a = ap.parse_args()
    import build as b
    ftp = b.ps4_ftp()
    try:
        if a.cmd == "backup":
            dest = Path(a.dest) if a.dest else ROOT.parent / "backups" / ("data-" + datetime.date.today().isoformat())
            if ROOT in dest.resolve().parents or dest.resolve() == ROOT:
                sys.exit("the destination must be outside the repository (it holds the API key)")
            backup(ftp, dest.resolve())
        elif a.cmd == "verify":
            sys.exit(verify(ftp, Path(a.src), a.remote_dir))
        else:
            sys.exit(restore(ftp, Path(a.src), a.remote_dir or "/data"))
    finally:
        ftp.quit()


if __name__ == "__main__":
    main()

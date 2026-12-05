"""Pre-push hygiene check: catches personal-device network fingerprints before they reach a
public remote (origin/fork). Born from s121: a phone's wireless-debugging IP:port was
committed into a session doc and pushed before anyone noticed (see tasks/lessons.md,
"no scrubbear datos personales antes de pushear").

Scans staged files (or given paths) for:
  - a private IPv4 address immediately followed by ":<port>" (LAN IP alone, e.g. the PS4's
    192.168.137.2, is fine and already all over the docs; IP:PORT together is what flags a
    specific device/session, e.g. adb wireless-debugging pairs)
  - known Android device codenames this project has used (extend CODENAMES as new phones
    show up)

Exits 1 and prints file:line for anything suspicious; 0 if clean. Stdlib only. .githooks/pre-push
runs it on every file a push adds or modifies (enable once per clone: git config core.hooksPath .githooks).

Usage:
  python pc/scrub_check.py                  # scan files staged in git (git diff --cached)
  python pc/scrub_check.py path/to/file.md   # scan specific files instead
  python pc/scrub_check.py --selftest
"""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# Private ranges (RFC 1918) + port, e.g. a phone's wireless-debugging endpoint. A bare private
# IP (no port) is not flagged: this repo documents the PS4's and PC's LAN IPs on purpose,
# session after session.
IP_PORT_RE = re.compile(
    r"\b(?:10(?:\.\d{1,3}){3}"
    r"|172\.(?:1[6-9]|2\d|3[01])(?:\.\d{1,3}){2}"
    r"|192\.168(?:\.\d{1,3}){2})"
    r":\d{2,5}\b"
)

# The PS4's and this PC's own addresses: part of the documented system architecture, repeated
# on purpose across ~120 session docs (audited 2026-11-30, all clean of personal fingerprints
# except the single incident this tool was born from). Not a personal device - never flag it.
KNOWN_SYSTEM_IP_PORTS = {"192.168.137.2:8080", "192.168.137.2:2121", "192.168.137.1:8443"}

# Internal Android device codenames seen in this project's sessions; not secret on their own,
# but paired with the IP:port above they fingerprint a specific personal device. Add new ones
# here as they come up rather than ad hoc.
CODENAMES = ["tegu"]
CODENAME_RE = re.compile(r"\b(?:" + "|".join(re.escape(c) for c in CODENAMES) + r")\b", re.I)


def staged_files() -> list[str]:
    r = subprocess.run(["git", "diff", "--cached", "--name-only"], cwd=ROOT,
                        capture_output=True, text=True, check=True)
    return [f for f in r.stdout.splitlines() if f]


def scan(paths: list[str]) -> list[tuple[str, int, str]]:
    hits = []
    for rel in paths:
        if Path(rel).name == "scrub_check.py":
            continue  # its own CODENAMES declaration is config, not a leaked combination
        p = ROOT / rel
        if not p.is_file():
            continue
        try:
            text = p.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        for i, line in enumerate(text.splitlines(), 1):
            ip_hit = IP_PORT_RE.search(line)
            if ip_hit and ip_hit.group(0) in KNOWN_SYSTEM_IP_PORTS:
                ip_hit = None
            if ip_hit or CODENAME_RE.search(line):
                hits.append((rel, i, line.strip()))
    return hits


def main() -> int:
    sys.stdout.reconfigure(errors="replace")   # a flagged line may hold characters the console code page lacks
    if "--selftest" in sys.argv:
        import tempfile
        with tempfile.TemporaryDirectory() as td:
            bad = Path(td) / "bad.md"
            bad.write_text("telefono de prueba `tegu`, IP:puerto `192.168.50.77:50123`\n",
                            encoding="utf-8")
            ok = Path(td) / "ok.md"
            ok.write_text("La PS4 vive en 192.168.137.2, puerto 8080 aparte en otra linea.\n",
                           encoding="utf-8")
            global ROOT
            saved, ROOT = ROOT, Path(td)
            try:
                hits_bad = scan(["bad.md"])
                hits_ok = scan(["ok.md"])
            finally:
                ROOT = saved
        assert len(hits_bad) == 1, f"expected 1 hit, got {hits_bad}"
        assert hits_ok == [], f"expected no hits, got {hits_ok}"
        print("scrub_check: selftest PASS")
        return 0

    paths = sys.argv[1:] or staged_files()
    hits = scan(paths)
    if hits:
        print("scrub_check: posible fingerprint de dispositivo personal en lo que vas a subir:")
        for rel, i, line in hits:
            print(f"  {rel}:{i}: {line}")
        print("Si es necesario para continuidad, generaliza (quita IP:puerto y codename) antes de commitear.")
        return 1
    print("scrub_check: limpio")
    return 0


if __name__ == "__main__":
    sys.exit(main())

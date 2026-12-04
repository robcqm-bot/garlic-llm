"""Kiwix OPDS/Metalink catalog resolver, downloader, and multi-ZIM library sync tool (stdlib-only)."""
from __future__ import annotations

import argparse
import concurrent.futures
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
from typing import Any
from urllib.parse import urlencode
import urllib.request
import xml.etree.ElementTree as ET

try:
    from pc import knowledge_corpus as kc
    from pc import rag_kiwix
except ModuleNotFoundError:
    import knowledge_corpus as kc  # type: ignore
    import rag_kiwix  # type: ignore

_META_NS = {"m": "urn:ietf:params:xml:ns:metalink"}
_ATOM_NS = {"a": "http://www.w3.org/2005/Atom"}


def parse_meta4(raw_xml: bytes | str) -> tuple[str, str, int]:
    """Extract highest-priority HTTPS URL, SHA-256 hex digest, and size from a Metalink v4 document."""
    root = ET.fromstring(raw_xml if isinstance(raw_xml, (bytes, bytearray)) else raw_xml.encode("utf-8"))
    file_el = root.find("m:file", _META_NS)
    if file_el is None:
        raise ValueError("metalink missing <file> element")
    size_text = file_el.findtext("m:size", "", _META_NS).strip()
    size_bytes = int(size_text) if size_text else 0
    sha_hex = ""
    for h in file_el.findall("m:hash", _META_NS):
        if h.attrib.get("type", "").lower() == "sha-256":
            cand = (h.text or "").strip().lower()
            if re.fullmatch(r"[0-9a-f]{64}", cand):
                sha_hex = cand
                break
    urls: list[tuple[int, str]] = []
    for u in file_el.findall("m:url", _META_NS):
        href = (u.text or "").strip()
        if href.startswith("https://"):
            prio = int(u.attrib.get("priority", "999") or "999")
            urls.append((prio, href))
    if not urls:
        raise ValueError("metalink missing HTTPS <url>")
    urls.sort(key=lambda item: item[0])
    return urls[0][1], sha_hex, size_bytes


def resolve_meta4(meta4_url: str, timeout: float = 25.0) -> tuple[str, str, int]:
    """Fetch and parse a remote .meta4 Metalink v4 URL."""
    if not meta4_url.startswith("https://"):
        raise ValueError("HTTPS metalink URL required")
    req = urllib.request.Request(meta4_url, headers={"User-Agent": "GarlicKnowledge/0.2"})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return parse_meta4(resp.read(1 << 20))


def discover_opds(names: list[str], prefer_nopic: bool = True) -> list[dict[str, Any]]:
    """Query Kiwix OPDS v2 catalog by book name and resolve Metalink v4 digests."""
    found: list[dict[str, Any]] = []
    for name in names:
        url = "https://library.kiwix.org/catalog/v2/entries?" + urlencode({"name": name, "count": 8})
        req = urllib.request.Request(url, headers={"User-Agent": "GarlicKnowledge/0.2"})
        with urllib.request.urlopen(req, timeout=25) as resp:
            root = ET.fromstring(resp.read(2 << 20))
        candidates: list[tuple[str, str, str, str, int]] = []
        for entry in root.findall("a:entry", _ATOM_NS):
            ename = entry.findtext("a:name", "", _ATOM_NS)
            if ename != name:
                continue
            title = entry.findtext("a:title", ename, _ATOM_NS)
            lang = entry.findtext("a:language", "eng", _ATOM_NS)
            updated = entry.findtext("a:updated", "", _ATOM_NS)[:10]
            for lk in entry.findall("a:link", _ATOM_NS):
                if lk.attrib.get("rel") == "http://opds-spec.org/acquisition/open-access":
                    href = lk.attrib.get("href", "")
                    length = int(lk.attrib.get("length", "0") or "0")
                    candidates.append((ename, title, lang, updated, length, href))  # type: ignore[arg-type]
        if not candidates:
            continue
        pick = next((c for c in candidates if prefer_nopic and "nopic" in c[5]), candidates[0])
        ename, title, lang, updated, _, meta4_href = pick
        direct_url, sha_hex, size_bytes = resolve_meta4(meta4_href)
        found.append(
            {
                "name": ename,
                "title": title,
                "language": lang,
                "edition": updated,
                "url": direct_url,
                "expected_sha256": sha_hex,
                "bytes": size_bytes,
                "landing_url": f"https://library.kiwix.org/#lang={lang.split(',')[0]}",
            }
        )
    return found


def fetch_catalog(
    catalog_path: Path,
    root: Path,
    tiers: set[str] | None = None,
    only: set[str] | None = None,
    workers: int = 4,
) -> dict[str, Any]:
    """Download selected catalog sources concurrently via knowledge_corpus.fetch() and measure throughput."""
    catalog = json.loads(Path(catalog_path).read_text(encoding="utf-8"))
    sources = catalog["sources"]
    if len({s["id"] for s in sources}) != len(sources):
        raise ValueError("duplicate source IDs in catalog")
    selected = [
        s
        for s in sources
        if (not tiers or s.get("batch_tier") in tiers) and (not only or s["id"] in only)
    ]
    selected.sort(key=lambda item: int(item.get("max_bytes", 0)))
    for s in selected:
        kc.validate(s)

    def _download_one(s: dict[str, Any]) -> dict[str, Any]:
        t0 = time.monotonic()
        try:
            res = kc.fetch(s, root)
            dt = max(1e-6, time.monotonic() - t0)
            b = int(res.get("bytes", 0))
            res["elapsed_seconds"] = round(dt, 2)
            res["mb_per_second"] = round((b / (1024 * 1024)) / dt, 2)
            return res
        except Exception as exc:
            return {
                "id": s["id"],
                "status": "failed",
                "error_type": type(exc).__name__,
                "error": str(exc)[:240],
            }

    started = time.monotonic()
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, int(workers))) as pool:
        results = list(pool.map(_download_one, selected))
    total_bytes = sum(int(r.get("bytes", 0)) for r in results if r.get("status") == "downloaded")
    elapsed = max(1e-6, time.monotonic() - started)
    return {
        "schema_version": 1,
        "selected": len(selected),
        "downloaded": sum(1 for r in results if r["status"] == "downloaded"),
        "verified_existing": sum(1 for r in results if r["status"] == "verified_existing"),
        "failed": sum(1 for r in results if r["status"] == "failed"),
        "downloaded_mb": round(total_bytes / (1024 * 1024), 2),
        "elapsed_seconds": round(elapsed, 2),
        "results": results,
    }


def _book_slug(sid: str, src: dict[str, Any], meta: dict[str, Any]) -> str:
    """Return a safe unique ZIM filename stem matching the expected Kiwix /content/ slug."""
    raw = str(meta.get("kiwix_book") or src.get("kiwix_book") or sid).strip()
    slug = re.sub(r"[^A-Za-z0-9_.-]+", "_", raw).strip(".")
    if not slug or ".." in slug:
        raise ValueError(f"invalid kiwix book slug for {sid!r}")
    return slug


def _link_zim(zim_path: Path, link_path: Path) -> None:
    """Create a zero-copy hard link (with cross-volume copy fallback) for kiwix-manage."""
    if link_path.exists() or link_path.is_symlink():
        link_path.unlink()
    try:
        os.link(zim_path, link_path)
    except OSError:
        shutil.copy2(zim_path, link_path)


def build_library_config(
    library_xml: Path,
    receipts: dict[str, dict[str, Any]],
    catalog_meta: dict[str, dict[str, Any]] | None = None,
) -> dict[str, Any]:
    """Parse Kiwix library.xml and receipts to produce a KiwixLibrary JSON config."""
    lib_path = Path(library_xml).resolve()
    lib_dir = lib_path.parent
    root = ET.fromstring(lib_path.read_text(encoding="utf-8"))
    by_path: dict[str, tuple[str, dict[str, Any], bool]] = {}
    for sid, rec in receipts.items():
        art = str((Path(rec["_dir"]) / "artifact.zim").resolve())
        by_path[art.lower()] = (sid, rec, False)
        if rec.get("_linked_path"):
            linked = str(Path(rec["_linked_path"]).resolve())
            by_path[linked.lower()] = (sid, rec, True)

    books: list[dict[str, Any]] = []
    for book_el in root.findall("book"):
        bid = book_el.attrib.get("id", "").strip()
        bpath = book_el.attrib.get("path", "").strip()
        if not bid or not bpath:
            continue
        bp = Path(bpath)
        resolved = str((bp if bp.is_absolute() else (lib_dir / bp)).resolve()).lower()
        if resolved not in by_path:
            continue
        sid, rec, is_linked = by_path[resolved]
        src = rec["source"]
        meta = (catalog_meta or {}).get(sid, {})
        book_slug = Path(bpath).stem if is_linked else (meta.get("kiwix_book") or src.get("kiwix_book") or Path(bpath).stem)
        domains = meta.get("domains") or src.get("domains") or ([src["domain"]] if src.get("domain") and src["domain"] != "general_archive" else [])
        books.append(
            {
                "source_id": sid,
                "book": book_slug,
                "uuid": bid if bid.startswith("urn:uuid:") else f"urn:uuid:{bid}",
                "edition": src.get("edition", ""),
                "archive_sha256": rec["sha256"],
                "license": src.get("license", ""),
                "domains": domains,
                "allow_critical": bool(meta.get("allow_critical", src.get("allow_critical", False))),
                "priority": int(meta.get("priority", src.get("priority", 100))),
                "base_url": meta.get("base_url", src.get("base_url", "https://es.wikipedia.org/wiki/")),
            }
        )
    if not books:
        raise ValueError("no verified ZIM books matched library.xml")
    return {"schema_version": 1, "books": books}


def sync_library(
    sources_dir: Path,
    kiwix_manage_exe: Path,
    library_xml: Path,
    config_out: Path,
    catalog_path: Path | None = None,
) -> dict[str, Any]:
    """Register all hash-verified ZIM files via unique hard-linked slugs and write KiwixLibrary config."""
    sources_dir = Path(sources_dir)
    library_xml = Path(library_xml)
    config_out = Path(config_out)
    catalog_meta: dict[str, dict[str, Any]] = {}
    if catalog_path and Path(catalog_path).exists():
        cat = json.loads(Path(catalog_path).read_text(encoding="utf-8"))
        catalog_meta = {s["id"]: s for s in cat.get("sources", [])}

    receipts: dict[str, dict[str, Any]] = {}
    zims: list[tuple[str, Path, Path]] = []
    seen_slugs: set[str] = set()
    books_dir = library_xml.parent / "kiwix-books"
    books_dir.mkdir(parents=True, exist_ok=True)
    for rec_path in sorted(sources_dir.glob("*/receipt.json")):
        rec = json.loads(rec_path.read_text(encoding="utf-8"))
        src = rec.get("source", {})
        if src.get("format") != "zim":
            continue
        zim_path = rec_path.parent / "artifact.zim"
        if not zim_path.exists() or zim_path.stat().st_size != rec.get("bytes"):
            continue
        if kc.digest_file(zim_path) != rec.get("sha256"):
            raise ValueError(f"hash mismatch on {zim_path}")
        sid = src["id"]
        slug = _book_slug(sid, src, catalog_meta.get(sid, {}))
        if slug in seen_slugs:
            slug = _book_slug(sid, {"id": sid}, {})
        if slug in seen_slugs:
            raise ValueError(f"duplicate kiwix book slug {slug!r}")
        seen_slugs.add(slug)
        link_path = books_dir / f"{slug}.zim"
        _link_zim(zim_path, link_path)
        rec["_dir"] = str(rec_path.parent)
        rec["_linked_path"] = str(link_path)
        receipts[sid] = rec
        zims.append((sid, zim_path, link_path))

    if not zims:
        raise ValueError("no verified ZIM artifacts found")

    expected_links = {lp.resolve() for _, _, lp in zims}
    for old in books_dir.glob("*.zim"):
        if old.resolve() not in expected_links:
            old.unlink()

    if library_xml.exists():
        library_xml.unlink()
    library_xml.parent.mkdir(parents=True, exist_ok=True)
    for sid, _zim_path, link_path in zims:
        proc = subprocess.run(
            [str(kiwix_manage_exe), str(library_xml), "add", str(link_path)],
            capture_output=True,
            text=True,
            timeout=60,
        )
        if proc.returncode != 0:
            raise RuntimeError(f"kiwix-manage failed on {sid}: {proc.stderr or proc.stdout}")

    cfg = build_library_config(library_xml, receipts, catalog_meta=catalog_meta)
    config_out.parent.mkdir(parents=True, exist_ok=True)
    config_out.write_text(json.dumps(cfg, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return {"books_registered": len(cfg["books"]), "library_xml": str(library_xml), "config_out": str(config_out)}


def selftest() -> dict[str, Any]:
    """Verify Metalink parsing, multi-book config generation, and critical-domain filtering offline."""
    sample_meta4 = """<?xml version="1.0" encoding="UTF-8"?>
<metalink xmlns="urn:ietf:params:xml:ns:metalink">
  <file name="sample.zim">
    <size>123456</size>
    <hash type="sha-256">0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef</hash>
    <url priority="2">https://mirror-b.example/sample.zim</url>
    <url priority="1">https://mirror-a.example/sample.zim</url>
  </file>
</metalink>"""
    url, sha, sz = parse_meta4(sample_meta4)
    assert url == "https://mirror-a.example/sample.zim" and sz == 123456 and len(sha) == 64

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        z1 = root / "s1" / "artifact.zim"
        z2 = root / "s2" / "artifact.zim"
        z1.parent.mkdir(parents=True)
        z2.parent.mkdir(parents=True)
        z1.write_bytes(b"zim1")
        z2.write_bytes(b"zim2")
        l1 = root / "kiwix-books" / "es-wiki.zim"
        l2 = root / "kiwix-books" / "devdocs_en_c_2026-10.zim"
        l1.parent.mkdir(parents=True)
        _link_zim(z1, l1)
        _link_zim(z2, l2)
        lib_xml = root / "library.xml"
        lib_xml.write_text(
            f'<library><book id="1111" path="{l1}" /><book id="2222" path="{l2}" /></library>',
            encoding="utf-8",
        )
        receipts = {
            "es-wiki": {
                "_dir": str(z1.parent),
                "_linked_path": str(l1),
                "sha256": "a" * 64,
                "source": {"id": "es-wiki", "edition": "2026-10", "license": "CC BY-SA", "domains": []},
            },
            "devdocs-c": {
                "_dir": str(z2.parent),
                "_linked_path": str(l2),
                "sha256": "b" * 64,
                "source": {
                    "id": "devdocs-c",
                    "edition": "2026-10",
                    "license": "MIT",
                    "domains": ["programming"],
                    "kiwix_book": "devdocs_en_c_2026-10",
                    "priority": 10,
                },
            },
        }
        cfg = build_library_config(lib_xml, receipts)
        assert {b["book"] for b in cfg["books"]} == {"es-wiki", "devdocs_en_c_2026-10"}
        cfg_path = root / "cfg.json"
        cfg_path.write_text(json.dumps(cfg), encoding="utf-8")
        lib = rag_kiwix.load(cfg_path)
        assert isinstance(lib, rag_kiwix.KiwixLibrary)
        assert [c["source_id"] for c, _ in lib.select_books("programming")] == ["devdocs-c", "es-wiki"]
        assert lib.select_books("medicine") == []
    return {"selftest": "pass", "meta4_url": url, "books": 2}


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("selftest")
    disc = sub.add_parser("discover")
    disc.add_argument("--names", nargs="+", required=True)
    ft = sub.add_parser("fetch")
    ft.add_argument("--catalog", type=Path, required=True)
    ft.add_argument("--root", type=Path, required=True)
    ft.add_argument("--tier", nargs="*")
    ft.add_argument("--only", nargs="*")
    ft.add_argument("--workers", type=int, default=4)
    ft.add_argument("--report", type=Path)
    sy = sub.add_parser("sync")
    sy.add_argument("--sources", type=Path, required=True)
    sy.add_argument("--kiwix-manage", type=Path, required=True)
    sy.add_argument("--library-xml", type=Path, required=True)
    sy.add_argument("--config-out", type=Path, required=True)
    sy.add_argument("--catalog", type=Path)

    if "--selftest" in sys.argv[1:]:
        print(json.dumps(selftest()))
        return 0
    a = p.parse_args()
    if a.cmd == "selftest":
        print(json.dumps(selftest()))
        return 0
    if a.cmd == "discover":
        print(json.dumps(discover_opds(a.names), ensure_ascii=False, indent=2))
        return 0
    if a.cmd == "fetch":
        res = fetch_catalog(
            a.catalog,
            a.root,
            tiers=set(a.tier) if a.tier else None,
            only=set(a.only) if a.only else None,
            workers=a.workers,
        )
        if a.report:
            a.report.parent.mkdir(parents=True, exist_ok=True)
            a.report.write_text(json.dumps(res, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(json.dumps({k: v for k, v in res.items() if k != "results"}, indent=2))
        return 1 if res["failed"] else 0
    if a.cmd == "sync":
        res = sync_library(a.sources, a.kiwix_manage, a.library_xml, a.config_out, a.catalog)
        print(json.dumps(res, indent=2))
        return 0
    return 1


if __name__ == "__main__":
    raise SystemExit(main())

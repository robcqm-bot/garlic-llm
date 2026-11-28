#!/usr/bin/env python3
"""Build verified binary .grag (Garlic RAG) v1 packs from Lastbook offline knowledge JSONs.

Binary layout (little-endian):
  Header (64 bytes):
    0..3   : magic "GRAG"
    4..7   : uint32 version = 1
    8..11  : uint32 doc_count
    12..15 : uint32 flags = 0
    16..19 : uint32 table_offset = 64
    20..23 : uint32 payload_offset = 64 + doc_count * 128
    24..31 : uint64 total_bytes
    32..63 : sha256[32] over file bytes [64 .. total_bytes)
  Record table (doc_count * 128 bytes):
    0..31   : id (UTF-8, NUL-terminated)
    32..55  : topic (UTF-8, NUL-terminated)
    56..103 : title (UTF-8, NUL-terminated)
    104..107: uint32 text_off (absolute file offset)
    108..111: uint32 text_len (UTF-8 byte length excl. NUL)
    112..115: uint32 token_count
    116..119: uint32 reserved = 0
    120..127: pad[8] = 0
  Payload:
    Concatenated NUL-terminated UTF-8 strings at [payload_offset .. total_bytes).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import struct
import tempfile
from pathlib import Path

MAGIC = b"GRAG"
VERSION = 1
HEADER_SIZE = 64
RECORD_SIZE = 128
MAX_ID_BYTES = 31
MAX_TOPIC_BYTES = 23
MAX_TITLE_BYTES = 47
MAX_CHUNK_BYTES = 1150
MAX_DOCS = 2048

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_SRC = ROOT.parent / "references" / "lastbook" / "content"
DEFAULT_OUT = ROOT / "chat" / "assets" / "rag" / "lastbook.grag"


def _utf8_trunc(text: str, max_bytes: int) -> bytes:
    clean = " ".join(str(text or "").split())
    raw = clean.encode("utf-8", errors="ignore")
    if len(raw) <= max_bytes:
        return raw
    cut = raw[:max_bytes]
    while cut and (cut[-1] & 0xC0) == 0x80:
        cut = cut[:-1]
    if cut and (cut[-1] & 0x80) != 0 and (cut[-1] & 0xC0) != 0xC0:
        # Unlikely fallback, decode/encode safely
        pass
    try:
        cut.decode("utf-8")
        return cut
    except UnicodeDecodeError:
        return clean.encode("ascii", errors="ignore")[:max_bytes]


def _pack_cstr(text: str, field_len: int) -> bytes:
    raw = _utf8_trunc(text, field_len - 1)
    return raw + b"\x00" * (field_len - len(raw))


def _ascii_tokens(text: str) -> list[str]:
    return re.findall(r"[a-z0-9]+", text.lower())


def _split_chunks(base_id: str, topic: str, title: str, lines: list[str]) -> list[dict]:
    chunks: list[dict] = []
    cur_lines: list[str] = []
    cur_bytes = 0
    part = 0

    def flush() -> None:
        nonlocal cur_lines, cur_bytes, part
        if not cur_lines:
            return
        body = "\n".join(cur_lines).strip()
        if not body:
            cur_lines = []
            cur_bytes = 0
            return
        part += 1
        cid = base_id if part == 1 and len(chunks) == 0 else f"{base_id}-p{part}"
        chunks.append({
            "id": cid,
            "topic": topic,
            "title": title,
            "text": body,
        })
        cur_lines = []
        cur_bytes = 0

    for line in lines:
        item = " ".join(str(line).split())
        if not item:
            continue
        item_b = _utf8_trunc(item, MAX_CHUNK_BYTES).decode("utf-8", errors="ignore")
        add_len = len(item_b.encode("utf-8")) + (1 if cur_lines else 0)
        if cur_lines and cur_bytes + add_len > MAX_CHUNK_BYTES:
            flush()
        cur_lines.append(item_b)
        cur_bytes += len(item_b.encode("utf-8")) + 1
    flush()
    return chunks


def extract_lastbook_chunks(content_dir: Path) -> list[dict]:
    chunks: list[dict] = []
    topics_dir = content_dir / "topics"
    if not topics_dir.is_dir():
        raise FileNotFoundError(f"Missing topics dir: {topics_dir}")

    for path in sorted(topics_dir.glob("*.json")):
        d = json.loads(path.read_text(encoding="utf-8"))
        topic = str(d.get("id") or path.stem)
        title = str(d.get("title") or topic)

        overview_lines = []
        if d.get("short"):
            overview_lines.append(f"Summary: {d['short']}")
        if d.get("intro"):
            overview_lines.append(str(d["intro"]))
        if d.get("keywords"):
            overview_lines.append("Keywords: " + ", ".join(str(k) for k in d["keywords"]))
        if d.get("related"):
            overview_lines.append("Related topics: " + ", ".join(str(r) for r in d["related"]))
        chunks.extend(_split_chunks(f"{topic}-overview", topic, title, overview_lines))

        for c in d.get("choices") or []:
            cid = str(c.get("id") or "step")
            label = str(c.get("label") or title)
            lines = []
            if c.get("hint"):
                lines.append(f"When: {c['hint']}")
            for r in c.get("read") or []:
                lbl = str(r.get("label") or "").strip()
                note = str(r.get("note") or "").strip()
                doc = str(r.get("doc") or "").strip()
                page = r.get("page")
                cite = f"[{doc}" + (f" p.{page}]" if page is not None else "]") if doc else ""
                entry = f"- {lbl}: {note} {cite}".strip()
                lines.append(entry)
            chunks.extend(_split_chunks(f"{topic}-{cid}", topic, label, lines))

        if d.get("limits"):
            lim_lines = []
            for item in d["limits"]:
                txt = str(item.get("text") or "").strip()
                doc = str(item.get("doc") or "").strip()
                page = item.get("page")
                cite = f"[{doc}" + (f" p.{page}]" if page is not None else "]") if doc else ""
                if txt:
                    lim_lines.append(f"- {txt} {cite}".strip())
            chunks.extend(_split_chunks(f"{topic}-limits", topic, f"{title} - Limits", lim_lines))

        if d.get("prepare"):
            prep_lines = []
            for item in d["prepare"]:
                lbl = str(item.get("label") or "").strip()
                note = str(item.get("note") or "").strip()
                doc = str(item.get("doc") or "").strip()
                page = item.get("page")
                cite = f"[{doc}" + (f" p.{page}]" if page is not None else "]") if doc else ""
                prep_lines.append(f"- {lbl}: {note} {cite}".strip())
            chunks.extend(_split_chunks(f"{topic}-prepare", topic, f"{title} - Prepare", prep_lines))

        if d.get("learn"):
            learn_lines = []
            for item in d["learn"]:
                lbl = str(item.get("label") or "").strip()
                note = str(item.get("note") or "").strip()
                doc = str(item.get("doc") or "").strip()
                cite = f"[{doc}]" if doc else ""
                learn_lines.append(f"- {lbl}: {note} {cite}".strip())
            chunks.extend(_split_chunks(f"{topic}-learn", topic, f"{title} - Learn", learn_lines))

    emg_dir = content_dir / "emergency"
    if emg_dir.is_dir():
        for path in sorted(emg_dir.glob("*.json")):
            d = json.loads(path.read_text(encoding="utf-8"))
            cc = str(d.get("code") or path.stem).lower()
            country = str(d.get("country") or cc.upper())
            for idx, svc in enumerate(d.get("services") or []):
                kind = str(svc.get("kind") or f"svc{idx}")
                name = str(svc.get("name") or kind)
                num = str(svc.get("number") or "")
                kws = []
                if isinstance(svc.get("keywords"), dict):
                    for arr in svc["keywords"].values():
                        kws.extend(str(x) for x in arr)
                lines = [
                    f"Country: {country} ({d.get('calling_code', '')})",
                    f"Service: {name} | Kind: {kind} | Number: {num}",
                ]
                if svc.get("when"):
                    lines.append(f"When: {svc['when']}")
                if kws:
                    lines.append("Keywords: " + ", ".join(kws))
                if svc.get("url"):
                    lines.append(f"URL: {svc['url']}")
                chunks.extend(_split_chunks(
                    f"emg-{cc}-{idx}-{kind}",
                    "emergency",
                    f"{country}: {name} ({num})",
                    lines,
                ))

    if not chunks or len(chunks) > MAX_DOCS:
        raise ValueError(f"Chunk count out of bounds: {len(chunks)}")
    return chunks


def serialize_grag(chunks: list[dict]) -> bytes:
    doc_count = len(chunks)
    if doc_count == 0 or doc_count > MAX_DOCS:
        raise ValueError(f"Invalid doc_count: {doc_count}")

    table_offset = HEADER_SIZE
    payload_offset = HEADER_SIZE + doc_count * RECORD_SIZE

    table_buf = bytearray()
    payload_buf = bytearray()
    seen_ids: set[str] = set()

    for idx, c in enumerate(chunks):
        raw_id = c["id"]
        if raw_id in seen_ids:
            raw_id = f"{raw_id[:24]}-{idx}"
        seen_ids.add(raw_id)

        text_bytes = _utf8_trunc(c["text"], MAX_CHUNK_BYTES)
        # Preserve newlines inside chunk payload
        raw_lines = "\n".join(line.strip() for line in str(c["text"]).splitlines() if line.strip())
        raw_text_b = raw_lines.encode("utf-8", errors="ignore")
        if len(raw_text_b) > MAX_CHUNK_BYTES:
            raw_text_b = _utf8_trunc(raw_lines, MAX_CHUNK_BYTES)
        if not raw_text_b:
            raise ValueError(f"Empty chunk text for {raw_id}")

        tok_cnt = max(1, len(_ascii_tokens(raw_text_b.decode("utf-8", errors="ignore"))))
        text_off = payload_offset + len(payload_buf)
        text_len = len(raw_text_b)

        payload_buf.extend(raw_text_b)
        payload_buf.append(0)

        rec = bytearray()
        rec.extend(_pack_cstr(raw_id, 32))
        rec.extend(_pack_cstr(c["topic"], 24))
        rec.extend(_pack_cstr(c["title"], 48))
        rec.extend(struct.pack("<IIII8s", text_off, text_len, tok_cnt, 0, b"\x00" * 8))
        assert len(rec) == RECORD_SIZE
        table_buf.extend(rec)

    body = bytes(table_buf) + bytes(payload_buf)
    total_bytes = HEADER_SIZE + len(body)
    digest = hashlib.sha256(body).digest()
    header = struct.pack(
        "<4sIIIIIQ32s",
        MAGIC,
        VERSION,
        doc_count,
        0,
        table_offset,
        payload_offset,
        total_bytes,
        digest,
    )
    assert len(header) == HEADER_SIZE
    return header + body


def verify_grag_bytes(blob: bytes) -> dict:
    if len(blob) < HEADER_SIZE:
        raise ValueError("Truncated header")
    magic, ver, doc_count, flags, tbl_off, pay_off, total_bytes, digest = struct.unpack(
        "<4sIIIIIQ32s", blob[:HEADER_SIZE]
    )
    if magic != MAGIC or ver != VERSION:
        raise ValueError("Bad GRAG header")
    if doc_count == 0 or doc_count > MAX_DOCS or flags != 0:
        raise ValueError("Invalid header counts/flags")
    if tbl_off != HEADER_SIZE or pay_off != HEADER_SIZE + doc_count * RECORD_SIZE:
        raise ValueError("Invalid offsets")
    if total_bytes != len(blob) or total_bytes <= pay_off:
        raise ValueError("Total byte length mismatch")
    if hashlib.sha256(blob[HEADER_SIZE:]).digest() != digest:
        raise ValueError("SHA-256 verification failed")
    for i in range(doc_count):
        off = tbl_off + i * RECORD_SIZE
        rec = blob[off : off + RECORD_SIZE]
        text_off, text_len, tok_cnt, _ = struct.unpack("<IIII", rec[104:120])
        if text_off < pay_off or text_len == 0 or text_len > MAX_CHUNK_BYTES or tok_cnt == 0:
            raise ValueError(f"Invalid record {i}")
        if text_off + text_len + 1 > total_bytes or blob[text_off + text_len] != 0:
            raise ValueError(f"Invalid payload bounds at record {i}")
    return {"doc_count": doc_count, "total_bytes": total_bytes, "sha256": digest.hex()}


def run_selftest() -> int:
    with tempfile.TemporaryDirectory() as tmp:
        tdir = Path(tmp) / "content"
        (tdir / "topics").mkdir(parents=True)
        (tdir / "emergency").mkdir(parents=True)
        (tdir / "topics" / "water.json").write_text(json.dumps({
            "id": "water",
            "title": "Safe water",
            "short": "Boil and filter water",
            "intro": "Bring clear water to a rolling boil for 1 minute.",
            "keywords": ["boil", "filter", "bleach"],
            "choices": [{
                "id": "boil",
                "label": "How to boil water",
                "hint": "Suspected germs",
                "read": [{"doc": "fema", "page": 13, "label": "Boiling steps", "note": "Boil for 1 minute and store clean."}],
            }],
            "limits": [{"text": "Boiling does not remove chemicals.", "doc": "fema", "page": 13}],
        }), encoding="utf-8")
        (tdir / "emergency" / "CL.json").write_text(json.dumps({
            "country": "Chile",
            "code": "CL",
            "calling_code": "+56",
            "services": [{"kind": "ambulance", "name": "SAMU", "number": "131", "when": "Medical emergency", "keywords": {"en": ["ambulance"]}}],
        }), encoding="utf-8")
        chunks = extract_lastbook_chunks(tdir)
        assert len(chunks) >= 4
        blob = serialize_grag(chunks)
        info = verify_grag_bytes(blob)
        assert info["doc_count"] == len(chunks)
        tampered = bytearray(blob)
        tampered[-2] ^= 0xFF
        try:
            verify_grag_bytes(bytes(tampered))
            raise AssertionError("Tamper check did not fail")
        except ValueError:
            pass
    print("SELFTEST PASS")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Build .grag v1 binary pack from Lastbook content JSONs.")
    ap.add_argument("--selftest", action="store_true", help="Run self-test and exit")
    ap.add_argument("--src", type=Path, default=DEFAULT_SRC, help="Path to lastbook/content directory")
    ap.add_argument("--out", type=Path, default=DEFAULT_OUT, help="Output .grag pack path")
    args = ap.parse_args(argv)
    if args.selftest:
        return run_selftest()
    chunks = extract_lastbook_chunks(args.src)
    blob = serialize_grag(chunks)
    info = verify_grag_bytes(blob)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(blob)
    print(f"BUILT_GRAG path={args.out} docs={info['doc_count']} bytes={info['total_bytes']} sha256={info['sha256']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

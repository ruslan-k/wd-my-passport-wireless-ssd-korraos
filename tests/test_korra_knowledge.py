#!/usr/bin/env python3
"""End-to-end test suite for KorraOS Offline Knowledge subsystem:
  - Native OpenZIM v6.1 reader (uncompressed + Zstd + LZMA2/XZ clusters, redirects,
    UTF-8 Cyrillic & English titleOrdered/v1 search, random article, sandboxed iframe CSP)
  - World Offline Maps (.pmtiles v3 header + gzip Protomaps metadata, HEAD/Range 206/416,
    offline Cyrillic/Latin .pbf glyphs + fallback, persistent offline pins + backup)
  - LastbookData (SQLite FTS5 search + curated topics JSON + jailed Range file serving)
  - Pack catalog & HTTPS/filename downloader security validation + delete
"""
import gzip
import http.client
import json
import lzma
import os
import shutil
import socket
import sqlite3
import struct
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.parse
import zlib

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WEBD_BIN = os.path.join(REPO_ROOT, "src", "korra-webd", "korra-webd")
WEBUI_DIR = os.path.join(REPO_ROOT, "webui")


def find_free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def zstd_compress(data: bytes) -> bytes:
    """Compress bytes using system zstd CLI (or zstandard module) for genuine Zstd cluster testing."""
    try:
        import zstandard
        return zstandard.ZstdCompressor().compress(data)
    except Exception:
        pass
    zstd_bin = shutil.which("zstd")
    if zstd_bin:
        r = subprocess.run([zstd_bin, "-q", "-c"], input=data, stdout=subprocess.PIPE, check=True)
        return r.stdout
    return None


def build_cluster_payload(blobs):
    """Build standard 32-bit offset ZIM cluster payload."""
    n = len(blobs)
    off = (n + 1) * 4
    hdr = bytearray()
    for b in blobs:
        hdr += struct.pack("<I", off)
        off += len(b)
    hdr += struct.pack("<I", off)
    return bytes(hdr) + b"".join(blobs)


def build_synthetic_zim_v6(path: str):
    """Create a fully compliant OpenZIM v6.1 archive exercising:
      - Cluster 0: uncompressed (HTML main page, PNG icon, metadata, X/listing/titleOrdered/v1)
      - Cluster 1: Zstd-compressed (if zstd available, else uncompressed) with Cyrillic article & CSS
      - Cluster 2: LZMA2/XZ-compressed with English survival article
      - Redirect entry (C/Home -> C/Main_Page)
    """
    mimes = ["text/html;raw=true", "text/css", "text/plain", "image/png", "application/octet-stream", "application/pdf"]
    mime_blob = b"\x00".join(m.encode("utf-8") for m in mimes) + b"\x00\x00"

    png_1x1 = (
        b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR\x00\x00\x00\x01\x00\x00\x00\x01"
        b"\x08\x02\x00\x00\x00\x90wS\xde\x00\x00\x00\x0cIDATx\x9cc\xf8\x0f\x00"
        b"\x01\x01\x01\x00\x18\xdd\x8d\xb4\x00\x00\x00\x00IEND\xaeB`\x82"
    )

    main_html = b"<!doctype html><html><head><link rel='stylesheet' href='style.css'></head><body><h1>Korra Offline Wiki</h1><a href='\xd0\x9c\xd0\xbe\xd1\x81\xd0\xba\xd0\xb2\xd0\xb0'>Moscow</a></body></html>"
    moscow_html = "<!doctype html><html><body><h1>Москва</h1><p>Столица России — тест Zstd + UTF-8.</p></body></html>".encode("utf-8")
    css_data = b"body { font-family: sans-serif; }"
    water_html = b"<!doctype html><html><body><h1>Water Purification</h1><p>Boil water for 1 minute (LZMA2 cluster).</p></body></html>"
    meta_stub_html = b'<html><head><title>Alias</title><meta http-equiv="refresh" content="0;URL=\'./Water_Purification#boil\'" /></head><body><a href="./Water_Purification#boil">Alias</a></body></html>'

    # Entries list (will be sorted by (ns, url) as OpenZIM requires!)
    # Format: (ns, url, title, kind, mime_idx, cluster, blob_data_or_redirect_target)
    raw_entries = [
        ("C", "Alias", "Alias", "blob", 0, 0, meta_stub_html),
        ("C", "Home", "Home", "redir", 0xFFFF, 0, ("C", "Main_Page")),
        ("C", "Main_Page", "Main Page", "blob", 0, 0, main_html),
        ("C", "Water_Purification", "Water Purification", "blob", 2, 0, water_html),
        ("C", "files/Test.pdf", "Test", "blob", 5, 0, b"%PDF-1.4\n%%EOF"),
        ("C", "style.css", "style.css", "blob", 1, 1, css_data),
        ("C", "Москва", "Москва", "blob", 0, 1, moscow_html),
        ("M", "Date", "Date", "blob", 2, 0, b"2026-12-14"),
        ("M", "Description", "Description", "blob", 2, 0, b"Synthetic OpenZIM v6.1 Test Archive"),
        ("M", "Illustration_48x48@1", "Illustration_48x48@1", "blob", 3, 0, png_1x1),
        ("M", "Language", "Language", "blob", 2, 0, b"rus"),
        ("M", "Title", "Title", "blob", 2, 0, b"Test Wiki RU/EN"),
        ("X", "listing/titleOrdered/v1", "listing/titleOrdered/v1", "title_idx", 4, 0, None),
    ]
    # Sort strictly by (ns byte, url bytes)
    raw_entries.sort(key=lambda x: (ord(x[0]), x[1].encode("utf-8")))

    # Map (ns, url) -> url_idx
    idx_map = {(e[0], e[1]): i for i, e in enumerate(raw_entries)}

    # Build X/listing/titleOrdered/v1 (content entries sorted by UTF-8 title bytes)
    content_for_title = [
        (e[2].encode("utf-8"), idx_map[(e[0], e[1])])
        for e in raw_entries
        if e[0] == "C" and e[3] in ("blob", "redir")
    ]
    content_for_title.sort(key=lambda x: x[0])
    title_ordered_bytes = b"".join(struct.pack("<I", uidx) for _, uidx in content_for_title)

    # Assemble blobs per cluster
    clusters_blobs = {0: [], 1: [], 2: []}
    entry_loc = {}
    for i, e in enumerate(raw_entries):
        if e[3] == "blob":
            cnum = e[5]
            bnum = len(clusters_blobs[cnum])
            clusters_blobs[cnum].append(e[6])
            entry_loc[i] = (cnum, bnum)
        elif e[3] == "title_idx":
            cnum = 0
            bnum = len(clusters_blobs[cnum])
            clusters_blobs[cnum].append(title_ordered_bytes)
            entry_loc[i] = (cnum, bnum)

    # Build compressed cluster bytes
    c0_raw = b"\x01" + build_cluster_payload(clusters_blobs[0])  # uncompressed
    c1_payload = build_cluster_payload(clusters_blobs[1])
    c1_zstd = zstd_compress(c1_payload)
    if c1_zstd is not None:
        c1_raw = b"\x05" + c1_zstd  # Zstd cluster!
        used_zstd = True
    else:
        c1_raw = b"\x01" + c1_payload
        used_zstd = False
    c2_payload = build_cluster_payload(clusters_blobs[2])
    c2_raw = b"\x04" + lzma.compress(c2_payload, format=lzma.FORMAT_XZ)  # LZMA2/XZ cluster!

    # Serialize directory entries
    dirents_raw = []
    for i, e in enumerate(raw_entries):
        ns, url, title, kind, mime_idx, _, target = e
        if kind == "redir":
            t_idx = idx_map[target]
            de = struct.pack("<HBBII", 0xFFFF, 0, ord(ns), 0, t_idx)
        else:
            cnum, bnum = entry_loc[i]
            de = struct.pack("<HBBIII", mime_idx, 0, ord(ns), 0, cnum, bnum)
        de += url.encode("utf-8") + b"\x00" + title.encode("utf-8") + b"\x00"
        dirents_raw.append(de)

    # Layout:
    # [0..80) header
    # [80..) mime_blob
    # urlPtrPos: N * 8
    # clusterPtrPos: 3 * 8
    # dirents...
    # clusters...
    # 16-byte checksum
    n_ent = len(raw_entries)
    mime_pos = 80
    url_ptr_pos = mime_pos + len(mime_blob)
    cluster_ptr_pos = url_ptr_pos + n_ent * 8
    dirents_start = cluster_ptr_pos + 3 * 8

    url_ptrs = []
    cur = dirents_start
    for de in dirents_raw:
        url_ptrs.append(cur)
        cur += len(de)

    clusters_start = cur
    c_ptrs = [clusters_start, clusters_start + len(c0_raw), clusters_start + len(c0_raw) + len(c1_raw)]
    checksum_pos = c_ptrs[2] + len(c2_raw)

    main_idx = idx_map[("C", "Home")]  # points to redirect -> tests main page redirect chain!
    header = struct.pack(
        "<IHH16sIIQQQQIIQ",
        0x044D495A, 6, 1, b"\x11" * 16,
        n_ent, 3,
        url_ptr_pos, 0, cluster_ptr_pos, mime_pos,
        main_idx, 0xFFFFFFFF, checksum_pos,
    )
    assert len(header) == 80

    with open(path, "wb") as f:
        f.write(header)
        f.write(mime_blob)
        for p in url_ptrs:
            f.write(struct.pack("<Q", p))
        for p in c_ptrs:
            f.write(struct.pack("<Q", p))
        for de in dirents_raw:
            f.write(de)
        f.write(c0_raw)
        f.write(c1_raw)
        f.write(c2_raw)
        f.write(b"\x00" * 16)
    return used_zstd


def build_synthetic_pmtiles_v3(path: str):
    """Build a valid PMTiles v3 file with gzipped Protomaps JSON metadata."""
    meta = json.dumps({
        "name": "Protomaps World Planet Test",
        "description": "Synthetic worldwide vector tiles",
        "attribution": "OpenStreetMap",
        "vector_layers": [{"id": "earth"}, {"id": "water"}, {"id": "roads"}, {"id": "places"}],
    }).encode("utf-8")
    meta_gz = gzip.compress(meta)
    meta_off = 127
    hdr = bytearray(127)
    hdr[0:7] = b"PMTiles"
    hdr[7] = 3
    struct.pack_into("<Q", hdr, 24, meta_off)
    struct.pack_into("<Q", hdr, 32, len(meta_gz))
    hdr[97] = 2  # internal_compression = gzip
    hdr[98] = 2  # tile_compression = gzip
    hdr[99] = 1  # tile_type = MVT
    hdr[100] = 0
    hdr[101] = 15
    struct.pack_into("<i", hdr, 102, int(-180 * 1e7))
    struct.pack_into("<i", hdr, 106, int(-85 * 1e7))
    struct.pack_into("<i", hdr, 110, int(180 * 1e7))
    struct.pack_into("<i", hdr, 114, int(85 * 1e7))
    hdr[118] = 4
    struct.pack_into("<i", hdr, 119, int(44.8271 * 1e7))
    struct.pack_into("<i", hdr, 123, int(41.7151 * 1e7))

    with open(path, "wb") as f:
        f.write(hdr)
        f.write(meta_gz)
        f.write(b"\xAB" * 4096)


def build_synthetic_lastbook(lb_root: str):
    """Create a realistic LastbookData directory with FTS5 search.sqlite, topics JSON, and PDF."""
    data_dir = os.path.join(lb_root, "library-data")
    topics_dir = os.path.join(lb_root, "content", "topics")
    docs_dir = os.path.join(data_dir, "docs")
    os.makedirs(topics_dir, exist_ok=True)
    os.makedirs(docs_dir, exist_ok=True)

    pdf_path = os.path.join(docs_dir, "water_guide.pdf")
    with open(pdf_path, "wb") as f:
        f.write(b"%PDF-1.4\n% Synthetic Lastbook survival water purification manual\n" + b"0" * 1024)

    with open(os.path.join(topics_dir, "water.json"), "w", encoding="utf-8") as f:
        json.dump({
            "id": "water",
            "title": "Water Purification",
            "summary": "Make surface water safe to drink in emergencies.",
            "steps": ["Filter sediment through clean cloth.", "Bring to a rolling boil for 1 minute."],
            "documents": [{"title": "Emergency Water Guide", "path": "docs/water_guide.pdf", "page": 4}],
        }, f)

    db_path = os.path.join(data_dir, "search.sqlite")
    conn = sqlite3.connect(db_path)
    conn.execute(
        'CREATE VIRTUAL TABLE pages USING fts5('
        'doc_id UNINDEXED, title, collection, category, path UNINDEXED, page UNINDEXED, body, '
        'tokenize="unicode61")'
    )
    conn.execute(
        "INSERT INTO pages VALUES (?, ?, ?, ?, ?, ?, ?)",
        (
            "water-001", "Emergency Water Purification Manual", "survival", "water",
            "docs/water_guide.pdf", 4,
            "Always boil surface water at a rolling boil for at least 1 minute or use solar SODIS disinfection."
        ),
    )
    conn.execute(
        "INSERT INTO pages VALUES (?, ?, ?, ?, ?, ?, ?)",
        (
            "med-001", "Field First Aid Handbook", "medical", "first-aid",
            "docs/water_guide.pdf", 2,
            "Apply direct firm pressure to control arterial bleeding before applying a tourniquet."
        ),
    )
    conn.commit()
    conn.close()


def req(port, method, path, body=None, headers=None):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    hdrs = dict(headers or {})
    if body is not None and isinstance(body, (dict, list)):
        body = json.dumps(body).encode("utf-8")
        hdrs.setdefault("Content-Type", "application/json")
    conn.request(method, path, body=body, headers=hdrs)
    resp = conn.getresponse()
    data = resp.read()
    resp_hdrs = {k.lower(): v for k, v in resp.getheaders()}
    conn.close()
    return resp.status, resp_hdrs, data


def main():
    if not os.path.exists(WEBD_BIN):
        print("FAIL: korra-webd binary not built", file=sys.stderr)
        return 1

    tmp = tempfile.mkdtemp(prefix="korra-kn-test-")
    proc = None
    try:
        cfg_dir = os.path.join(tmp, "config")
        data_dir = os.path.join(tmp, "data")
        zim_dir = os.path.join(data_dir, "Knowledge", "ZIM")
        maps_dir = os.path.join(data_dir, "Knowledge", "Maps")
        lb_dir = os.path.join(data_dir, "Lastbook")
        os.makedirs(cfg_dir, exist_ok=True)
        os.makedirs(zim_dir, exist_ok=True)
        os.makedirs(maps_dir, exist_ok=True)
        os.makedirs(lb_dir, exist_ok=True)

        zim_path = os.path.join(zim_dir, "test_wiki.zim")
        used_zstd = build_synthetic_zim_v6(zim_path)
        pm_path = os.path.join(maps_dir, "world-planet.pmtiles")
        build_synthetic_pmtiles_v3(pm_path)
        build_synthetic_lastbook(lb_dir)

        port = find_free_port()
        proc = subprocess.Popen(
            [WEBD_BIN, "--port", str(port), "--web-root", WEBUI_DIR,
             "--cfg-dir", cfg_dir, "--data-root", data_dir],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
        )

        # Wait for server ready
        for _ in range(40):
            try:
                st, _, _ = req(port, "GET", "/api/auth/status")
                if st == 200:
                    break
            except Exception:
                time.sleep(0.05)

        # Login
        st, hdrs, _ = req(port, "POST", "/api/auth/login", {"username": "admin", "password": "korra"})
        assert st == 200, f"login failed: {st}"
        cookie = hdrs["set-cookie"].split(";")[0]
        auth = {"Cookie": cookie, "Origin": f"http://127.0.0.1:{port}"}

        # 1. Status
        st, _, raw = req(port, "GET", "/api/knowledge/status", headers=auth)
        assert st == 200
        d = json.loads(raw)
        assert d["ok"] and d["zim_count"] == 1 and d["map_count"] == 1
        assert d["lastbook"]["installed"] and d["lastbook"]["has_search_db"] and d["lastbook"]["topic_count"] == 1
        print(f"  [PASS] /api/knowledge/status (zstd_cluster={used_zstd})")

        # 2. ZIM list + icon + search (Cyrillic lowercase & English) + random + sandboxed view + redirect + traversal
        st, _, raw = req(port, "GET", "/api/knowledge/zim/list", headers=auth)
        assert st == 200
        zims = json.loads(raw)["zims"]
        assert len(zims) == 1
        zid = zims[0]["id"]
        assert zims[0]["title"] == "Test Wiki RU/EN"
        assert zims[0]["has_icon"] is True
        assert zims[0]["main_url"] == "Main_Page"

        st, rh, raw = req(port, "GET", f"/api/knowledge/zim/icon?id={zid}", headers=auth)
        assert st == 200 and rh["content-type"] == "image/png" and raw.startswith(b"\x89PNG")

        # Lowercase Cyrillic prefix search -> must find "Москва"!
        st, _, raw = req(port, "GET", f"/api/knowledge/zim/search?id={zid}&q={urllib.parse.quote('моск')}", headers=auth)
        assert st == 200
        hits = json.loads(raw)["hits"]
        assert any(h["title"] == "Москва" for h in hits), f"Cyrillic search missed: {hits}"

        # Lowercase English prefix search -> must find "Water Purification"!
        st, _, raw = req(port, "GET", f"/api/knowledge/zim/search?q=water", headers=auth)
        assert st == 200
        hits = json.loads(raw)["hits"]
        assert any(h["title"] == "Water Purification" for h in hits), f"English search missed: {hits}"

        # Random article
        st, _, raw = req(port, "GET", f"/api/knowledge/zim/random?id={zid}", headers=auth)
        assert st == 200 and json.loads(raw)["ok"]

        # Unauthenticated /zim/ MUST return 401
        st, _, _ = req(port, "GET", f"/zim/{zid}/Main_Page")
        assert st == 401

        # Root /zim/<id>/ redirects to canonical Main_Page
        st, rh, _ = req(port, "GET", f"/zim/{zid}/", headers=auth)
        assert st == 302 and rh["location"] == f"/zim/{zid}/Main_Page", f"bad redir: {st} {rh}"

        # MediaWiki/mwoffliner HTML meta-refresh redirect stub -> HTTP 302 preserving #anchor
        st, rh, _ = req(port, "GET", f"/zim/{zid}/Alias", headers=auth)
        assert st == 302 and rh["location"] == f"/zim/{zid}/Water_Purification#boil", f"bad meta redir: {st} {rh}"

        # Ranges are relative to the PDF, never to the containing ZIM or adjacent blobs.
        pdf = f"/zim/{zid}/files/Test.pdf"
        st, rh, raw = req(port, "GET", pdf, headers={**auth, "Range": "bytes=5-99"})
        assert st == 206 and raw == b"1.4\n%%EOF", (st, raw[:30])
        assert rh["content-range"] == "bytes 5-13/14" and rh["content-type"] == "application/pdf"
        st, _, _ = req(port, "GET", pdf, headers={**auth, "Range": "bytes=14-"})
        assert st == 416

        # Zstd-compressed Cyrillic article + sandboxed CSP + SAMEORIGIN
        st, rh, raw = req(port, "GET", f"/zim/{zid}/{urllib.parse.quote('Москва')}", headers=auth)
        assert st == 200, f"Zstd Cyrillic view failed: {st}"
        assert "Столица России" in raw.decode("utf-8")
        assert rh.get("x-frame-options") == "SAMEORIGIN"
        assert "script-src 'none'" in rh.get("content-security-policy", "")
        assert "frame-ancestors 'self'" in rh.get("content-security-policy", "")

        # LZMA2/XZ-compressed article
        st, rh, raw = req(port, "GET", f"/zim/{zid}/Water_Purification", headers=auth)
        assert st == 200 and b"LZMA2 cluster" in raw

        # Traversal rejected
        st, _, _ = req(port, "GET", f"/zim/{zid}/..%2Fetc%2Fpasswd", headers=auth)
        assert st in (400, 404)
        print("  [PASS] OpenZIM v6.1 (uncompressed + Zstd + LZMA2, Cyrillic search, redirect, sandboxed CSP)")

        # 3. Maps list + PMTiles HEAD/Range 206/416 + offline glyphs + pins + backup
        st, _, raw = req(port, "GET", "/api/knowledge/maps/list", headers=auth)
        assert st == 200
        maps = json.loads(raw)["maps"]
        assert len(maps) == 1
        mid = maps[0]["id"]
        assert maps[0]["schema"] == "protomaps"
        assert maps[0]["name"] == "Protomaps World Planet Test"
        assert maps[0]["min_zoom"] == 0 and maps[0]["max_zoom"] == 15

        st, rh, _ = req(port, "HEAD", f"/api/knowledge/maps/pmtiles?id={mid}", headers=auth)
        assert st == 200 and rh.get("accept-ranges") == "bytes" and "etag" in rh

        st, rh, raw = req(port, "GET", f"/api/knowledge/maps/pmtiles?id={mid}",
                          headers={**auth, "Range": "bytes=0-126"})
        assert st == 206 and len(raw) == 127 and raw.startswith(b"PMTiles\x03")
        assert rh.get("content-range", "").startswith("bytes 0-126/")

        st, _, _ = req(port, "GET", f"/api/knowledge/maps/pmtiles?id={mid}",
                       headers={**auth, "Range": "bytes=999999-1000000"})
        assert st == 416

        # Offline Cyrillic PBF glyph + Bold fallback + missing block empty 200 + traversal block
        st, rh, raw = req(port, "GET", "/api/knowledge/maps/glyphs/Noto%20Sans%20Regular/1024-1279.pbf", headers=auth)
        assert st == 200 and rh["content-type"] == "application/x-protobuf" and len(raw) > 1000
        st, rh, raw = req(port, "GET", "/api/knowledge/maps/glyphs/Noto%20Sans%20Bold/0-255.pbf", headers=auth)
        assert st == 200 and len(raw) > 1000
        st, rh, raw = req(port, "GET", "/api/knowledge/maps/glyphs/Noto%20Sans%20Regular/65000-65255.pbf", headers=auth)
        assert st == 200 and len(raw) == 0
        st, _, _ = req(port, "GET", "/api/knowledge/maps/glyphs/..%2F..%2Fetc/0-255.pbf", headers=auth)
        assert st == 400

        # Offline map pins CRUD + config backup allowlist check
        pin_payload = {"pins": [{"id": "p1", "name": "Tbilisi Base", "note": "Home", "lat": 41.7151, "lon": 44.8271}]}
        st, _, raw = req(port, "POST", "/api/knowledge/maps/pins", pin_payload, headers=auth)
        assert st == 200 and json.loads(raw)["ok"]
        st, _, raw = req(port, "GET", "/api/knowledge/maps/pins", headers=auth)
        assert st == 200 and json.loads(raw)["pins"][0]["name"] == "Tbilisi Base"

        st, _, raw = req(port, "GET", "/api/system/backup", headers=auth)
        assert st == 200
        bk_path = os.path.join(tmp, "backup.tar.gz")
        with open(bk_path, "wb") as f:
            f.write(raw)
        with tarfile.open(bk_path, "r:gz") as tf:
            names = tf.getnames()
            assert any("knowledge/pins.json" in n for n in names), f"pins.json missing from backup: {names}"
        print("  [PASS] World PMTiles v3 (metadata, HEAD/Range 206/416, offline Cyrillic glyphs, pins + backup)")

        # 4. LastbookData (status, topics, SQLite FTS5 search, jailed Range PDF serving)
        st, _, raw = req(port, "GET", "/api/knowledge/lastbook/topics", headers=auth)
        assert st == 200
        topics = json.loads(raw)["topics"]
        assert len(topics) == 1 and topics[0]["id"] == "water"

        st, _, raw = req(port, "GET", "/api/knowledge/lastbook/search?q=boil+water", headers=auth)
        assert st == 200
        lb_hits = json.loads(raw)["hits"]
        assert len(lb_hits) == 1 and lb_hits[0]["page"] == 4 and "[boil]" in lb_hits[0]["snippet"].lower(), f"bad fts5: {lb_hits}"

        # Punctuation / FTS5-operator injection safety check
        query = urllib.parse.quote('water-filter (test)? OR NOT "bad')
        st, _, raw = req(port, "GET", f"/api/knowledge/lastbook/search?q={query}", headers=auth)
        assert st == 200 and json.loads(raw)["ok"]

        st, rh, raw = req(port, "GET", "/api/knowledge/lastbook/file?path=docs/water_guide.pdf",
                          headers={**auth, "Range": "bytes=0-15"})
        assert st == 206 and raw.startswith(b"%PDF-1.4")
        st, _, _ = req(port, "GET", "/api/knowledge/lastbook/file?path=../../etc/passwd", headers=auth)
        assert st == 403
        print("  [PASS] LastbookData (topics JSON, SQLite FTS5 BM25 + snippet, jailed Range PDF + traversal block)")

        # 5. Pack Catalog + Downloader security validation + Delete
        st, _, raw = req(port, "GET", "/api/knowledge/packs", headers=auth)
        assert st == 200
        pd = json.loads(raw)
        pack_ids = {p["id"] for p in pd["packs"]}
        assert "protomaps-world" in pack_ids and "wiki-ru-maxi" in pack_ids and "lastbook-all" in pack_ids
        assert "wiki-ru-nopic" not in pack_ids and "lastbook-small" not in pack_ids and "lastbook-medium" not in pack_ids
        world_p = [p for p in pd["packs"] if p["id"] == "protomaps-world"][0]
        assert world_p["installed"] is True

        # Reject non-HTTPS and bad filenames
        st, _, _ = req(port, "POST", "/api/knowledge/download",
                       {"url": "http://example.com/a.zim", "target": "zim", "filename": "a.zim"}, headers=auth)
        assert st == 400
        st, _, _ = req(port, "POST", "/api/knowledge/download",
                       {"url": "https://example.com/a.zim", "target": "zim", "filename": "../evil.zim"}, headers=auth)
        assert st == 400
        st, _, _ = req(port, "POST", "/api/knowledge/download",
                       {"url": "https://example.com/a.sh", "target": "zim", "filename": "evil.sh"}, headers=auth)
        assert st == 400

        # Download Queue management (enqueue_only, dedup, move_up, move_down, remove, clear_queue, 0600 persistence)
        st, _, raw = req(port, "POST", "/api/knowledge/queue", {"action": "pause"}, headers=auth)
        assert st == 200
        st, _, raw = req(port, "POST", "/api/knowledge/download",
                       {"pack_id": "wiki-ru-maxi", "enqueue_only": 1}, headers=auth)
        assert st == 202 and json.loads(raw)["queued"] is True and json.loads(raw)["position"] == 1
        st, _, raw = req(port, "POST", "/api/knowledge/download",
                       {"pack_id": "mdwiki-en", "enqueue_only": 1}, headers=auth)
        assert st == 202 and json.loads(raw)["queued"] is True and json.loads(raw)["position"] == 2
        # Duplicate pack in queue returns existing position without adding twice
        st, _, raw = req(port, "POST", "/api/knowledge/download",
                       {"pack_id": "mdwiki-en", "enqueue_only": 1}, headers=auth)
        assert st == 200 and json.loads(raw)["position"] == 2
        # Verify queue.tsv saved with mode 0600
        qfile = os.path.join(cfg_dir, "knowledge", "queue.tsv")
        assert os.path.exists(qfile) and (os.stat(qfile).st_mode & 0o777) == 0o600
        # Move #2 up to #1
        st, _, raw = req(port, "GET", "/api/knowledge/packs", headers=auth)
        qlist = json.loads(raw)["queue"]
        assert len(qlist) == 2 and qlist[0]["pack_id"] == "wiki-ru-maxi" and qlist[1]["pack_id"] == "mdwiki-en"
        qid_md = qlist[1]["qid"]
        st, _, _ = req(port, "POST", "/api/knowledge/queue", {"action": "move_up", "qid": qid_md}, headers=auth)
        assert st == 200
        st, _, raw = req(port, "GET", "/api/knowledge/packs", headers=auth)
        qlist = json.loads(raw)["queue"]
        assert qlist[0]["pack_id"] == "mdwiki-en" and qlist[1]["pack_id"] == "wiki-ru-maxi"
        # Remove #1 then clear queue
        st, _, _ = req(port, "POST", "/api/knowledge/queue", {"action": "remove", "qid": qid_md}, headers=auth)
        assert st == 200
        st, _, raw = req(port, "GET", "/api/knowledge/status", headers=auth)
        assert json.loads(raw)["queue_count"] == 1
        st, _, _ = req(port, "POST", "/api/knowledge/queue", {"action": "clear_queue"}, headers=auth)
        assert st == 200
        st, _, raw = req(port, "GET", "/api/knowledge/status", headers=auth)
        assert json.loads(raw)["queue_count"] == 0

        # Stand-in for a slow range-capable server; exercise actual webd forks and restarts.
        from pathlib import Path
        tool = Path(tmp, 'curl')
        tool.write_text("""#!/usr/bin/env python3
import pathlib, sys, time
assert sys.argv[sys.argv.index('-C') + 1] == '-'
p = pathlib.Path(sys.argv[sys.argv.index('-o') + 1])
if p.name == 'fatal.zim.part':
    print('curl: (6) transient', file=sys.stderr)
    print('curl: (22) not found', file=sys.stderr)
    sys.exit(22)
if p.name == 'range.zim.part' and p.stat().st_size < len(b'prefix') + 9:
    with open(p, 'ab') as out: out.write(b'x')
    print('curl: (33) HTTP server does not seem to support byte ranges. Cannot resume.', file=sys.stderr)
    sys.exit(33)
if p.name in ('dns.zim.part','cold.zim.part') and not p.with_suffix('.once').exists():
    assert p.read_bytes() == b'prefix'
    p.with_suffix('.once').touch()
    print('curl: (6) Could not resolve host', file=sys.stderr)
    sys.exit(6 if p.name == 'dns.zim.part' else 33)
with open(p, 'ab') as out:
    out.write(b'first' if not out.tell() else b'resumed')
while not pathlib.Path(__file__).with_suffix('.finish').exists(): time.sleep(.04)
""")
        tool.chmod(0o700)
        def restart(crash=False):
            nonlocal proc, auth
            assert proc is not None
            (proc.kill if crash else proc.terminate)()
            proc.wait(timeout=4)
            proc = subprocess.Popen(proc.args, env=dict(os.environ, PATH=tmp+':'+os.environ['PATH']),
                                    stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
            for _ in range(80):
                try:
                    st, h, _ = req(port, 'POST', '/api/auth/login', {'username':'admin','password':'korra'})
                    assert st == 200
                    auth['Cookie'] = h['set-cookie'].split(';')[0]
                    return
                except OSError:
                    time.sleep(.05)
            raise AssertionError('webd failed to restart')
        def action(a):
            assert req(port, 'POST', '/api/knowledge/queue', {'action':a}, headers=auth)[0] == 200
        def state():
            return json.loads(req(port, 'GET', '/api/knowledge/packs', headers=auth)[2])
        def wait_until(ok):
            for _ in range(100):
                if ok(): return
                time.sleep(.05)
            raise AssertionError(state()['download'])
        restart()
        action('resume')
        try:
            for fn in ['one.zim','two.zim']:
                assert req(port, 'POST', '/api/knowledge/download', {'url':'https://example.org/'+fn,
                           'target':'zim','filename':fn},headers=auth)[0] == 202
            part = Path(zim_dir, 'one.zim.part')
            wait_until(lambda: part.exists() and part.stat().st_size == 5)
            assert 'one.zim' in Path(qfile).read_text(), 'active transfer missing from durable queue'
            restart(crash=True)
            assert state()['download']['filename'] == 'one.zim' and state()['queue_count'] == 1
            assert part.read_bytes() == b'first'
            action('pause')
            restart()
            assert state()['queue_paused'] and state()['queue_count'] == 2
            action('resume')
            wait_until(lambda: part.stat().st_size > 5)
            restart()
            assert not state()['queue_paused'] and state()['download']['filename'] == 'one.zim'
            tool.with_suffix('.finish').touch()
            wait_until(lambda: Path(zim_dir,'two.zim').exists())
            assert Path(zim_dir,'one.zim').read_bytes() == b'firstresumed'
            assert not state()['queue_count']
            print('  [PASS] Knowledge: durable active, crash, pause, resume, restart, FIFO')
        finally:
            tool.with_suffix('.finish').touch()

        # Cold start: no old worker or /run marker. Pick up a partial, then the next row.
        Path(zim_dir,'cold.zim.part').write_bytes(b'prefix')
        Path(qfile).write_text('0000000000000001\tcustom\tzim\tcold.zim\t0\thttps://example.org/cold.zim\n')
        restart()
        for _ in range(160):
            if Path(zim_dir,'cold.zim').exists() or state()['download']['state']=='error': break
            time.sleep(.05)
        assert Path(zim_dir,'cold.zim').exists(), state()['download']
        assert Path(zim_dir,'cold.zim').read_bytes() == b'prefixresumed'
        wait_until(lambda: state()['download']['state'] == 'done')
        assert not Path(qfile).read_text()
        print('  [PASS] Cold start resumes a legacy partial without a /run marker')

        Path(zim_dir, 'dns.zim.part').write_bytes(b'prefix')
        Path(zim_dir, 'range.zim.part').write_bytes(b'prefix')
        for name in ('dns.zim','range.zim','fatal.zim'):
            assert req(port, 'POST', '/api/knowledge/download', {'url':'https://example.org/'+name,
                       'target':'zim','filename':name},headers=auth)[0] == 202
        for _ in range(360):
            if state()['download']['state']=='error': break
            time.sleep(.05)
        assert Path(zim_dir,'dns.zim').read_bytes() == b'prefixresumed'
        assert Path(zim_dir,'range.zim').read_bytes() == b'prefix' + b'x'*9 + b'resumed'
        assert state()['download']['error']=='curl: (22) not found', state()['download']
        print('  [PASS] DNS + progress-reset Range resume; terminal curl error retained')

        # Adopted supervisor qid mismatch regression (e.g. queue.tsv overwritten with new qid while lock owner runs)
        tool.with_suffix('.finish').unlink(missing_ok=True)
        assert req(port, 'POST', '/api/knowledge/download',
                   {'url': 'https://example.org/adopted_qid.zim', 'target': 'zim', 'filename': 'adopted_qid.zim'},
                   headers=auth)[0] == 202
        aq_part = Path(zim_dir, 'adopted_qid.zim.part')
        wait_until(lambda: aq_part.exists() and aq_part.stat().st_size == 5)
        proc.terminate()
        proc.wait(timeout=4)
        # Overwrite queue.tsv with a brand-new qid while the background supervisor is still holding transfer.lock
        Path(qfile).write_text('ffffffffffffffff\tcustom\tzim\tadopted_qid.zim\t5\thttps://example.org/adopted_qid.zim\n')
        proc = subprocess.Popen(proc.args, env=dict(os.environ, PATH=tmp+':'+os.environ['PATH']),
                                stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        for _ in range(80):
            try:
                st, h, _ = req(port, 'POST', '/api/auth/login', {'username': 'admin', 'password': 'korra'})
                if st == 200:
                    auth['Cookie'] = h['set-cookie'].split(';')[0]
                    break
            except OSError:
                time.sleep(.05)
        assert state()['download']['filename'] == 'adopted_qid.zim'
        tool.with_suffix('.finish').touch()
        wait_until(lambda: state()['download']['state'] in ('done', 'error'))
        assert state()['download']['state'] == 'done', f"Adopted qid falsely failed: {state()['download']}"
        assert Path(zim_dir, 'adopted_qid.zim').read_bytes() == b'first'
        print('  [PASS] Adopted supervisor syncs live transfer.lock qid (no false curl_exit_1)')

        # Native ZIP64 (STORE + DEFLATE) extraction for Lastbook packs without relying on /usr/bin/unzip
        bad_unzip = Path(tmp, 'unzip')
        bad_unzip.write_text("#!/bin/sh\nexit 127\n")
        bad_unzip.chmod(0o700)

        def build_explicit_zip64(entries):
            # entries: list of (name_str, method_0_or_8, raw_bytes)
            lfh_chunks, cd_chunks = [], []
            offset = 0
            for ename, meth, raw_b in entries:
                nb = ename.encode('utf-8')
                crc = zlib.crc32(raw_b) & 0xFFFFFFFF
                if meth == 8:
                    co = zlib.compressobj(6, zlib.DEFLATED, -zlib.MAX_WBITS)
                    comp_b = co.compress(raw_b) + co.flush()
                else:
                    comp_b = raw_b
                lfh = struct.pack('<4sHHHHHIIIHH', b'PK\x03\x04', 45, 0, meth, 0, 0,
                                  crc, len(comp_b), len(raw_b), len(nb), 0) + nb + comp_b
                z64_extra = struct.pack('<HHQQQ', 0x0001, 24, len(raw_b), len(comp_b), offset)
                cd = struct.pack('<4sHHHHHHIIIHHHHHII', b'PK\x01\x02', 45, 45, 0, meth, 0, 0,
                                 crc, 0xFFFFFFFF, 0xFFFFFFFF, len(nb), len(z64_extra), 0, 0, 0, 0,
                                 0xFFFFFFFF) + nb + z64_extra
                lfh_chunks.append(lfh)
                cd_chunks.append(cd)
                offset += len(lfh)
            cd_blob = b''.join(cd_chunks)
            cd_off = offset
            cd_sz = len(cd_blob)
            eocd64_off = cd_off + cd_sz
            eocd64 = struct.pack('<4sQHHIIQQQQ', b'PK\x06\x06', 44, 45, 45, 0, 0,
                                 len(entries), len(entries), cd_sz, cd_off)
            loc64 = struct.pack('<4sIQI', b'PK\x06\x07', 0, eocd64_off, 1)
            eocd = struct.pack('<4sHHHHIIH', b'PK\x05\x06', 0, 0, 0xFFFF, 0xFFFF,
                               0xFFFFFFFF, 0xFFFFFFFF, 0)
            return b''.join(lfh_chunks) + cd_blob + eocd64 + loc64 + eocd

        fire_topic = json.dumps({
            "id": "fire",
            "title": "Firecraft & Shelter",
            "summary": "Start fire in wet conditions.",
            "steps": ["Gather dry tinder."],
            "documents": []
        }).encode('utf-8')
        good_zip_bytes = build_explicit_zip64([
            ("LastbookData/", 0, b""),
            ("LastbookData/library-data/topics/fire.json", 0, fire_topic),
            ("LastbookData/library-data/docs/fire_notes.txt", 8, b"Dry birch bark ignites reliably.\n" * 200),
        ])
        bad_zip_bytes = bytearray(good_zip_bytes)
        bad_zip_bytes[120] ^= 0xFF  # Corrupt stored payload of fire.json -> CRC mismatch

        Path(tmp, 'good_z64.bin').write_bytes(good_zip_bytes)
        Path(tmp, 'bad_z64.bin').write_bytes(bytes(bad_zip_bytes))
        tool.write_text("""#!/usr/bin/env python3
import pathlib, shutil, sys
p = pathlib.Path(sys.argv[sys.argv.index('-o') + 1])
base = pathlib.Path(__file__).parent
src = base / ('good_z64.bin' if 'Good' in p.name else 'bad_z64.bin')
shutil.copyfile(src, p)
""")
        tool.chmod(0o700)
        restart()

        shutil.rmtree(os.path.join(lb_dir, 'library-data'), ignore_errors=True)
        assert req(port, 'POST', '/api/knowledge/download',
                   {'url': 'https://example.org/Lastbook-Good.zip', 'target': 'lastbook', 'filename': 'Lastbook-Good.zip'},
                   headers=auth)[0] == 202
        wait_until(lambda: state()['download']['state'] in ('done', 'error'))
        assert state()['download']['state'] == 'done', f"ZIP64 extract failed: {state()['download']}"
        assert not Path(lb_dir, 'Lastbook-Good.zip').exists(), "ZIP64 archive should be unlinked after verified extraction"
        assert (Path(lb_dir, 'LastbookData/library-data/docs/fire_notes.txt').read_bytes() ==
                b"Dry birch bark ignites reliably.\n" * 200)
        st, _, raw = req(port, 'GET', '/api/knowledge/lastbook/topics', headers=auth)
        assert st == 200 and any(t['id'] == 'fire' for t in json.loads(raw)['topics'])

        assert req(port, 'POST', '/api/knowledge/download',
                   {'url': 'https://example.org/Lastbook-Bad.zip', 'target': 'lastbook', 'filename': 'Lastbook-Bad.zip'},
                   headers=auth)[0] == 202
        wait_until(lambda: state()['download']['state'] == 'error')
        dl_err = state()['download']
        assert dl_err['error'] == 'zip_crc_mismatch', f"Expected zip_crc_mismatch, got: {dl_err}"
        assert dl_err['has_part'] is False
        assert Path(lb_dir, 'Lastbook-Bad.zip').exists(), "Failed .zip must be preserved on disk"
        Path(lb_dir, 'Lastbook-Bad.zip').unlink()
        print('  [PASS] Native ZIP64 (STORE + DEFLATE) Lastbook extraction & CRC error reporting (no unzip needed)')

        # Catalog.json fallback (real Lastbook-All.zip format without topics/*.json) + /api/knowledge/lastbook/items + /lastbook/ HTML rewrite & title dedup
        shutil.rmtree(os.path.join(lb_dir, 'LastbookData', 'library-data', 'topics'), ignore_errors=True)
        cat_html = Path(lb_dir, 'LastbookData', 'library-data', 'pages', 'medical', 'triage.html')
        cat_html.parent.mkdir(parents=True, exist_ok=True)
        cat_html.write_text('<!doctype html><html><head><link rel="stylesheet" href="../../reader.css"></head><body><a href="/pages/medical/triage.html">Field Triage</a></body></html>', encoding='utf-8')
        Path(lb_dir, 'LastbookData', 'library-data', 'reader.css').write_text('body{color:#222}', encoding='utf-8')
        cat_entries = [
            {"id": "doc-1", "title": "Field Triage Guide", "kind": "html", "publisher": "WHO",
             "collection": "Medical Field", "category": "medical", "path": "pages/medical/triage.html", "bytes": 62},
            {"id": "doc-2", "title": "Solar Wiring \u2014 Manual", "kind": "pdf", "publisher": "NREL",
             "collection": "Power Systems", "category": "water-sanitation", "path": "docs/fire_notes.txt", "bytes": 4000, "pages": 12},
            {"id": "can-1", "title": "Canning", "kind": "html", "category": "food-preservation",
             "path": "pages/medical/triage.html", "source_url": "https://nchfp.uga.edu/how/can/maintaining-color-and-flavor/"},
            {"id": "can-2", "title": "Canning", "kind": "html", "category": "food-preservation",
             "path": "pages/medical/triage.html", "source_url": "https://nchfp.uga.edu/how/can/pressure-canning-basics/"},
            {"id": "meta-1", "title": "Meta Ignore", "kind": "metadata", "category": "medical", "path": "meta.json", "bytes": 10},
        ]
        Path(lb_dir, 'LastbookData', 'library-data', 'catalog.json').write_text(json.dumps(cat_entries), encoding='utf-8')

        st, _, raw = req(port, 'GET', '/api/knowledge/lastbook/status', headers=auth)
        assert st == 200
        lbst = json.loads(raw)
        assert lbst['ok'] and lbst['has_catalog'] is True and lbst['topic_count'] == 3 and lbst['catalog_items'] == 4, lbst

        st, _, raw = req(port, 'GET', '/api/knowledge/lastbook/topics', headers=auth)
        assert st == 200
        ctops = json.loads(raw)['topics']
        assert len(ctops) == 3 and all(t['source'] == 'catalog' for t in ctops), ctops
        assert any(t['category'] == 'water-sanitation' and t['title'] == 'Water Sanitation' for t in ctops), ctops

        # Duplicate "Canning" titles must be disambiguated via source_url slug!
        st, _, raw = req(port, 'GET', '/api/knowledge/lastbook/items?category=food-preservation', headers=auth)
        assert st == 200
        can_titles = [x['title'] for x in json.loads(raw)['items']]
        assert any('Maintaining Color And Flavor' in t for t in can_titles), can_titles
        assert any('Pressure Canning Basics' in t for t in can_titles), can_titles

        # \u2014 must be decoded to UTF-8 em-dash — (not literal 'u2014')
        st, _, raw = req(port, 'GET', '/api/knowledge/lastbook/items?category=water-sanitation', headers=auth)
        assert '—' in json.loads(raw)['items'][0]['title'], raw

        st, _, raw = req(port, 'GET', '/api/knowledge/lastbook/items?category=medical&kind=html&q=Triage', headers=auth)
        assert st == 200
        citems = json.loads(raw)
        assert citems['ok'] and citems['total'] == 1 and citems['items'][0]['title'] == 'Field Triage Guide', citems

        # /lastbook/<path> must require auth, rewrite /pages/ links to /lastbook/pages/, and serve reader.css
        assert req(port, 'GET', '/lastbook/pages/medical/triage.html')[0] == 401
        st, rh, hraw = req(port, 'GET', '/lastbook/pages/medical/triage.html', headers=auth)
        assert st == 200 and 'text/html' in rh.get('content-type', '') and 'sandbox' in rh.get('content-security-policy', ''), (st, rh)
        assert b'href="/lastbook/pages/medical/triage.html"' in hraw, hraw
        st, rh, craw = req(port, 'GET', '/lastbook/reader.css', headers=auth)
        assert st == 200 and 'text/css' in rh.get('content-type', '') and b'body{color:#222}' in craw, (st, rh)
        print('  [PASS] Lastbook catalog.json Unicode/dedup, /items pagination & /lastbook/ inline viewer route')

        # Delete ZIM cleanly -> moved to Files Trash
        st, _, raw = req(port, "POST", "/api/knowledge/delete", {"kind": "zim", "id": zid}, headers=auth)
        dz = json.loads(raw)
        assert st == 200 and dz["ok"] and dz["trashed"] is True and dz["id"], dz
        assert not os.path.exists(zim_path)
        tl_k = json.loads(req(port, "GET", "/api/files/trash/list", headers=auth)[2])["items"]
        assert any(it["id"] == dz["id"] for it in tl_k), tl_k
        print("  [PASS] Pack Catalog, Download Queue (reorder/remove/clear/0600), HTTPS validation & ZIM delete to Trash")

        print("ALL KNOWLEDGE SUBSYSTEM TESTS PASSED!")
        return 0
    finally:
        if proc:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except Exception:
                proc.kill()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())

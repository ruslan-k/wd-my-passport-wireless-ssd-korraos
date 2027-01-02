#!/usr/bin/env python3
"""Integration & security tests for KorraOS Audiobooks player (/api/audiobooks/*)."""
import hashlib
import http.client
import json
import os
import shutil
import socket
import subprocess
import tempfile
import time
import urllib.parse

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WEBD = os.path.join(REPO, "src", "korra-webd", "korra-webd")
WEBUI = os.path.join(REPO, "webui")

FAKE_JPG = b"\xff\xd8\xff\xe0\x00\x10JFIF\x00\x01\x01\x00\x00\x01\x00\x01\x00\x00\xff\xd9"
FAKE_PNG = b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR\x00\x00\x00\x01\x00\x00\x00\x01\x08\x02\x00\x00\x00\x90wS\xde\x00\x00\x00\x0cIDATx\x9cc\xf8\xcf\xc0\x00\x00\x03\x01\x01\x00\x18\xdd\x8d\xb0\x00\x00\x00\x00IEND\xaeB`\x82"


def req(port, method, path, body=None, headers=None):
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
    hdrs = dict(headers or {})
    if isinstance(body, (dict, list)):
        body = json.dumps(body).encode("utf-8")
        hdrs.setdefault("Content-Type", "application/json")
    c.request(method, path, body=body, headers=hdrs)
    r = c.getresponse()
    data = r.read()
    res_hdrs = {k.lower(): v for k, v in r.getheaders()}
    c.close()
    return r.status, res_hdrs, data


def start_webd(data_root, cfg_dir):
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    proc = subprocess.Popen(
        [WEBD, "--port", str(port), "--tls-port", "0", "--web-root", WEBUI,
         "--data-root", data_root, "--cfg-dir", cfg_dir],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )
    cookie = None
    for _ in range(40):
        try:
            st, hdrs, _ = req(port, "POST", "/api/auth/login", {"username": "admin", "password": "korra"})
            if st == 200:
                cookie = hdrs["set-cookie"].split(";")[0]
                break
        except Exception:
            pass
        time.sleep(0.1)
    assert cookie, "Login failed"
    return proc, port, cookie


def main():
    assert os.path.exists(WEBD), f"Missing binary: {WEBD}"
    tmpd = tempfile.mkdtemp(prefix="korra_ab_test_")
    try:
        data_root = os.path.join(tmpd, "data")
        cfg_dir = os.path.join(tmpd, "cfg")
        os.makedirs(data_root, exist_ok=True)
        os.makedirs(cfg_dir, exist_ok=True)

        proc, port, cookie = start_webd(data_root, cfg_dir)
        try:
            # 1. Unauthenticated 401 on all audiobooks endpoints
            for ep in ["/api/audiobooks/list", "/api/audiobooks/tracks?book=Test",
                       "/api/audiobooks/cover?book=Test", "/api/audiobooks/stream?path=Test/1.mp3",
                       "/api/audiobooks/state"]:
                st, _, _ = req(port, "GET", ep)
                assert st == 401, (ep, st)
            st, _, _ = req(port, "POST", "/api/audiobooks/state", {"repeat_one": True})
            assert st == 401, st
            print("1. Unauthenticated 401 guards: PASS")

            # 2. Missing /mnt/data/Audiobooks handled cleanly
            st, _, body = req(port, "GET", "/api/audiobooks/list", headers={"Cookie": cookie})
            assert st == 200
            d = json.loads(body)
            assert d["ok"] is True and d["exists"] is False and d["total_books"] == 0 and d["books"] == [], d
            print("2. Missing Audiobooks dir graceful empty response: PASS")

            # 3. Populate Audiobooks hierarchy with subdirs, natural numbers, Cyrillic, loose m4b, hidden, symlink
            ab_dir = os.path.join(data_root, "Audiobooks")
            dune = os.path.join(ab_dir, "Dune")
            os.makedirs(os.path.join(dune, "CD1"), exist_ok=True)
            os.makedirs(os.path.join(dune, "CD2"), exist_ok=True)
            os.makedirs(os.path.join(dune, "CD10"), exist_ok=True)
            os.makedirs(os.path.join(dune, ".hidden_sub"), exist_ok=True)

            sample_mp3 = b"ID3\x03\x00\x00\x00\x00\x00\x00" + (b"\xff\xfb\x90\x00" + b"A" * 413) * 16
            sample_sha = hashlib.sha256(sample_mp3).hexdigest()

            for rel in [
                "00 Intro.mp3",
                "CD1/01.mp3",
                "CD1/2.mp3",
                "CD1/10.mp3",
                "CD2/01.mp3",
                "CD10/01.mp3",
                ".hidden.mp3",
                ".hidden_sub/secret.mp3",
                "notes.txt",
            ]:
                p = os.path.join(dune, rel)
                with open(p, "wb") as f:
                    f.write(sample_mp3 if rel.endswith(".mp3") else b"plain text")
            with open(os.path.join(dune, "other.png"), "wb") as f:
                f.write(FAKE_PNG)
            with open(os.path.join(dune, "Cover.jpg"), "wb") as f:
                f.write(FAKE_JPG)
            os.symlink("/etc/passwd", os.path.join(dune, "evil.mp3"))

            cyr = os.path.join(ab_dir, "Стругацкие - Пикник")
            os.makedirs(cyr, exist_ok=True)
            with open(os.path.join(cyr, "Глава 1.opus"), "wb") as f:
                f.write(b"OggS" + b"\x00" * 512)

            # Loose top-level single-file audiobook + empty dir (must be excluded)
            with open(os.path.join(ab_dir, "Standalone.m4b"), "wb") as f:
                f.write(b"\x00\x00\x00\x18ftypM4B " + b"\x00" * 512)
            os.makedirs(os.path.join(ab_dir, "EmptyFolder"), exist_ok=True)

            st, _, body = req(port, "GET", "/api/audiobooks/list", headers={"Cookie": cookie})
            assert st == 200
            d = json.loads(body)
            names = [b["name"] for b in d["books"]]
            assert d["exists"] is True and d["total_books"] == 3, d
            assert set(names) == {"Dune", "Standalone.m4b", "Стругацкие - Пикник"}, names
            by_name = {b["name"]: b for b in d["books"]}
            assert by_name["Dune"]["tracks"] == 6 and by_name["Dune"]["has_cover"] is True, by_name["Dune"]
            assert by_name["Standalone.m4b"]["is_dir"] is False and by_name["Standalone.m4b"]["tracks"] == 1
            # Search filter
            st, _, body = req(port, "GET", "/api/audiobooks/list?q=" + urllib.parse.quote("Пикник"), headers={"Cookie": cookie})
            assert len(json.loads(body)["books"]) == 1
            print("3. Top-level folder listing, subdir counts, Cyrillic search & exclusions: PASS")

            # 4. Natural sequential order across subdirectories
            st, _, body = req(port, "GET", "/api/audiobooks/tracks?book=Dune", headers={"Cookie": cookie})
            assert st == 200
            trks = json.loads(body)["tracks"]
            rels = [t["rel"] for t in trks]
            want = ["00 Intro.mp3", "CD1/01.mp3", "CD1/2.mp3", "CD1/10.mp3", "CD2/01.mp3", "CD10/01.mp3"]
            assert rels == want, f"Order mismatch: {rels} != {want}"
            print("4. Natural sequential order across subdirectories (root -> CD1 1,2,10 -> CD2 -> CD10): PASS")

            # 5. Cover art preference (Cover.jpg > other.png) + ETag 304
            st, hdrs, cov = req(port, "GET", "/api/audiobooks/cover?book=Dune", headers={"Cookie": cookie})
            assert st == 200 and hdrs["content-type"] == "image/jpeg" and cov == FAKE_JPG, (st, hdrs)
            etag = hdrs["etag"]
            st, _, cov304 = req(port, "GET", "/api/audiobooks/cover?book=Dune",
                                headers={"Cookie": cookie, "If-None-Match": etag})
            assert st == 304 and cov304 == b"", st
            st, _, _ = req(port, "GET", "/api/audiobooks/cover?book=Standalone.m4b", headers={"Cookie": cookie})
            assert st == 404, st
            print("5. Cover detection (prefer Cover.jpg) + ETag/304: PASS")

            # 6. Forked HTTP Range streaming + security guards (traversal, non-audio, symlink)
            spath = urllib.parse.quote("Dune/CD1/2.mp3")
            st, hdrs, full_bytes = req(port, "GET", f"/api/audiobooks/stream?path={spath}", headers={"Cookie": cookie})
            assert st == 200 and hdrs["content-type"] == "audio/mpeg"
            assert hashlib.sha256(full_bytes).hexdigest() == sample_sha

            st, hdrs, part = req(port, "GET", f"/api/audiobooks/stream?path={spath}",
                                 headers={"Cookie": cookie, "Range": "bytes=10-109"})
            assert st == 206 and len(part) == 100 and part == sample_mp3[10:110], (st, len(part))

            st, _, _ = req(port, "GET", f"/api/audiobooks/stream?path={spath}",
                           headers={"Cookie": cookie, "Range": "bytes=9999999-99999999"})
            assert st == 416, st

            for bad in ["../etc/passwd", "Dune/notes.txt", "Dune/evil.mp3"]:
                st, _, _ = req(port, "GET", "/api/audiobooks/stream?path=" + urllib.parse.quote(bad),
                               headers={"Cookie": cookie})
                assert st in (403, 404), (bad, st)
            st, _, _ = req(port, "GET", "/api/audiobooks/tracks?book=../etc", headers={"Cookie": cookie})
            assert st == 400, st
            print("6. Forked HTTP Range streaming (200/206/416) & traversal/symlink/non-audio guards: PASS")

            # 7. Playback state persistence (last_book, pos, repeat_one, rate, multi-book + restart)
            st, _, body = req(port, "POST", "/api/audiobooks/state", {
                "book": "Dune",
                "track": "CD1/2.mp3",
                "pos": 342.75,
                "dur": 1200.0,
                "idx": 2,
                "total": 6,
                "repeat_one": True,
                "rate": 1.25,
            }, headers={"Cookie": cookie})
            assert st == 200
            d = json.loads(body)
            assert d["last_book"] == "Dune" and d["repeat_one"] is True and abs(d["rate"] - 1.25) < 1e-3, d
            assert d["books"]["Dune"]["track"] == "CD1/2.mp3" and abs(d["books"]["Dune"]["pos"] - 342.75) < 1e-2

            # Update a second book without losing Dune's saved position
            st, _, body = req(port, "POST", "/api/audiobooks/state", {
                "book": "Стругацкие - Пикник",
                "track": "Глава 1.opus",
                "pos": 88.5,
                "dur": 900.0,
                "idx": 0,
                "total": 1,
                "repeat_one": False,
            }, headers={"Cookie": cookie})
            assert st == 200
            d = json.loads(body)
            assert d["last_book"] == "Стругацкие - Пикник" and d["repeat_one"] is False
            assert "Dune" in d["books"] and abs(d["books"]["Dune"]["pos"] - 342.75) < 1e-2

            st_file = os.path.join(data_root, ".korraos", "audiobooks", "state.conf")
            assert os.path.exists(st_file) and (os.stat(st_file).st_mode & 0o777) == 0o600
        finally:
            proc.terminate()
            proc.wait(timeout=5)

        # Restart korra-webd and verify state persisted across daemon restart
        proc2, port2, cookie2 = start_webd(data_root, cfg_dir)
        try:
            st, _, body = req(port2, "GET", "/api/audiobooks/state", headers={"Cookie": cookie2})
            assert st == 200
            d = json.loads(body)
            assert d["last_book"] == "Стругацкие - Пикник" and d["repeat_one"] is False and abs(d["rate"] - 1.25) < 1e-3, d
            assert abs(d["books"]["Dune"]["pos"] - 342.75) < 1e-2
            assert abs(d["books"]["Стругацкие - Пикник"]["pos"] - 88.5) < 1e-2
            print("7. State persistence (last_book, position, repeat_one, rate, multi-book, restart): PASS")

            # 8. Delete single track (unauth 401, traversal/hidden/non-audio/symlink/dir guards, missing 404, state cleanup)
            st, _, _ = req(port2, "POST", "/api/audiobooks/delete-track", {"path": "Dune/CD1/2.mp3"})
            assert st == 401, st
            for bad_p in ["../etc/passwd", "/etc/passwd", ".hidden.mp3", "Dune/.hidden.mp3", "Dune/CD1/../01.mp3"]:
                st, _, _ = req(port2, "POST", "/api/audiobooks/delete-track", {"path": bad_p}, headers={"Cookie": cookie2})
                assert st == 400, (bad_p, st)
            for forbidden_p in ["Dune/notes.txt", "Dune/Cover.jpg", "Dune/CD1"]:
                st, _, _ = req(port2, "POST", "/api/audiobooks/delete-track", {"path": forbidden_p}, headers={"Cookie": cookie2})
                assert st == 403, (forbidden_p, st)
            st, _, _ = req(port2, "POST", "/api/audiobooks/delete-track", {"path": "Dune/evil.mp3"}, headers={"Cookie": cookie2})
            assert st in (403, 404) and os.path.lexists(os.path.join(dune, "evil.mp3")), st
            st, _, _ = req(port2, "POST", "/api/audiobooks/delete-track", {"path": "Dune/CD1/missing.mp3"}, headers={"Cookie": cookie2})
            assert st == 404, st

            st, _, body = req(port2, "POST", "/api/audiobooks/delete-track", {"path": "Dune/CD1/2.mp3"}, headers={"Cookie": cookie2})
            dt = json.loads(body)
            assert st == 200 and dt["ok"] is True and dt["trashed"] is True and dt["id"], (st, body)
            tl = json.loads(req(port2, "GET", "/api/files/trash/list", headers={"Cookie": cookie2})[2])["items"]
            assert any(it["id"] == dt["id"] and it["path"] == "/Audiobooks/Dune/CD1/2.mp3" for it in tl), tl
            assert not os.path.exists(os.path.join(data_root, "Audiobooks", "Dune", "CD1", "2.mp3"))
            assert os.path.exists(os.path.join(data_root, "Audiobooks", "Dune", "CD1", "01.mp3"))

            st, _, body = req(port2, "GET", "/api/audiobooks/tracks?book=Dune", headers={"Cookie": cookie2})
            rels_after = [t["rel"] for t in json.loads(body)["tracks"]]
            assert rels_after == ["00 Intro.mp3", "CD1/01.mp3", "CD1/10.mp3", "CD2/01.mp3", "CD10/01.mp3"], rels_after

            st, _, body = req(port2, "GET", "/api/audiobooks/state", headers={"Cookie": cookie2})
            d = json.loads(body)
            assert "Dune" not in d["books"] and "Стругацкие - Пикник" in d["books"], d
            print("8. Single track delete + state cleanup & security guards: PASS")

            # 9. Delete audiobook (unauth 401, traversal 400, missing 404, recursive dir + loose file + state cleanup)
            st, _, _ = req(port2, "POST", "/api/audiobooks/delete", {"book": "Dune"})
            assert st == 401, st
            for bad_b in ["../etc", ".", "..", "Dune/CD1", ".hidden"]:
                st, _, _ = req(port2, "POST", "/api/audiobooks/delete", {"book": bad_b}, headers={"Cookie": cookie2})
                assert st == 400, (bad_b, st)
            st, _, _ = req(port2, "POST", "/api/audiobooks/delete", {"book": "NoSuchBook"}, headers={"Cookie": cookie2})
            assert st == 404, st

            st, _, body = req(port2, "POST", "/api/audiobooks/delete", {"book": "Dune"}, headers={"Cookie": cookie2})
            db = json.loads(body)
            assert st == 200 and db["ok"] is True and db["trashed"] is True and db["id"], (st, body)
            assert not os.path.exists(os.path.join(data_root, "Audiobooks", "Dune"))

            st, _, body = req(port2, "POST", "/api/audiobooks/delete", {"book": "Standalone.m4b"}, headers={"Cookie": cookie2})
            ds = json.loads(body)
            assert st == 200 and ds["ok"] is True and ds["trashed"] is True and ds["id"], (st, body)
            assert not os.path.exists(os.path.join(data_root, "Audiobooks", "Standalone.m4b"))
            tl = json.loads(req(port2, "GET", "/api/files/trash/list", headers={"Cookie": cookie2})[2])["items"]
            assert any(it["id"] == db["id"] and it["path"] == "/Audiobooks/Dune" for it in tl), tl
            assert any(it["id"] == ds["id"] and it["path"] == "/Audiobooks/Standalone.m4b" for it in tl), tl

            st, _, body = req(port2, "GET", "/api/audiobooks/list", headers={"Cookie": cookie2})
            names = [b["name"] for b in json.loads(body)["books"]]
            assert names == ["Стругацкие - Пикник"], names

            st, _, body = req(port2, "GET", "/api/audiobooks/state", headers={"Cookie": cookie2})
            d = json.loads(body)
            assert "Dune" not in d["books"] and "Стругацкие - Пикник" in d["books"], d
            print("9. Recursive audiobook delete + single-file delete + state cleanup & guards: PASS")
        finally:
            proc2.terminate()
            proc2.wait(timeout=5)

        print("ALL 9 KORRA-AUDIOBOOKS TESTS PASSED!")
    finally:
        shutil.rmtree(tmpd, ignore_errors=True)


if __name__ == "__main__":
    main()

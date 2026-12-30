#!/usr/bin/env python3
"""Host integration tests for korra-webd HTTP/REST backend & Web UI."""
import gzip
import hashlib
import http.client
import http.cookiejar
import json
import os
import shutil
import ssl
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
BIN = os.path.join(REPO, "src", "korra-webd", "korra-webd")


def main():
    if not os.path.exists(BIN):
        subprocess.check_call(["make", "-C", os.path.join(REPO, "src", "korra-webd"), "all"])

    tmpd = tempfile.mkdtemp(prefix="korra_webd_test_")
    os.makedirs(os.path.join(tmpd, "data"))
    os.makedirs(os.path.join(tmpd, "cfg"))
    log_dir = os.path.join(tmpd, "logs")
    os.makedirs(log_dir)
    with open(os.path.join(log_dir, "messages.1"), "w") as f:
        f.write(
            "Dec 14 17:00:01 korraos authpriv.info dropbear[100]: Child connection from 192.168.50.10\n"
            "Dec 14 17:00:02 korraos kern.warn kernel: [ 10.0] [I2C0] KHz = 100, div_h = 127\n"
        )
    with open(os.path.join(log_dir, "messages.0"), "w") as f:
        f.write(
            "Dec 14 17:01:01 korraos kern.debug kernel: [ 20.0] Set regulator-6 voltage selector as 20\n"
            "Dec 14 17:01:02 korraos daemon.info korra-net: wlan0 connected 192.168.50.53\n"
        )
    with open(os.path.join(log_dir, "messages"), "w") as f:
        f.write(
            "Dec 14 17:02:01 korraos kern.info kernel: [ 30.0]  [clk] frequency change: [ 720 > 1100]\n"
            "Dec 14 17:02:05 korraos authpriv.notice dropbear[100]: Pubkey auth succeeded for 'root'\n"
        )
    with open(os.path.join(log_dir, "dmesg.log"), "w") as f:
        f.write(
            "[ 0.000000] Booting Linux on physical CPU 0x0\n"
            "[ 1.234567] [I2C0] KHz = 100, div_h = 127\n"
            "[ 2.345678] EXT4-fs (sda1): mounted filesystem\n"
        )
    with open(os.path.join(log_dir, "samba-smbd.log"), "w") as f:
        f.write("smbd version 4.22.11 started.\n")
    bat_hist_file = os.path.join(tmpd, "bat-hist")
    with open(bat_hist_file, "w") as f:
        f.write("# mode=0\n100 84 3950\n160 84 3952\n")
    hwd_file = os.path.join(tmpd, "hwd.json")
    with open(hwd_file, "w") as f:
        json.dump({
            "mcu_version": "5.19",
            "battery_percent": 84,
            "charging": True,
            "battery_mv": 4080,
            "temp_c": [38, 41, 28, 29],
        }, f)

    env = os.environ.copy()
    env["KORRA_LOG_DIR"] = log_dir
    env["KORRA_BAT_HISTORY"] = bat_hist_file
    proc = subprocess.Popen([
        BIN, "--port", "18899", "--tls-port", "18943",
        "--debrid-sock", os.path.join(tmpd, "fake-debrid.sock"),
        "--web-root", os.path.join(REPO, "webui"),
        "--data-root", os.path.join(tmpd, "data"),
        "--cfg-dir", os.path.join(tmpd, "cfg"),
        "--hwd-state", hwd_file,
    ], env=env, umask=0o077)
    try:
        time.sleep(0.4)
        cj = http.cookiejar.CookieJar()
        op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(cj))
        base = "http://127.0.0.1:18899"

        # 1. Unauthenticated API must return 401
        try:
            op.open(f"{base}/api/system/overview")
            raise AssertionError("Expected 401")
        except urllib.error.HTTPError as e:
            assert e.code == 401, e.code
        print("1. Unauth 401: PASS")

        # 2. Static UI serves index.html, app.css, app.js, favicons + gzip + ETag/304 + non-blocking Keep-Alive
        for asset in ("/", "/app.css", "/app.js"):
            r = op.open(f"{base}{asset}")
            assert r.status == 200 and len(r.read()) > 100
        for fav_path, fav_mime in (
            ("/favicon.svg", "image/svg+xml"),
            ("/favicon.ico", "image/x-icon"),
            ("/apple-touch-icon.png", "image/png"),
        ):
            r = op.open(f"{base}{fav_path}")
            assert r.status == 200 and len(r.read()) > 100, fav_path
            assert (r.headers.get("Content-Type") or "").startswith(fav_mime), (fav_path, r.headers.get("Content-Type"))
        # 2b. Verify gzip compression, ETag, Cache-Control: no-cache, Vary, and 304 Not Modified
        raw_js = open(os.path.join(REPO, "webui", "app.js"), "rb").read()
        r_gz = op.open(urllib.request.Request(f"{base}/app.js", headers={"Accept-Encoding": "gzip"}))
        assert r_gz.status == 200
        assert (r_gz.headers.get("Content-Encoding") or "").lower() == "gzip"
        assert "no-cache" in (r_gz.headers.get("Cache-Control") or "")
        assert "Accept-Encoding" in (r_gz.headers.get("Vary") or "")
        etag_gz = r_gz.headers.get("ETag")
        assert etag_gz and etag_gz.endswith('-gz"'), etag_gz
        gz_bytes = r_gz.read()
        assert len(gz_bytes) < len(raw_js) * 0.4, (len(gz_bytes), len(raw_js))
        assert gzip.decompress(gz_bytes) == raw_js
        # Conditional GET with matching ETag returns 304 Not Modified with empty body
        try:
            op.open(urllib.request.Request(
                f"{base}/app.js",
                headers={"Accept-Encoding": "gzip", "If-None-Match": etag_gz},
            ))
            raise AssertionError("Expected 304 Not Modified")
        except urllib.error.HTTPError as e:
            assert e.code == 304, e.code
            assert e.read() == b""
            assert e.headers.get("ETag") == etag_gz
        # 2c. Verify HTTP/1.1 Keep-Alive connection reuse + zero-blocking yield to concurrent client
        kc = http.client.HTTPConnection("127.0.0.1", 18899, timeout=5)
        try:
            seen_fds = []
            for pth in ("/app.css", "/app.js", "/api/auth/status", "/"):
                kc.request("GET", pth, headers={"Accept-Encoding": "gzip"})
                resp = kc.getresponse()
                body_b = resp.read()
                assert resp.status == 200 and len(body_b) > 0, (pth, resp.status)
                assert (resp.getheader("Connection") or "").lower() == "keep-alive", resp.getheaders()
                seen_fds.append(kc.sock.fileno())
            assert len(set(seen_fds)) == 1, f"Expected single reused TCP socket, got {seen_fds}"
            # While kc stays open & idle in 300ms Keep-Alive wait, a 2nd client must NOT block
            t0 = time.monotonic()
            r2 = op.open(f"{base}/api/auth/status")
            dt = time.monotonic() - t0
            assert r2.status == 200 and dt < 0.15, f"Keep-Alive blocked 2nd client for {dt:.3f}s"
        finally:
            kc.close()
        # 2d. Idle/preconnected sockets (Chrome speculative preconnect) must never stall other requests
        import socket
        idle = []
        try:
            for _ in range(3):
                idle.append(socket.create_connection(("127.0.0.1", 18899), timeout=5))
            tctx = ssl.create_default_context()
            tctx.check_hostname = False
            tctx.verify_mode = ssl.CERT_NONE
            try:
                socket.create_connection(("127.0.0.1", 18943), timeout=1).close()
                have_tls = True
            except OSError:
                have_tls = False  # host build without GnuTLS
            if have_tls:
                for _ in range(2):
                    raw = socket.create_connection(("127.0.0.1", 18943), timeout=5)
                    idle.append(tctx.wrap_socket(raw))  # handshake done, then idle (no request)
                idle.append(socket.create_connection(("127.0.0.1", 18943), timeout=5))  # TCP only, no ClientHello
            time.sleep(0.1)
            t0 = time.monotonic()
            r3 = op.open(f"{base}/api/auth/status")
            dt = time.monotonic() - t0
            assert r3.status == 200 and dt < 0.5, f"Idle preconnected sockets blocked request for {dt:.3f}s"
            if have_tls:
                t0 = time.monotonic()
                hs = http.client.HTTPSConnection("127.0.0.1", 18943, timeout=5, context=tctx)
                hs.request("GET", "/api/auth/status")
                hr = hs.getresponse()
                hr.read()
                dt = time.monotonic() - t0
                assert hr.status == 200 and dt < 1.0, f"Idle sockets blocked HTTPS request for {dt:.3f}s"
                hs.close()
            # Interleaved keep-alive reuse across two connections (pooled, not closed on concurrency)
            ka1 = http.client.HTTPConnection("127.0.0.1", 18899, timeout=5)
            ka2 = http.client.HTTPConnection("127.0.0.1", 18899, timeout=5)
            for _ in range(3):
                for kk in (ka1, ka2):
                    kk.request("GET", "/api/auth/status")
                    rr = kk.getresponse()
                    rr.read()
                    assert rr.status == 200
            fds = (ka1.sock.fileno(), ka2.sock.fileno())
            ka1.request("GET", "/app.css")
            rr = ka1.getresponse()
            rr.read()
            assert rr.status == 200 and ka1.sock.fileno() == fds[0]
            ka1.close()
            ka2.close()
            # Idle socket that was already preconnected can still be used later
            idle[0].sendall(b"GET /api/auth/status HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n")
            data = idle[0].recv(4096)
            assert data.startswith(b"HTTP/1.1 200"), data[:64]
        finally:
            for sck in idle:
                try:
                    sck.close()
                except OSError:
                    pass
        print(f"2. Static UI + gzip ({len(gz_bytes)}/{len(raw_js)} B) + ETag/304 + non-blocking Keep-Alive + idle-socket pool: PASS")

        # 3. Login + HttpOnly session cookie
        req = urllib.request.Request(
            f"{base}/api/auth/login",
            data=b'{"username":"admin","password":"korra"}',
            method="POST",
        )
        d = json.loads(op.open(req).read())
        assert d["ok"] is True
        print("3. Login + session cookie: PASS")

        # 4. Overview real telemetry + MCU JSON
        ov = json.loads(op.open(f"{base}/api/system/overview").read())
        assert ov["hardware"]["mcu_version"] == "5.19"
        assert ov["mem"]["total_kb"] > 0
        res = json.loads(op.open(f"{base}/api/system/resources").read())
        assert res['hz'] > 0 and res['uptime'] > 0
        assert any(p['name'] == 'korra-webd' and p['rss'] > 0 for p in res['processes'])
        assert res['battery_history'] == [[100, 84, 3950], [160, 84, 3952]], res['battery_history']
        assert not res['pause_low']
        for value in (1, 0):
            r = op.open(urllib.request.Request(f"{base}/api/system/resources", data=json.dumps({'pause_low': value}).encode()))
            assert json.load(r)['pause_low'] == bool(value)
        ram_kb = ov["mem"]["total_kb"]
        bat = ov["hardware"]["battery_percent"]
        print(f"4. Overview telemetry: PASS (RAM={ram_kb} KiB, bat={bat}%)")

        # 5. Path traversal blocked (403)
        for bad in ("/../../etc", "/%2e%2e/%2e%2e/etc"):
            try:
                op.open(f"{base}/api/files/list?path={bad}")
                raise AssertionError(f"Expected 403 for {bad}")
            except urllib.error.HTTPError as e:
                assert e.code == 403, (bad, e.code)
        print("5. Path traversal blocked 403: PASS")

        shared = os.path.join(tmpd, 'data', 'Shared')
        os.makedirs(shared, exist_ok=True)
        os.chmod(shared, 0o2775)
        op.open(urllib.request.Request(f"{base}/api/files/mkdir", data=b'{"path":"/Shared/Films"}', method="POST"))
        assert os.stat(os.path.join(shared, 'Films')).st_mode & 0o2070 == 0o2070
        music = os.path.join(tmpd, 'data', 'Music')
        os.makedirs(music, exist_ok=True)
        if os.geteuid() == 0:
            os.chown(music, -1, 65534)
        os.chmod(music, 0o0770)
        op.open(urllib.request.Request(f"{base}/api/files/mkdir", data=b'{"path":"/Music/Albums"}', method="POST"))
        mst = os.stat(os.path.join(music, 'Albums'))
        assert mst.st_mode & 0o070 == 0o070 and mst.st_gid == os.stat(music).st_gid
        op.open(urllib.request.Request(f"{base}/api/files/mkdir", data=b'{"path":"/Private"}', method="POST"))
        assert os.stat(os.path.join(tmpd, 'data', 'Private')).st_mode & 0o077 == 0
        # 6. File Manager CRUD + 1 MiB streaming upload/download SHA-256
        op.open(urllib.request.Request(f"{base}/api/files/mkdir", data=b'{"path":"/tdir"}', method="POST"))
        blob = os.urandom(1024 * 1024)
        h1 = hashlib.sha256(blob).hexdigest()
        up = json.loads(op.open(urllib.request.Request(
            f"{base}/api/files/upload?path=/tdir/a.bin", data=blob, method="POST"
        )).read())
        assert up["ok"] and up["bytes"] == len(blob)

        lst = json.loads(op.open(f"{base}/api/files/list?path=/tdir").read())
        assert len(lst["entries"]) == 1 and lst["entries"][0]["name"] == "a.bin"

        # 6a. Server-side sort, pagination, and hidden filter across >limit entries
        sdir = os.path.join(tmpd, "data", "sdir")
        os.makedirs(os.path.join(sdir, "z_dir"), exist_ok=True)
        os.makedirs(os.path.join(sdir, "a_dir"), exist_ok=True)
        for nm, sz, ts in [("item10.txt", 10, 1700000100), ("item2.txt", 500, 1700000300),
                           ("beta.txt", 50, 1700000200), (".secret", 9999, 1700000999)]:
            p = os.path.join(sdir, nm)
            open(p, "wb").write(b"x" * sz)
            os.utime(p, (ts, ts))
        os.utime(os.path.join(sdir, "a_dir"), (1700000050, 1700000050))
        os.utime(os.path.join(sdir, "z_dir"), (1700000500, 1700000500))
        # mtime desc, hidden=0, paged limit=2: newest dir first, then older dir, then newest file
        p0 = json.loads(op.open(f"{base}/api/files/list?path=/sdir&offset=0&limit=2&sort=mtime&dir=desc&hidden=0").read())
        p1 = json.loads(op.open(f"{base}/api/files/list?path=/sdir&offset=2&limit=2&sort=mtime&dir=desc&hidden=0").read())
        assert p0["total"] == 5 and [e["name"] for e in p0["entries"]] == ["z_dir", "a_dir"], p0
        assert [e["name"] for e in p1["entries"]] == ["item2.txt", "beta.txt"], p1
        # name asc natural order + hidden=1 includes .secret
        pn = json.loads(op.open(f"{base}/api/files/list?path=/sdir&offset=0&limit=10&sort=name&dir=asc&hidden=1").read())
        assert pn["total"] == 6 and [e["name"] for e in pn["entries"]] == ["a_dir", "z_dir", ".secret", "beta.txt", "item2.txt", "item10.txt"], pn
        # size desc, hidden=0
        ps = json.loads(op.open(f"{base}/api/files/list?path=/sdir&offset=2&limit=3&sort=size&dir=desc&hidden=0").read())
        assert [e["name"] for e in ps["entries"]] == ["item2.txt", "beta.txt", "item10.txt"], ps
        shutil.rmtree(sdir)

        op.open(urllib.request.Request(
            f"{base}/api/files/move",
            data=b'{"from":"/tdir/a.bin","to":"/tdir/b.bin"}',
            method="POST",
        ))
        dl = op.open(f"{base}/api/files/download?path=/tdir/b.bin").read()
        assert hashlib.sha256(dl).hexdigest() == h1

        op.open(urllib.request.Request(f"{base}/api/files/delete", data=b'{"path":"/tdir/b.bin"}', method="POST"))
        op.open(urllib.request.Request(f"{base}/api/files/delete", data=b'{"path":"/tdir"}', method="POST"))
        print(f"6. File Manager CRUD + 1 MiB SHA-256 ({h1[:12]}...): PASS")

        # 6b. Quantum Files APIs: search, raw Range/XSS guard, write, copy, stat, recursive delete
        op.open(urllib.request.Request(f"{base}/api/files/mkdir", data=b'{"path":"/qdir"}', method="POST"))
        op.open(urllib.request.Request(f"{base}/api/files/mkdir", data=b'{"path":"/qdir/sub"}', method="POST"))
        wres = json.loads(op.open(urllib.request.Request(
            f"{base}/api/files/write?path=/qdir/sub/note.txt", data=b"Hello KorraOS Quantum!", method="POST"
        )).read())
        assert wres["ok"] and wres["bytes"] == 22
        op.open(urllib.request.Request(
            f"{base}/api/files/write?path=/qdir/evil.svg", data=b"<svg onload=alert(1)/>", method="POST"
        ))
        # Raw preview forces .svg to text/plain (no stored XSS) + Range 206 works
        r_svg = op.open(f"{base}/api/files/raw?path=/qdir/evil.svg")
        assert r_svg.headers.get("Content-Type", "").startswith("text/plain")
        assert r_svg.headers.get("X-Frame-Options") == "SAMEORIGIN"
        r_rng = op.open(urllib.request.Request(
            f"{base}/api/files/raw?path=/qdir/sub/note.txt", headers={"Range": "bytes=6-12"}
        ))
        assert r_rng.status == 206 and r_rng.read() == b"KorraOS"
        # Recursive search + type filter
        sr = json.loads(op.open(f"{base}/api/files/search?path=/&q=note&type=doc&recursive=1").read())
        assert sr["ok"] and sr["total"] == 1 and sr["entries"][0]["path"] == "/qdir/sub/note.txt"
        # Copy file & directory stat
        cp = json.loads(op.open(urllib.request.Request(
            f"{base}/api/files/copy", data=b'{"from":"/qdir/sub/note.txt","to":"/qdir/note_copy.txt"}', method="POST"
        )).read())
        assert cp["ok"]
        st_dir = json.loads(op.open(f"{base}/api/files/stat?path=/qdir").read())
        assert st_dir["ok"] and st_dir["type"] == "dir" and st_dir["files"] == 3 and st_dir["dirs"] == 1 and st_dir["size"] == 66
        # Copy-into-self rejected with 400
        try:
            op.open(urllib.request.Request(f"{base}/api/files/copy", data=b'{"from":"/qdir","to":"/qdir/inside"}', method="POST"))
            raise AssertionError("Expected 400 on copy into self")
        except urllib.error.HTTPError as e:
            assert e.code == 400
        # Recursive delete cleans non-empty directory
        dr = json.loads(op.open(urllib.request.Request(
            f"{base}/api/files/delete", data=b'{"path":"/qdir","recursive":1}', method="POST"
        )).read())
        assert dr["ok"] and not os.path.exists(os.path.join(tmpd, "data", "qdir"))
        # Dynamic JSON API gzip compression for payloads >= 1 KiB
        gdir = os.path.join(tmpd, "data", "gdir")
        os.makedirs(gdir, exist_ok=True)
        for gi in range(25):
            open(os.path.join(gdir, f"track_{gi:02d}_sample_audio_file.flac"), "wb").write(b"x")
        r_api_gz = op.open(urllib.request.Request(
            f"{base}/api/files/list?path=/gdir&limit=100",
            headers={"Accept-Encoding": "gzip"},
        ))
        assert (r_api_gz.headers.get("Content-Encoding") or "").lower() == "gzip"
        assert "Accept-Encoding" in (r_api_gz.headers.get("Vary") or "")
        gz_api = r_api_gz.read()
        raw_api = gzip.decompress(gz_api)
        assert len(gz_api) < len(raw_api) * 0.5, (len(gz_api), len(raw_api))
        j_api = json.loads(raw_api)
        assert j_api["ok"] and len(j_api["entries"]) == 25
        shutil.rmtree(gdir)

        # 6c. Recycle Bin / Trash: move-to-trash, hidden guard, restore w/ missing parent, conflict auto-rename, permanent delete & empty
        op.open(urllib.request.Request(f"{base}/api/files/trash/empty", data=b"{}", method="POST"))
        os.makedirs(os.path.join(tmpd, "data", "trdir", "sub"), exist_ok=True)
        tp_data = b"trash-restore-payload-0123456789" * 40
        tp_sha = hashlib.sha256(tp_data).hexdigest()
        with open(os.path.join(tmpd, "data", "trdir", "sub", "note.txt"), "wb") as f:
            f.write(tp_data)
        d1 = json.loads(op.open(urllib.request.Request(
            f"{base}/api/files/delete", data=b'{"path":"/trdir/sub/note.txt"}', method="POST"
        )).read())
        assert d1["ok"] and d1["trashed"] and d1["id"], d1
        assert not os.path.exists(os.path.join(tmpd, "data", "trdir", "sub", "note.txt"))
        # .korra-trash must stay hidden even with hidden=1 and blocked on direct read/delete
        lst_root = json.loads(op.open(f"{base}/api/files/list?path=/&hidden=1").read())
        assert all(e["name"] != ".korra-trash" for e in lst_root["entries"]), lst_root
        srch_root = json.loads(op.open(f"{base}/api/files/search?path=/&q=korra-trash&hidden=1&recursive=1").read())
        assert srch_root["total"] == 0, srch_root
        for bad_t in ("/api/files/raw?path=/.korra-trash/info/" + d1["id"],
                      "/api/files/download?path=/.korra-trash/files/" + d1["id"],
                      "/api/files/list?path=/.korra-trash"):
            try:
                op.open(f"{base}{bad_t}")
                raise AssertionError(f"Expected 403 on {bad_t}")
            except urllib.error.HTTPError as e:
                assert e.code == 403, (bad_t, e.code)
        # Trash dir deletion & listing
        d2 = json.loads(op.open(urllib.request.Request(
            f"{base}/api/files/delete", data=b'{"path":"/trdir","recursive":1}', method="POST"
        )).read())
        assert d2["ok"] and d2["trashed"], d2
        tl = json.loads(op.open(f"{base}/api/files/trash/list").read())
        assert tl["ok"] and tl["count"] == 2 and tl["total_bytes"] == len(tp_data), tl
        # Restore note.txt after /trdir/sub was removed (recreates parents)
        rr = json.loads(op.open(urllib.request.Request(
            f"{base}/api/files/trash/restore", data=json.dumps({"id": d1["id"]}).encode(), method="POST"
        )).read())
        assert rr["ok"] and rr["path"] == "/trdir/sub/note.txt", rr
        assert hashlib.sha256(open(os.path.join(tmpd, "data", "trdir", "sub", "note.txt"), "rb").read()).hexdigest() == tp_sha
        # Re-delete note.txt, recreate colliding file, verify 409 then auto_rename=1
        d3 = json.loads(op.open(urllib.request.Request(
            f"{base}/api/files/delete", data=b'{"path":"/trdir/sub/note.txt"}', method="POST"
        )).read())
        with open(os.path.join(tmpd, "data", "trdir", "sub", "note.txt"), "wb") as f:
            f.write(b"new-content")
        try:
            op.open(urllib.request.Request(
                f"{base}/api/files/trash/restore", data=json.dumps({"id": d3["id"]}).encode(), method="POST"
            ))
            raise AssertionError("Expected 409 on restore conflict")
        except urllib.error.HTTPError as e:
            assert e.code == 409, e.code
        rr2 = json.loads(op.open(urllib.request.Request(
            f"{base}/api/files/trash/restore",
            data=json.dumps({"id": d3["id"], "auto_rename": 1}).encode(), method="POST"
        )).read())
        assert rr2["ok"] and rr2["path"] == "/trdir/sub/note (restored).txt", rr2
        assert hashlib.sha256(open(os.path.join(tmpd, "data", "trdir", "sub", "note (restored).txt"), "rb").read()).hexdigest() == tp_sha
        # Permanent delete bypasses trash
        dp = json.loads(op.open(urllib.request.Request(
            f"{base}/api/files/delete", data=b'{"path":"/trdir","recursive":1,"permanent":1}', method="POST"
        )).read())
        assert dp["ok"] and dp["trashed"] is False, dp
        # Invalid trash ID rejected 400
        try:
            op.open(urllib.request.Request(f"{base}/api/files/trash/restore", data=b'{"id":"../evil"}', method="POST"))
            raise AssertionError("Expected 400 on invalid trash id")
        except urllib.error.HTTPError as e:
            assert e.code == 400, e.code
        # SD root guard rejects trash mutations 403
        try:
            op.open(urllib.request.Request(f"{base}/api/files/trash/empty?root=sd", data=b"{}", method="POST"))
            raise AssertionError("Expected 403 on SD trash empty")
        except urllib.error.HTTPError as e:
            assert e.code == 403, e.code
        # Empty Trash removes remaining items cleanly
        em = json.loads(op.open(urllib.request.Request(f"{base}/api/files/trash/empty", data=b"{}", method="POST")).read())
        assert em["ok"] and em["deleted"] == 1, em
        tl_end = json.loads(op.open(f"{base}/api/files/trash/list").read())
        assert tl_end["ok"] and tl_end["count"] == 0 and tl_end["total_bytes"] == 0, tl_end
        print("6c. Recycle Bin / Trash (move, hide, restore, conflict, permanent, empty): PASS")
        print(f"6b. Quantum Files APIs + dynamic JSON gzip ({len(gz_api)}/{len(raw_api)} B): PASS")

        # 7. Storage, network, import, services, SSH, config backup endpoints
        for ep in ("/api/system/services", "/api/system/ssh", "/api/storage/info", "/api/network/status", "/api/import/status"):
            res = json.loads(op.open(f"{base}{ep}").read())
            assert isinstance(res, dict)
        bak = op.open(f"{base}/api/system/backup").read()
        assert bak[:2] == b"\x1f\x8b" and len(bak) > 40, "Invalid gzip config backup"
        # Verify invalid SSH key is rejected with 400 (no shell injection possible)
        try:
            op.open(urllib.request.Request(f"{base}/api/system/ssh/keys", data=b'{"key":"not-a-key; rm -rf /"}', method="POST"))
            raise AssertionError("Expected 400 for invalid SSH key")
        except urllib.error.HTTPError as e:
            assert e.code == 400
        # Verify short Wi-Fi passphrase is rejected with 400
        try:
            op.open(urllib.request.Request(f"{base}/api/network/connect", data=b'{"ssid":"TestNet","password":"short","band":"5g"}', method="POST"))
            raise AssertionError("Expected 400 for short Wi-Fi password")
        except urllib.error.HTTPError as e:
            assert e.code == 400
        print("7. Services/SSH/Storage/Network/Import JSON & input validation: PASS")

        # 8. Change password, verify other sessions invalidated & re-login with new password
        cj_other = http.cookiejar.CookieJar()
        op_other = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(cj_other))
        assert json.loads(op_other.open(urllib.request.Request(
            f"{base}/api/auth/login",
            data=b'{"username":"admin","password":"korra"}',
            method="POST",
        )).read())["ok"] is True

        try:
            op.open(urllib.request.Request(
                f"{base}/api/auth/password",
                data=b'{"current_password":"korra","new_password":"newpass123","confirm_password":"mismatch123"}',
                method="POST",
            ))
            raise AssertionError("Expected 400 for password_mismatch")
        except urllib.error.HTTPError as e:
            assert e.code == 400 and b"password_mismatch" in e.read()

        cp = json.loads(op.open(urllib.request.Request(
            f"{base}/api/auth/password",
            data=b'{"current_password":"korra","new_password":"newpass123"}',
            method="POST",
        )).read())
        assert cp["ok"] is True
        # Other session must be invalidated immediately
        try:
            op_other.open(f"{base}/api/system/overview")
            raise AssertionError("Expected 401 for invalidated other session")
        except urllib.error.HTTPError as e:
            assert e.code == 401, e.code

        cj2 = http.cookiejar.CookieJar()
        op2 = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(cj2))
        l2 = json.loads(op2.open(urllib.request.Request(
            f"{base}/api/auth/login",
            data=b'{"username":"admin","password":"newpass123"}',
            method="POST",
        )).read())
        assert l2["ok"] is True
        print("8. Password change (SHA-512 crypt) + session invalidation + re-login: PASS")

        # 9. Security headers (CSP, X-Frame-Options: DENY, nosniff, Referrer-Policy)
        r_idx = op2.open(f"{base}/")
        assert r_idx.headers.get("X-Frame-Options") == "DENY"
        assert r_idx.headers.get("X-Content-Type-Options") == "nosniff"
        assert r_idx.headers.get("Referrer-Policy") == "no-referrer"
        assert "default-src 'self'" in (r_idx.headers.get("Content-Security-Policy") or "")
        print("9. Security headers (CSP/DENY/nosniff/Referrer-Policy): PASS")

        # 10. Symlink escape (dangling + existing) & root-delete blocked
        outside_target = os.path.join(tmpd, "pwned.txt")
        dangling_link = os.path.join(tmpd, "data", "evil_dangling")
        os.symlink(outside_target, dangling_link)
        try:
            op2.open(urllib.request.Request(f"{base}/api/files/upload?path=/evil_dangling", data=b"PWN", method="POST"))
            raise AssertionError("Expected 403 on dangling symlink upload")
        except urllib.error.HTTPError as e:
            assert e.code == 403, e.code
        assert not os.path.exists(outside_target), "Dangling symlink created file outside jail!"

        with open(outside_target, "wb") as f:
            f.write(b"SECRET")
        try:
            op2.open(f"{base}/api/files/download?path=/evil_dangling")
            raise AssertionError("Expected 403 on symlink download")
        except urllib.error.HTTPError as e:
            assert e.code == 403, e.code
        os.unlink(dangling_link)
        os.unlink(outside_target)

        for root_bad in (b'{"path":"/"}', b'{"path":"///"}', b'{"path":""}'):
            try:
                op2.open(urllib.request.Request(f"{base}/api/files/delete", data=root_bad, method="POST"))
                raise AssertionError(f"Expected 400/403 deleting root {root_bad}")
            except urllib.error.HTTPError as e:
                assert e.code in (400, 403), e.code
        print("10. Symlink escape & root-delete blocked: PASS")

        # 11. Content-Disposition sanitization (no quote/semicolon header injection)
        weird_name = 'evil";x=1.txt'
        with open(os.path.join(tmpd, "data", weird_name), "wb") as f:
            f.write(b"hello")
        r_dl = op2.open(f"{base}/api/files/download?path=%2Fevil%22%3Bx%3D1.txt")
        cd = r_dl.headers.get("Content-Disposition") or ""
        assert cd == 'attachment; filename="evilx=1.txt"', cd
        assert r_dl.headers.get("X-Content-Type-Options") == "nosniff"
        os.unlink(os.path.join(tmpd, "data", weird_name))
        print("11. Content-Disposition header sanitization: PASS")

        # 12. Cross-origin CSRF Origin check on POST
        try:
            req_csrf = urllib.request.Request(
                f"{base}/api/files/mkdir",
                data=b'{"path":"/csrf_dir"}',
                method="POST",
                headers={"Origin": "http://evil.example"},
            )
            op2.open(req_csrf)
            raise AssertionError("Expected 403 on cross-origin POST")
        except urllib.error.HTTPError as e:
            assert e.code == 403, e.code
        print("12. Cross-origin CSRF POST rejected 403: PASS")

        # 13. Config backup uses strict allowlist (excludes Wi-Fi, SSH/TLS keys, Samba, Music tokens & auth.hash)
        os.makedirs(os.path.join(tmpd, "cfg", "dropbear"), exist_ok=True)
        os.makedirs(os.path.join(tmpd, "cfg", "samba"), exist_ok=True)
        os.makedirs(os.path.join(tmpd, "cfg", "tls"), exist_ok=True)
        os.makedirs(os.path.join(tmpd, "cfg", "network"), exist_ok=True)
        os.makedirs(os.path.join(tmpd, "cfg", "music"), exist_ok=True)
        with open(os.path.join(tmpd, "cfg", "dropbear", "dropbear_ed25519_host_key"), "wb") as f:
            f.write(b"PRIVATE_KEY_MATERIAL")
        with open(os.path.join(tmpd, "cfg", "samba", "passdb.tdb"), "wb") as f:
            f.write(b"SAMBA_HASH_DB")
        with open(os.path.join(tmpd, "cfg", "network", "wifi.conf"), "wb") as f:
            f.write(b"AP_PASS='supersecretwifi'\nSTA_PASS='homewifipass'\n")
        with open(os.path.join(tmpd, "cfg", "music", "music.conf"), "wb") as f:
            f.write(b"MUSIC_DISCOGS_TOKEN=secret_discogs_tok\n")
        with open(os.path.join(tmpd, "cfg", "power.conf"), "wb") as f:
            f.write(b"BAT_PROTECT=1\n")
        key_p = os.path.join(tmpd, "cfg", "tls", "key.pem")
        if not os.path.exists(key_p):
            with open(key_p, "wb") as f:
                f.write(b"TLS_PRIVATE_KEY")
        import io, tarfile
        bak2 = op2.open(f"{base}/api/system/backup").read()
        with tarfile.open(fileobj=io.BytesIO(bak2), mode="r:gz") as tf:
            names = tf.getnames()
            for secret in ("auth.hash", "dropbear_ed25519_host_key", "passdb.tdb", "key.pem", "wifi.conf", "music.conf"):
                assert not any(secret in n for n in names), (secret, names)
            assert any("power.conf" in n for n in names), names
            assert any("MANIFEST.txt" in n for n in names), names
        print("13. Allowlist backup excludes wifi.conf/music.conf/auth.hash/keys & keeps power.conf: PASS")

        # 14. TLS status / HTTPS (TLS 1.2/1.3, auto ECDSA cert, Secure cookie, HTTP->HTTPS 301)
        tls_st = json.loads(op2.open(f"{base}/api/system/tls").read())
        assert tls_st["ok"] is True
        if tls_st["tls_enabled"]:
            assert tls_st["tls_port"] == 18943 and len(tls_st["cert_fingerprint"]) > 40
            assert (os.stat(os.path.join(tmpd, "cfg", "tls", "key.pem")).st_mode & 0o777) == 0o600
            ctx = ssl.create_default_context()
            ctx.check_hostname = False
            ctx.verify_mode = ssl.CERT_NONE
            cj_tls = http.cookiejar.CookieJar()
            class NoRedirect(urllib.request.HTTPRedirectHandler):
                def redirect_request(self, *a, **kw):
                    return None
            op_tls = urllib.request.build_opener(
                urllib.request.HTTPSHandler(context=ctx),
                urllib.request.HTTPCookieProcessor(cj_tls),
                NoRedirect(),
            )
            https_base = "https://127.0.0.1:18943"
            r_login = op_tls.open(urllib.request.Request(
                f"{https_base}/api/auth/login",
                data=b'{"username":"admin","password":"newpass123"}',
                method="POST",
            ))
            sc = r_login.headers.get("Set-Cookie") or ""
            assert "Secure;" in sc and "HttpOnly;" in sc and "SameSite=Strict" in sc, sc
            st_https = json.loads(op_tls.open(f"{https_base}/api/system/tls").read())
            assert st_https["is_https"] is True
            # Enable HTTP -> HTTPS redirect and verify 301 + HSTS
            op_tls.open(urllib.request.Request(
                f"{https_base}/api/system/tls",
                data=b'{"force_https":1}',
                method="POST",
            ))
            r_hsts = op_tls.open(f"{https_base}/")
            assert "max-age=" in (r_hsts.headers.get("Strict-Transport-Security") or "")
            op_noredir = urllib.request.build_opener(NoRedirect())
            try:
                op_noredir.open(f"{base}/")
                raise AssertionError("Expected 301 redirect on HTTP")
            except urllib.error.HTTPError as e:
                assert e.code == 301, e.code
                assert (e.headers.get("Location") or "").startswith("https://127.0.0.1:18943/"), e.headers.get("Location")
            # Restore force_https=0 for remaining HTTP tests
            op_tls.open(urllib.request.Request(
                f"{https_base}/api/system/tls",
                data=b'{"force_https":0}',
                method="POST",
            ))
            print("14a. Native GnuTLS HTTPS (TLS 1.2/1.3, auto ECDSA cert, Secure cookie, 301+HSTS): PASS")
        else:
            print("14a. TLS API status check: PASS (host built without GnuTLS)")

        # 14b. SMB3 service enable/disable + encryption toggle persistence (GET/POST /api/system/smb)
        smb0 = json.loads(op2.open(f"{base}/api/system/smb").read())
        assert smb0["ok"] is True and smb0["enabled"] is True and smb0["encrypt"] is True and smb0["port"] == 445, smb0
        smb_off = json.loads(op2.open(urllib.request.Request(
            f"{base}/api/system/smb", data=b'{"enabled":0}', method="POST"
        )).read())
        assert smb_off["ok"] is True and smb_off["enabled"] is False and smb_off["encrypt"] is True, smb_off
        svc_conf = os.path.join(tmpd, "cfg", "services.conf")
        assert (os.stat(svc_conf).st_mode & 0o777) == 0o600
        assert "ENABLE_SMB=0" in open(svc_conf).read()
        smb_noenc = json.loads(op2.open(urllib.request.Request(
            f"{base}/api/system/smb", data=b'{"enabled":1,"encrypt":0}', method="POST"
        )).read())
        assert smb_noenc["ok"] is True and smb_noenc["enabled"] is True and smb_noenc["encrypt"] is False, smb_noenc
        sc_txt = open(svc_conf).read()
        assert "ENABLE_SMB=1" in sc_txt and "SMB_ENCRYPT=0" in sc_txt, sc_txt
        smb_on = json.loads(op2.open(urllib.request.Request(
            f"{base}/api/system/smb", data=b'{"enabled":1,"encrypt":1}', method="POST"
        )).read())
        assert smb_on["ok"] is True and smb_on["enabled"] is True and smb_on["encrypt"] is True, smb_on
        sc_txt2 = open(svc_conf).read()
        assert "ENABLE_SMB=1" in sc_txt2 and "SMB_ENCRYPT=1" in sc_txt2, sc_txt2
        try:
            op2.open(urllib.request.Request(f"{base}/api/system/smb", data=b'{}', method="POST"))
            raise AssertionError("Expected 400 on missing enabled")
        except urllib.error.HTTPError as e:
            assert e.code == 400, e.code
        print("14b. SMB3 enable/disable & encryption toggle + services.conf 0600 persistence: PASS")

        # 14c. Soulseek API config persistence, secret hiding, backup exclusion & traversal guard
        data_dir = os.path.join(tmpd, "data")
        slsk_share_p = os.path.join(data_dir, "Music")
        slsk_dl_p = os.path.join(data_dir, "Downloads", "Soulseek")
        slsk_cfg = json.loads(op2.open(urllib.request.Request(
            f"{base}/api/slsk/config",
            data=json.dumps({
                "enabled": 0, "username": "testuser", "password": "topsecret",
                "share_dir": slsk_share_p, "download_dir": slsk_dl_p,
                "listen_port": 50300, "upload_slots": 2, "pause_on_battery": 1,
            }).encode(),
            method="POST",
        )).read())
        assert slsk_cfg["ok"] is True and slsk_cfg["username"] == "testuser" and slsk_cfg["has_password"] is True, slsk_cfg
        assert slsk_cfg["upnp"] is False, slsk_cfg
        assert slsk_cfg["incomplete_dir"] == f"{slsk_dl_p}/.incomplete", slsk_cfg
        assert "topsecret" not in json.dumps(slsk_cfg), slsk_cfg
        slsk_conf_p = os.path.join(tmpd, "cfg", "slsk", "slsk.conf")
        assert (os.stat(slsk_conf_p).st_mode & 0o777) == 0o600
        # Verify offline Wishlist API persistence (0600) & Chat API
        w_add = json.loads(op2.open(urllib.request.Request(
            f"{base}/api/slsk/wishlist", data=b'{"query":"aphex twin flac"}', method="POST"
        )).read())
        assert w_add["ok"] is True and len(w_add["items"]) == 1 and w_add["items"][0]["query"] == "aphex twin flac", w_add
        assert (os.stat(os.path.join(tmpd, "cfg", "slsk", "wishlist.conf")).st_mode & 0o777) == 0o600
        w_del = json.loads(op2.open(urllib.request.Request(
            f"{base}/api/slsk/wishlist", data=b'{"delete_id":1}', method="POST"
        )).read())
        assert w_del["ok"] is True and len(w_del["items"]) == 0, w_del
        chat0 = json.loads(op2.open(f"{base}/api/slsk/chat").read())
        assert chat0["ok"] is True and "pm" in chat0 and "rooms" not in chat0, chat0
        br0 = json.loads(op2.open(f"{base}/api/slsk/browse").read())
        assert br0["ok"] is True and "files" in br0, br0
        lg0 = json.loads(op2.open(f"{base}/api/slsk/logs").read())
        assert lg0["ok"] is True and "lines" in lg0, lg0
        # Verify backup excludes slsk/ credentials
        bak3 = op2.open(f"{base}/api/system/backup").read()
        with tarfile.open(fileobj=io.BytesIO(bak3), mode="r:gz") as tf:
            assert not any("slsk.conf" in n for n in tf.getnames())
        # Reject traversal, system directories, and .korraos internal paths across service configs
        for bad_ep, bad_payload in [
            ("/api/slsk/config", {"share_dir": f"{data_dir}/../etc"}),
            ("/api/slsk/config", {"share_dir": "/etc"}),
            ("/api/slsk/config", {"share_dir": f"{data_dir}/.korraos"}),
            ("/api/books/config", {"books_dir": "/etc"}),
            ("/api/knowledge/config", {"lastbook_dir": "/config/korraos"}),
            ("/api/photos/config", {"roots": "/etc"}),
        ]:
            try:
                op2.open(urllib.request.Request(f"{base}{bad_ep}", data=json.dumps(bad_payload).encode(), method="POST"))
                raise AssertionError(f"Expected 400 on {bad_ep} {bad_payload}")
            except urllib.error.HTTPError as e:
                assert e.code == 400, (bad_ep, e.code)
        print("14c. Soulseek API config 0600, password hidden, backup excluded & path guard: PASS")

        # 14c2. EXIF JPEG thumbnail extractor (/api/files/thumb) + ETag/304 + 204 fallback
        import struct
        fake_thumb = b"\xff\xd8\xff\xe0" + (b"\x42" * 506) + b"\xff\xd9"
        # Minimal little-endian TIFF inside EXIF APP1:
        # 0..7: "II" + 42 + IFD0 offset (8)
        # 8..25: IFD0 (1 entry: 12B) + next IFD1 offset (26)
        # 26..55: IFD1 (2 entries: 0x0201 offset=56, 0x0202 len=len(fake_thumb)) + next=0
        # 56..: fake_thumb
        tiff = bytearray()
        tiff += b"II" + struct.pack("<HI", 42, 8)
        tiff += struct.pack("<H", 1) + struct.pack("<HHII", 0x0112, 3, 1, 1) + struct.pack("<I", 26)
        tiff += struct.pack("<H", 2)
        tiff += struct.pack("<HHII", 0x0201, 4, 1, 56)
        tiff += struct.pack("<HHII", 0x0202, 4, 1, len(fake_thumb))
        tiff += struct.pack("<I", 0)
        assert len(tiff) == 56
        tiff += fake_thumb
        app1_payload = b"Exif\x00\x00" + bytes(tiff)
        exif_jpg = (
            b"\xff\xd8\xff\xe1"
            + struct.pack(">H", len(app1_payload) + 2)
            + app1_payload
            + b"\xff\xda" + (b"\x00" * 600000) + b"\xff\xd9"
        )
        with open(os.path.join(tmpd, "data", "exif_big.jpg"), "wb") as f:
            f.write(exif_jpg)
        with open(os.path.join(tmpd, "data", "no_exif_big.jpg"), "wb") as f:
            f.write(b"\xff\xd8\xff\xda" + (b"\x11" * 600000) + b"\xff\xd9")
        small_png = b"\x89PNG\r\n\x1a\n" + (b"\x00" * 2048)
        with open(os.path.join(tmpd, "data", "small.png"), "wb") as f:
            f.write(small_png)

        r_th = op2.open(f"{base}/api/files/thumb?path=/exif_big.jpg")
        assert r_th.status == 200
        assert "image/jpeg" in (r_th.headers.get("Content-Type") or "")
        th_etag = r_th.headers.get("ETag")
        assert th_etag and th_etag.startswith('"th-'), th_etag
        assert r_th.read() == fake_thumb
        try:
            op2.open(urllib.request.Request(
                f"{base}/api/files/thumb?path=/exif_big.jpg",
                headers={"If-None-Match": th_etag},
            ))
            raise AssertionError("Expected 304 Not Modified on /api/files/thumb")
        except urllib.error.HTTPError as e:
            assert e.code == 304, e.code

        r_noex = op2.open(f"{base}/api/files/thumb?path=/no_exif_big.jpg")
        assert r_noex.status == 204, r_noex.status
        assert r_noex.read() == b""

        r_spng = op2.open(f"{base}/api/files/thumb?path=/small.png")
        assert r_spng.status == 200
        assert "image/png" in (r_spng.headers.get("Content-Type") or "")
        assert r_spng.read() == small_png

        # Malicious 32-bit overflow EXIF payload (ifd0=0xFFFFFFFE) must return 204 cleanly, never crash
        evil_app1 = b"Exif\x00\x00II" + struct.pack("<HI", 42, 0xFFFFFFFE) + (b"\x00" * 32)
        evil_jpg = b"\xff\xd8\xff\xe1" + struct.pack(">H", len(evil_app1) + 2) + evil_app1 + b"\xff\xda" + (b"\x00" * 600000) + b"\xff\xd9"
        with open(os.path.join(tmpd, "data", "evil_exif.jpg"), "wb") as f:
            f.write(evil_jpg)
        r_evil = op2.open(f"{base}/api/files/thumb?path=/evil_exif.jpg")
        assert r_evil.status == 204, r_evil.status
        print("14c2. EXIF JPEG thumbnail extractor (/api/files/thumb) + 304 + 204 + overflow guard: PASS")

        # 14c3. Video playback progress (/api/files/video-state) stored in .korraos/video, never in video dir
        vdir = os.path.join(tmpd, "data", "Videos")
        os.makedirs(vdir, exist_ok=True)
        with open(os.path.join(vdir, "ep01.mkv"), "wb") as f:
            f.write(b"\x1a\x45\xdf\xa3" + b"\x00" * 64)
        try:
            urllib.request.urlopen(f"{base}/api/files/video-state?path=Videos/ep01.mkv")
            raise AssertionError("Expected 401 on unauth video-state")
        except urllib.error.HTTPError as e:
            assert e.code == 401
        try:
            op2.open(f"{base}/api/files/video-state?path=../etc/passwd")
            raise AssertionError("Expected 400 on traversal video-state")
        except urllib.error.HTTPError as e:
            assert e.code == 400
        vs0 = json.loads(op2.open(f"{base}/api/files/video-state?path=Videos/ep01.mkv").read())
        assert vs0["ok"] is True and vs0["pos"] == 0, vs0
        op2.open(urllib.request.Request(
            f"{base}/api/files/video-state",
            data=json.dumps({"path": "/Videos/ep01.mkv", "pos": 412.5, "dur": 1440.0}).encode(),
            method="POST",
        )).read()
        vs1 = json.loads(op2.open(f"{base}/api/files/video-state?path=Videos/ep01.mkv").read())
        assert vs1["ok"] is True and abs(vs1["pos"] - 412.5) < 1e-2 and abs(vs1["dur"] - 1440.0) < 1e-2, vs1
        assert os.listdir(vdir) == ["ep01.mkv"], os.listdir(vdir)
        vst_file = os.path.join(tmpd, "data", ".korraos", "video", "state.conf")
        assert os.path.exists(vst_file) and (os.stat(vst_file).st_mode & 0o777) == 0o600
        # Reset to 0 removes entry
        op2.open(urllib.request.Request(
            f"{base}/api/files/video-state",
            data=json.dumps({"path": "Videos/ep01.mkv", "pos": 0, "dur": 1440.0}).encode(),
            method="POST",
        )).read()
        vs2 = json.loads(op2.open(f"{base}/api/files/video-state?path=Videos/ep01.mkv").read())
        assert vs2["ok"] is True and vs2["pos"] == 0, vs2
        print("14c3. Video playback resume (/api/files/video-state in .korraos/video, 0 files in Videos/): PASS")

        # 14d. Oversized JSON (413; must exceed the 32 KiB per-connection body cap), NUL-byte URL (400/403), and Logout
        try:
            op2.open(urllib.request.Request(f"{base}/api/files/mkdir", data=b"A" * 40000, method="POST"))
            raise AssertionError("Expected 413 on oversized JSON")
        except urllib.error.HTTPError as e:
            assert e.code == 413, e.code
        try:
            op2.open(f"{base}/api/files/download?path=/a%00b")
            raise AssertionError("Expected 400/403 on NUL byte path")
        except urllib.error.HTTPError as e:
            assert e.code in (400, 403), e.code
        # Test the kind that webd actually forwards to the daemon.
        import threading
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as srv:
            srv.bind(os.path.join(tmpd, "fake-debrid.sock"))
            srv.listen(1)
            srv.settimeout(5)
            def echo_kind():
                conn, _ = srv.accept()
                with conn, conn.makefile('rb') as stream:
                    cmd = stream.readline(4800).decode().split('\t')
                    conn.sendall(json.dumps({"kind": cmd[1]}).encode() + b'\n')
            for suffix, expected in [('/getnzb/item.nzb&i=123&r=test', 'nzb'), ('/getnzb/id?r=test', 'nzb'),
                                     ('/api?t=nzb&id=123', 'nzb'), ('/api?t=get&id=123&apikey=test', 'nzb'),
                                     ('/file.NZB?token=test', 'nzb'), ('/file?t=get&id=123', 'url'),
                                     ('/file.nzb.html', 'url'), ('/file?format=nzb', 'url'), ('/file', 'url')]:
                thread = threading.Thread(target=echo_kind)
                thread.start()
                data = json.dumps({"provider":"torbox", "source":"https://www.nzb.example" + suffix}).encode()
                result = json.loads(op2.open(urllib.request.Request(f"{base}/api/debrid/add", data=data,
                                    headers={"Content-Type":"application/json"})).read())
                thread.join(5)
                assert result.get('kind') == expected, (suffix, result)
        print("14d-nzb. Debrid add NZB link classification: PASS")

        lo = json.loads(op2.open(urllib.request.Request(f"{base}/api/auth/logout", data=b"", method="POST")).read())
        assert lo["ok"] is True
        try:
            op2.open(f"{base}/api/system/overview")
            raise AssertionError("Expected 401 after logout")
        except urllib.error.HTTPError as e:
            assert e.code == 401, e.code
        print("14. Oversized JSON 413, NUL-byte URL block & logout: PASS")

        # 14e. Auth status posture & fail-closed auth.hash (unreadable / deleted never falls back to 'korra')
        st_unauth = json.loads(urllib.request.urlopen(f"{base}/api/auth/status").read())
        assert st_unauth == {"authenticated": False}, st_unauth

        auth_hash_p = os.path.join(tmpd, "cfg", "auth.hash")
        auth_hash_bak = open(auth_hash_p, "rb").read()
        # 14e1: unreadable auth.hash (EACCES) must fail closed even with "korra"
        os.chmod(auth_hash_p, 0o000)
        try:
            try:
                urllib.request.urlopen(urllib.request.Request(
                    f"{base}/api/auth/login",
                    data=b'{"username":"admin","password":"korra"}',
                    method="POST",
                ))
                raise AssertionError("Expected 401 fail-closed on unreadable auth.hash")
            except urllib.error.HTTPError as e:
                assert e.code == 401, e.code
        finally:
            os.chmod(auth_hash_p, 0o600)
        # 14e2: deleted auth.hash after initialization must ALSO fail closed (no fallback to "korra")
        os.unlink(auth_hash_p)
        try:
            try:
                urllib.request.urlopen(urllib.request.Request(
                    f"{base}/api/auth/login",
                    data=b'{"username":"admin","password":"korra"}',
                    method="POST",
                ))
                raise AssertionError("Expected 401 fail-closed after auth.hash deletion")
            except urllib.error.HTTPError as e:
                assert e.code == 401, e.code
        finally:
            with open(auth_hash_p, "wb") as f:
                f.write(auth_hash_bak)
            os.chmod(auth_hash_p, 0o600)
        # Clear login rate slot with valid login and verify authenticated /api/auth/status posture
        cj_ok = http.cookiejar.CookieJar()
        op_ok = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(cj_ok))
        assert json.loads(op_ok.open(urllib.request.Request(
            f"{base}/api/auth/login",
            data=b'{"username":"admin","password":"newpass123"}',
            method="POST",
        )).read())["ok"] is True
        st_auth = json.loads(op_ok.open(f"{base}/api/auth/status").read())
        assert st_auth["authenticated"] is True and st_auth["default_password"] is False, st_auth
        print("14e. Fail-closed auth.hash (EACCES & post-init delete never revert to 'korra'): PASS")

        # 14f. System & Kernel Logs API (/api/system/logs)
        try:
            urllib.request.urlopen(f"{base}/api/system/logs?source=syslog")
            raise AssertionError("Expected 401 on unauth /api/system/logs")
        except urllib.error.HTTPError as e:
            assert e.code == 401, e.code
        for bad_src in ("../etc/passwd", "invalid", "shadow"):
            try:
                op_ok.open(f"{base}/api/system/logs?source={bad_src}")
                raise AssertionError(f"Expected 400 on bad source {bad_src}")
            except urllib.error.HTTPError as e:
                assert e.code == 400, (bad_src, e.code)
        # Syslog chronological merge (.1 -> .0 -> messages) + default DVFS noise filter
        lg = json.loads(op_ok.open(f"{base}/api/system/logs?source=syslog&lines=50&hide_noise=1").read())
        assert lg["ok"] is True and lg["returned"] == 3 and lg["filtered_noise"] == 3, lg
        lines_out = lg["text"].splitlines()
        assert "Child connection" in lines_out[0] and "wlan0 connected" in lines_out[1] and "Pubkey auth" in lines_out[2], lines_out
        # Raw unfiltered syslog includes DVFS/I2C lines
        lg_raw = json.loads(op_ok.open(f"{base}/api/system/logs?source=syslog&lines=50&hide_noise=0").read())
        assert lg_raw["returned"] == 6 and lg_raw["filtered_noise"] == 0, lg_raw
        # Case-insensitive search filter + kernel/samba sources + download format=text
        lg_q = json.loads(op_ok.open(f"{base}/api/system/logs?source=syslog&q=DROPBEAR").read())
        assert lg_q["returned"] == 2 and "wlan0" not in lg_q["text"], lg_q
        lg_k = json.loads(op_ok.open(f"{base}/api/system/logs?source=kernel&hide_noise=1").read())
        assert lg_k["returned"] == 2 and lg_k["filtered_noise"] == 1 and "EXT4-fs" in lg_k["text"], lg_k
        lg_smb = json.loads(op_ok.open(f"{base}/api/system/logs?source=samba").read())
        assert lg_smb["returned"] == 1 and "4.22.11" in lg_smb["text"], lg_smb
        dl_r = op_ok.open(f"{base}/api/system/logs?source=syslog&hide_noise=1&format=text")
        assert dl_r.status == 200
        assert "text/plain" in (dl_r.headers.get("Content-Type") or "")
        assert 'filename="korraos-syslog.log"' in (dl_r.headers.get("Content-Disposition") or "")
        assert b"Pubkey auth succeeded" in dl_r.read()
        print("14f. System & Kernel Logs API (syslog merge, DVFS noise filter, search, dmesg/samba, download): PASS")

        # 14g. Shared-library permission alignment on move/copy/upload/write
        shared_lib = os.path.join(tmpd, "data", "SharedMusic")
        private_dir = os.path.join(tmpd, "data", "PrivateBox")
        src_album = os.path.join(private_dir, "Album0700")
        src_track = os.path.join(src_album, "track0600.mp3")
        os.makedirs(shared_lib, exist_ok=True)
        os.chmod(shared_lib, 0o2770)
        os.makedirs(src_album, exist_ok=True)
        with open(src_track, "wb") as fh:
            fh.write(b"ID3test")
        os.chmod(src_track, 0o600)
        os.chmod(src_album, 0o700)
        os.chmod(private_dir, 0o700)

        # Move 0700 dir + 0600 file into shared library -> aligned to g+rwx / g+rw
        mv_r = json.loads(op_ok.open(urllib.request.Request(
            f"{base}/api/files/move",
            data=json.dumps({"from": "/PrivateBox/Album0700", "to": "/SharedMusic/Album0700"}).encode(),
            method="POST",
        )).read())
        assert mv_r["ok"] is True, mv_r
        dst_album = os.path.join(shared_lib, "Album0700")
        dst_track = os.path.join(dst_album, "track0600.mp3")
        assert (os.stat(dst_album).st_mode & 0o070) == 0o070, oct(os.stat(dst_album).st_mode)
        assert (os.stat(dst_track).st_mode & 0o060) == 0o060, oct(os.stat(dst_track).st_mode)

        # Copy 0700 dir into shared library -> aligned; moving 0700 into PrivateBox stays 0700
        src2 = os.path.join(private_dir, "Album2")
        os.makedirs(src2, exist_ok=True)
        with open(os.path.join(src2, "t.mp3"), "wb") as fh:
            fh.write(b"ID3two")
        os.chmod(os.path.join(src2, "t.mp3"), 0o600)
        os.chmod(src2, 0o700)
        cp_r = json.loads(op_ok.open(urllib.request.Request(
            f"{base}/api/files/copy",
            data=json.dumps({"from": "/PrivateBox/Album2", "to": "/SharedMusic/Album2"}).encode(),
            method="POST",
        )).read())
        assert cp_r["ok"] is True, cp_r
        assert (os.stat(os.path.join(shared_lib, "Album2")).st_mode & 0o070) == 0o070
        assert (os.stat(os.path.join(shared_lib, "Album2", "t.mp3")).st_mode & 0o060) == 0o060
        mv_priv = json.loads(op_ok.open(urllib.request.Request(
            f"{base}/api/files/move",
            data=json.dumps({"from": "/PrivateBox/Album2", "to": "/PrivateBox/Album2Moved"}).encode(),
            method="POST",
        )).read())
        assert mv_priv["ok"] is True, mv_priv
        assert (os.stat(os.path.join(private_dir, "Album2Moved")).st_mode & 0o070) == 0, "private dir must not gain g+rwx"

        # Upload & write into shared library -> g+rw
        up_r = json.loads(op_ok.open(urllib.request.Request(
            f"{base}/api/files/upload?path=/SharedMusic/up.txt",
            data=b"hello",
            method="POST",
        )).read())
        assert up_r["ok"] is True, up_r
        assert (os.stat(os.path.join(shared_lib, "up.txt")).st_mode & 0o060) == 0o060
        wr_r = json.loads(op_ok.open(urllib.request.Request(
            f"{base}/api/files/write?path=/SharedMusic/wr.txt",
            data=b"world",
            method="POST",
        )).read())
        assert wr_r["ok"] is True, wr_r
        assert (os.stat(os.path.join(shared_lib, "wr.txt")).st_mode & 0o060) == 0o060
        print("14g. Shared-library permission alignment (move/copy/upload/write vs private): PASS")

        # 14h. DNS Rebinding defense: reject external FQDN Host headers, allow IPv4 / korraos.local
        import socket as _sock
        for bad_host in ("rebind.attacker.com", "192.168.50.53.nip.io:80"):
            with _sock.create_connection(("127.0.0.1", 18899), timeout=5) as s:
                s.sendall(f"GET /api/auth/status HTTP/1.1\r\nHost: {bad_host}\r\nConnection: close\r\n\r\n".encode())
                resp = s.makefile("rb").read()
                assert b"403 Forbidden" in resp and b"invalid_host" in resp, (bad_host, resp[:200])
        with _sock.create_connection(("127.0.0.1", 18899), timeout=5) as s:
            s.sendall(b"GET /api/auth/status HTTP/1.1\r\nHost: korraos.local\r\nConnection: close\r\n\r\n")
            resp = s.makefile("rb").read()
            assert b"200 OK" in resp, resp[:200]
        print("14h. DNS Rebinding Host-header guard (rejects external FQDNs, allows IP/.local): PASS")

        # 14i. Smart Disk Usage Analyzer (/api/storage/usage + /api/storage/usage/scan)
        du_dir = os.path.join(tmpd, "data", "DiskUsageTest", "SubA")
        os.makedirs(du_dir, exist_ok=True)
        with open(os.path.join(du_dir, "blob.bin"), "wb") as fh:
            fh.write(b"X" * 131072)
        du1 = json.loads(op_ok.open(f"{base}/api/storage/usage").read())
        assert du1["ok"] is True, du1
        # Wait briefly for background worker to finish scanning tmp data_dir
        du2 = du1
        for _ in range(40):
            if not du2.get("scanning") and du2.get("tree"):
                break
            time.sleep(0.1)
            du2 = json.loads(op_ok.open(f"{base}/api/storage/usage").read())
        assert du2.get("tree") is not None and du2["tree"]["b"] >= 131072, du2
        kids = {c["n"]: c for c in du2["tree"].get("c", [])}
        assert "DiskUsageTest" in kids and kids["DiskUsageTest"]["b"] >= 131072, kids
        # Second immediate read should be cached & up_to_date without re-scanning
        du3 = json.loads(op_ok.open(f"{base}/api/storage/usage").read())
        assert du3["scanning"] is False and du3["reason"] == "up_to_date", du3
        # Explicit POST rescan triggers scan cleanly
        du4 = json.loads(op_ok.open(urllib.request.Request(
            f"{base}/api/storage/usage/scan", data=b"{}", method="POST"
        )).read())
        assert du4["ok"] is True and du4["reason"] == "manual", du4
        for _ in range(40):
            du5 = json.loads(op_ok.open(f"{base}/api/storage/usage").read())
            if not du5.get("scanning"):
                break
            time.sleep(0.1)
        print("14i. Smart Disk Usage Analyzer (cache, auto-scan, up_to_date & manual rescan): PASS")

        # 15. Login brute-force rate limiting (5 fails -> 429)
        cj_bf = http.cookiejar.CookieJar()
        op_bf = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(cj_bf))
        for attempt in range(5):
            try:
                op_bf.open(urllib.request.Request(
                    f"{base}/api/auth/login",
                    data=b'{"username":"admin","password":"wrongpw"}',
                    method="POST",
                ))
                raise AssertionError("Expected 401")
            except urllib.error.HTTPError as e:
                assert e.code == 401, (attempt, e.code)
        try:
            op_bf.open(urllib.request.Request(
                f"{base}/api/auth/login",
                data=b'{"username":"admin","password":"newpass123"}',
                method="POST",
            ))
            raise AssertionError("Expected 429 rate-limit lockout")
        except urllib.error.HTTPError as e:
            assert e.code == 429, e.code
        print("15. Login brute-force rate limiting (429): PASS")
        print("ALL 15 KORRA-WEBD INTEGRATION & SECURITY TESTS PASSED!")
    finally:
        proc.terminate()
        proc.wait(timeout=3)
        shutil.rmtree(tmpd, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())

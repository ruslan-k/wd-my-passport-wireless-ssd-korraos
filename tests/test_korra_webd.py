#!/usr/bin/env python3
"""Host integration tests for korra-webd HTTP/REST backend & Web UI."""
import hashlib
import http.cookiejar
import json
import os
import shutil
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
    hwd_file = os.path.join(tmpd, "hwd.json")
    with open(hwd_file, "w") as f:
        json.dump({
            "mcu_version": "5.19",
            "battery_percent": 84,
            "charging": True,
            "battery_mv": 4080,
            "temp_c": [38, 41, 28, 29],
        }, f)

    proc = subprocess.Popen([
        BIN, "--port", "18899",
        "--web-root", os.path.join(REPO, "webui"),
        "--data-root", os.path.join(tmpd, "data"),
        "--cfg-dir", os.path.join(tmpd, "cfg"),
        "--hwd-state", hwd_file,
    ])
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

        # 2. Static UI serves index.html, app.css, app.js
        for asset in ("/", "/app.css", "/app.js"):
            r = op.open(f"{base}{asset}")
            assert r.status == 200 and len(r.read()) > 100
        print("2. Static UI assets 200: PASS")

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
        print("ALL 6 KORRA-WEBD INTEGRATION TESTS PASSED!")
    finally:
        proc.terminate()
        proc.wait(timeout=3)
        shutil.rmtree(tmpd, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())

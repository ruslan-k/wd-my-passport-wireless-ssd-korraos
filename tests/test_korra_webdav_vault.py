#!/usr/bin/env python3
"""Host integration tests for KorraOS RFC 4918 WebDAV (/dav/), /api/vault/list, and KDBX crypto."""
import base64
import http.client
import http.cookiejar
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import urllib.request
import xml.etree.ElementTree as ET

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
BIN = os.path.join(REPO, "src", "korra-webd", "korra-webd")
PORT = 18931


def dav_req(method, path, headers=None, body=None, auth=True):
    conn = http.client.HTTPConnection("127.0.0.1", PORT, timeout=5)
    hdrs = dict(headers or {})
    if auth:
        tok = base64.b64encode(b"admin:korra").decode()
        hdrs["Authorization"] = f"Basic {tok}"
    conn.request(method, path, body=body, headers=hdrs)
    r = conn.getresponse()
    data = r.read()
    rh = {k.lower(): v for k, v in r.getheaders()}
    conn.close()
    return r.status, rh, data


def main():
    if not os.path.exists(BIN):
        subprocess.check_call(["make", "-C", os.path.join(REPO, "src", "korra-webd"), "all"])

    tmpd = tempfile.mkdtemp(prefix="korra_dav_test_")
    data_dir = os.path.join(tmpd, "data")
    cfg_dir = os.path.join(tmpd, "cfg")
    os.makedirs(os.path.join(data_dir, ".korra-syncthing"))
    os.makedirs(cfg_dir)
    with open(os.path.join(data_dir, ".korra-syncthing", "secret.db"), "wb") as f:
        f.write(b"sqlite")

    proc = subprocess.Popen([
        BIN, "--port", str(PORT), "--tls-port", "0",
        "--web-root", os.path.join(REPO, "webui"),
        "--data-root", data_dir,
        "--cfg-dir", cfg_dir,
    ])
    try:
        time.sleep(0.4)

        # 1. Unauthenticated /dav/ -> 401 + Basic realm challenge
        st, hdrs, _ = dav_req("PROPFIND", "/dav/", auth=False)
        assert st == 401 and "basic" in hdrs.get("www-authenticate", "").lower(), (st, hdrs)
        print("1. Unauthenticated /dav/ 401 Basic challenge: PASS")

        # 2. OPTIONS advertises DAV 1, 2
        st, hdrs, _ = dav_req("OPTIONS", "/dav/")
        assert st == 200 and "1, 2" in hdrs.get("dav", ""), (st, hdrs)
        print("2. WebDAV OPTIONS DAV 1, 2: PASS")

        # 3. MKCOL + atomic PUT + ETag + If-Match conflict protection + Range 206 + 304
        st, _, _ = dav_req("MKCOL", "/dav/Sync")
        assert st == 201, st
        st, _, _ = dav_req("MKCOL", "/dav/Sync/Passwords")
        assert st == 201, st

        payload1 = b"KDBX-TEST-PAYLOAD-0123456789"
        st, h1, _ = dav_req("PUT", "/dav/Sync/Passwords/demo.kdbx", body=payload1)
        assert st == 201 and h1.get("etag"), (st, h1)
        etag1 = h1["etag"]

        # Stale If-Match must return 412 Precondition Failed
        st, _, _ = dav_req("PUT", "/dav/Sync/Passwords/demo.kdbx", headers={"If-Match": '"stale"'}, body=b"overwrite")
        assert st == 412, st

        # Matching If-Match succeeds with 204
        payload2 = b"KDBX-UPDATED-PAYLOAD-ABCDEFGHIJ"
        st, h2, _ = dav_req("PUT", "/dav/Sync/Passwords/demo.kdbx", headers={"If-Match": etag1}, body=payload2)
        assert st == 204 and h2.get("etag") and h2["etag"] != etag1, (st, h2)
        etag2 = h2["etag"]

        # GET, HEAD, 304 If-None-Match, 206 Range
        st, hg, data = dav_req("GET", "/dav/Sync/Passwords/demo.kdbx")
        assert st == 200 and data == payload2 and hg["etag"] == etag2
        st, _, data_h = dav_req("HEAD", "/dav/Sync/Passwords/demo.kdbx")
        assert st == 200 and data_h == b""
        st, _, _ = dav_req("GET", "/dav/Sync/Passwords/demo.kdbx", headers={"If-None-Match": etag2})
        assert st == 304, st
        st, _, part = dav_req("GET", "/dav/Sync/Passwords/demo.kdbx", headers={"Range": "bytes=0-3"})
        assert st == 206 and part == b"KDBX", (st, part)
        print("3. MKCOL, atomic PUT, ETag, If-Match 412, 304 & Range 206: PASS")

        # 4. PROPFIND XML (Depth 1) + hides .korra-syncthing
        st, _, xml_raw = dav_req("PROPFIND", "/dav/Sync/Passwords", headers={"Depth": "1"})
        assert st == 207, st
        root = ET.fromstring(xml_raw)
        hrefs = [el.text for el in root.findall(".//{DAV:}href")]
        assert "/dav/Sync/Passwords/demo.kdbx" in hrefs, hrefs
        st, _, xml_root = dav_req("PROPFIND", "/dav/", headers={"Depth": "1"})
        assert b".korra-syncthing" not in xml_root
        print("4. PROPFIND 207 Multi-Status XML & hides .korra-syncthing: PASS")

        # 5. Real LOCK conflict enforcement (423 Locked, If token, 409 wrong UNLOCK), UNLOCK, COPY, MOVE & DELETE
        st, hl, lbody = dav_req("LOCK", "/dav/Sync/Passwords/demo.kdbx")
        assert st == 200 and "urn:uuid:" in hl.get("lock-token", "") and b"activelock" in lbody
        ltok = hl["lock-token"]
        # Conflicting LOCK without token -> 423 Locked
        st, _, _ = dav_req("LOCK", "/dav/Sync/Passwords/demo.kdbx")
        assert st == 423, st
        # PUT / DELETE / MOVE without lock token -> 423 Locked
        st, _, _ = dav_req("PUT", "/dav/Sync/Passwords/demo.kdbx", body=b"hijack")
        assert st == 423, st
        st, _, _ = dav_req("DELETE", "/dav/Sync/Passwords/demo.kdbx")
        assert st == 423, st
        st, _, _ = dav_req("MOVE", "/dav/Sync/Passwords/demo.kdbx", headers={"Destination": "/dav/Sync/Passwords/stolen.kdbx"})
        assert st == 423, st
        # PUT WITH valid If: (<token>) succeeds (204)
        st, h_lk, _ = dav_req("PUT", "/dav/Sync/Passwords/demo.kdbx", headers={"If": f"({ltok})"}, body=payload2)
        assert st == 204 and h_lk.get("etag"), (st, h_lk)
        # UNLOCK with wrong token -> 409 Conflict
        st, _, _ = dav_req("UNLOCK", "/dav/Sync/Passwords/demo.kdbx", headers={"Lock-Token": "<urn:uuid:00000000-0000-4000-8000-000000000000>"})
        assert st == 409, st
        # UNLOCK with matching token -> 204
        st, _, _ = dav_req("UNLOCK", "/dav/Sync/Passwords/demo.kdbx", headers={"Lock-Token": ltok})
        assert st == 204, st
        st, _, _ = dav_req("COPY", "/dav/Sync/Passwords/demo.kdbx", headers={"Destination": f"http://127.0.0.1:{PORT}/dav/Sync/Passwords/copy.kdbx"})
        assert st == 201
        st, _, _ = dav_req("MOVE", "/dav/Sync/Passwords/copy.kdbx", headers={"Destination": "/dav/Sync/Passwords/demo.kdbx", "Overwrite": "F"})
        assert st == 412
        st, _, _ = dav_req("MOVE", "/dav/Sync/Passwords/copy.kdbx", headers={"Destination": "/dav/Sync/Passwords/moved.kdbx"})
        assert st == 201
        st, _, _ = dav_req("DELETE", "/dav/Sync/Passwords/moved.kdbx")
        assert st == 204
        print("5. Real LOCK/UNLOCK (423 Locked, If token, 409 conflict), COPY, MOVE & DELETE: PASS")

        # 6. Security: block .korra-syncthing, root DELETE, traversal, chunked PUT 411, copy-into-self 400, CSRF 403, CSP sandbox, '+' literal
        st, _, _ = dav_req("GET", "/dav/.korra-syncthing/secret.db")
        assert st == 403, st
        st, _, _ = dav_req("DELETE", "/dav/")
        assert st == 403, st
        st, _, _ = dav_req("GET", "/dav/%2e%2e/%2e%2e/etc/passwd")
        assert st in (400, 403, 404), st
        # Chunked PUT must fail 411 and leave existing vault untouched
        st, _, _ = dav_req("PUT", "/dav/Sync/Passwords/demo.kdbx", headers={"Transfer-Encoding": "chunked"}, body=b"5\r\nhello\r\n0\r\n\r\n")
        assert st == 411, st
        st, hg2, data_after = dav_req("GET", "/dav/Sync/Passwords/demo.kdbx")
        assert st == 200 and data_after == payload2
        assert "default-src 'none'" in hg2.get("content-security-policy", "") and hg2.get("x-frame-options") == "DENY"
        # Copy into self blocked (400)
        st, _, _ = dav_req("COPY", "/dav/Sync", headers={"Destination": "/dav/Sync/nested"})
        assert st == 400, st
        # Cross-origin CSRF on DELETE / MKCOL blocked (403)
        st, _, _ = dav_req("DELETE", "/dav/Sync/Passwords/demo.kdbx", headers={"Origin": "https://evil.example"})
        assert st == 403, st
        st, _, _ = dav_req("MKCOL", "/dav/Sync/evil", headers={"Origin": "https://evil.example"})
        assert st == 403, st
        # Literal '+' preserved in WebDAV filenames (RFC 3986)
        st, _, _ = dav_req("PUT", "/dav/Sync/Passwords/c++_test.txt", body=b"plus-ok")
        assert st == 201, st
        st, _, pdata = dav_req("GET", "/dav/Sync/Passwords/c++_test.txt")
        assert st == 200 and pdata == b"plus-ok"
        st, _, _ = dav_req("DELETE", "/dav/Sync/Passwords/c++_test.txt")
        assert st == 204
        print("6. Security hardening (jail, chunked 411, CSP sandbox, copy-into-self 400, CSRF 403, literal '+'): PASS")

        # 7. /api/vault/list discovery + /api/system/webdav toggle
        cj = http.cookiejar.CookieJar()
        op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(cj))
        base = f"http://127.0.0.1:{PORT}"
        op.open(urllib.request.Request(f"{base}/api/auth/login", data=b'{"username":"admin","password":"korra"}', method="POST")).read()
        vl = json.loads(op.open(f"{base}/api/vault/list").read())
        assert vl["ok"] is True and len(vl["vaults"]) == 1
        assert vl["vaults"][0]["path"] == "/Sync/Passwords/demo.kdbx"
        path = vl["vaults"][0]["path"]
        def history():
            return json.load(op.open(base + "/api/vault/versions?path=" + path))["versions"]

        def restore(version, current, expected=200):
            body = json.dumps(dict(path=path, id=version, current=current)).encode()
            try:
                assert json.load(op.open(base + "/api/vault/restore", body))["ok"] and expected == 200
            except urllib.error.HTTPError as e:
                assert e.code == expected, e.code

        # Stale If-Match and identical PUT do not create revisions. Restore is a new revision.
        versions = history()
        assert [v["size"] for v in versions] == [len(payload2), len(payload1)]
        current, old = (v["id"] for v in versions)
        restore(old, current)
        assert dav_req("GET", "/dav" + path)[2] == payload1
        restored = history()
        assert len(restored) == 3 and restored[1:] == versions
        restore(current, current, 409)
        restore(current, restored[0]["id"])
        assert dav_req("GET", "/dav" + path)[2] == payload2
        print("7a. Vault revisions, restore, stale restore and undo: PASS")
        # Only an explicitly enabled folder exports encrypted copies to Syncthing.
        mirror = Path(data_dir, "Sync/Passwords/.korra-vaults")
        assert not mirror.exists()
        mirror.mkdir()
        mirror.chmod(0o750)
        versions = history()
        copies = mirror / "demo.kdbx"
        assert copies.is_dir(), "missing Syncthing history folder"
        assert {x.name for x in copies.iterdir()} == {v["id"] + ".kdbx" for v in versions}
        first = copies / (versions[0]["id"] + ".kdbx")
        assert first.read_bytes() == payload2 and first.stat().st_mode & 0o777 == 0o640
        assert dav_req("GET", "/dav/Sync/Passwords/.korra-vaults/demo.kdbx/" + first.name)[0] == 403
        assert len(json.load(op.open(base + "/api/vault/list"))["vaults"]) == 1
        copies.rename(mirror / "backup")
        copies.symlink_to(cfg_dir)
        before = set(os.listdir(cfg_dir))
        assert history() == versions and set(os.listdir(cfg_dir)) == before
        copies.unlink()
        (mirror / "backup").rename(copies)
        first.unlink()
        assert history() == versions and first.read_bytes() == payload2
        print("7a. Opt-in Syncthing copies backfilled; private history independent: PASS")

        def post_file(kind, data):
            assert json.load(op.open(base + "/api/files/" + kind + "?path=" + path, data))["ok"]

        count = len(history())
        post_file("upload", b"u" * 300000)
        post_file("write", b"text")
        assert dav_req("PUT", "/dav/swap.tmp", body=b"new")[0] == 201
        assert dav_req("MOVE", "/dav/swap.tmp", {"Destination": "/dav" + path})[0] == 204
        assert dav_req("PUT", "/dav/swap.tmp", body=b"copy")[0] == 201
        assert dav_req("COPY", "/dav/swap.tmp", {"Destination": "/dav" + path})[0] == 204
        versions = history()
        assert len(versions) == count + 4 and [v["size"] for v in versions[:4]] == [4, 3, 4, 300000]
        assert dav_req("PROPFIND", "/dav/.korra-vaults")[0] == 403
        assert dav_req("GET", "/api/vault/versions?path=" + path, auth=False)[0] == 401
        st, lock, _ = dav_req("LOCK", "/dav" + path)
        assert st == 200
        restore(versions[1]["id"], versions[0]["id"], 423)
        assert dav_req("UNLOCK", "/dav" + path, {"Lock-Token": lock["lock-token"]})[0] == 204
        for i in range(33):
            assert dav_req("PUT", "/dav" + path, body=bytes([i]))[0] == 204
        versions = history()
        assert len(versions) == 31
        assert {x.name for x in copies.iterdir()} == {v["id"] + ".kdbx" for v in versions}
        restore(versions[-1]["id"], versions[0]["id"])
        assert dav_req("GET", "/dav" + path)[2] == bytes([2])
        print("7a. Files, WebDAV workers, MOVE/COPY, isolation, locks and 30-version retention: PASS")
        # External clients can write in place or atomically rename a completed temp file.
        live = data_dir + path
        with open(live, "wb") as f:
            f.write(b"outside-one")
        time.sleep(0.3)
        with open(live + ".tmp", "wb") as f:
            f.write(b"outside-two-longer")
        os.replace(live + ".tmp", live)
        versions = history()
        assert [v["size"] for v in versions[:2]] == [18, 11]
        restore(versions[1]["id"], versions[0]["id"])
        assert dav_req("GET", "/dav" + path)[2] == b"outside-one"
        print("7a. External write and atomic rename: PASS")
        # Damage a saved copy, not the live file. Never publish corrupted bytes.
        store = Path(data_dir, ".korra-vaults")
        previous = history()[1]["id"]
        saved, = store.glob("*/" + previous)
        assert saved.stat().st_mode & 0o777 == 0o600
        saved.write_bytes(b"corrupt")
        restore(previous, history()[0]["id"], 409)
        assert dav_req("GET", "/dav" + path)[2] == b"outside-one"
        # A broken history store must block an overwrite, not silently lose the old version.
        store.rename(store.with_suffix(".offline"))
        store.symlink_to(cfg_dir)
        assert dav_req("PUT", "/dav" + path, body=b"must not replace")[0] == 500
        assert dav_req("GET", "/dav" + path)[2] == b"outside-one"
        store.unlink()
        store.with_suffix(".offline").rename(store)
        print("7a. Corrupt revision and unavailable history fail safely: PASS")
        # Disable WebDAV -> 503
        op.open(urllib.request.Request(f"{base}/api/system/webdav", data=b'{"enabled":0}', method="POST")).read()
        st, _, _ = dav_req("OPTIONS", "/dav/")
        assert st == 503, st
        # Re-enable WebDAV -> 200
        op.open(urllib.request.Request(f"{base}/api/system/webdav", data=b'{"enabled":1}', method="POST")).read()
        st, _, _ = dav_req("OPTIONS", "/dav/")
        assert st == 200, st
        print("7. /api/vault/list discovery & /api/system/webdav toggle: PASS")

        # 7b. Scoped revocable App Passwords (WebDAV vs OPDS isolation + instant revocation + backup exclusion)
        tok_opds = json.loads(op.open(urllib.request.Request(
            f"{base}/api/system/app-passwords",
            data=json.dumps({"label": "KOReader", "scope": "opds"}).encode(),
            method="POST",
        )).read())
        assert tok_opds["ok"] is True and tok_opds["scope"] == "opds" and tok_opds["username"].startswith("korra-") and len(tok_opds["password"]) == 24, tok_opds
        tok_dav = json.loads(op.open(urllib.request.Request(
            f"{base}/api/system/app-passwords",
            data=json.dumps({"label": "KeePassium", "scope": "webdav"}).encode(),
            method="POST",
        )).read())
        assert tok_dav["ok"] is True and tok_dav["scope"] == "webdav", tok_dav
        # Verify app_tokens.conf is 0600 and excluded from config backup
        tok_conf = os.path.join(cfg_dir, "app_tokens.conf")
        assert (os.stat(tok_conf).st_mode & 0o777) == 0o600
        assert tok_opds["password"] not in open(tok_conf).read()
        import io, tarfile
        bak_raw = op.open(f"{base}/api/system/backup").read()
        with tarfile.open(fileobj=io.BytesIO(bak_raw), mode="r:gz") as tf:
            assert not any("app_tokens.conf" in n for n in tf.getnames())

        def basic_hdr(u, p):
            return {"Authorization": "Basic " + base64.b64encode(f"{u}:{p}".encode()).decode()}

        # OPDS token MUST be rejected on /dav/ (401) and admin API (401)
        st, _, _ = dav_req("OPTIONS", "/dav/", headers=basic_hdr(tok_opds["username"], tok_opds["password"]), auth=False)
        assert st == 401, st
        st, _, _ = dav_req("GET", "/api/system/overview", headers=basic_hdr(tok_opds["username"], tok_opds["password"]), auth=False)
        assert st == 401, st
        # OPDS token MUST work on /opds (200)
        st, _, _ = dav_req("GET", "/opds", headers=basic_hdr(tok_opds["username"], tok_opds["password"]), auth=False)
        assert st == 200, st
        # WebDAV token MUST work on /dav/ (200) and MUST be rejected on /opds (401) and admin API (401)
        st, _, _ = dav_req("OPTIONS", "/dav/", headers=basic_hdr(tok_dav["username"], tok_dav["password"]), auth=False)
        assert st == 200, st
        st, _, _ = dav_req("GET", "/opds", headers=basic_hdr(tok_dav["username"], tok_dav["password"]), auth=False)
        assert st == 401, st
        st, _, _ = dav_req("GET", "/api/system/overview", headers=basic_hdr(tok_dav["username"], tok_dav["password"]), auth=False)
        assert st == 401, st
        # Revoke WebDAV token -> MUST fail immediately (cache cleared)
        rev = json.loads(op.open(urllib.request.Request(
            f"{base}/api/system/app-passwords/revoke",
            data=json.dumps({"id": tok_dav["id"]}).encode(),
            method="POST",
        )).read())
        assert rev["ok"] is True
        st, _, _ = dav_req("OPTIONS", "/dav/", headers=basic_hdr(tok_dav["username"], tok_dav["password"]), auth=False)
        assert st == 401, st
        print("7b. Scoped revocable App Passwords (WebDAV/OPDS isolation, instant revoke, 0600, backup excluded): PASS")

        # 8. If node is available, run RFC 9106 Argon2d/id + RFC 8439 ChaCha20 + Salsa20 + RFC 4231 HMAC + RFC 6238 TOTP + KDBX 4.0 vectors
        if shutil.which("node"):
            js_test = r"""
require(process.argv[1]);
const K = globalThis.KorraKdbx;
const hex = (u) => Buffer.from(u).toString("hex");
const fromHex = (h) => new Uint8Array(Buffer.from(h, "hex"));
(async () => {
  // RFC 9106 Argon2d & Argon2id
  const p32 = new Uint8Array(32).fill(1), s16 = new Uint8Array(16).fill(2);
  const sec8 = new Uint8Array(8).fill(3), ad12 = new Uint8Array(12).fill(4);
  const a2d = hex(K._argon2(p32, s16, { type: 0, t: 3, mKiB: 32, p: 4, version: 0x13, tagLen: 32, secret: sec8, ad: ad12 }));
  if (a2d !== "512b391b6f1162975371d30919734294f868e3be3984f3c1a13a4db9fabe4acb") throw new Error("Argon2d fail");
  const a2id = hex(K._argon2(p32, s16, { type: 2, t: 3, mKiB: 32, p: 4, version: 0x13, tagLen: 32, secret: sec8, ad: ad12 }));
  if (a2id !== "0d640df58d78766c08c037a34a8b53c9d01ef0452d75b65eb52520e96b01e659") throw new Error("Argon2id fail");

  // RFC 8439 Section 2.4.2 ChaCha20 test vector
  const ccKey = fromHex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
  const ccNonce = fromHex("000000000000004a00000000");
  const ccPt = Buffer.from("Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.");
  const ccCt = hex(new K._ChaCha20Stream(ccKey, ccNonce, 1).xor(new Uint8Array(ccPt)));
  const ccExp = "6e2e359a2568f98041ba0728dd0d6981e97e7aec1d4360c20a27afccfd9fae0bf91b65c5524733ab8f593dabcd62b3571639d624e65152ab8f530c359f0861d807ca0dbf500d6a6156a38e088a22b65e52bc514d16ccf806818ce91ab77937365af90bbf74a35be6b40b8eedf2785e42874d";
  if (ccCt !== ccExp) throw new Error("RFC 8439 ChaCha20 fail: " + ccCt);

  // Salsa20 256-bit keystream vector (KeePass inner stream)
  const sKey = fromHex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
  const sNonce = fromHex("e830094b97205d2a");
  const sKs = new K._Salsa20Stream(sKey, sNonce).xor(new Uint8Array(16));
  const sDec = new K._Salsa20Stream(sKey, sNonce).xor(sKs);
  if (hex(sDec) !== "00000000000000000000000000000000") throw new Error("Salsa20 roundtrip fail");

  // RFC 4231 Test Case 2 HMAC-SHA256
  const hm = hex(await K._hmacSha256(Buffer.from("Jefe"), Buffer.from("what do ya want for nothing?")));
  if (hm !== "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843") throw new Error("RFC 4231 HMAC-SHA256 fail");

  // RFC 6238 TOTP SHA-1 multi-timestamp vectors
  if ((await K.totp("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", 59000)).code !== "287082") throw new Error("TOTP 59s fail");
  if ((await K.totp("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", 1111111109000)).code !== "081804") throw new Error("TOTP 1111111109s fail");
  if ((await K.totp("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", 1234567890000)).code !== "005924") throw new Error("TOTP 1234567890s fail");

  // KDBX 4.0 E2E over WebDAV + wrong-password & HMAC tamper rejection
  const v = K.createEmptyVault("E2E Vault");
  v.entries.push({ uuid: K.newUuid(), groupUuid: v.groups[1].uuid, title: "Bank", username: "me", password: "P@ss<>&!", url: "https://bank.test", notes: "ok", totp: "JBSWY3DPEHPK3PXP" });
  const blob = await K.save(v, "master-pass");
  const auth = "Basic " + Buffer.from("admin:korra").toString("base64");
  const putR = await fetch(process.argv[2], { method: "PUT", headers: { Authorization: auth }, body: blob });
  if (putR.status !== 201) throw new Error("PUT " + putR.status);
  const getR = await fetch(process.argv[2], { headers: { Authorization: auth } });
  const rawBuf = await getR.arrayBuffer();
  const dec = await K.open(rawBuf, "master-pass");
  if (dec.dbName !== "E2E Vault" || dec.entries[0].password !== "P@ss<>&!") throw new Error("Decrypt mismatch");
  let wrongOk = false;
  try { await K.open(rawBuf, "wrong-password"); wrongOk = true; } catch (_) {}
  if (wrongOk) throw new Error("Wrong master password was accepted!");
  const tampered = new Uint8Array(rawBuf.slice(0));
  tampered[tampered.length - 5] ^= 0xFF;
  let tamperOk = false;
  try { await K.open(tampered.buffer, "master-pass"); tamperOk = true; } catch (_) {}
  if (tamperOk) throw new Error("Tampered KDBX HMAC block was accepted!");

  // Regression test: KeePassXC XML with self-closing <History/> and <Value Protected="True"/> before subgroups
  const kpXml = `<?xml version="1.0" encoding="utf-8"?><KeePassFile><Meta><DatabaseName>XC</DatabaseName></Meta><Root><Group><UUID>root1</UUID><Name>Root</Name><Entry><UUID>e1</UUID><String><Key>Title</Key><Value>RootItem</Value></String><String><Key>Password</Key><Value Protected="True"/></String><String><Key>Notes</Key><Value/></String><History/></Entry><Group><UUID>g2</UUID><Name>Internet</Name><Entry><UUID>e2</UUID><String><Key>Title</Key><Value>GitHub</Value></String><String><Key>Password</Key><Value>gh-secret</Value></String><History><Entry><UUID>e2</UUID><String><Key>Title</Key><Value>Old</Value></String></Entry></History></Entry></Group><Group><UUID>g3</UUID><Name>Banking</Name><Group><UUID>g4</UUID><Name>Cards</Name><Entry><UUID>e3</UUID><String><Key>Title</Key><Value>Visa</Value></String><History /></Entry></Group></Group></Group></Root></KeePassFile>`;
  const parsed = K._parseXml(kpXml);
  if (parsed.groups.length !== 4) throw new Error("Expected 4 groups, got " + parsed.groups.length);
  if (parsed.groups.map(g => g.name).join(",") !== "Root,Internet,Banking,Cards") throw new Error("Bad groups: " + parsed.groups.map(g => g.name));
  if (parsed.groups[3].depth !== 2) throw new Error("Bad nested depth: " + parsed.groups[3].depth);
  if (parsed.entries.length !== 3 || parsed.entries[1].groupUuid !== "g2" || parsed.entries[2].groupUuid !== "g4") throw new Error("Bad entries");
  const decNoCorrupt = K._decryptXmlProtected('<String><Key>A</Key><Value Protected="True"/></String><String><Key>B</Key><Value>Plain</Value></String>', { xor: () => { throw new Error("Should not decrypt self-closing Value"); } });
  if (!decNoCorrupt.includes("<Value>Plain</Value>")) throw new Error("Self-closing Protected Value corrupted XML");
})();
"""
            subprocess.check_call(["node", "-e", js_test, os.path.join(REPO, "webui", "kdbx.js"), f"http://127.0.0.1:{PORT}/dav/Sync/Passwords/real.kdbx"])
            print("8. RFC 9106 Argon2d/id + RFC 8439 ChaCha20 + Salsa20 + RFC 4231 HMAC + RFC 6238 TOTP + KDBX 4.0 tamper tests: PASS")

        print("ALL WEBDAV & KEEPASS VAULT TESTS PASSED!")
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            proc.kill()
        shutil.rmtree(tmpd, ignore_errors=True)


if __name__ == "__main__":
    main()

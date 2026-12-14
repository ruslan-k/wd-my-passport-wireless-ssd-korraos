#!/usr/bin/env python3
"""Host integration tests for KorraOS RFC 4918 WebDAV (/dav/), /api/vault/list, and KDBX crypto."""
import base64
import http.client
import http.cookiejar
import json
import os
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
        # Disable WebDAV -> 503
        op.open(urllib.request.Request(f"{base}/api/system/webdav", data=b'{"enabled":0}', method="POST")).read()
        st, _, _ = dav_req("OPTIONS", "/dav/")
        assert st == 503, st
        # Re-enable WebDAV -> 200
        op.open(urllib.request.Request(f"{base}/api/system/webdav", data=b'{"enabled":1}', method="POST")).read()
        st, _, _ = dav_req("OPTIONS", "/dav/")
        assert st == 200, st
        print("7. /api/vault/list discovery & /api/system/webdav toggle: PASS")

        # 8. If node is available, run RFC 9106 Argon2d/Argon2id + RFC 6238 TOTP + KDBX 4.0 roundtrip via WebDAV
        if shutil.which("node"):
            js_test = r"""
require(process.argv[1]);
const K = globalThis.KorraKdbx;
const hex = (u) => Buffer.from(u).toString("hex");
(async () => {
  const p32 = new Uint8Array(32).fill(1), s16 = new Uint8Array(16).fill(2);
  const sec8 = new Uint8Array(8).fill(3), ad12 = new Uint8Array(12).fill(4);
  const a2d = hex(K._argon2(p32, s16, { type: 0, t: 3, mKiB: 32, p: 4, version: 0x13, tagLen: 32, secret: sec8, ad: ad12 }));
  if (a2d !== "512b391b6f1162975371d30919734294f868e3be3984f3c1a13a4db9fabe4acb") throw new Error("Argon2d fail");
  const a2id = hex(K._argon2(p32, s16, { type: 2, t: 3, mKiB: 32, p: 4, version: 0x13, tagLen: 32, secret: sec8, ad: ad12 }));
  if (a2id !== "0d640df58d78766c08c037a34a8b53c9d01ef0452d75b65eb52520e96b01e659") throw new Error("Argon2id fail");
  const tp = await K.totp("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", 59000);
  if (tp.code !== "287082") throw new Error("TOTP fail");
  const v = K.createEmptyVault("E2E Vault");
  v.entries.push({ uuid: K.newUuid(), groupUuid: v.groups[1].uuid, title: "Bank", username: "me", password: "P@ss<>&!", url: "https://bank.test", notes: "ok", totp: "JBSWY3DPEHPK3PXP" });
  const blob = await K.save(v, "master-pass");
  const auth = "Basic " + Buffer.from("admin:korra").toString("base64");
  const putR = await fetch(process.argv[2], { method: "PUT", headers: { Authorization: auth }, body: blob });
  if (putR.status !== 201) throw new Error("PUT " + putR.status);
  const getR = await fetch(process.argv[2], { headers: { Authorization: auth } });
  const dec = await K.open(await getR.arrayBuffer(), "master-pass");
  if (dec.dbName !== "E2E Vault" || dec.entries[0].password !== "P@ss<>&!") throw new Error("Decrypt mismatch");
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
            print("8. RFC 9106 Argon2d/Argon2id + RFC 6238 TOTP + KDBX 4.0 E2E over WebDAV: PASS")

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

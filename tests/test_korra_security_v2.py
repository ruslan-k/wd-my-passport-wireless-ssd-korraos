#!/usr/bin/env python3
"""Regression tests for KorraOS v1.7.1 Deep Security Audit Remediations (F-01 .. F-11)."""
import http.client
import json
import os
import socket
import subprocess
import tempfile
import time

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WEBD_BIN = os.path.join(REPO, "src", "korra-webd", "korra-webd")
SLSK_BIN = os.path.join(REPO, "src", "korra-slskd", "korra-slskd")
WEBUI_DIR = os.path.join(REPO, "webui")


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def raw_req(port, method, path, body=None, headers=None, timeout=3.0):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=timeout)
    hdrs = dict(headers or {})
    if isinstance(body, str):
        body = body.encode("utf-8")
    conn.request(method, path, body=body, headers=hdrs)
    resp = conn.getresponse()
    data = resp.read()
    rh = {k.lower(): v for k, v in resp.getheaders()}
    conn.close()
    return resp.status, rh, data


def test_debrid_http_security(tmpd):
    """Verify F-04: strict SSRF loopback block, redirect auth stripping, and multipart header sanitization."""
    c_src = os.path.join(tmpd, "check_dhttp_sec.c")
    c_bin = os.path.join(tmpd, "check_dhttp_sec")
    with open(c_src, "w") as f:
        f.write(r'''
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "debrid_http.c"

int main(void) {
    /* 1. Multipart filename/field CRLF + quote injection sanitization */
    dhttp_form_field_t fld = { "bad\"name\r\nX-Inj: 1", "val" };
    const uint8_t payload[] = "abc";
    size_t mlen = 0;
    uint8_t *mp = dhttp_build_multipart("BND", &fld, 1, "file\"x\r\n", "evil.nzb\"\r\nX-Evil: yes", payload, 3, &mlen);
    assert(mp != NULL && mlen > 0);
    assert(memmem(mp, mlen, "X-Evil:", 7) == NULL || memmem(mp, mlen, "\r\nX-Evil:", 9) == NULL);
    assert(memmem(mp, mlen, "\r\nX-Inj:", 8) == NULL);
    assert(memmem(mp, mlen, "evil.nzb_", 9) != NULL);
    free(mp);

    /* 2. Strict SSRF blocks loopback 127.0.0.1 and link-local 169.254.169.254 */
    dhttp_set_strict_ssrf(true);
    parsed_url_t u1 = { .is_https = false, .host = "127.0.0.1", .port = 80, .path = "/" };
    conn_t c;
    char err[64] = "";
    assert(!conn_open(&u1, 1, &c, err, sizeof(err)));
    assert(strcmp(err, "ssrf_blocked") == 0);

    parsed_url_t u2 = { .is_https = false, .host = "169.254.169.254", .port = 80, .path = "/" };
    err[0] = '\0';
    assert(!conn_open(&u2, 1, &c, err, sizeof(err)));
    assert(strcmp(err, "ssrf_blocked") == 0);

    /* 3. Public -> Private RFC1918 redirect block */
    parsed_url_t u3 = { .is_https = false, .host = "192.168.1.1", .port = 80, .path = "/" };
    err[0] = '\0';
    assert(!conn_open_ex(&u3, 1, true, NULL, &c, err, sizeof(err)));
    assert(strcmp(err, "ssrf_redirect_blocked") == 0);

    puts("4. debrid_http SSRF, redirect & multipart sanitization: PASS");
    return 0;
}
''')
    subprocess.check_call([
        "cc", "-O1", "-Wall", "-Werror", "-std=gnu11",
        f"-I{os.path.join(REPO, 'src', 'korra-debridd')}",
        c_src, "-o", c_bin,
    ])
    subprocess.check_call([c_bin])


def main():
    assert os.path.exists(WEBD_BIN), f"Build {WEBD_BIN} first"
    with tempfile.TemporaryDirectory(prefix="korra_sec_v2_") as tmpd:
        data_dir = os.path.join(tmpd, "data")
        cfg_dir = os.path.join(tmpd, "cfg")
        os.makedirs(os.path.join(data_dir, "Photos"), exist_ok=True)
        os.makedirs(os.path.join(cfg_dir, "slsk"), exist_ok=True)
        os.makedirs(os.path.join(cfg_dir, "debrid"), exist_ok=True)
        os.makedirs(os.path.join(cfg_dir, "syncthing"), exist_ok=True)

        # F-01: Pre-plant FIFOs and symlinks in korra-owned config paths to ensure webd never hangs or follows symlinks
        os.mkfifo(os.path.join(cfg_dir, "slsk", "slsk.conf"))
        os.symlink("/etc/passwd", os.path.join(cfg_dir, "debrid", "debrid.conf"))
        os.symlink("/etc/passwd", os.path.join(cfg_dir, "syncthing", "korra.conf"))

        # Plant a symlink inside data_dir pointing to /etc to verify symlink-escape rejection in config handlers
        os.symlink("/etc", os.path.join(data_dir, "escape_etc"))

        # Plant an SVG image in Photos to verify SVG HTTP CSP sandbox
        with open(os.path.join(data_dir, "Photos", "vec.svg"), "w") as f:
            f.write('<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32"><circle cx="16" cy="16" r="10"/></svg>')

        port = free_port()
        proc = subprocess.Popen(
            [
                WEBD_BIN,
                "--port", str(port),
                "--tls-port", "0",
                "--web-root", WEBUI_DIR,
                "--data-root", data_dir,
                "--cfg-dir", cfg_dir,
            ],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
        )
        try:
            for _ in range(60):
                try:
                    st, _, _ = raw_req(port, "GET", "/api/auth/status")
                    if st == 200:
                        break
                except OSError:
                    time.sleep(0.05)

            # Login with proper browser JSON headers; verify browser text/plain login is blocked
            origin = f"http://127.0.0.1:{port}"
            with open(os.path.join(WEBUI_DIR, "app.js"), "r", encoding="utf-8") as f:
                app_js = f.read()
            login_idx = app_js.index("fetch('/api/auth/login'")
            assert "application/json" in app_js[login_idx:login_idx + 240], "login-form must send Content-Type: application/json"

            st_bad_login, _, _ = raw_req(
                port, "POST", "/api/auth/login",
                body=json.dumps({"username": "admin", "password": "korra"}),
                headers={"Origin": origin, "Content-Type": "text/plain;charset=UTF-8"},
            )
            assert st_bad_login == 403, st_bad_login

            st, rh, _ = raw_req(
                port, "POST", "/api/auth/login",
                body=json.dumps({"username": "admin", "password": "korra"}),
                headers={"Origin": origin, "Content-Type": "application/json"},
            )
            assert st == 200, st
            cookie = rh["set-cookie"].split(";")[0]
            j_auth = {"Cookie": cookie, "Origin": origin, "Content-Type": "application/json"}

            # 1. F-01: FIFO & symlink config files do not hang korra-webd or leak /etc/passwd
            t0 = time.monotonic()
            st1, _, b1 = raw_req(port, "GET", "/api/slsk/status", headers={"Cookie": cookie})
            st2, _, b2 = raw_req(port, "GET", "/api/debrid/status", headers={"Cookie": cookie})
            st3, _, b3 = raw_req(port, "GET", "/api/sync/status", headers={"Cookie": cookie})
            elapsed = time.monotonic() - t0
            assert st1 == 200 and st2 == 200 and st3 == 200 and elapsed < 1.5, (st1, st2, st3, elapsed)
            assert b"root:x:0" not in b1 + b2 + b3
            print("1. FIFO & symlink immunity on korra-owned config files: PASS")

            # 2. F-03: Symlink-escape and internal .korraos/.korra-vault path jailing
            sym_escape = os.path.join(data_dir, "escape_etc")
            for ep, pl in [
                ("/api/slsk/config", {"share_dir": sym_escape}),
                ("/api/slsk/config", {"download_dir": f"{sym_escape}/sub"}),
                ("/api/debrid/config", {"download_dir": sym_escape}),
                ("/api/debrid/config", {"download_dir": f"{data_dir}/.korra-vault"}),
                ("/api/books/config", {"books_dir": sym_escape}),
                ("/api/books/config", {"books_dir": f"{data_dir}/.korraos/books"}),
                ("/api/music/config", {"music_dir": sym_escape}),
                ("/api/knowledge/config", {"knowledge_dir": sym_escape}),
                ("/api/photos/config", {"roots": "escape_etc"}),
            ]:
                st_c, _, _ = raw_req(port, "POST", ep, body=json.dumps(pl), headers=j_auth)
                assert st_c == 400, f"Expected 400 on {ep} {pl}, got {st_c}"
            print("2. Symlink-escape & internal dot-dir path jailing across all services: PASS")

            # 3. F-05: Browser <form> CSRF (text/plain, form-urlencoded, Sec-Fetch-Mode: navigate, Sec-Fetch-Site, Referer)
            for bad_hdrs in [
                {"Cookie": cookie, "Origin": origin, "Content-Type": "text/plain;charset=UTF-8"},
                {"Cookie": cookie, "Origin": origin, "Content-Type": "application/x-www-form-urlencoded"},
                {"Cookie": cookie, "Origin": origin, "Content-Type": "application/json", "Sec-Fetch-Mode": "navigate"},
                {"Cookie": cookie, "Content-Type": "application/json", "Sec-Fetch-Site": "cross-site"},
                {"Cookie": cookie, "Content-Type": "application/json", "Sec-Fetch-Site": "same-site"},
                {"Cookie": cookie, "Content-Type": "application/json", "Referer": "http://127.0.0.1:9999/attack.html"},
            ]:
                st_f, _, _ = raw_req(port, "POST", "/api/books/config",
                                     body=json.dumps({"opds_enabled": 1}), headers=bad_hdrs)
                assert st_f == 403, f"Expected 403 for {bad_hdrs}, got {st_f}"

            # Valid browser JSON POST succeeds
            st_ok, _, _ = raw_req(port, "POST", "/api/books/config",
                                  body=json.dumps({"opds_enabled": 1, "kosync_enabled": 1}), headers=j_auth)
            assert st_ok == 200, st_ok

            # SVG photo preview enforces HTTP CSP sandbox
            st_sc, _, _ = raw_req(port, "POST", "/api/photos/rescan?sync=1", body="{}", headers=j_auth)
            assert st_sc == 200
            st_ls, _, raw_ls = raw_req(port, "GET", "/api/photos/list", headers={"Cookie": cookie})
            items = json.loads(raw_ls).get("items", [])
            assert len(items) == 1 and items[0]["fmt"] == "svg"
            st_sv, rh_sv, _ = raw_req(port, "GET", f"/api/photos/preview?id={items[0]['id']}", headers={"Cookie": cookie})
            assert st_sv == 200
            csp_sv = rh_sv.get("content-security-policy", "")
            assert "sandbox" in csp_sv and "default-src 'none'" in csp_sv, csp_sv
            print("3. Browser <form>/Sec-Fetch/Referer CSRF guard & SVG CSP sandbox: PASS")

            # 4. F-04: Debrid HTTP client security checks
            test_debrid_http_security(tmpd)

            # 5. F-08: Unauthenticated KOReader /koreader/users/create rate-limit protection
            codes = []
            for idx in range(7):
                st_k, _, _ = raw_req(
                    port, "POST", "/koreader/users/create",
                    body=json.dumps({"username": f"reader{idx}", "password": "secretpassword"}),
                    headers={"Content-Type": "application/json"},
                )
                codes.append(st_k)
            assert codes[:5] == [201, 201, 201, 201, 201] and 429 in codes[5:], codes
            print("5. KOReader /koreader/users/create rate-limit anti-flood guard: PASS")

            # 6. F-03 (daemon side): korra-slskd resets tampered SLSK_SHARE_DIR=/etc under KORRA_DATA_ROOT
            if os.path.exists(SLSK_BIN):
                sl_conf = os.path.join(tmpd, "tampered_slsk.conf")
                sl_sock = os.path.join(tmpd, "slsk.sock")
                with open(sl_conf, "w") as f:
                    f.write("SLSK_ENABLED=0\nSLSK_SHARE_DIR=/etc\nSLSK_DOWNLOAD_DIR=/config\n")
                env = os.environ.copy()
                env["KORRA_DATA_ROOT"] = data_dir
                sp = subprocess.Popen([SLSK_BIN, "--config", sl_conf, "--sock", sl_sock],
                                      env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                try:
                    for _ in range(40):
                        if os.path.exists(sl_sock):
                            break
                        time.sleep(0.05)
                    out = subprocess.check_output([SLSK_BIN, "--sock", sl_sock, "--cmd", "status"], timeout=3)
                    sjs = json.loads(out)
                    assert sjs["share_dir"] == "/mnt/data/Music", sjs
                    assert sjs["download_dir"] == "/mnt/data/Downloads/Soulseek", sjs
                    print("6. korra-slskd daemon-side KORRA_DATA_ROOT config jail: PASS")
                finally:
                    sp.terminate()
                    sp.wait(timeout=3)

        finally:
            proc.terminate()
            proc.wait(timeout=3)


if __name__ == "__main__":
    main()

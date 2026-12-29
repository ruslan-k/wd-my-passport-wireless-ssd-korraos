#!/usr/bin/env python3
"""End-to-end host tests (T1-T7) for korra-cloudd + korra-webd /api/cloud/* API.

Uses a loopback mock Google Drive v3 + OAuth 2.0 server, real SQLite cloud.db,
real korra-cloudd rclone-crypt encryption, real streaming HTTP downloads, and
real rclone (if installed) to verify recovery-config interoperability.
"""

import gzip
import hashlib
import http.server
import io
import json
import os
import re
import shutil
import socket
import socketserver
import sqlite3
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CLOUDD_BIN = os.path.join(ROOT, "src", "korra-cloudd", "korra-cloudd")
WEBD_BIN = os.path.join(ROOT, "src", "korra-webd", "korra-webd")


def find_free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class MockGDriveState:
    def __init__(self, base_url):
        self.base_url = base_url
        self.lock = threading.Lock()
        self.next_id = 1
        self.items = {
            "root": {
                "id": "root",
                "name": "root",
                "mimeType": "application/vnd.google-apps.folder",
                "parents": [],
                "data": b"",
                "mtime": "2026-01-01T00:00:00Z",
                "trashed": False,
            }
        }
        self.sessions = {}  # sid -> {parent_id, existing_id, name, total, buf}
        self.device_polls = 0
        self.fail_on_chunk_seq = None  # int: 1-based PUT chunk count to start failing with 503
        self.fail_remaining = 0        # number of consecutive 503 failures to inject once triggered
        self.range_queries = 0
        self.put_chunk_seq = 0
        self.patches = []
        self.deletes = []
        self.uploads_count = 0
        self.multipart_uploads = 0

    def new_id(self, prefix="f"):
        v = self.next_id
        self.next_id += 1
        return f"{prefix}{v}"

    def export_folder_tree(self, folder_id, dest_dir):
        os.makedirs(dest_dir, exist_ok=True)
        for it in list(self.items.values()):
            if it["trashed"] or folder_id not in it["parents"]:
                continue
            p = os.path.join(dest_dir, it["name"])
            if it["mimeType"] == "application/vnd.google-apps.folder":
                self.export_folder_tree(it["id"], p)
            else:
                with open(p, "wb") as f:
                    f.write(it["data"])


def make_gdrive_handler(state: MockGDriveState):
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt, *args):
            pass

        def _send_json(self, code, obj, extra=None):
            raw = json.dumps(obj).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            if extra:
                for k, v in extra.items():
                    self.send_header(k, v)
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(raw)

        def _read_body(self):
            cl = int(self.headers.get("Content-Length") or "0")
            return self.rfile.read(cl) if cl > 0 else b""

        def do_POST(self):
            u = urllib.parse.urlparse(self.path)
            qs = urllib.parse.parse_qs(u.query)
            body = self._read_body()

            if u.path == "/device/code":
                state.device_polls = 0
                return self._send_json(200, {
                    "device_code": "mock-dev-code",
                    "user_code": "ABCD-EFGH",
                    "verification_url": "https://www.google.com/device",
                    "expires_in": 600,
                    "interval": 2,
                })

            if u.path == "/token":
                form = urllib.parse.parse_qs(body.decode("utf-8", "replace"))
                gt = (form.get("grant_type") or [""])[0]
                if "device_code" in gt:
                    state.device_polls += 1
                    if state.device_polls < 2:
                        return self._send_json(400, {"error": "authorization_pending"})
                    return self._send_json(200, {
                        "access_token": "tok-dev-access",
                        "refresh_token": "tok-dev-refresh",
                        "expires_in": 3600,
                    })
                if gt == "authorization_code":
                    if (form.get("code") or [""])[0] != "pkce_ok":
                        return self._send_json(400, {"error": "invalid_grant"})
                    return self._send_json(200, {
                        "access_token": "tok-pkce-access",
                        "refresh_token": "tok-pkce-refresh",
                        "expires_in": 3600,
                    })
                if gt == "refresh_token":
                    return self._send_json(200, {
                        "access_token": "tok-refreshed",
                        "expires_in": 3600,
                    })
                return self._send_json(400, {"error": "unsupported_grant_type"})

            if u.path == "/drive/v3/files":
                meta = json.loads(body.decode("utf-8"))
                with state.lock:
                    fid = state.new_id("dir")
                    state.items[fid] = {
                        "id": fid,
                        "name": meta["name"],
                        "mimeType": meta.get("mimeType", "application/vnd.google-apps.folder"),
                        "parents": list(meta.get("parents") or ["root"]),
                        "data": b"",
                        "mtime": "2026-12-29T00:00:00Z",
                        "trashed": False,
                    }
                return self._send_json(200, {"id": fid})

            if u.path == "/upload/drive/v3/files" and (qs.get("uploadType") or [""])[0] == "multipart":
                ct = self.headers.get("Content-Type", "")
                bm = re.search(r"boundary=([^\s;]+)", ct)
                if not bm:
                    return self._send_json(400, {"error": {"message": "missing_boundary"}})
                sep = ("--" + bm.group(1)).encode("ascii")
                parts = body.split(sep)
                if len(parts) < 4:
                    return self._send_json(400, {"error": {"message": "bad_multipart"}})
                _, meta_raw = parts[1].split(b"\r\n\r\n", 1)
                meta = json.loads(meta_raw.rstrip(b"\r\n").decode("utf-8"))
                _, file_raw = parts[2].split(b"\r\n\r\n", 1)
                if file_raw.endswith(b"\r\n"):
                    file_raw = file_raw[:-2]
                with state.lock:
                    fid = state.new_id("file")
                    state.items[fid] = {
                        "id": fid,
                        "name": meta["name"],
                        "mimeType": "application/octet-stream",
                        "parents": [list(meta.get("parents") or ["root"])[0]],
                        "data": file_raw,
                        "mtime": "2026-12-29T00:00:00Z",
                        "trashed": False,
                    }
                    state.uploads_count += 1
                    state.multipart_uploads += 1
                return self._send_json(200, {"id": fid})

            if u.path == "/upload/drive/v3/files" and (qs.get("uploadType") or [""])[0] == "resumable":
                meta = json.loads(body.decode("utf-8"))
                total = int(self.headers.get("X-Upload-Content-Length") or "0")
                with state.lock:
                    sid = state.new_id("sess")
                    state.sessions[sid] = {
                        "parent_id": (meta.get("parents") or ["root"])[0],
                        "existing_id": None,
                        "name": meta["name"],
                        "total": total,
                        "buf": bytearray(),
                    }
                loc = f"{state.base_url}/upload/session/{sid}"
                return self._send_json(200, {}, extra={"Location": loc})

            return self._send_json(404, {"error": {"message": f"unknown POST {u.path}"}})

        def do_PUT(self):
            u = urllib.parse.urlparse(self.path)
            body = self._read_body()
            if not u.path.startswith("/upload/session/"):
                return self._send_json(404, {"error": {"message": "bad upload path"}})
            sid = u.path.split("/")[-1]
            cr = self.headers.get("Content-Range", "")
            with state.lock:
                sess = state.sessions.get(sid)
                if not sess:
                    return self._send_json(404, {"error": {"message": "session_expired"}})
                if cr.startswith("bytes */"):
                    state.range_queries += 1
                    if len(sess["buf"]) == 0:
                        return self._send_json(308, {})
                    return self._send_json(308, {}, extra={"Range": f"bytes=0-{len(sess['buf']) - 1}"})

                state.put_chunk_seq += 1
                if state.fail_on_chunk_seq is not None and state.put_chunk_seq >= state.fail_on_chunk_seq and state.fail_remaining > 0:
                    state.fail_remaining -= 1
                    if state.fail_remaining == 0:
                        state.fail_on_chunk_seq = None
                    return self._send_json(503, {"error": {"message": "injected_interrupt"}})

                m = re.match(r"bytes (\d+)-(\d+)/(\d+)", cr)
                if m:
                    start = int(m.group(1))
                    if start == len(sess["buf"]):
                        sess["buf"].extend(body)
                    elif start < len(sess["buf"]):
                        end_idx = start + len(body)
                        sess["buf"][start:end_idx] = body
                    else:
                        return self._send_json(400, {"error": {"message": "gap_in_range"}})
                else:
                    sess["buf"].extend(body)

                if len(sess["buf"]) < sess["total"]:
                    return self._send_json(308, {}, extra={"Range": f"bytes=0-{len(sess['buf']) - 1}"})

                data = bytes(sess["buf"])
                if sess["existing_id"] and sess["existing_id"] in state.items:
                    fid = sess["existing_id"]
                    state.items[fid]["data"] = data
                    state.items[fid]["name"] = sess["name"]
                    state.items[fid]["mtime"] = "2026-12-29T00:01:00Z"
                else:
                    fid = state.new_id("file")
                    state.items[fid] = {
                        "id": fid,
                        "name": sess["name"],
                        "mimeType": "application/octet-stream",
                        "parents": [sess["parent_id"]],
                        "data": data,
                        "mtime": "2026-12-29T00:01:00Z",
                        "trashed": False,
                    }
                state.uploads_count += 1
                del state.sessions[sid]
                return self._send_json(200, {"id": fid})

        def do_PATCH(self):
            u = urllib.parse.urlparse(self.path)
            qs = urllib.parse.parse_qs(u.query)
            body = self._read_body()
            if u.path.startswith("/upload/drive/v3/files/") and (qs.get("uploadType") or [""])[0] == "multipart":
                fid = u.path.split("/")[-1]
                ct = self.headers.get("Content-Type", "")
                bm = re.search(r"boundary=([^\s;]+)", ct)
                if not bm:
                    return self._send_json(400, {"error": {"message": "missing_boundary"}})
                sep = ("--" + bm.group(1)).encode("ascii")
                parts = body.split(sep)
                _, meta_raw = parts[1].split(b"\r\n\r\n", 1)
                meta = json.loads(meta_raw.rstrip(b"\r\n").decode("utf-8"))
                _, file_raw = parts[2].split(b"\r\n\r\n", 1)
                if file_raw.endswith(b"\r\n"):
                    file_raw = file_raw[:-2]
                with state.lock:
                    state.items[fid]["data"] = file_raw
                    if meta.get("name"):
                        state.items[fid]["name"] = meta["name"]
                    state.uploads_count += 1
                    state.multipart_uploads += 1
                return self._send_json(200, {"id": fid})

            if u.path.startswith("/upload/drive/v3/files/"):
                fid = u.path.split("/")[-1]
                meta = json.loads(body.decode("utf-8"))
                total = int(self.headers.get("X-Upload-Content-Length") or "0")
                with state.lock:
                    sid = state.new_id("sess")
                    state.sessions[sid] = {
                        "parent_id": None,
                        "existing_id": fid,
                        "name": meta.get("name") or state.items[fid]["name"],
                        "total": total,
                        "buf": bytearray(),
                    }
                loc = f"{state.base_url}/upload/session/{sid}"
                return self._send_json(200, {}, extra={"Location": loc})

            if u.path.startswith("/drive/v3/files/"):
                fid = u.path.split("/")[-1]
                meta = json.loads(body.decode("utf-8")) if body else {}
                add_p = (qs.get("addParents") or [""])[0]
                rem_p = (qs.get("removeParents") or [""])[0]
                with state.lock:
                    it = state.items.get(fid)
                    if not it:
                        return self._send_json(404, {"error": {"message": "not_found"}})
                    for rp in [x for x in rem_p.split(",") if x]:
                        if rp in it["parents"]:
                            it["parents"].remove(rp)
                    for ap in [x for x in add_p.split(",") if x]:
                        if ap not in it["parents"]:
                            it["parents"].append(ap)
                    if "name" in meta and meta["name"]:
                        it["name"] = meta["name"]
                    state.patches.append((fid, rem_p, add_p, meta.get("name", "")))
                return self._send_json(200, {"id": fid})

            return self._send_json(404, {"error": {"message": "bad PATCH"}})

        def do_DELETE(self):
            u = urllib.parse.urlparse(self.path)
            if u.path.startswith("/drive/v3/files/"):
                fid = u.path.split("/")[-1]
                with state.lock:
                    if fid in state.items:
                        state.items[fid]["trashed"] = True
                        state.deletes.append(fid)
                self.send_response(204)
                self.send_header("Connection", "close")
                self.end_headers()
                return
            return self._send_json(404, {"error": {"message": "bad DELETE"}})

        def do_GET(self):
            u = urllib.parse.urlparse(self.path)
            qs = urllib.parse.parse_qs(u.query)
            if u.path == "/drive/v3/about":
                return self._send_json(200, {
                    "user": {"emailAddress": "backup@example.com", "displayName": "Korra Test"},
                    "storageQuota": {"limit": "16106127360", "usage": "1234567", "usageInDriveTrash": "0"},
                })

            if u.path == "/drive/v3/files":
                q = (qs.get("q") or [""])[0]
                with state.lock:
                    m_folder = re.search(r"name='((?:\\'|[^'])*)' and mimeType='application/vnd\.google-apps\.folder' and '([^']+)' in parents", q)
                    if m_folder:
                        want_name = m_folder.group(1).replace("\\'", "'").replace("\\\\", "\\")
                        want_pid = m_folder.group(2)
                        hits = [
                            {"id": it["id"], "name": it["name"]}
                            for it in state.items.values()
                            if not it["trashed"]
                            and it["mimeType"] == "application/vnd.google-apps.folder"
                            and it["name"] == want_name
                            and want_pid in it["parents"]
                        ]
                        return self._send_json(200, {"files": hits})
                    m_list = re.search(r"'([^']+)' in parents", q)
                    if m_list:
                        want_pid = m_list.group(1)
                        hits = [
                            {
                                "id": it["id"],
                                "name": it["name"],
                                "mimeType": it["mimeType"],
                                "size": str(len(it["data"])),
                                "modifiedTime": it["mtime"],
                            }
                            for it in state.items.values()
                            if not it["trashed"] and want_pid in it["parents"]
                        ]
                        return self._send_json(200, {"files": hits})
                return self._send_json(200, {"files": []})

            if u.path.startswith("/drive/v3/files/") and (qs.get("alt") or [""])[0] == "media":
                fid = u.path.split("/")[-1]
                with state.lock:
                    it = state.items.get(fid)
                    if not it or it["trashed"]:
                        return self._send_json(404, {"error": {"message": "not_found"}})
                    raw = it["data"]
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Content-Length", str(len(raw)))
                self.send_header("Connection", "close")
                self.end_headers()
                self.wfile.write(raw)
                return

            return self._send_json(404, {"error": {"message": f"unknown GET {u.path}"}})

    return Handler


class ThreadedHTTP(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def http_req(base, method, path, data=None, headers=None):
    hdrs = dict(headers or {})
    body = None
    if data is not None:
        body = json.dumps(data).encode("utf-8")
        hdrs.setdefault("Content-Type", "application/json")
    req = urllib.request.Request(f"{base}{path}", data=body, headers=hdrs, method=method)
    try:
        with urllib.request.urlopen(req, timeout=20) as r:
            raw = r.read()
            ct = r.headers.get("Content-Type", "")
            return r.status, (json.loads(raw.decode("utf-8")) if "json" in ct else raw), r.headers
    except urllib.error.HTTPError as e:
        raw = e.read()
        try:
            return e.code, json.loads(raw.decode("utf-8")), e.headers
        except Exception:
            return e.code, raw, e.headers


def unix_http(sock_path, method, path, headers=None):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(10)
    s.connect(sock_path)
    lines = [f"{method} {path} HTTP/1.1", "Host: korraos.tail123.ts.net", "Connection: close"]
    if headers:
        for k, v in headers.items():
            lines.append(f"{k}: {v}")
    lines.append("")
    lines.append("")
    s.sendall("\r\n".join(lines).encode("utf-8"))
    chunks = []
    while True:
        b = s.recv(4096)
        if not b:
            break
        chunks.append(b)
    s.close()
    raw = b"".join(chunks)
    head, _, body = raw.partition(b"\r\n\r\n")
    code = int(head.split(b" ")[1])
    return code, body


def wait_worker_idle(base, timeout=20):
    deadline = time.time() + timeout
    while time.time() < deadline:
        code, st, _ = http_req(base, "GET", "/api/cloud/status")
        assert code == 200 and st["ok"], st
        if not st["worker"]["running"]:
            return st
        time.sleep(0.2)
    raise AssertionError("korra-cloudd worker stayed running too long")


def main():
    assert os.path.isfile(CLOUDD_BIN), f"missing {CLOUDD_BIN}"
    assert os.path.isfile(WEBD_BIN), f"missing {WEBD_BIN}"

    # T1: Crypto self-test (scrypt, XSalsa20-Poly1305, AES-256-EME, base32hex, rclone obscure)
    r = subprocess.run([CLOUDD_BIN, "--self-test"], capture_output=True, text=True, check=True)
    assert json.loads(r.stdout)["self_test"] == "PASS"
    print("T1 PASS: korra-cloudd --self-test")

    tmp = tempfile.mkdtemp(prefix="korra-cloud-test-")
    webd = None
    gdrive = None
    try:
        cfg_dir = os.path.join(tmp, "cfg")
        data_root = os.path.join(tmp, "data")
        web_root = os.path.join(tmp, "web")
        run_dir = os.path.join(tmp, "run")
        for d in (cfg_dir, data_root, web_root, run_dir):
            os.makedirs(d, exist_ok=True)
        with open(os.path.join(web_root, "index.html"), "w") as f:
            f.write("ok")
        # Tunnel policy: allow_admin_ops=0
        os.makedirs(os.path.join(cfg_dir, "remote"), exist_ok=True)
        with open(os.path.join(cfg_dir, "remote", "tailscale.conf"), "w") as f:
            f.write("ALLOW_WEBDAV=1\nALLOW_MEDIA=1\nALLOW_ADMIN_OPS=0\n")

        # Populate test SSD data with normal + hidden + excluded + symlink
        src = os.path.join(data_root, "MyPhotos")
        os.makedirs(os.path.join(src, "sub"), exist_ok=True)
        os.makedirs(os.path.join(src, ".hidden_dir"), exist_ok=True)
        os.makedirs(os.path.join(data_root, ".secret_top"), exist_ok=True)
        with open(os.path.join(src, "hello.txt"), "wb") as f:
            f.write(b"Hello KorraOS v1")
        cyr_rel = "sub/Заметка.txt"
        cyr_bytes = "Привет, защищённый бэкап!".encode("utf-8")
        with open(os.path.join(src, cyr_rel), "wb") as f:
            f.write(cyr_bytes)
        with open(os.path.join(src, ".secret"), "wb") as f:
            f.write(b"must-not-upload")
        with open(os.path.join(src, ".DS_Store"), "wb") as f:
            f.write(b"mac-junk")
        with open(os.path.join(src, ".hidden_dir", "nope.txt"), "wb") as f:
            f.write(b"must-not-upload")
        with open(os.path.join(src, "cache.tmp"), "wb") as f:
            f.write(b"glob-excluded")
        os.symlink("/etc/hosts", os.path.join(src, "link.txt"))
        os.symlink("/etc", os.path.join(data_root, "symdir"))

        gport = find_free_port()
        gbase = f"http://127.0.0.1:{gport}"
        gstate = MockGDriveState(gbase)
        gdrive = ThreadedHTTP(("127.0.0.1", gport), make_gdrive_handler(gstate))
        threading.Thread(target=gdrive.serve_forever, daemon=True).start()

        wport = find_free_port()
        ts_sock = os.path.join(run_dir, "ts.sock")
        ts_host_file = os.path.join(run_dir, "ts-host")
        with open(ts_host_file, "w") as f:
            f.write("korraos.tail123.ts.net\n100.64.0.10\n")
        env = os.environ.copy()
        env.update({
            "KORRA_CLOUD_BIN": CLOUDD_BIN,
            "KORRA_CFG_DIR": cfg_dir,
            "KORRA_DATA_ROOT": data_root,
            "KORRA_CLOUD_STATUS": os.path.join(run_dir, "status.json"),
            "KORRA_CLOUD_PID": os.path.join(run_dir, "cloudd.pid"),
            "KORRA_CLOUD_STOP": os.path.join(run_dir, "cloudd.stop"),
            "KORRA_CLOUD_LOCK": os.path.join(run_dir, "cloudd.lock"),
            "KORRA_HWD_STATE": os.path.join(run_dir, "hwd.json"),
            "KORRA_GDRIVE_API_BASE": gbase,
            "KORRA_GOOGLE_OAUTH_BASE": gbase,
            "KORRA_GOOGLE_AUTH_URL": f"{gbase}/o/oauth2/v2/auth",
            "KORRA_GDRIVE_CHUNK_SIZE": "524288",
            "KORRA_GDRIVE_RETRY_BASE_MS": "20",
            "KORRA_GDRIVE_MAX_RETRIES": "2",
        })
        webd = subprocess.Popen(
            [
                WEBD_BIN, "--port", str(wport), "--tls-port", "0", "--cf-port", "0",
                "--tunnel-sock", ts_sock, "--ts-host-file", ts_host_file, "--web-root", web_root,
                "--data-root", data_root, "--cfg-dir", cfg_dir,
                "--hwd-state", os.path.join(run_dir, "hwd.json"), "--no-auth",
            ],
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        base = f"http://127.0.0.1:{wport}"
        for _ in range(40):
            try:
                c, _, _ = http_req(base, "GET", "/api/cloud/status")
                if c == 200:
                    break
            except Exception:
                time.sleep(0.1)
        else:
            raise AssertionError("korra-webd failed to start")

        # T2: Account CRUD, 0600 perms, secret masking, Device Flow + PKCE, Quota
        code, r, _ = http_req(base, "POST", "/api/cloud/accounts", {
            "name": "TestDrive", "provider": "gdrive",
            "client_id": "test-cid.apps.googleusercontent.com",
            "client_secret": "SUPER_SECRET_CLIENT_KEY",
        })
        assert code == 200 and r["ok"], r
        acc_id = r["id"]
        acc_conf = os.path.join(cfg_dir, "cloud", "accounts.conf")
        assert (os.stat(acc_conf).st_mode & 0o777) == 0o600
        code, st, _ = http_req(base, "GET", "/api/cloud/status")
        assert "SUPER_SECRET_CLIENT_KEY" not in json.dumps(st)
        assert st["accounts"][0]["has_secret"] is True

        # Device flow
        code, ds, _ = http_req(base, "POST", "/api/cloud/auth/start", {"account_id": acc_id, "mode": "device"})
        assert code == 200 and ds["user_code"] == "ABCD-EFGH", ds
        code, dp1, _ = http_req(base, "POST", "/api/cloud/auth/poll", {"account_id": acc_id})
        assert code == 200 and dp1["status"] == "pending", dp1
        code, dp2, _ = http_req(base, "POST", "/api/cloud/auth/poll", {"account_id": acc_id})
        assert code == 200 and dp2["status"] == "authorized" and dp2["email"] == "backup@example.com", dp2

        # PKCE flow on a second account
        code, a2, _ = http_req(base, "POST", "/api/cloud/accounts", {
            "name": "PKCE Drive", "provider": "gdrive",
            "client_id": "pkce-cid", "client_secret": "PKCE_SEC",
        })
        acc2 = a2["id"]
        code, ps, _ = http_req(base, "POST", "/api/cloud/auth/start", {"account_id": acc2, "mode": "pkce"})
        assert code == 200 and "code_challenge=" in ps["auth_url"], ps
        code, pe, _ = http_req(base, "POST", "/api/cloud/auth/exchange", {
            "account_id": acc2, "code": "http://127.0.0.1:53682/?code=pkce_ok&state=xyz"
        })
        assert code == 200 and pe["status"] == "authorized", pe

        code, q, _ = http_req(base, "POST", "/api/cloud/quota", {"account_id": acc_id})
        assert code == 200 and q["quota_total"] == 16106127360, q
        print("T2 PASS: Account CRUD (0600), masking, Device Flow, PKCE exchange, Quota")

        # T3: Folder picker + Job CRUD
        code, fl, _ = http_req(base, "GET", "/api/cloud/folders")
        names = [x["name"] for x in fl["folders"]]
        assert "MyPhotos" in names and ".secret_top" not in names and "symdir" not in names, names
        code, _, _ = http_req(base, "GET", "/api/cloud/folders?path=/etc")
        assert code == 403
        code, _, _ = http_req(base, "GET", "/api/cloud/folders?path=../cfg")
        assert code == 400
        code, _, _ = http_req(base, "POST", "/api/cloud/jobs", {
            "name": "Bad", "account_id": acc_id, "local_path": "/etc", "crypt_password": "pw"
        })
        assert code in (400, 403)
        code, jr, _ = http_req(base, "POST", "/api/cloud/jobs", {
            "name": "Photos", "account_id": acc_id, "local_path": src,
            "remote_prefix": "KorraBackup", "sync_mode": "versioned",
            "encrypt_mode": "rclone_crypt", "crypt_password": "MyMasterPass123",
            "crypt_salt": "MySalt456", "exclude_patterns": "*.tmp",
            "max_snapshots": 5, "retain_days": 0, "power_guard": False,
        })
        assert code == 200 and jr["ok"], jr
        job_id = jr["id"]
        job_conf = os.path.join(cfg_dir, "cloud", "jobs.conf")
        assert (os.stat(job_conf).st_mode & 0o777) == 0o600
        # Edit leaving password/salt blank preserves them
        code, _, _ = http_req(base, "POST", "/api/cloud/jobs", {
            "id": job_id, "name": "Photos", "account_id": acc_id, "local_path": src,
            "remote_prefix": "KorraBackup", "sync_mode": "versioned",
            "encrypt_mode": "rclone_crypt", "crypt_password": "", "crypt_salt": "",
            "exclude_patterns": "*.tmp", "max_snapshots": 5, "retain_days": 0, "power_guard": False,
        })
        assert code == 200
        with open(job_conf) as f:
            jc = f.read()
        assert "crypt_password=MyMasterPass123" in jc and "exclude_hidden=1" in jc
        print("T3 PASS: Folder picker jails & hides .*, Job CRUD preserves secrets")

        # T4: Encrypted versioned sync excludes hidden/glob/symlinks
        code, rr, _ = http_req(base, "POST", "/api/cloud/jobs/run", {"job_id": job_id})
        assert code == 200 and rr["started"], rr
        st = wait_worker_idle(base)
        j = [x for x in st["jobs"] if x["id"] == job_id][0]
        assert j["last_status"] == "ok" and j["tracked_files"] == 2, j
        up_files = [it for it in gstate.items.values() if it["mimeType"] == "application/octet-stream" and not it["trashed"]]
        assert len(up_files) == 2, up_files
        for it in up_files:
            assert it["data"].startswith(b"RCLONE\x00\x00"), "missing RCLONE magic header"
            assert re.fullmatch(r"[0-9a-v]+", it["name"]), f"filename not base32hex: {it['name']}"
            assert b"Hello KorraOS" not in it["data"] and b"must-not-upload" not in it["data"]
        print("T4 PASS: Encrypted sync (RCLONE header, EME names, hidden/glob/symlink excluded)")

        # T5a: Transient 503 errors on chunk 2 auto-recover in-process via backoff + 308 offset query
        transient_data = os.urandom(1200000)
        transient_sha = hashlib.sha256(transient_data).hexdigest()
        with open(os.path.join(src, "transient.bin"), "wb") as f:
            f.write(transient_data)
        gstate.put_chunk_seq = 0
        gstate.fail_on_chunk_seq = 2
        gstate.fail_remaining = 2  # within max_retries=2 -> must auto-recover in single run
        rq_before = gstate.range_queries
        code, _, _ = http_req(base, "POST", "/api/cloud/jobs/run", {"job_id": job_id})
        assert code == 200
        st = wait_worker_idle(base)
        j = [x for x in st["jobs"] if x["id"] == job_id][0]
        assert j["last_status"] == "ok" and j["tracked_files"] == 3, j
        assert gstate.range_queries >= rq_before + 2, (rq_before, gstate.range_queries)
        code, dl_tr, _ = http_req(base, "GET", f"/api/cloud/download?job_id={job_id}&snapshot=current&path=transient.bin")
        assert code == 200 and hashlib.sha256(dl_tr).hexdigest() == transient_sha
        print("T5a PASS: Auto-retry + 308 offset resync recovered 2 transient 503s in single run")

        # T5b: Persistent interruption exhausts retries, saves session, next run resumes via 308
        big_data = os.urandom(1363148)
        big_sha = hashlib.sha256(big_data).hexdigest()
        with open(os.path.join(src, "big.bin"), "wb") as f:
            f.write(big_data)
        gstate.put_chunk_seq = 0
        gstate.fail_on_chunk_seq = 2  # commit chunk 0 (512 KiB), persistently fail chunk 1
        gstate.fail_remaining = 5     # > max_retries=2 -> fails cleanly, preserving session
        code, _, _ = http_req(base, "POST", "/api/cloud/jobs/run", {"job_id": job_id})
        assert code == 200
        st = wait_worker_idle(base)
        j = [x for x in st["jobs"] if x["id"] == job_id][0]
        assert j["last_status"] == "error", j
        db_path = os.path.join(data_root, ".korraos", "cloud", "cloud.db")
        con = sqlite3.connect(db_path)
        srow = con.execute("SELECT uploaded_bytes,file_nonce_hex,session_uri FROM cloud_upload_sessions WHERE rel_path='big.bin'").fetchone()
        con.close()
        assert srow and srow[0] >= 524288 and len(srow[1]) == 48 and srow[2].startswith(gbase), srow
        # Clear fault and retry — must resume from byte 524288 cleanly
        gstate.fail_on_chunk_seq = None
        gstate.fail_remaining = 0
        code, _, _ = http_req(base, "POST", "/api/cloud/jobs/run", {"job_id": job_id})
        assert code == 200
        st = wait_worker_idle(base)
        j = [x for x in st["jobs"] if x["id"] == job_id][0]
        assert j["last_status"] == "ok" and j["tracked_files"] == 4, j
        code, dl_big, _ = http_req(base, "GET", f"/api/cloud/download?job_id={job_id}&snapshot=current&path=big.bin")
        assert code == 200 and hashlib.sha256(dl_big).hexdigest() == big_sha
        print("T5b PASS: Interrupted 1.3 MiB upload resumed cross-run via 308 with exact SHA-256")

        # T6: Zero-bandwidth versioning, snapshot tree, stream download, safe/overwrite restore, import-tree, prune
        time.sleep(1.1)  # ensure distinct mtime/timestamp
        with open(os.path.join(src, "hello.txt"), "wb") as f:
            f.write(b"Hello KorraOS v2 updated")
        os.remove(os.path.join(src, cyr_rel))
        gstate.patches.clear()
        up_before = gstate.uploads_count
        code, _, _ = http_req(base, "POST", "/api/cloud/jobs/run", {"job_id": job_id})
        assert code == 200
        st = wait_worker_idle(base)
        assert gstate.uploads_count == up_before + 1, "only modified file should upload"
        assert len(gstate.patches) >= 2, f"expected PATCH moves for modified+deleted: {gstate.patches}"

        code, sn, _ = http_req(base, "GET", f"/api/cloud/snapshots?job_id={job_id}")
        assert code == 200 and len(sn["snapshots"]) == 1, sn
        snap_id = sn["snapshots"][0]["id"]
        assert sn["snapshots"][0]["files_modified"] == 1 and sn["snapshots"][0]["files_deleted"] == 1, sn

        code, tr_cur, _ = http_req(base, "GET", f"/api/cloud/tree?job_id={job_id}&snapshot=current&path=")
        assert any(f["name"] == "hello.txt" for f in tr_cur["files"]), tr_cur
        code, dl_v2, _ = http_req(base, "GET", f"/api/cloud/download?job_id={job_id}&snapshot=current&path=hello.txt")
        assert code == 200 and dl_v2 == b"Hello KorraOS v2 updated"
        code, dl_v1, _ = http_req(base, "GET", f"/api/cloud/download?job_id={job_id}&snapshot={snap_id}&path=hello.txt")
        assert code == 200 and dl_v1 == b"Hello KorraOS v1"
        q_cyr = urllib.parse.quote(cyr_rel)
        code, dl_cyr, _ = http_req(base, "GET", f"/api/cloud/download?job_id={job_id}&snapshot={snap_id}&path={q_cyr}")
        assert code == 200 and dl_cyr == cyr_bytes

        # Safe restore of deleted Cyrillic file from snapshot
        code, rs, _ = http_req(base, "POST", "/api/cloud/restore", {
            "job_id": job_id, "snapshot": str(snap_id), "path": cyr_rel, "mode": "safe"
        })
        assert code == 200 and rs["started"]
        wait_worker_idle(base)
        restored_root = os.path.join(data_root, "Restored")
        found_cyr = False
        for dp, _, fns in os.walk(restored_root):
            if "Заметка.txt" in fns:
                with open(os.path.join(dp, "Заметка.txt"), "rb") as f:
                    assert f.read() == cyr_bytes
                    found_cyr = True
        assert found_cyr, "safe restore missing Cyrillic file"

        # Overwrite restore of v1 hello.txt
        code, _, _ = http_req(base, "POST", "/api/cloud/restore", {
            "job_id": job_id, "snapshot": str(snap_id), "path": "hello.txt", "mode": "overwrite"
        })
        assert code == 200
        wait_worker_idle(base)
        with open(os.path.join(src, "hello.txt"), "rb") as f:
            assert f.read() == b"Hello KorraOS v1"

        # Rebuild index via --import-tree
        con = sqlite3.connect(db_path)
        con.execute("DELETE FROM cloud_files WHERE job_id=?", (job_id,))
        con.commit()
        con.close()
        code, imp, _ = http_req(base, "POST", "/api/cloud/import-tree", {"job_id": job_id})
        assert code == 200 and imp["ok"] and imp["imported"] == 3, imp
        code, dl_imp, _ = http_req(base, "GET", f"/api/cloud/download?job_id={job_id}&snapshot=current&path=hello.txt")
        assert code == 200 and dl_imp == b"Hello KorraOS v2 updated"

        # Second snapshot + dry-run/live prune (max_snapshots=1)
        time.sleep(1.1)
        with open(os.path.join(src, "hello.txt"), "wb") as f:
            f.write(b"Hello KorraOS v3")
        http_req(base, "POST", "/api/cloud/jobs/run", {"job_id": job_id})
        wait_worker_idle(base)
        # Tighten retention to max_snapshots=1, then verify dry-run preview and live prune
        code, _, _ = http_req(base, "POST", "/api/cloud/jobs", {
            "id": job_id, "name": "Photos", "account_id": acc_id, "local_path": src,
            "remote_prefix": "KorraBackup", "sync_mode": "versioned",
            "encrypt_mode": "rclone_crypt", "crypt_password": "", "crypt_salt": "",
            "exclude_patterns": "*.tmp", "max_snapshots": 1, "retain_days": 0, "power_guard": False,
        })
        assert code == 200
        code, pd, _ = http_req(base, "POST", "/api/cloud/jobs/prune", {"job_id": job_id, "dry_run": True})
        assert code == 200 and pd["dry_run"] is True and pd["deleted_snapshots"] == 1, pd
        code, pl, _ = http_req(base, "POST", "/api/cloud/jobs/prune", {"job_id": job_id, "dry_run": False})
        assert code == 200 and pl["deleted_snapshots"] == 1 and len(gstate.deletes) >= 1, pl
        print("T6 PASS: Zero-BW PATCH versioning, snapshots, streaming download, restore, import-tree, prune")

        # T7: rclone.conf export + real rclone interop + backup exclusion + tunnel RBAC
        code, rconf, _ = http_req(base, "GET", f"/api/cloud/recovery-config?job_id={job_id}")
        assert code == 200
        rconf_txt = rconf.decode("utf-8") if isinstance(rconf, bytes) else rconf
        assert f"[korra-{job_id}-crypt]" in rconf_txt and "password =" in rconf_txt

        rclone_bin = shutil.which("rclone") or os.path.expanduser("~/.local/bin/rclone")
        if os.path.isfile(rclone_bin):
            exp_root = os.path.join(tmp, "mock_drive")
            gstate.export_folder_tree("root", exp_root)
            local_cur = os.path.join(exp_root, "KorraBackup", "current")
            rc_path = os.path.join(tmp, "rclone_test.conf")
            patched = re.sub(r"^remote = .*$", f"remote = {local_cur}", rconf_txt, flags=re.M)
            with open(rc_path, "w") as f:
                f.write(patched)
            rc_out = subprocess.run(
                [rclone_bin, "--config", rc_path, "cat", f"korra-{job_id}-crypt:hello.txt"],
                capture_output=True, check=True,
            )
            assert rc_out.stdout == b"Hello KorraOS v3", rc_out.stdout
            print("T7a PASS: Real rclone decrypted korra-cloudd ciphertext byte-for-byte")
        else:
            print("T7a SKIP: rclone binary not installed")

        # System backup must exclude cloud secrets
        code, bak, _ = http_req(base, "GET", "/api/system/backup")
        assert code == 200
        with tarfile.open(fileobj=io.BytesIO(bak), mode="r:gz") as tf:
            members = tf.getnames()
        assert not any("cloud/" in m or "accounts.conf" in m or "jobs.conf" in m for m in members), members

        # Tunnel RBAC: ALLOW_ADMIN_OPS=0 blocks recovery-config GET and mutating POST
        tc1, tb1 = unix_http(ts_sock, "GET", f"/api/cloud/recovery-config?job_id={job_id}")
        assert tc1 == 403 and b"remote_admin_ops_disabled" in tb1, (tc1, tb1)
        tc2, tb2 = unix_http(ts_sock, "POST", "/api/cloud/jobs/run")
        assert tc2 == 403 and b"remote_admin_ops_disabled" in tb2, (tc2, tb2)
        print("T7 PASS: Backup secret exclusion + tunnel RBAC enforced")

        # T8: Default OAuth client + auto-callback over tunnel (ALLOW_ADMIN_OPS=0, no cookie) + replay guard
        code, st8, _ = http_req(base, "GET", "/api/cloud/status")
        assert code == 200 and st8["oauth_defaults"]["gdrive"]["configured"] is True, st8
        assert "SUPER_SECRET_CLIENT_KEY" not in json.dumps(st8)
        assert "https://korraos.tail123.ts.net/api/cloud/oauth/callback" in st8["callback_urls"], st8["callback_urls"]
        def_conf = os.path.join(cfg_dir, "cloud", "oauth_defaults.conf")
        assert os.path.isfile(def_conf) and (os.stat(def_conf).st_mode & 0o777) == 0o600
        assert not any("oauth_defaults" in m for m in members), members

        # Account using default OAuth client (empty client_id/secret)
        code, a3, _ = http_req(base, "POST", "/api/cloud/accounts", {
            "name": "OneClick Drive", "provider": "gdrive", "client_id": "", "client_secret": ""
        })
        assert code == 200 and a3["ok"], a3
        acc3 = a3["id"]
        code, st8b, _ = http_req(base, "GET", "/api/cloud/status")
        a3_obj = [x for x in st8b["accounts"] if x["id"] == acc3][0]
        assert a3_obj["use_default_client"] is True and a3_obj["has_secret"] is True, a3_obj

        # Bad redirect_uri rejected
        code, _, _ = http_req(base, "POST", "/api/cloud/auth/start", {
            "account_id": acc3, "mode": "callback", "redirect_uri": "https://evil.example/steal"
        })
        assert code == 400

        # Valid auto-callback start + tunnel callback without cookie + status poll + replay block
        cb_uri = "https://korraos.tail123.ts.net/api/cloud/oauth/callback"
        code, cs, _ = http_req(base, "POST", "/api/cloud/auth/start", {
            "account_id": acc3, "mode": "callback", "redirect_uri": cb_uri
        })
        assert code == 200 and cs["mode"] == "callback" and len(cs["state"]) == 32, cs
        assert f"state={cs['state']}" in cs["auth_url"] and "redirect_uri=" in cs["auth_url"], cs["auth_url"]
        assert "pkce_redirect=" in open(acc_conf).read()

        cb_code, cb_body = unix_http(
            ts_sock, "GET", f"/api/cloud/oauth/callback?state={cs['state']}&code=pkce_ok"
        )
        assert cb_code == 200 and b"backup@example.com" in cb_body and b"<script" not in cb_body.lower(), (cb_code, cb_body)

        code, cst, _ = http_req(base, "GET", f"/api/cloud/auth/callback-status?state={cs['state']}")
        assert code == 200 and cst["status"] == "authorized" and cst["email"] == "backup@example.com", cst

        # Replaying single-use state must fail 400
        rp_code, _ = unix_http(
            ts_sock, "GET", f"/api/cloud/oauth/callback?state={cs['state']}&code=pkce_ok"
        )
        assert rp_code == 400, rp_code
        print("T8 PASS: Default OAuth client + auto-callback (tunnel, no cookie, CSP, replay guard)")

        # T9: Parallel 3-worker upload + multipart fast-path + H-4 tampered session_uri + M-6 symlink restore guard
        par_dir = os.path.join(src, "parallel_album")
        os.makedirs(par_dir, exist_ok=True)
        for idx in range(6):
            with open(os.path.join(par_dir, f"track_{idx:02d}.bin"), "wb") as f:
                f.write(os.urandom(32768 + idx * 4096))

        # Inject a tampered external session_uri into cloud.db (H-4): korra-cloudd must ignore it & never contact evil host
        import sqlite3 as _sq
        conn = _sq.connect(db_path)
        conn.execute(
            "INSERT OR REPLACE INTO cloud_upload_sessions"
            "(job_id,rel_path,size,mtime,enc_size,file_nonce_hex,session_uri,uploaded_bytes,updated_at) "
            "VALUES(?,?,?,?,?,?,?,?,?)",
            (job_id, "parallel_album/track_00.bin",
             os.path.getsize(os.path.join(par_dir, "track_00.bin")),
             int(os.path.getmtime(os.path.join(par_dir, "track_00.bin"))),
             os.path.getsize(os.path.join(par_dir, "track_00.bin")) + 48,
             "00" * 24, "http://127.0.0.1:1/steal-token", 0, int(time.time())),
        )
        conn.commit()
        conn.close()

        mp_before = gstate.multipart_uploads
        par_env = dict(env)
        par_env["KORRA_CLOUD_WORKERS"] = "3"
        par_env.pop("KORRA_GDRIVE_CHUNK_SIZE", None)  # default 16 MiB enables multipart for <=5 MiB files
        pr9 = subprocess.run([CLOUDD_BIN, "--run-job", job_id], env=par_env, capture_output=True, text=True, timeout=60)
        assert pr9.returncode == 0, (pr9.returncode, pr9.stdout, pr9.stderr)
        rj9 = json.loads(pr9.stdout)
        assert rj9["ok"] and rj9["added"] == 6, rj9
        assert gstate.multipart_uploads >= mp_before + 6, (gstate.multipart_uploads, mp_before)

        # Verify all 6 parallel tracks download & decrypt cleanly with exact SHA-256
        for idx in range(6):
            relp = f"parallel_album/track_{idx:02d}.bin"
            exp_h = hashlib.sha256(open(os.path.join(par_dir, f"track_{idx:02d}.bin"), "rb").read()).hexdigest()
            sc, dl_b, _ = http_req(base, "GET", f"/api/cloud/download?job_id={job_id}&snapshot=current&path={urllib.parse.quote(relp)}")
            assert sc == 200 and hashlib.sha256(dl_b).hexdigest() == exp_h, (idx, sc)

        # M-6: Symlink intermediate dir in restore target must be rejected
        outside = os.path.join(tmp, "outside_escape")
        os.makedirs(outside, exist_ok=True)
        sym_job_rel = "parallel_album/track_00.bin"
        shutil.rmtree(par_dir)
        os.symlink(outside, par_dir)
        pr_sym = subprocess.run(
            [CLOUDD_BIN, "--restore", job_id, "current", sym_job_rel, "overwrite"],
            env=par_env, capture_output=True, text=True, timeout=30,
        )
        assert pr_sym.returncode != 0 and "unsafe_restore_path" in pr_sym.stdout, (pr_sym.returncode, pr_sym.stdout)
        assert not os.listdir(outside), f"Symlink escape wrote outside dir: {os.listdir(outside)}"
        print("T9 PASS: Parallel 3-worker + multipart fast-path + H-4 session_uri guard + M-6 restore symlink guard")
        print("ALL CLOUD BACKUP TESTS PASSED")
    finally:
        if webd:
            webd.terminate()
            try:
                webd.wait(timeout=5)
            except subprocess.TimeoutExpired:
                webd.kill()
        if gdrive:
            gdrive.shutdown()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()

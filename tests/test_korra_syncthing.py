#!/usr/bin/env python3
"""Host integration tests for KorraOS Syncthing REST proxy, security jail, and config."""
import http.cookiejar
import http.server
import json
import os
import shutil
import socketserver
import subprocess
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
BIN = os.path.join(REPO, "src", "korra-webd", "korra-webd")
MY_ID = "AAAAAAA-BBBBBBB-CCCCCCC-DDDDDDD-EEEEEEE-FFFFFFF-GGGGGGG-HHHHHHH"
PEER_ID = "1111111-2222222-3333333-4444444-5555555-6666666-7777777-8888888"


class MockSyncthing:
    def __init__(self):
        self.expected_key = None
        self.options = {"globalAnnounceEnabled": True, "relaysEnabled": True}
        self.defaults_folder = {"rescanIntervalS": 21600, "fsWatcherDelayS": 30}
        self.devices = {
            MY_ID: {"deviceID": MY_ID, "name": "korraos", "paused": False}
        }
        self.folders = {}
        self.ignores = {}
        self.rescans = []
        self.reverts = []
        self.pending_devices = {
            "9999999-8888888-7777777-6666666-5555555-4444444-3333333-2222222": {
                "name": "Pixel 9",
                "address": "192.168.50.99:22000",
            }
        }
        self.pending_folders = {}

    def make_handler(self):
        st = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, fmt, *args):
                pass

            def _check_key(self):
                got = self.headers.get("X-API-Key", "")
                if st.expected_key and got != st.expected_key:
                    self.send_response(403)
                    self.end_headers()
                    self.wfile.write(b"CSRF/API key mismatch")
                    return False
                return True

            def _send(self, code, obj):
                raw = json.dumps(obj).encode() if obj is not None else b""
                self.send_response(code)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                if raw:
                    self.wfile.write(raw)

            def _read_json(self):
                ln = int(self.headers.get("Content-Length", "0"))
                raw = self.rfile.read(ln) if ln > 0 else b""
                return json.loads(raw.decode()) if raw else {}

            def do_GET(self):
                if not self._check_key():
                    return
                u = urllib.parse.urlparse(self.path)
                q = urllib.parse.parse_qs(u.query)
                if u.path == "/rest/system/status":
                    self._send(200, {"myID": MY_ID, "uptime": 42})
                elif u.path == "/rest/system/connections":
                    self._send(200, {
                        "total": {"inBytesTotal": 4096, "outBytesTotal": 2048},
                        "connections": {
                            PEER_ID: {"connected": True, "type": "tcp-client", "inBytesTotal": 4096, "outBytesTotal": 2048}
                        },
                    })
                elif u.path == "/rest/config/devices":
                    self._send(200, list(st.devices.values()))
                elif u.path == "/rest/config/folders":
                    st.folder_gets = getattr(st, "folder_gets", 0) + 1
                    if getattr(st, "chunked_folders", False):
                        raw = json.dumps(list(st.folders.values()), indent=2).encode()
                        self.send_response(200)
                        self.send_header("Content-Type", "application/json")
                        self.send_header("Transfer-Encoding", "chunked")
                        self.end_headers()
                        for off in range(0, len(raw), 2048):
                            ch = raw[off:off + 2048]
                            self.wfile.write(f"{len(ch):x}\r\n".encode() + ch + b"\r\n")
                            self.wfile.flush()
                        self.wfile.write(b"0\r\n\r\n")
                        self.wfile.flush()
                    else:
                        self._send(200, list(st.folders.values()))
                elif u.path == "/rest/cluster/pending/devices":
                    self._send(200, st.pending_devices)
                elif u.path == "/rest/cluster/pending/folders":
                    self._send(200, st.pending_folders)
                elif u.path == "/rest/events":
                    assert q["timeout"] == ["0"] and q["events"] == ["FolderScanProgress"]
                    self._send(200, [{"type":"FolderScanProgress", "data":{"folder":"photos","current":42,"total":100}}])
                elif u.path == "/rest/db/status":
                    fid = q.get("folder", [""])[0]
                    if fid in st.folders:
                        self._send(200, {"state": getattr(st, "scan_state", "idle"), "localFiles": 3, "globalFiles": 3, "localBytes": 12345, "globalBytes": 12345, "needBytes": 0})
                    else:
                        self._send(404, {"error": "not found"})
                elif u.path == "/rest/db/ignores":
                    fid = q.get("folder", [""])[0]
                    self._send(200, {"ignore": st.ignores.get(fid, [])})
                else:
                    self._send(404, {"error": "unknown"})

            def do_PUT(self):
                if not self._check_key():
                    return
                u = urllib.parse.urlparse(self.path)
                body = self._read_json()
                if u.path.startswith("/rest/config/devices/"):
                    did = u.path.split("/")[-1]
                    st.devices[did] = body
                    self._send(200, None)
                elif u.path.startswith("/rest/config/folders/"):
                    fid = u.path.split("/")[-1]
                    st.folders[fid] = body
                    self._send(200, None)
                else:
                    self._send(404, {"error": "unknown"})

            def do_PATCH(self):
                if not self._check_key():
                    return
                u = urllib.parse.urlparse(self.path)
                body = self._read_json()
                if u.path == "/rest/config/options":
                    st.options.update(body)
                    self._send(200, None)
                elif u.path == "/rest/config/defaults/folder":
                    st.defaults_folder.update(body)
                    self._send(200, None)
                elif u.path.startswith("/rest/config/devices/"):
                    did = u.path.split("/")[-1]
                    if did in st.devices:
                        st.devices[did].update(body)
                        self._send(200, None)
                    else:
                        self._send(404, {"error": "no device"})
                elif u.path.startswith("/rest/config/folders/"):
                    fid = u.path.split("/")[-1]
                    if fid in st.folders:
                        st.folders[fid].update(body)
                        self._send(200, None)
                    else:
                        self._send(404, {"error": "no folder"})
                else:
                    self._send(404, {"error": "unknown"})

            def do_POST(self):
                if not self._check_key():
                    return
                u = urllib.parse.urlparse(self.path)
                q = urllib.parse.parse_qs(u.query)
                if u.path == "/rest/db/scan":
                    st.rescans.append(q.get("folder", [""])[0])
                    self._send(200, None)
                elif u.path == "/rest/db/revert":
                    st.reverts.append(q.get("folder", [""])[0])
                    self._send(200, None)
                elif u.path == "/rest/db/ignores":
                    fid = q.get("folder", [""])[0]
                    body = self._read_json()
                    st.ignores[fid] = body.get("ignore", [])
                    self._send(200, None)
                else:
                    self._send(404, {"error": "unknown"})

            def do_DELETE(self):
                if not self._check_key():
                    return
                u = urllib.parse.urlparse(self.path)
                q = urllib.parse.parse_qs(u.query)
                if u.path.startswith("/rest/config/devices/"):
                    did = u.path.split("/")[-1]
                    st.devices.pop(did, None)
                    self._send(200, None)
                elif u.path.startswith("/rest/config/folders/"):
                    fid = u.path.split("/")[-1]
                    st.folders.pop(fid, None)
                    self._send(200, None)
                elif u.path == "/rest/cluster/pending/devices":
                    did = q.get("device", [""])[0]
                    st.pending_devices.pop(did, None)
                    self._send(200, None)
                else:
                    self._send(404, {"error": "unknown"})

        return Handler


def main():
    if not os.path.exists(BIN):
        subprocess.check_call(["make", "-C", os.path.join(REPO, "src", "korra-webd"), "all"])

    tmpd = tempfile.mkdtemp(prefix="korra_sync_test_")
    data_dir = os.path.join(tmpd, "data")
    cfg_dir = os.path.join(tmpd, "cfg")
    os.makedirs(data_dir)
    os.makedirs(cfg_dir)
    log_file = os.path.join(tmpd, "syncthing.log")
    with open(log_file, "w") as f:
        f.write("2026-12-13 INF Syncthing test line 1\n2026-12-13 INF Ready\n")

    # Fake init script that records actions & writes pidfile
    init_log = os.path.join(tmpd, "init.log")
    pidfile = os.path.join(tmpd, "st.pid")
    fake_init = os.path.join(tmpd, "S67fake")
    with open(fake_init, "w") as f:
        f.write(f"#!/bin/sh\necho \"$1\" >> {init_log}\n"
                f"if [ \"$1\" = start ] || [ \"$1\" = restart ]; then echo $$ > {pidfile}; fi\n"
                f"if [ \"$1\" = stop ]; then rm -f {pidfile}; fi\n")
    os.chmod(fake_init, 0o755)

    mock = MockSyncthing()
    srv = socketserver.TCPServer(("127.0.0.1", 0), mock.make_handler())
    st_port = srv.server_address[1]
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()

    env = os.environ.copy()
    env["KORRA_SYNCTHING_ADDR"] = f"127.0.0.1:{st_port}"
    env["KORRA_SYNCTHING_INIT"] = fake_init
    env["KORRA_SYNCTHING_PIDFILE"] = pidfile
    env["KORRA_SYNCTHING_LOG"] = log_file

    proc = subprocess.Popen([
        BIN, "--port", "18921", "--tls-port", "0",
        "--web-root", os.path.join(REPO, "webui"),
        "--data-root", data_dir,
        "--cfg-dir", cfg_dir,
    ], env=env)

    try:
        time.sleep(0.4)
        cj = http.cookiejar.CookieJar()
        op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(cj))
        base = "http://127.0.0.1:18921"

        # 1. Unauthenticated /api/sync/status rejected (401)
        try:
            op.open(f"{base}/api/sync/status")
            raise AssertionError("Expected 401")
        except urllib.error.HTTPError as e:
            assert e.code == 401
        print("1. Unauthenticated /api/sync/status 401: PASS")

        # Login
        op.open(urllib.request.Request(
            f"{base}/api/auth/login",
            data=b'{"username":"admin","password":"korra"}',
            method="POST",
        )).read()

        # 2. Default status is disabled
        st = json.loads(op.open(f"{base}/api/sync/status").read())
        assert st["ok"] is True and st["enabled"] is False
        assert st["config"]["mem_limit_mib"] == 96
        assert st["config"]["rescan_interval_s"] == 21600
        print("2. Default disabled status & low-resource defaults: PASS")

        # 3. Enable & save clamped config (generates 0600 korra.conf + API_KEY)
        st = json.loads(op.open(urllib.request.Request(
            f"{base}/api/sync/config",
            data=json.dumps({
                "enabled": True, "mem_limit_mib": 128, "cpu_procs": 99,
                "lan_only": True, "rescan_interval_s": 43200, "watcher_delay_s": 45,
            }).encode(),
            method="POST",
        )).read())
        assert st["ok"] is True and st["enabled"] is True
        assert st["config"]["mem_limit_mib"] == 128
        assert st["config"]["cpu_procs"] == 1  # clamped
        assert st["config"]["lan_only"] is True
        assert st["system"]["myID"] == MY_ID
        assert "API_KEY" not in json.dumps(st)  # never leaked
        cfg_file = os.path.join(cfg_dir, "syncthing.conf")
        assert (os.stat(cfg_file).st_mode & 0o777) == 0o600
        assert not os.path.exists(os.path.join(cfg_dir, "syncthing", "korra.conf"))
        with open(cfg_file) as f:
            for line in f:
                if line.startswith("API_KEY="):
                    mock.expected_key = line.strip().split("=", 1)[1]
        assert mock.expected_key and len(mock.expected_key) == 32
        print("3. Config save, clamping, 0600 perms & secret API_KEY: PASS")

        # 4. Device add / pause / resume / dismiss_pending / remove
        r = json.loads(op.open(urllib.request.Request(
            f"{base}/api/sync/device",
            data=json.dumps({"action": "add", "device_id": PEER_ID, "name": "MacBook", "auto_accept": True}).encode(),
            method="POST",
        )).read())
        assert r["ok"] is True and PEER_ID in mock.devices
        assert mock.devices[PEER_ID]["autoAcceptFolders"] is True
        op.open(urllib.request.Request(
            f"{base}/api/sync/device",
            data=json.dumps({"action": "pause", "device_id": PEER_ID}).encode(),
            method="POST",
        )).read()
        assert mock.devices[PEER_ID]["paused"] is True
        op.open(urllib.request.Request(
            f"{base}/api/sync/device",
            data=json.dumps({"action": "dismiss_pending", "device_id": "9999999-8888888-7777777-6666666-5555555-4444444-3333333-2222222"}).encode(),
            method="POST",
        )).read()
        assert len(mock.pending_devices) == 0
        print("4. Device add / pause / pending dismiss: PASS")

        # 5. Folder security jail: reject traversal, outside data_root, and .korra-syncthing
        for bad_path in ("/etc/passwd", "/config/korraos", "../escape", f"{data_dir}/.korra-syncthing", ".korra-syncthing/db"):
            try:
                op.open(urllib.request.Request(
                    f"{base}/api/sync/folder",
                    data=json.dumps({"action": "add", "id": "bad", "label": "Bad", "path": bad_path, "type": "sendreceive"}).encode(),
                    method="POST",
                ))
                raise AssertionError(f"Expected 400 for {bad_path}")
            except urllib.error.HTTPError as e:
                assert e.code == 400, (bad_path, e.code)
        print("5. Folder path jail & .korra-syncthing protection: PASS")

        os.symlink(cfg_dir, os.path.join(data_dir, 'link'))
        try:
            op.open(urllib.request.Request(f"{base}/api/sync/folder", data=json.dumps({
                'action': 'add', 'id': 'escape', 'path': 'link/outside'}).encode()))
            raise AssertionError('symlinked parent accepted')
        except urllib.error.HTTPError as e:
            assert e.code == 400 and not os.path.exists(os.path.join(cfg_dir, 'outside'))

        # 6. Folder add (creates dir inside data_root), status/folder_stats, rescan, ignores, remove
        r = json.loads(op.open(urllib.request.Request(
            f"{base}/api/sync/folder",
            data=json.dumps({
                "action": "add", "id": "photos", "label": "Photos",
                "path": "Sync/Photos", "type": "receiveonly", "ignore_perms": True, "scan_progress": True,
                "device_ids": [PEER_ID],
            }).encode(),
            method="POST",
        )).read())
        assert r["ok"] is True
        assert os.path.isdir(os.path.join(data_dir, "Sync", "Photos"))
        assert mock.folders["photos"]["copiers"] == 1
        assert mock.folders["photos"]["hashers"] == 1
        assert mock.folders["photos"]["ignorePerms"] is True
        assert len(mock.folders["photos"]["devices"]) == 2

        st2 = json.loads(op.open(f"{base}/api/sync/status").read())
        assert st2["folder_stats"]["photos"]["state"] == "idle"
        assert st2["folder_stats"]["photos"]["localFiles"] == 3
        count = mock.folder_gets
        poll = json.loads(op.open(f"{base}/api/sync/status?poll=1").read())
        assert poll['folders'] == st2['folders'] and mock.folder_gets == count
        assert poll['folder_stats']['photos']['localFiles'] == 3
        assert mock.folders['photos']['scanProgressIntervalS'] == 10
        mock.scan_state = 'scanning'
        scan = json.load(op.open(f'{base}/api/sync/status?poll=1'))
        assert scan['scan_events'][0]['data']['current'] == 42
        mock.scan_state = 'idle'

        op.open(urllib.request.Request(
            f"{base}/api/sync/folder",
            data=json.dumps({"action": "rescan", "id": "photos"}).encode(),
            method="POST",
        )).read()
        assert "photos" in mock.rescans

        op.open(urllib.request.Request(
            f"{base}/api/sync/folder",
            data=json.dumps({"action": "revert", "id": "photos"}).encode(),
            method="POST",
        )).read()
        assert "photos" in mock.reverts

        # Ignores POST & GET
        op.open(urllib.request.Request(
            f"{base}/api/sync/ignores",
            data=json.dumps({"folder": "photos", "text": "(?d).DS_Store\n*.tmp"}).encode(),
            method="POST",
        )).read()
        ig = json.loads(op.open(f"{base}/api/sync/ignores?folder=photos").read())
        assert ig["ok"] is True and ig["data"]["ignore"] == ["(?d).DS_Store", "*.tmp"]

        # Remove folder from Syncthing (SSD directory must stay untouched!)
        op.open(urllib.request.Request(
            f"{base}/api/sync/folder",
            data=json.dumps({"action": "remove", "id": "photos"}).encode(),
            method="POST",
        )).read()
        assert "photos" not in mock.folders
        assert json.loads(op.open(f"{base}/api/sync/status?poll=1").read())['folders'] == []
        assert os.path.isdir(os.path.join(data_dir, "Sync", "Photos"))
        print("6. Folder CRUD, low-resource defaults, stats, rescan & .stignore: PASS")

        # 7. RAM logs endpoint & backup exclusion
        lg = json.loads(op.open(f"{base}/api/sync/logs").read())
        assert lg["ok"] is True and len(lg["lines"]) == 2
        assert "Syncthing test line 1" in lg["lines"][0]
        bak = op.open(f"{base}/api/system/backup").read()
        import gzip, io, tarfile
        with tarfile.open(fileobj=io.BytesIO(gzip.decompress(bak)), mode="r:") as tf:
            names = tf.getnames()
            assert not any("syncthing" in n for n in names), names
        print("7. RAM logs endpoint & backup excludes syncthing secrets: PASS")

        # 8. Large (>12 KiB) chunked /rest/config/folders triggers realloc while has_hdr=true
        mock.chunked_folders = True
        for i in range(12):
            fid = f"fld-{i:02d}"
            mock.folders[fid] = {
                "id": fid,
                "label": f"Folder {i} " + ("X" * 800),
                "path": f"/mnt/data/Sync/F{i}",
                "type": "sendreceive",
                "devices": [{"deviceID": MY_ID}, {"deviceID": PEER_ID}],
            }
        st_big = json.loads(op.open(f"{base}/api/sync/status").read())
        assert st_big["ok"] is True and len(st_big["folders"]) == 12, len(st_big.get("folders", []))
        assert len(st_big["folder_stats"]) == 12
        print("8. Large >12 KiB chunked /rest/config/folders realloc safety: PASS")

        print("ALL SYNCTHING TESTS PASSED!")
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            proc.kill()
        srv.shutdown()
        shutil.rmtree(tmpd, ignore_errors=True)


if __name__ == "__main__":
    main()

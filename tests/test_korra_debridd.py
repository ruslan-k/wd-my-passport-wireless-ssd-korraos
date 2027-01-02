#!/usr/bin/env python3
"""
End-to-end tests for korra-debridd + korra-webd /api/debrid/* endpoints:
- Config persistence (0600 permissions, API keys hidden on GET, excluded from backup)
- All 8 Stremio Debrid providers exposed with capability flags (Torrent/Magnet/NZB)
- Live account verification (/api/debrid/verify)
- Magnet add with custom destination folder override + HTTP Range resume from .incomplete
- Streaming .torrent upload into default Downloads/Debrid folder
- Streaming .nzb upload via Usenet API + NZB rejection on non-NZB providers
- Path traversal rejection, duplicate skip, scoped clear (completed vs failed), and logs
"""
import hashlib
import http.client
import json
import os
import shutil
import signal
import socket
import stat
import subprocess
import tarfile
import tempfile
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEBRID_BIN = ROOT / "src" / "korra-debridd" / "korra-debridd"
WEBD_BIN = ROOT / "src" / "korra-webd" / "korra-webd"

API_KEY = "test-tb-secret-key-987654"
PAYLOAD_MAGNET = bytes([(i * 31 + 7) & 0xFF for i in range(96 * 1024)])
PAYLOAD_TORRENT = bytes([(i * 17 + 3) & 0xFF for i in range(48 * 1024)])
PAYLOAD_NZB = bytes([(i * 13 + 11) & 0xFF for i in range(40 * 1024)])
PAYLOAD_WEBDL = bytes([(i * 23 + 5) & 0xFF for i in range(56 * 1024)])


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class MockDebridState:
    def __init__(self):
        self.range_requests = 0
        self.torrent_uploads = 0
        self.nzb_uploads = 0
        self.nzb_filenames = []
        self.nzb_names = []
        self.magnet_submits = 0
        self.webdl_submits = 0
        self.get_qs = []
        self.slow_cid = None
        self.usenet_503_left = 0
        self.fail_polls = {}
        self.items = {
            "101": {"kind": "torrents", "name": "Demo.Movie.2026", "file_id": "1",
                    "fname": "Demo.Movie.2026.mkv", "data": PAYLOAD_MAGNET},
            "102": {"kind": "torrents", "name": "Sample.Album", "file_id": "2",
                    "fname": "01-Track.flac", "data": PAYLOAD_TORRENT},
            "201": {"kind": "usenet", "name": "Sample.Usenet.Book", "file_id": "3",
                    "fname": "Guide.epub", "data": PAYLOAD_NZB},
            "202": {"kind": "usenet", "name": "download", "file_id": "7",
                    "fname": "Victorian.Psycho.2026.mkv", "data": PAYLOAD_NZB},
            "301": {"kind": "webdl", "name": "Hoster.Archive", "file_id": "4",
                    "fname": "Archive.zip", "data": PAYLOAD_WEBDL},
            "302": {"kind": "webdl", "name": "Second.Hoster.File", "file_id": "5",
                    "fname": "Second.zip", "data": PAYLOAD_WEBDL},
            "303": {"kind": "webdl", "name": "Third.Hoster.File", "file_id": "6",
                    "fname": "Third.zip", "data": PAYLOAD_WEBDL},
        }



TORZNAB_RSS = (
    '<?xml version="1.0"?><rss version="2.0" xmlns:torznab="http://torznab.com/schemas/2015/feed"><channel>'
    '<item><title>Fixture &amp; Movie 2026</title><link>magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567</link>'
    '<guid>item-1</guid><size>12345</size><category>2040</category>'
    '<torznab:attr name="seeders" value="42"/><torznab:attr name="peers" value="48"/>'
    '<torznab:attr name="infohash" value="0123456789abcdef0123456789abcdef01234567"/></item>'
    '</channel></rss>'
).encode()

TORZNAB_KEYS = []

def make_mock_handler(state: MockDebridState, port: int):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def _send_json(self, code: int, obj: dict):
            raw = json.dumps(obj).encode()
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def _auth_ok(self) -> bool:
            return self.headers.get("Authorization") == f"Bearer {API_KEY}"

        def do_GET(self):
            u = urllib.parse.urlparse(self.path)
            qs = urllib.parse.parse_qs(u.query)
            if u.path == '/tcsv/service/search':
                return self._send_json(200, {'torrents': [
                    {'infohash': 'c'*40, 'name': 'Fixture TCSV', 'size_bytes': 6000000000, 'seeders': 12, 'leechers': 2, 'created_unix': 1700000000}
                ]})
            if u.path.startswith('/trbg/get-posts/'):
                return self._send_json(200, {'results': [
                    {'n': 'Fixture TRBG', 'h': ('d'*40).upper(), 's': 7000000000, 'se': 21, 'le': 4, 'c': 'Movies', 'u': 'DHT', 'a': 1700000000}
                ]})
            if u.path == '/api/v2/list_movies.json' and qs.get('query_term'):
                return self._send_json(200, {'status':'ok','data':{'movie_count':1,'movies':[
                    {'title_long':'Fixture Movie (2021)','torrents':[{'quality':'720p','hash':'a'*40,
                        'size_bytes':77777,'seeds':17,'peers':2}]}]}})
            if u.path == '/nyaa/' and qs.get('page') == ['rss']:
                feed = b'<rss xmlns:nyaa="urn:nyaa"><channel><item><title>Fixture Anime</title><nyaa:infoHash>' + b'b'*40 + b'</nyaa:infoHash><nyaa:seeders>55</nyaa:seeders></item></channel></rss>'
                self.send_response(200)
                self.send_header('Content-Length', str(len(feed)))
                self.end_headers()
                self.wfile.write(feed)
                return
            if u.path.startswith("/torznab"):
                TORZNAB_KEYS.append(qs.get("apikey", [""])[0])
                self.send_response(200)
                self.send_header("Content-Type", "application/xml")
                self.send_header("Content-Length", str(len(TORZNAB_RSS)))
                self.end_headers()
                self.wfile.write(TORZNAB_RSS)
                return
            if u.path == "/user/me":
                if not self._auth_ok():
                    return self._send_json(401, {"success": False, "detail": "invalid_token"})
                return self._send_json(200, {
                    "success": True,
                    "data": {
                        "email": "tester@korra.local",
                        "plan": 2,
                        "premium_expires_at": "2027-01-01T00:00:00Z",
                    },
                })
            if u.path in ("/torrents/mylist", "/usenet/mylist", "/webdl/mylist"):
                if not self._auth_ok():
                    return self._send_json(401, {"success": False})
                cid = (qs.get("id") or [""])[0]
                if cid == "209":
                    n = state.fail_polls.get(cid, 0) + 1
                    state.fail_polls[cid] = n
                    dstate = "failed" if n == 1 else "failed (Aborted, cannot be completed - https://sabnzbd.org/not-complete)"
                    return self._send_json(200, {
                        "success": True,
                        "data": {
                            "id": 209,
                            "name": "Incomplete.Release.2026",
                            "download_state": dstate,
                            "progress": 1.0,
                            "size": 100000,
                            "download_present": False,
                            "download_finished": True,
                            "files": [],
                        },
                    })
                it = state.items.get(cid)
                if not it:
                    return self._send_json(404, {"success": False})
                return self._send_json(200, {
                    "success": True,
                    "data": {
                        "id": int(cid),
                        "name": it["name"],
                        "download_state": "cached",
                        "progress": 1.0,
                        "size": len(it["data"]),
                        "download_present": True,
                        "download_finished": True,
                        "files": [{
                            "id": int(it["file_id"]),
                            "short_name": it["fname"],
                            "name": f"{it['name']}/{it['fname']}",
                            "size": len(it["data"]),
                        }],
                    },
                })
            if u.path in ("/torrents/requestdl", "/usenet/requestdl", "/webdl/requestdl"):
                tok = (qs.get("token") or [""])[0]
                if tok != API_KEY:
                    return self._send_json(401, {"success": False})
                cid = (qs.get("torrent_id") or qs.get("usenet_id") or qs.get("web_id") or [""])[0]
                if cid not in state.items:
                    return self._send_json(404, {"success": False})
                return self._send_json(200, {
                    "success": True,
                    "data": f"http://127.0.0.1:{port}/cdn/{cid}",
                })
            if u.path.startswith("/getnzb/") or u.path == "/api":
                if u.path == "/api":
                    state.get_qs.append((u.path, qs))
                if u.path.endswith('/bad.nzb'):
                    return self._send_json(200, {"error": "quota"})
                cd_hdr = None
                if '/cd.nzb' in u.path:
                    nzb_doc = b'<?xml version="1.0" encoding="UTF-8"?><nzb><file subject="generic"></file></nzb>'
                    cd_hdr = 'attachment; filename="Movie.From.CD.nzb"'
                elif '/meta.nzb' in u.path:
                    nzb_doc = b'<?xml version="1.0" encoding="UTF-8"?><nzb><head><meta type="title">Movie.From.Meta.2026</meta></head><file subject="ignored"/></nzb>'
                elif '/generic.nzb' in u.path:
                    nzb_doc = b'<?xml version="1.0" encoding="UTF-8"?><nzb><file subject="download"/></nzb>'
                else:
                    nzb_doc = b'<?xml version="1.0" encoding="UTF-8"?><nzb><file subject="Ubuntu.iso"/></nzb>'
                self.send_response(200)
                self.send_header("Content-Type", "application/x-nzb")
                if cd_hdr:
                    self.send_header("Content-Disposition", cd_hdr)
                self.send_header("Content-Length", str(len(nzb_doc)))
                self.end_headers()
                self.wfile.write(nzb_doc)
                return
            if u.path.startswith("/cdn/"):
                cid = u.path.split("/")[-1]
                it = state.items.get(cid)
                if not it:
                    self.send_error(404)
                    return
                data = it["data"]
                rng = self.headers.get("Range")
                if rng and rng.startswith("bytes="):
                    start = int(rng.split("=")[1].split("-")[0])
                    state.range_requests += 1
                    chunk = data[start:]
                    self.send_response(206)
                    self.send_header("Content-Type", "application/octet-stream")
                    self.send_header("Content-Range", f"bytes {start}-{len(data)-1}/{len(data)}")
                    self.send_header("Content-Length", str(len(chunk)))
                    self.end_headers()
                    self.wfile.write(chunk)
                    return
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                if state.slow_cid == cid:
                    half = len(data) // 2
                    self.wfile.write(data[:half])
                    self.wfile.flush()
                    time.sleep(1.2)
                    self.wfile.write(data[half:])
                else:
                    self.wfile.write(data)
                return
            self.send_error(404)

        def do_POST(self):
            u = urllib.parse.urlparse(self.path)
            clen = int(self.headers.get("Content-Length", "0"))
            body = self.rfile.read(clen) if clen > 0 else b""
            if u.path == '/knaben':
                return self._send_json(200, {'hits': [
                    {'title': 'Fixture Knaben', 'hash': ('f'*40).upper(), 'bytes': 5000000000, 'seeders': 44, 'peers': 6, 'category': 'Movies / HD', 'tracker': '1337x'}
                ]})
            if not self._auth_ok():
                return self._send_json(401, {"success": False, "detail": "invalid_token"})
            if u.path == "/torrents/createtorrent":
                if b'name="file"' in body:
                    state.torrent_uploads += 1
                    return self._send_json(200, {"success": True, "data": {"torrent_id": 102}})
                if b"magnet:?" in body:
                    state.magnet_submits += 1
                    return self._send_json(200, {"success": True, "data": {"torrent_id": 101}})
                return self._send_json(400, {"success": False, "detail": "bad_torrent"})
            if u.path == "/usenet/createusenetdownload":
                if state.usenet_503_left > 0:
                    state.usenet_503_left -= 1
                    return self._send_json(503, {"success": False, "detail": "No servers available for download this usenet file. Please try again later."})
                filename = body.partition(b'name="file"; filename="')[2].partition(b'"')[0]
                if not filename.endswith(b'.nzb') or b'&' in filename or b'?' in filename:
                    return self._send_json(400, {"success": False, "detail": "Invalid file type. Please provide a valid nzb file."})
                tb_name = b""
                if b'name="name"\r\n\r\n' in body:
                    tb_name = body.partition(b'name="name"\r\n\r\n')[2].partition(b'\r\n')[0]
                state.nzb_filenames.append(filename.decode("utf-8", "replace"))
                state.nzb_names.append(tb_name.decode("utf-8", "replace"))
                if b"<nzb>" in body:
                    state.nzb_uploads += 1
                    if b"fail_delayed" in body:
                        cid = 209
                    elif b'subject="download"' in body or b'RoboDoc.2023.1080p' in body:
                        cid = 202
                    else:
                        cid = 201
                    return self._send_json(200, {"success": True, "data": {"usenetdownload_id": cid}})
                return self._send_json(400, {"success": False, "detail": "bad_nzb"})
            if u.path == "/webdl/createwebdownload":
                if b"https://gofile.io/d/Third" in body:
                    state.webdl_submits += 1
                    return self._send_json(200, {"success": True, "data": {"webdownload_id": 303}})
                if b"https://gofile.io/d/Second" in body:
                    state.webdl_submits += 1
                    return self._send_json(200, {"success": True, "data": {"webdownload_id": 302}})
                if b"https://gofile.io/" in body:
                    state.webdl_submits += 1
                    return self._send_json(200, {"success": True, "data": {"webdownload_id": 301}})
                return self._send_json(400, {"success": False, "detail": "bad_webdl"})
            self.send_error(404)

    return Handler


def http_req(port: int, method: str, path: str, body: bytes = None, headers: dict = None):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=15)
    hdrs = dict(headers or {})
    if body is not None and "Content-Type" not in hdrs:
        hdrs["Content-Type"] = "application/json"
    conn.request(method, path, body=body, headers=hdrs)
    resp = conn.getresponse()
    raw = resp.read()
    conn.close()
    return resp.status, raw


def wait_task_done(port: int, tid: int, timeout: float = 15.0) -> dict:
    deadline = time.time() + timeout
    while time.time() < deadline:
        st, raw = http_req(port, "GET", "/api/debrid/tasks")
        assert st == 200
        tasks = json.loads(raw)["tasks"]
        for t in tasks:
            if t["id"] == tid and t["state"] in ("completed", "failed", "cancelled"):
                return t
        time.sleep(0.25)
    _, raw_t = http_req(port, "GET", "/api/debrid/tasks")
    _, raw_l = http_req(port, "GET", "/api/debrid/logs")
    raise AssertionError(f"Task #{tid} did not finish within {timeout}s\ntasks={raw_t.decode()}\nlogs={raw_l.decode()}")


def main():
    assert DEBRID_BIN.exists(), f"Missing {DEBRID_BIN}"
    assert WEBD_BIN.exists(), f"Missing {WEBD_BIN}"

    tmp = Path(tempfile.mkdtemp(prefix="korra-debrid-test-"))
    debrid_proc = None
    webd_proc = None
    mock_srv = None
    try:
        data_dir = tmp / "data"
        cfg_dir = tmp / "cfg"
        data_dir.mkdir(parents=True)
        cfg_dir.mkdir(parents=True)
        sock_path = tmp / "debrid.sock"

        mock_port = free_port()
        state = MockDebridState()
        mock_srv = ThreadingHTTPServer(("127.0.0.1", mock_port), make_mock_handler(state, mock_port))
        threading.Thread(target=mock_srv.serve_forever, daemon=True).start()

        (cfg_dir / "debrid").mkdir(parents=True, exist_ok=True)
        (cfg_dir / "debrid" / "debrid.conf").write_text(
            f"DEBRID_SEARCH_INDEXERS=ma|MockAPI|usenet|newznab|http://127.0.0.1:{mock_port}/api|ixkey999\n"
        )

        debrid_proc = subprocess.Popen(
            [str(DEBRID_BIN), "--config", str(cfg_dir / "debrid" / "debrid.conf"),
             "--sock", str(sock_path), "--api-base", f"http://127.0.0.1:{mock_port}"],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        for _ in range(40):
            if sock_path.exists():
                break
            time.sleep(0.05)
        assert sock_path.exists(), "korra-debridd socket did not appear"

        web_port = free_port()
        webd_proc = subprocess.Popen(
            [str(WEBD_BIN), "--port", str(web_port), "--tls-port", "0",
             "--web-root", str(ROOT / "webui"), "--data-root", str(data_dir),
             "--cfg-dir", str(cfg_dir), "--debrid-sock", str(sock_path), "--no-auth"],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        for _ in range(40):
            try:
                st, _ = http_req(web_port, "GET", "/api/debrid/status")
                if st == 200:
                    break
            except OSError:
                time.sleep(0.05)

        # T1: Save config, verify 0600 permissions, secret hidden on GET, and excluded from backup
        dl_default = str(data_dir / "Downloads" / "Debrid")
        inc_default = str(data_dir / "Downloads" / "Debrid" / ".incomplete")
        st, raw = http_req(web_port, "POST", "/api/debrid/config", json.dumps({
            "active": "torbox",
            "download_dir": dl_default,
            "incomplete_dir": inc_default,
            "pause_on_battery": 1,
            "key_torbox": API_KEY,
        }).encode())
        assert st == 200, raw
        js = json.loads(raw)
        assert js["ok"] is True
        assert API_KEY not in raw.decode(), "API key leaked in status response!"
        assert len(js["providers"]) == 8
        pmap = {p["id"]: p for p in js["providers"]}
        assert pmap["torbox"]["has_key"] is True and pmap["torbox"]["nzb"] is True
        assert pmap["premiumize"]["nzb"] is True and pmap["offcloud"]["nzb"] is True
        assert pmap["realdebrid"]["nzb"] is False

        conf_file = cfg_dir / "debrid" / "debrid.conf"
        assert stat.S_IMODE(conf_file.stat().st_mode) == 0o600
        assert stat.S_IMODE((cfg_dir / "debrid").stat().st_mode) == 0o700

        # Backup must exclude debrid/
        (cfg_dir / "safe.txt").write_text("ok\n")
        st, bdata = http_req(web_port, "GET", "/api/system/backup")
        assert st == 200
        bpath = tmp / "backup.tar.gz"
        bpath.write_bytes(bdata)
        with tarfile.open(bpath, "r:gz") as tf:
            names = tf.getnames()
            assert not any("debrid" in n for n in names), f"debrid leaked into backup: {names}"
        print("[PASS] T1: Config 0600, 8 Stremio providers, API key hidden & backup excluded")

        # T2: Verify TorBox account
        st, raw = http_req(web_port, "POST", "/api/debrid/verify", json.dumps({"provider": "torbox"}).encode())
        assert st == 200
        vj = json.loads(raw)
        assert vj["ok"] is True and "tester@korra.local" in vj["info"], vj
        print(f"[PASS] T2: TorBox verify OK ({vj['info']})")

        blocked = data_dir / 'not-a-folder'
        blocked.write_bytes(b'keep')
        _, raw = http_req(web_port, 'POST', '/api/debrid/add', json.dumps({
            'provider':'torbox', 'dest_dir':str(blocked), 'source':'magnet:?xt=urn:btih:'+'e'*40}).encode())
        assert json.loads(raw).get('error') == 'dest_not_writable' and not state.magnet_submits, (raw, state.magnet_submits)
        assert blocked.read_bytes() == b'keep'
        # T3: Magnet add with custom destination folder + .incomplete HTTP Range resume
        Path(inc_default).mkdir(parents=True, exist_ok=True)
        part_file = Path(inc_default) / "d1_0_Demo.Movie.2026.mkv.part"
        part_file.write_bytes(PAYLOAD_MAGNET[:32768])
        # First submit must survive a real connection refusal, without a second POST.
        mock_srv.shutdown()
        mock_srv.server_close()
        custom_movies = str(data_dir / "Movies")
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox",
            "dest_dir": custom_movies,
            "source": "magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567&dn=Demo.Movie.2026",
        }).encode())
        assert st == 200, raw
        t1_id = json.loads(raw)["id"]
        for _ in range(30):
            row = json.loads(http_req(web_port, "GET", "/api/debrid/tasks")[1])["tasks"][0]
            if row["error"]:
                break
            time.sleep(0.05)
        assert row["state"] == "queued" and row["error"] == "connect_failed", row
        assert row["retries"] == 1 and not row["cloud_id"] and not state.magnet_submits
        # A queued retry must neither block another task nor resurrect it after cancellation.
        st, tmp_result = http_req(web_port, "POST", "/api/debrid/upload?provider=torbox&name=cancel.torrent",
                                  body=b"d8:announce15:http://test.lan4:infod4:name6:Cancelee",
                                  headers={"Content-Type":"application/octet-stream"})
        assert st==200, tmp_result
        cancelled = json.loads(tmp_result)["id"]
        for _ in range(25):
            rows=json.loads(http_req(web_port, "GET", "/api/debrid/tasks")[1])["tasks"]
            if any(x["id"]==cancelled and x["retries"]==1 for x in rows):
                break
            time.sleep(.04)
        assert any(x["id"]==cancelled and x["state"]=="queued" and x["retries"]==1 for x in rows), rows
        assert list(Path(inc_default).glob('.upload-*'))
        assert http_req(web_port, "POST", "/api/debrid/cancel", json.dumps({"id":cancelled}).encode())[0]==200
        assert not list(Path(inc_default).glob('.upload-*'))
        mock_srv = ThreadingHTTPServer(("127.0.0.1", mock_port), make_mock_handler(state, mock_port))
        threading.Thread(target=mock_srv.serve_forever, daemon=True).start()
        t1 = wait_task_done(web_port, t1_id)
        assert state.magnet_submits == 1 and not t1["error"], t1
        assert wait_task_done(web_port,cancelled)["state"]=="cancelled"
        assert http_req(web_port, "POST", "/api/debrid/cancel", json.dumps({"id":cancelled}).encode())[0]==200
        assert t1["state"] == "completed", t1
        assert state.range_requests >= 1, "Expected HTTP Range resume request!"
        out_movie = Path(custom_movies) / "Demo.Movie.2026.mkv"
        assert out_movie.exists() and hashlib.sha256(out_movie.read_bytes()).hexdigest() == hashlib.sha256(PAYLOAD_MAGNET).hexdigest()
        assert not part_file.exists(), ".part file left behind after atomic move!"
        print("[PASS] T3: Magnet + custom dest_dir + .incomplete HTTP Range resume + SHA-256")

        # T4: .torrent file streaming upload into default Downloads/Debrid
        fake_torrent = b"d8:announce15:http://test.lan4:infod4:name11:SampleAlbumee"
        st, raw = http_req(
            web_port, "POST",
            f"/api/debrid/upload?provider=torbox&dest={urllib.parse.quote(dl_default)}&name=SampleAlbum.torrent",
            body=fake_torrent, headers={"Content-Type": "application/octet-stream"},
        )
        assert st == 200, raw
        t2_id = json.loads(raw)["id"]
        t2 = wait_task_done(web_port, t2_id)
        assert t2["state"] == "completed", t2
        assert state.torrent_uploads == 1
        out_track = Path(dl_default) / "01-Track.flac"
        assert out_track.exists() and hashlib.sha256(out_track.read_bytes()).hexdigest() == hashlib.sha256(PAYLOAD_TORRENT).hexdigest()
        print("[PASS] T4: .torrent streaming upload into default Downloads/Debrid + SHA-256")

        # T5: .nzb file streaming upload into custom /Books + reject NZB on Real-Debrid
        fake_nzb = b'<?xml version="1.0" encoding="UTF-8"?><nzb><file subject="Guide.epub"/></nzb>'
        custom_books = str(data_dir / "Books")
        st, raw = http_req(
            web_port, "POST",
            f"/api/debrid/upload?provider=torbox&dest={urllib.parse.quote(custom_books)}&name=Guide.nzb",
            body=fake_nzb, headers={"Content-Type": "application/octet-stream"},
        )
        assert st == 200, raw
        t3_id = json.loads(raw)["id"]
        t3 = wait_task_done(web_port, t3_id)
        assert t3["state"] == "completed", t3
        assert state.nzb_uploads == 1
        out_book = Path(custom_books) / "Guide.epub"
        assert out_book.exists() and hashlib.sha256(out_book.read_bytes()).hexdigest() == hashlib.sha256(PAYLOAD_NZB).hexdigest()

        # Non-NZB provider must reject NZB
        st, raw = http_req(
            web_port, "POST",
            f"/api/debrid/upload?provider=realdebrid&dest={urllib.parse.quote(dl_default)}&name=Guide.nzb",
            body=fake_nzb, headers={"Content-Type": "application/octet-stream"},
        )
        assert st == 200 and json.loads(raw)["ok"] is False
        print("[PASS] T5: .nzb Usenet upload to custom /Books + non-NZB provider rejection")

        # T6: Path traversal rejection, failed task + scoped clear, and logs
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": "/etc", "source": "magnet:?xt=urn:btih:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
        }).encode())
        assert st == 400, raw

        # Create a failed task (missing API key on realdebrid)
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "realdebrid", "dest_dir": dl_default,
            "source": "magnet:?xt=urn:btih:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
        }).encode())
        assert st == 200
        t4_id = json.loads(raw)["id"]
        t4 = wait_task_done(web_port, t4_id)
        assert t4["state"] == "failed", t4

        # Clear finished must leave failed task intact
        st, _ = http_req(web_port, "POST", "/api/debrid/cancel", json.dumps({"clear": 1, "scope": "completed"}).encode())
        assert st == 200
        st, raw = http_req(web_port, "GET", "/api/debrid/tasks")
        rem = json.loads(raw)["tasks"]
        assert len(rem) == 1 and rem[0]["id"] == t4_id and rem[0]["state"] == "failed", rem

        # Clear failed removes failed task
        st, _ = http_req(web_port, "POST", "/api/debrid/cancel", json.dumps({"clear": 1, "scope": "failed"}).encode())
        assert st == 200
        st, raw = http_req(web_port, "GET", "/api/debrid/tasks")
        assert json.loads(raw)["tasks"] == []

        st, raw = http_req(web_port, "GET", "/api/debrid/logs")
        logs = json.loads(raw)["lines"]
        assert len(logs) >= 3, logs
        print("[PASS] T6: Traversal rejected, scoped clear (completed vs failed), and logs OK")

        # T7: Arbitrary web / file-hoster link via TorBox webdl API
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": dl_default,
            "source": "https://gofile.io/d/DemoArchive",
        }).encode())
        assert st == 200, raw
        t5_id = json.loads(raw)["id"]
        t5 = wait_task_done(web_port, t5_id)
        assert t5["state"] == "completed" and t5["kind"] == "url", t5
        assert state.webdl_submits == 1
        out_web = Path(dl_default) / "Archive.zip"
        assert out_web.exists() and hashlib.sha256(out_web.read_bytes()).hexdigest() == hashlib.sha256(PAYLOAD_WEBDL).hexdigest()
        print("[PASS] T7: Web / file-hoster URL download via TorBox webdl API + SHA-256")

        # T7b: Newznab NZB link — webd must classify it "nzb"; the daemon then fetches it locally and uploads the file
        nzb_before = state.nzb_uploads
        nzb_url_dest = str(data_dir / "NZBUrl")
        st, raw = http_req(
            web_port, "POST", "/api/debrid/add",
            body=json.dumps({"provider": "torbox", "dest_dir": nzb_url_dest, "force": 1, "source": f"http://127.0.0.1:{mock_port}/getnzb/x.nzb&i=123&r=testtoken"}).encode(),
            headers={"Content-Type": "application/json"},
        )
        assert st == 200 and json.loads(raw).get("ok") is True, raw
        t7b = wait_task_done(web_port, json.loads(raw)["id"])
        assert t7b["state"] == "completed", t7b
        assert state.nzb_uploads == nzb_before + 1, (state.nzb_uploads, nzb_before)
        print("[PASS] T7b: Newznab NZB URL auto-classified nzb, fetched locally, uploaded to TorBox usenet")

        # T7c: keyless indexer API link — the daemon attaches the stored apikey at fetch time
        state.get_qs.clear()
        st, raw = http_req(
            web_port, "POST", "/api/debrid/add",
            body=json.dumps({"provider": "torbox", "dest_dir": nzb_url_dest, "force": 1,
                             "source": f"http://127.0.0.1:{mock_port}/api?t=nzb&id=5"}).encode(),
            headers={"Content-Type": "application/json"},
        )
        assert st == 200 and json.loads(raw).get("ok") is True, raw
        t7c = wait_task_done(web_port, json.loads(raw)["id"])
        assert t7c["state"] == "completed", t7c
        assert state.nzb_uploads == nzb_before + 2, (state.nzb_uploads, nzb_before)
        api_hits = [q for p, q in state.get_qs if p == "/api"]
        assert api_hits and api_hits[-1].get("apikey") == ["ixkey999"], state.get_qs
        assert api_hits[-1].get("t") == ["nzb"] and api_hits[-1].get("id") == ["5"], api_hits
        print("[PASS] T7c: keyless API NZB link auto-appends the indexer apikey at fetch time")

        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "source": f"http://127.0.0.1:{mock_port}/getnzb/bad.nzb"}).encode())
        bad = wait_task_done(web_port, json.loads(raw)["id"])
        assert bad["state"] == "failed" and bad["error"] == "nzb_invalid_response", bad
        assert b'testtoken' not in http_req(web_port, "GET", "/api/debrid/logs")[1]
        print("[PASS] T7d: indexer error is not sent to TorBox; signed URL absent from logs")

        # T7e: NZB naming priority — explicit title, Content-Disposition, XML meta, and TorBox generic fallback to file basename
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": nzb_url_dest, "force": 1,
            "name": "RoboDoc.2023.1080p",
            "source": f"http://127.0.0.1:{mock_port}/getnzb/title.nzb&i=123&r=testtoken",
        }).encode())
        assert st == 200 and json.loads(raw).get("ok") is True, raw
        t7e1 = wait_task_done(web_port, json.loads(raw)["id"])
        assert t7e1["state"] == "completed" and t7e1["name"] == "RoboDoc.2023.1080p", t7e1
        assert state.nzb_filenames[-1] == "RoboDoc.2023.1080p.nzb", state.nzb_filenames
        assert state.nzb_names[-1] == "RoboDoc.2023.1080p", state.nzb_names
        assert all("testtoken" not in fn and "&" not in fn and "?" not in fn for fn in state.nzb_filenames), state.nzb_filenames

        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": nzb_url_dest, "force": 1,
            "source": f"http://127.0.0.1:{mock_port}/getnzb/cd.nzb&i=123&r=testtoken",
        }).encode())
        assert st == 200, raw
        t7e2 = wait_task_done(web_port, json.loads(raw)["id"])
        assert t7e2["state"] == "completed", t7e2
        assert state.nzb_filenames[-1] == "Movie.From.CD.nzb", state.nzb_filenames
        assert state.nzb_names[-1] == "Movie.From.CD", state.nzb_names

        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": nzb_url_dest, "force": 1,
            "source": f"http://127.0.0.1:{mock_port}/getnzb/meta.nzb&i=123&r=testtoken",
        }).encode())
        assert st == 200, raw
        t7e3 = wait_task_done(web_port, json.loads(raw)["id"])
        assert t7e3["state"] == "completed", t7e3
        assert state.nzb_filenames[-1] == "Movie.From.Meta.2026.nzb", state.nzb_filenames
        assert state.nzb_names[-1] == "Movie.From.Meta.2026", state.nzb_names

        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": nzb_url_dest, "force": 1,
            "source": f"http://127.0.0.1:{mock_port}/getnzb/generic.nzb",
        }).encode())
        assert st == 200, raw
        t7e4 = wait_task_done(web_port, json.loads(raw)["id"])
        assert t7e4["state"] == "completed" and t7e4["name"] == "Victorian.Psycho.2026.mkv", t7e4
        assert state.nzb_filenames[-1] == "download.nzb", state.nzb_filenames
        print("[PASS] T7e: NZB naming priority (API name, Content-Disposition, XML meta, largest file basename)")

        # T7f: Transient HTTP 503 auto-retry with backoff preserves uploaded NZB and completes
        state.usenet_503_left = 2
        st, raw = http_req(
            web_port, "POST",
            f"/api/debrid/upload?provider=torbox&dest={urllib.parse.quote(nzb_url_dest)}&name=Retry503.2026.nzb&force=1",
            body=b'<nzb><file subject="Retry503.2026"></file></nzb>',
            headers={"Content-Type": "application/octet-stream"},
        )
        assert st == 200 and json.loads(raw).get("ok") is True, raw
        t7f_id = json.loads(raw)["id"]
        saw_503 = None
        for _ in range(40):
            rows = json.loads(http_req(web_port, "GET", "/api/debrid/tasks")[1])["tasks"]
            cur = next((x for x in rows if x["id"] == t7f_id), None)
            if cur and cur["retries"] >= 1:
                saw_503 = cur
                break
            time.sleep(0.05)
        assert saw_503 is not None, "Expected HTTP 503 retry state"
        assert saw_503["state"] == "queued" and "503" in saw_503["error"], saw_503
        assert saw_503["max_retries"] == 4 and saw_503["retry_in"] >= 0, saw_503
        assert list(Path(inc_default).glob(".upload-*")), "Upload file deleted before retry!"
        t7f = wait_task_done(web_port, t7f_id, timeout=15.0)
        assert t7f["state"] == "completed" and state.usenet_503_left == 0, (t7f, state.usenet_503_left)
        assert t7f["retries"] == 0 and t7f["error"] == "", t7f
        assert not list(Path(inc_default).glob(".upload-*")), "Upload file leaked after completion!"
        print("[PASS] T7f: HTTP 503 auto-retry with backoff preserves uploaded NZB and completes")

        # T8: Parallel cloud submit/poll while SSD download is in progress (2-thread worker)
        out_web.unlink()
        state.slow_cid = "301"
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": dl_default,
            "source": "https://gofile.io/d/DemoSlow",
        }).encode())
        assert st == 200
        t6_id = json.loads(raw)["id"]
        # Wait until t6 enters downloading state
        for _ in range(30):
            _, rt = http_req(web_port, "GET", "/api/debrid/tasks")
            cur = [x for x in json.loads(rt)["tasks"] if x["id"] == t6_id]
            if cur and cur[0]["state"] == "downloading":
                break
            time.sleep(0.05)
        # Submit t7 while t6 is still downloading -> cloud_worker must process t7 to ready immediately!
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": dl_default,
            "source": "https://gofile.io/d/Second",
        }).encode())
        assert st == 200
        t7_id = json.loads(raw)["id"]
        saw_parallel_ready = False
        for _ in range(25):
            _, rt = http_req(web_port, "GET", "/api/debrid/tasks")
            by_id = {x["id"]: x for x in json.loads(rt)["tasks"]}
            if by_id.get(t6_id, {}).get("state") == "downloading" and by_id.get(t7_id, {}).get("state") in ("cloud", "ready"):
                saw_parallel_ready = True
                break
            time.sleep(0.05)
        t6 = wait_task_done(web_port, t6_id)
        t7 = wait_task_done(web_port, t7_id)
        assert t6["state"] == "completed" and t7["state"] == "completed", (t6, t7)
        assert saw_parallel_ready, "Expected second task to submit/cache in cloud while first task downloads to SSD!"
        assert (Path(dl_default) / "Second.zip").exists()
        print("[PASS] T8: 2-thread worker (parallel cloud submit/poll + FIFO SSD download)")

        # T9: Queue reorder (POST /api/debrid/move up/down)
        for fn in ("Archive.zip", "Second.zip", "Third.zip"):
            p = Path(dl_default) / fn
            if p.exists():
                p.unlink()
        state.slow_cid = "301"
        _, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": dl_default, "source": "https://gofile.io/d/SlowBlocker",
        }).encode())
        b_id = json.loads(raw)["id"]
        for _ in range(30):
            _, rt = http_req(web_port, "GET", "/api/debrid/tasks")
            cur = [x for x in json.loads(rt)["tasks"] if x["id"] == b_id]
            if cur and cur[0]["state"] == "downloading":
                break
            time.sleep(0.05)
        _, r2 = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": dl_default, "source": "https://gofile.io/d/Second",
        }).encode())
        _, r3 = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": dl_default, "source": "https://gofile.io/d/Third",
        }).encode())
        id2, id3 = json.loads(r2)["id"], json.loads(r3)["id"]
        # Wait until both id2 and id3 are in ready queue
        for _ in range(30):
            _, rt = http_req(web_port, "GET", "/api/debrid/tasks")
            by_id = {x["id"]: x for x in json.loads(rt)["tasks"]}
            if by_id.get(id2, {}).get("state") == "ready" and by_id.get(id3, {}).get("state") == "ready":
                break
            time.sleep(0.05)
        assert by_id[id2]["queue_pos"] == 1 and by_id[id3]["queue_pos"] == 2, (by_id.get(id2), by_id.get(id3))
        st, mraw = http_req(web_port, "POST", "/api/debrid/move", json.dumps({"id": id3, "dir": "up"}).encode())
        assert st == 200 and json.loads(mraw)["ok"] is True, mraw
        _, rt = http_req(web_port, "GET", "/api/debrid/tasks")
        by_id = {x["id"]: x for x in json.loads(rt)["tasks"]}
        assert by_id[id3]["queue_pos"] == 1 and by_id[id2]["queue_pos"] == 2, (by_id.get(id2), by_id.get(id3))
        wait_task_done(web_port, b_id)
        wait_task_done(web_port, id2)
        wait_task_done(web_port, id3)
        print("[PASS] T9: Queue reorder (POST /api/debrid/move up/down) verified")

        # T10: Duplicate & already-downloaded detection (active queue, magnet hex/base32, .torrent<->magnet, history, force, delete)
        # 10a: Clear finished list — persistent SSD history (.debrid-history.tsv) must still remember T3/T4/T9
        st, _ = http_req(web_port, "POST", "/api/debrid/cancel", json.dumps({"clear": 1, "scope": "completed"}).encode())
        assert st == 200

        # 10b: Same magnet with uppercase hex + extra tracker -> already_downloaded (Demo.Movie.2026.mkv still on SSD)
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": custom_movies,
            "source": "magnet:?xt=urn:btih:0123456789ABCDEF0123456789ABCDEF01234567&tr=udp://tracker.test:80",
        }).encode())
        assert st == 200, raw
        dj = json.loads(raw)
        assert dj["ok"] is False and dj["error"] == "already_downloaded", dj

        # 10c: Same magnet encoded as 32-char Base32 info-hash -> already_downloaded
        import base64
        b32_hash = base64.b32encode(bytes.fromhex("0123456789abcdef0123456789abcdef01234567")).decode()
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": dl_default,
            "source": f"magnet:?xt=urn:btih:{b32_hash}&dn=DifferentName",
        }).encode())
        dj = json.loads(raw)
        assert dj["ok"] is False and dj["error"] == "already_downloaded", dj

        # 10d: Cross-format .torrent <-> magnet dedup via info-dict SHA-1 (T4 SampleAlbum.torrent)
        t4_info_sha1 = hashlib.sha1(b"d4:name11:SampleAlbume").hexdigest()
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": dl_default,
            "source": f"magnet:?xt=urn:btih:{t4_info_sha1}&dn=SampleAlbum",
        }).encode())
        dj = json.loads(raw)
        assert dj["ok"] is False and dj["error"] == "already_downloaded", dj

        # Re-uploading identical .torrent file -> already_downloaded
        st, raw = http_req(
            web_port, "POST",
            f"/api/debrid/upload?provider=torbox&dest={urllib.parse.quote(dl_default)}&name=SampleAlbum.torrent",
            body=fake_torrent, headers={"Content-Type": "application/octet-stream"},
        )
        dj = json.loads(raw)
        assert dj["ok"] is False and dj["error"] == "already_downloaded", dj

        # 10e: URL normalization (uppercase scheme/host) matches already-downloaded URL from T9
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": dl_default,
            "source": "HTTPS://GOFILE.IO:443/d/Second",
        }).encode())
        dj = json.loads(raw)
        assert dj["ok"] is False and dj["error"] == "already_downloaded", dj

        # 10f: Active queue duplicate rejection (even with force=1)
        (Path(dl_default) / "Archive.zip").unlink()
        state.slow_cid = "301"
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": dl_default,
            "source": "https://gofile.io/d/ActiveDupTest",
        }).encode())
        assert st == 200 and json.loads(raw)["ok"] is True, raw
        act_id = json.loads(raw)["id"]
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": dl_default,
            "source": "HTTPS://GOFILE.IO/d/ActiveDupTest", "force": 1,
        }).encode())
        dj = json.loads(raw)
        assert dj["ok"] is False and dj["error"] == "duplicate_in_queue" and dj["existing_id"] == act_id, dj
        wait_task_done(web_port, act_id)

        # 10g: force=1 overrides already_downloaded
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": custom_movies,
            "source": "magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567",
            "force": 1,
        }).encode())
        assert st == 200 and json.loads(raw)["ok"] is True, raw
        f_id = json.loads(raw)["id"]
        tf = wait_task_done(web_port, f_id)
        assert tf["state"] == "completed", tf

        # 10h: Deleting downloaded file from SSD allows re-add without force AND adopts leftover .part from any task_id
        out_movie.unlink()
        orphan_part = Path(inc_default) / "d999_0_Demo.Movie.2026.mkv.part"
        orphan_part.write_bytes(PAYLOAD_MAGNET[:40960])
        prev_ranges = state.range_requests
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": custom_movies,
            "source": "magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567",
        }).encode())
        assert st == 200 and json.loads(raw)["ok"] is True, raw
        r_id = json.loads(raw)["id"]
        tr_done = wait_task_done(web_port, r_id)
        assert tr_done["state"] == "completed" and out_movie.exists(), tr_done
        assert state.range_requests > prev_ranges, "Expected cross-task_id HTTP Range resume from d999_0_*.part!"
        assert not orphan_part.exists(), "Orphan .part was not adopted!"
        assert hashlib.sha256(out_movie.read_bytes()).hexdigest() == hashlib.sha256(PAYLOAD_MAGNET).hexdigest()
        print("[PASS] T10: Dedup (active queue, magnet hex/base32, .torrent<->magnet, history, force, delete & cross-restart resume) verified")

        # T11: Move task to directory (POST /api/debrid/dest) — traversal check, completed SSD move + history update, mid-download change
        st, raw = http_req(web_port, "POST", "/api/debrid/dest", json.dumps({
            "id": r_id, "dest_dir": "/etc",
        }).encode())
        assert st == 400, raw

        moved_dir = str(data_dir / "Videos" / "Films")
        st, raw = http_req(web_port, "POST", "/api/debrid/dest", json.dumps({
            "id": r_id, "dest_dir": moved_dir,
        }).encode())
        assert st == 200, raw
        mj = json.loads(raw)
        assert mj["ok"] is True and mj["moved"] is True and mj["dest_dir"] == moved_dir, mj
        moved_file = Path(moved_dir) / "Demo.Movie.2026.mkv"
        assert not out_movie.exists() and moved_file.exists()
        assert hashlib.sha256(moved_file.read_bytes()).hexdigest() == hashlib.sha256(PAYLOAD_MAGNET).hexdigest()

        # Dedup history must now point to moved_dir
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": custom_movies,
            "source": "magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567",
        }).encode())
        dj = json.loads(raw)
        assert dj["ok"] is False and dj["error"] == "already_downloaded" and dj["existing_dest"] == moved_dir, dj

        # Mid-download destination change lands in new folder
        (Path(dl_default) / "Archive.zip").unlink()
        state.slow_cid = "301"
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": dl_default,
            "source": "https://gofile.io/d/MoveMidDownload",
        }).encode())
        assert st == 200 and json.loads(raw)["ok"] is True, raw
        md_id = json.loads(raw)["id"]
        for _ in range(30):
            _, rt = http_req(web_port, "GET", "/api/debrid/tasks")
            cur = [x for x in json.loads(rt)["tasks"] if x["id"] == md_id]
            if cur and cur[0]["state"] == "downloading":
                break
            time.sleep(0.05)
        mid_dir = str(data_dir / "Videos" / "Incoming")
        st, raw = http_req(web_port, "POST", "/api/debrid/dest", json.dumps({
            "id": md_id, "dest_dir": mid_dir,
        }).encode())
        assert st == 200 and json.loads(raw)["ok"] is True, raw
        tmd = wait_task_done(web_port, md_id)
        assert tmd["state"] == "completed" and tmd["dest_dir"] == mid_dir, tmd
        assert (Path(mid_dir) / "Archive.zip").exists() and not (Path(dl_default) / "Archive.zip").exists()
        print("[PASS] T11: Move to directory (completed atomic SSD move, history update & mid-download retarget) verified")

        # T12: Indexer search via korra-debridd Torznab listener, proxied through webd
        with conf_file.open("a") as f:
            f.write("DEBRID_SEARCH_INDEXERS=mz|MockZ|torrent|torznab|http://127.0.0.1:%d/torznab\n" % mock_port)
        debrid_proc.send_signal(signal.SIGHUP)
        time.sleep(0.5)
        st, raw = http_req(web_port, "GET", "/api/debrid/search?q=" + urllib.parse.quote("Fixture Movie"))
        assert st == 200, (st, raw[:300])
        xs = raw.decode()
        assert "<item>" in xs and "Fixture &amp; Movie 2026" in xs, xs[:300]
        assert "seeders" in xs and "S:" not in xs
        assert "apikey" not in xs and API_KEY not in xs, "client key leaked into search response"
        # Unauthenticated UI session must not proxy searches
        print("[PASS] T12: /api/debrid/search proxy returns Torznab items, keys hidden")

        # T13: indexer settings through the config API: save, key keep-on-blank, validation, no key leak
        TORZNAB_KEYS.clear()
        ix_line = f"mz|MockZ|torrent|torznab|http://127.0.0.1:{mock_port}/torznab|secret-indexer-key-1"
        st2, raw2 = http_req(web_port, "POST", "/api/debrid/config", json.dumps({"search_indexers": ix_line}).encode())
        assert st2 == 200, (st2, raw2[:300])
        js2 = json.loads(raw2)
        assert js2.get("ok") is True, js2
        srch = js2.get("search") or {}
        assert any(x.get("id") == "mz" and x.get("has_key") is True for x in srch.get("indexers", [])), srch
        assert "secret-indexer-key-1" not in raw2.decode()

        st3, raw3 = http_req(web_port, "GET", "/api/debrid/search?q=" + urllib.parse.quote("Fixture Movie"))
        assert st3 == 200 and b"<item>" in raw3, (st3, raw3[:200])
        assert TORZNAB_KEYS and TORZNAB_KEYS[-1] == "secret-indexer-key-1", TORZNAB_KEYS

        # blank key + same id keeps the stored key
        ix_keep = f"mz|MockZ|torrent|torznab|http://127.0.0.1:{mock_port}/torznab|"
        st4, raw4 = http_req(web_port, "POST", "/api/debrid/config", json.dumps({"search_indexers": ix_keep}).encode())
        assert st4 == 200 and json.loads(raw4).get("ok") is True, (st4, raw4[:200])
        TORZNAB_KEYS.clear()
        st5, raw5 = http_req(web_port, "GET", "/api/debrid/search?q=" + urllib.parse.quote("Fixture Movie"))
        assert st5 == 200 and b"<item>" in raw5, (st5, raw5[:200])
        assert TORZNAB_KEYS and TORZNAB_KEYS[-1] == "secret-indexer-key-1", TORZNAB_KEYS

        # https indexer URLs must be accepted (regression: only http:// was)
        st6b, raw6b = http_req(web_port, "POST", "/api/debrid/config",
                               json.dumps({"search_indexers": "hz|HttpZ|torrent|torznab|https://example.invalid/api"}).encode())
        assert st6b == 200 and json.loads(raw6b).get("ok") is True, (st6b, raw6b[:200])
        st6c, raw6c = http_req(web_port, "POST", "/api/debrid/config",
                               json.dumps({"search_indexers": ix_line}).encode())
        assert st6c == 200, (st6c, raw6c[:200])

        # malformed indexer rejected, config untouched
        st6, raw6 = http_req(web_port, "POST", "/api/debrid/config", json.dumps({"search_indexers": "x|X|torrent|torznab|notaurl"}).encode())
        assert st6 == 400 and b"invalid_indexer" in raw6, (st6, raw6[:200])
        print("[PASS] T13: indexer settings saved via API, key kept on blank, keys never exposed")
        # Probe a single saved or unsaved feed, without updating the config.
        original = conf_file.read_bytes()
        def probe(line):
            code, data = http_req(web_port, 'POST', '/api/debrid/indexer/test',
                                  json.dumps({'indexer':line}).encode())
            assert code == 200 and b'secret-indexer-key' not in data, code
            return json.loads(data)
        assert probe(ix_keep)['ok'] and TORZNAB_KEYS[-1] == 'secret-indexer-key-1'
        assert probe(ix_line.replace('key-1','key-2'))['ok'] and TORZNAB_KEYS[-1] == 'secret-indexer-key-2'
        assert not probe(ix_keep.replace('/torznab','/user/me'))['ok']
        jr = 'jr|JacRed Kinozal|torrent|jacred|https://docs.jacred.stream/trackers/kinozal|'
        assert probe(jr)['error'] == 'cache_not_ready'
        assert probe('jacred|JacRed|torrent|jacred|https://jacred.su/database/latest.tar.zst|')['error'] == 'cache_not_ready'
        for invalid in (jr + 'key', jr.replace('docs.jacred.stream','example.org'), jr.replace('kinozal','../test')):
            code, _ = http_req(web_port, 'POST', '/api/debrid/config', json.dumps({'search_indexers':invalid}).encode())
            assert code == 400
        assert conf_file.read_bytes() == original
        assert 'port' not in json.loads(raw2)['search']
        print('[PASS] T14: single-feed probe, draft, saved key, failure, no side effects')
        local = f'http://127.0.0.1:{mock_port}'
        direct = [f'y|YTS|torrent|yts|{local}|', f'n|Nyaa|torrent|nyaa|{local}/nyaa|']
        code, _ = http_req(web_port, 'POST', '/api/debrid/config', json.dumps({'search_indexers':';'.join(direct)}).encode())
        assert code == 200, code
        assert all(probe(x)['ok'] for x in direct)
        code, data = http_req(web_port, 'GET', '/api/debrid/search?q=Fixture')
        assert code == 200 and b'Fixture Anime' in data and b'Fixture Movie' in data and b'720p' in data
        assert b'urn:btih:' + b'a'*40 in data and b'urn:btih:' + b'b'*40 in data
        print('[PASS] T15: direct YTS and Nyaa search without a Prowlarr service')
        # WebUI filters must narrow the fan-out, not just hide rows on the first page.
        direct.append(f'z|Feed|usenet|newznab|{local}/torznab|')
        code, _ = http_req(web_port, 'POST', '/api/debrid/config', json.dumps({'search_indexers':';'.join(direct)}).encode())
        assert code == 200
        def filtered(args, expected=200):
            status, body = http_req(web_port, 'GET', '/api/debrid/search?q=Fixture&' + args)
            assert status == expected, (args, status)
            return body
        before = len(TORZNAB_KEYS)
        result = filtered('indexer=y&protocol=torrent&cat=2000&minsize=77777&maxsize=77777&minseeds=17&quality=720p')
        assert result.count(b'<item>') == 1 and b'Fixture Movie' in result
        assert b'name="indexerId" value="y"' in result and len(TORZNAB_KEYS) == before
        assert b'Fixture Movie' not in filtered('protocol=torrent&minseeds=18')
        assert b'<item>' not in filtered('indexer=y&maxsize=77776')
        assert b'<item>' not in filtered('indexer=y&quality=1080p')
        assert b'<item>' not in filtered('indexer=y&cat=7000')
        assert b'<item>' not in filtered('indexer=n&minsize=1')
        assert len(TORZNAB_KEYS) == before
        result = filtered('protocol=usenet&cat=2000')
        assert b'Fixture Movie' not in result and b'Fixture Anime' not in result and b'name="protocol" value="usenet"' in result
        assert len(TORZNAB_KEYS) == before + 1
        ordered = filtered('sort=smallest')
        assert 0 < ordered.find(b'Fixture &amp; Movie') < ordered.find(b'Fixture Movie')
        for args in ('minsize=100&maxsize=50', 'minseeds=-1', 'protocol=wrong', 'indexer=y%26cat%3D2000'):
            filtered(args, 400)
        print('[PASS] T16: source, protocol, category, size, resolution and seed filters')
        extra = [
            f'kb|Knaben|torrent|knaben|{local}/knaben|',
            f'tc|Torrents-CSV|torrent|torrentscsv|{local}/tcsv|',
            f'tr|TheRARBG|torrent|therarbg|{local}/trbg|',
        ]
        code, _ = http_req(web_port, 'POST', '/api/debrid/config', json.dumps({'search_indexers': f'bad|Bad|usenet|knaben|{local}/knaben|'}).encode())
        assert code == 400, code
        code, _ = http_req(web_port, 'POST', '/api/debrid/config', json.dumps({'search_indexers': f'bad|Bad|torrent|rats|{local}/rats|'}).encode())
        assert code == 400, code
        code, _ = http_req(web_port, 'POST', '/api/debrid/config', json.dumps({'search_indexers': ';'.join(extra)}).encode())
        assert code == 200, code
        for row in extra:
            assert probe(row)['ok'], row
        code, data = http_req(web_port, 'GET', '/api/debrid/search?q=Fixture')
        assert code == 200, (code, data[:300])
        for needle in (b'Fixture Knaben', b'Fixture TCSV', b'Fixture TRBG',
                       b'urn:btih:' + b'c'*40, b'urn:btih:' + b'd'*40,
                       b'urn:btih:' + b'f'*40):
            assert needle in data, (needle, data[:600])
        print('[PASS] T17: Knaben, Torrents-CSV, and TheRARBG end-to-end')

        # T18: Persistent active queue across SIGTERM restart (HTTP Range resume + queue.tsv 0600 cleanup)
        t18_dir = data_dir / "PersistT18"
        t18_dir.mkdir(parents=True, exist_ok=True)
        for fn in ("Archive.zip", "Second.zip"):
            p_old = t18_dir / fn
            if p_old.exists():
                p_old.unlink()
        state.slow_cid = "301"
        prev_ranges_18 = state.range_requests
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": str(t18_dir), "force": 1,
            "source": "https://gofile.io/d/DemoSlow",
        }).encode())
        assert st == 200, raw
        p1_id = json.loads(raw)["id"]
        st, raw = http_req(web_port, "POST", "/api/debrid/add", json.dumps({
            "provider": "torbox", "dest_dir": str(t18_dir), "force": 1,
            "source": "https://gofile.io/d/Second",
        }).encode())
        assert st == 200, raw
        p2_id = json.loads(raw)["id"]
        saw_dl = False
        for _ in range(50):
            _, rt = http_req(web_port, "GET", "/api/debrid/tasks")
            tmap = {x["id"]: x for x in json.loads(rt)["tasks"]}
            if p1_id in tmap and p2_id in tmap and tmap[p1_id]["state"] == "downloading" and tmap[p2_id]["state"] in ("cloud", "ready"):
                saw_dl = True
                break
            time.sleep(0.05)
        assert saw_dl, "T18 tasks did not reach downloading+cloud/ready before restart"
        debrid_proc.terminate()
        debrid_proc.wait(timeout=5)
        qfile = cfg_dir / "debrid" / "queue.tsv"
        assert qfile.exists(), "queue.tsv missing after graceful SIGTERM!"
        assert stat.S_IMODE(qfile.stat().st_mode) == 0o600, oct(qfile.stat().st_mode)
        qtxt = qfile.read_text()
        assert "DemoSlow" in qtxt and "Second" in qtxt, qtxt
        assert "301" in qtxt and "302" in qtxt, qtxt
        state.slow_cid = None
        if sock_path.exists():
            sock_path.unlink()
        debrid_proc = subprocess.Popen(
            [str(DEBRID_BIN), "--config", str(cfg_dir / "debrid" / "debrid.conf"),
             "--sock", str(sock_path), "--api-base", f"http://127.0.0.1:{mock_port}"],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        for _ in range(40):
            if sock_path.exists():
                break
            time.sleep(0.05)
        assert sock_path.exists(), "restarted korra-debridd socket did not appear"
        r1 = wait_task_done(web_port, p1_id)
        r2 = wait_task_done(web_port, p2_id)
        assert r1["state"] == "completed" and r2["state"] == "completed", (r1, r2)
        assert (t18_dir / "Archive.zip").exists() and hashlib.sha256((t18_dir / "Archive.zip").read_bytes()).hexdigest() == hashlib.sha256(PAYLOAD_WEBDL).hexdigest()
        assert (t18_dir / "Second.zip").exists() and hashlib.sha256((t18_dir / "Second.zip").read_bytes()).hexdigest() == hashlib.sha256(PAYLOAD_WEBDL).hexdigest()
        assert state.range_requests > prev_ranges_18, "Expected HTTP Range resume for DemoSlow after restart!"
        for _ in range(20):
            if not qfile.exists():
                break
            time.sleep(0.05)
        assert not qfile.exists(), "queue.tsv should be removed once queue is empty"
        print("[PASS] T18: Persistent active queue across SIGTERM restart (0600, HTTP Range resume, cleanup)")

        # T19: TorBox delayed Usenet failure reason (>64 B) re-poll & unwrap
        fail_nzb = b'<?xml version="1.0" encoding="UTF-8"?><nzb><file subject="fail_delayed.mkv"/></nzb>'
        st, raw = http_req(
            web_port, "POST",
            f"/api/debrid/upload?provider=torbox&dest={urllib.parse.quote(dl_default)}&name=Incomplete.Release.2026.nzb",
            body=fail_nzb, headers={"Content-Type": "application/octet-stream"},
        )
        assert st == 200 and json.loads(raw)["ok"] is True, raw
        t19_id = json.loads(raw)["id"]
        t19 = wait_task_done(web_port, t19_id, timeout=15)
        expected_err = "Aborted, cannot be completed - https://sabnzbd.org/not-complete"
        assert t19["state"] == "failed" and t19["error"] == expected_err, t19
        assert state.fail_polls.get("209", 0) >= 2, state.fail_polls
        print("[PASS] T19: TorBox delayed Usenet failure reason (>64 B) re-polled & unwrapped")
        print("ALL DEBRID TESTS PASSED")
    finally:
        for p in (webd_proc, debrid_proc):
            if p:
                p.terminate()
                try:
                    p.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    p.kill()
        if mock_srv:
            mock_srv.shutdown()
            mock_srv.server_close()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()

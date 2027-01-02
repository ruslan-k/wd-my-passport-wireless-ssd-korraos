#!/usr/bin/env python3
"""End-to-end tests for KorraOS Video Library, Direct Play, Remux & Subtitles API."""
import http.client
import http.server
import io
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import urllib.parse
import wave

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WEBD_BIN = os.path.join(REPO_ROOT, "src", "korra-webd", "korra-webd")
WEBUI_DIR = os.path.join(REPO_ROOT, "webui")


def find_free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def req(port, method, path, body=None, headers=None, read_limit=None):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=15)
    hdrs = dict(headers or {})
    data = None
    if body is not None:
        if isinstance(body, (dict, list)):
            data = json.dumps(body).encode("utf-8")
            hdrs.setdefault("Content-Type", "application/json")
        elif isinstance(body, str):
            data = body.encode("utf-8")
        else:
            data = body
        hdrs.setdefault("Content-Length", str(len(data)))
    conn.request(method, path, body=data, headers=hdrs)
    resp = conn.getresponse()
    if read_limit is not None:
        raw = resp.read(read_limit)
    else:
        raw = resp.read()
    hdr_map = {k.lower(): v for k, v in resp.getheaders()}
    status = resp.status
    conn.close()
    return status, hdr_map, raw


def has_bin(name):
    return shutil.which(name) is not None


def ffmpeg_has_encoder(enc):
    try:
        out = subprocess.check_output(["ffmpeg", "-hide_banner", "-encoders"], text=True, stderr=subprocess.DEVNULL)
        return any(line.split()[1] == enc for line in out.splitlines() if len(line.split()) >= 2 and line.split()[0].startswith(("V", "A", "S")))
    except Exception:
        return False


def main():
    if not os.path.isfile(WEBD_BIN):
        print(f"ERROR: {WEBD_BIN} not found", file=sys.stderr)
        return 1
    if not has_bin("ffmpeg") or not has_bin("ffprobe"):
        print("SKIP: ffmpeg/ffprobe not installed on host")
        return 0

    with tempfile.TemporaryDirectory(prefix="korra_video_test_") as tmp:
        data_root = os.path.join(tmp, "data")
        cfg_dir = os.path.join(tmp, "cfg")
        videos = os.path.join(data_root, "Videos")
        music = os.path.join(data_root, "Music")
        os.makedirs(videos)
        os.makedirs(music)
        os.makedirs(cfg_dir)

        # Create dummy outside file & symlink escape
        outside_mkv = os.path.join(music, "secret.mkv")
        with open(outside_mkv, "wb") as f:
            f.write(b"NOT_ALLOWED" * 100)
        os.symlink(outside_mkv, os.path.join(videos, "escape.mkv"))

        # Hidden dir & hidden file & non-video file
        os.makedirs(os.path.join(videos, ".hidden_dir"))
        with open(os.path.join(videos, ".hidden.mkv"), "wb") as f:
            f.write(b"HIDDEN")
        with open(os.path.join(videos, "notes.txt"), "w") as f:
            f.write("hello")

        # Show folder with natural sort, sidecar audio folder, Subs folder, poster
        show_dir = os.path.join(videos, "Show")
        snd_dir = os.path.join(show_dir, "Sound rus")
        sub_dir = os.path.join(show_dir, "Subs")
        other_dir = os.path.join(videos, "Other")
        os.makedirs(snd_dir)
        os.makedirs(sub_dir)
        os.makedirs(other_dir)

        # Minimal valid PNG poster (1x1)
        poster_path = os.path.join(show_dir, "poster.png")
        with open(poster_path, "wb") as f:
            f.write(bytes.fromhex(
                "89504e470d0a1a0a0000000d4948445200000001000000010802000000907753de"
                "0000000c4944415408d763f8cfc000000301010018dd8db00000000049454e44ae426082"
            ))

        # BDMV folder layout
        bdmv_stream = os.path.join(videos, "BDMovie", "BDMV", "STREAM")
        bdmv_cert = os.path.join(videos, "BDMovie", "CERTIFICATE")
        os.makedirs(bdmv_stream)
        os.makedirs(bdmv_cert)
        with open(os.path.join(bdmv_stream, "00001.m2ts"), "wb") as f:
            f.write(b"\x47" * 188 * 10)
        with open(os.path.join(bdmv_stream, "00000.m2ts"), "wb") as f:
            f.write(b"\x47" * 188 * 50)

        # External subtitle & audio sidecars
        with open(os.path.join(show_dir, "Ep 2.srt"), "w", encoding="utf-8-sig") as f:
            f.write("1\r\n00:00:00,500 --> 00:00:02,500\r\nHello external\r\n\r\n")
        with open(os.path.join(sub_dir, "Ep 2.vtt"), "w", encoding="utf-8") as f:
            f.write("WEBVTT\n\n00:00:01.000 --> 00:00:03.000\nChild sub\n")
        with open(os.path.join(other_dir, "Other.srt"), "w", encoding="utf-8") as f:
            f.write("1\n00:00:00,500 --> 00:00:01,500\nForbidden sub\n")

        # Generate real tiny test videos via ffmpeg
        srt_src = os.path.join(tmp, "emb.srt")
        with open(srt_src, "w", encoding="utf-8") as f:
            f.write("1\n00:00:01,000 --> 00:00:02,500\nEmbedded One\n\n2\n00:00:05,000 --> 00:00:07,500\nEmbedded Two\n")
        ffmeta = os.path.join(tmp, "chaps.txt")
        with open(ffmeta, "w", encoding="utf-8") as f:
            f.write(";FFMETADATA1\n[CHAPTER]\nTIMEBASE=1/1000\nSTART=0\nEND=4000\ntitle=Intro\n[CHAPTER]\nTIMEBASE=1/1000\nSTART=4000\nEND=8000\ntitle=Main\n")

        ep2_mkv = os.path.join(show_dir, "Ep 2.mkv")
        subprocess.run([
            "ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
            "-f", "lavfi", "-i", "testsrc2=size=160x120:rate=25:duration=8",
            "-f", "lavfi", "-i", "sine=frequency=440:duration=8",
            "-i", srt_src, "-i", ffmeta,
            "-map", "0:v", "-map", "1:a", "-map", "2:s", "-map_metadata", "3",
            "-c:v", "libx264", "-g", "25", "-pix_fmt", "yuv420p",
            "-c:a", "ac3", "-ac", "2",
            "-c:s", "srt",
            "-metadata:s:a:0", "language=eng", "-metadata:s:a:0", "title=Eng AC3",
            "-metadata:s:s:0", "language=eng", "-metadata:s:s:0", "title=Eng Emb",
            ep2_mkv
        ], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

        # Sibling external audio .mka in Sound rus/
        ext_mka = os.path.join(snd_dir, "Ep 2.mka")
        subprocess.run([
            "ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
            "-f", "lavfi", "-i", "sine=frequency=880:duration=8",
            "-c:a", "flac", ext_mka
        ], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

        # Ep 10 (natural sort check: Ep 2 < Ep 10)
        ep10_mp4 = os.path.join(show_dir, "Ep 10.mp4")
        subprocess.run([
            "ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
            "-f", "lavfi", "-i", "testsrc2=size=160x120:rate=25:duration=3",
            "-f", "lavfi", "-i", "sine=frequency=520:duration=3",
            "-c:v", "libx264", "-g", "25", "-pix_fmt", "yuv420p",
            "-c:a", "aac", "-ac", "2", "-movflags", "+faststart",
            ep10_mp4
        ], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

        has_hevc = ffmpeg_has_encoder("libx265")
        hevc_mkv = os.path.join(videos, "hevc_test.mkv")
        if has_hevc:
            subprocess.run([
                "ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
                "-f", "lavfi", "-i", "testsrc2=size=160x120:rate=25:duration=4",
                "-f", "lavfi", "-i", "sine=frequency=330:duration=4",
                "-c:v", "libx265", "-x265-params", "log-level=error:keyint=25",
                "-pix_fmt", "yuv420p10le",
                "-c:a", "flac", hevc_mkv
            ], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

        # Start korra-webd with real auth + loopback mock subs server
        def calc_moviehash(fpath):
            fsize = os.path.getsize(fpath)
            h = fsize
            with open(fpath, "rb") as f:
                chunk = min(fsize, 65536) & ~7
                data = f.read(chunk)
                for i in range(0, len(data) - (len(data) % 8), 8):
                    h = (h + struct.unpack_from("<Q", data, i)[0]) & 0xFFFFFFFFFFFFFFFF
                if fsize >= 65536:
                    f.seek(fsize - 65536)
                    data2 = f.read(65536)
                    for i in range(0, len(data2) - (len(data2) % 8), 8):
                        h = (h + struct.unpack_from("<Q", data2, i)[0]) & 0xFFFFFFFFFFFFFFFF
            return f"{h:016x}"

        # Synthetic MPEG4 (XviD) + AC3 AVI for wasm_legacy probe test
        legacy_avi = os.path.join(videos, "LegacyTest.avi")
        subprocess.run([
            "ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
            "-f", "lavfi", "-i", "testsrc2=size=160x120:rate=25:duration=4",
            "-f", "lavfi", "-i", "sine=frequency=440:duration=4",
            "-c:v", "mpeg4", "-vtag", "XVID", "-q:v", "6",
            "-c:a", "ac3", "-ac", "2", legacy_avi
        ], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        legacy_hash = calc_moviehash(legacy_avi)

        # Synthetic irregular speech-like burst clip (600s, tiny 64x48@1fps video + 1kHz bursts)
        # Enables testing both constant offset (+4.2s) and FPS drift (23.976 -> 25.000) recovery.
        burst_defs = [
            (18.0, 2.5), (29.0, 3.0), (41.0, 1.8), (52.0, 3.2), (65.0, 2.2), (79.0, 2.8),
            (130.0, 2.6), (144.0, 3.1), (158.0, 2.0), (171.0, 2.9), (186.0, 2.4), (201.0, 3.0),
            (255.0, 2.3), (269.0, 3.4), (284.0, 1.9), (298.0, 2.7), (313.0, 2.5), (328.0, 3.1),
            (380.0, 2.8), (395.0, 2.2), (410.0, 3.3), (426.0, 2.1), (441.0, 2.9), (456.0, 2.4),
            (500.0, 2.5), (514.0, 3.2), (529.0, 2.0), (543.0, 2.8), (558.0, 2.6), (573.0, 3.0),
        ]
        sync_dur = 600.0
        sync_wav = os.path.join(tmp, "sync.wav")
        sr = 16000
        with wave.open(sync_wav, "wb") as wf:
            wf.setnchannels(1)
            wf.setsampwidth(2)
            wf.setframerate(sr)
            import math
            # Precompute 1s of 1 kHz tone
            tone_1s = b"".join(struct.pack("<h", int(18000 * math.sin(2 * math.pi * 1000.0 * i / sr))) for i in range(sr))
            sil_1s = b"\x00\x00" * sr
            cur = 0
            total_s = int(sync_dur * sr)
            for bs, bd in burst_defs:
                s0 = int(bs * sr)
                s1 = min(total_s, int((bs + bd) * sr))
                while cur < s0:
                    step = min(sr, s0 - cur)
                    wf.writeframesraw(sil_1s[:step * 2])
                    cur += step
                while cur < s1:
                    step = min(sr, s1 - cur)
                    wf.writeframesraw(tone_1s[:step * 2])
                    cur += step
            while cur < total_s:
                step = min(sr, total_s - cur)
                wf.writeframesraw(sil_1s[:step * 2])
                cur += step

        sync_mp4 = os.path.join(videos, "SyncTest.mp4")
        subprocess.run([
            "ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
            "-f", "lavfi", "-i", f"color=c=black:s=64x48:r=1:d={int(sync_dur)}",
            "-i", sync_wav,
            "-c:v", "libx264", "-preset", "ultrafast", "-g", "10", "-pix_fmt", "yuv420p",
            "-c:a", "aac", "-ac", "1", "-b:a", "32k", "-shortest", sync_mp4
        ], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

        def fmt_srt_t(t):
            ms = max(0, int(round(t * 1000.0)))
            h, ms = divmod(ms, 3600000)
            m, ms = divmod(ms, 60000)
            s, ms = divmod(ms, 1000)
            return f"{h:02d}:{m:02d}:{s:02d},{ms:03d}"

        shift_srt = os.path.join(videos, "SyncTest.shift.srt")
        with open(shift_srt, "w", encoding="utf-8") as f:
            for idx, (bs, bd) in enumerate(burst_defs, 1):
                f.write(f"{idx}\n{fmt_srt_t(bs - 4.2)} --> {fmt_srt_t(bs + bd - 4.2)}\nLine {idx}\n\n")

        fps_ratio = 25.0 / 23.976024
        drift_srt = os.path.join(videos, "SyncTest.drift.srt")
        with open(drift_srt, "w", encoding="utf-8") as f:
            for idx, (bs, bd) in enumerate(burst_defs, 1):
                # Subtitles timed for 25fps while audio plays at 23.976fps speed: true = sub * fps_ratio + 2.0
                f.write(f"{idx}\n{fmt_srt_t((bs - 2.0) / fps_ratio)} --> {fmt_srt_t((bs + bd - 2.0) / fps_ratio)}\nDrift {idx}\n\n")

        # PAL 25fps -> 23.976fps + large +45.0s constant offset + bogus SDH noise cues (total lag +45..+70s)
        pal_off_srt = os.path.join(videos, "SyncTest.pal_off.srt")
        with open(pal_off_srt, "w", encoding="utf-8") as f:
            cno = 1
            for bs, bd in burst_defs:
                if bs >= 48.0:
                    f.write(f"{cno}\n{fmt_srt_t((bs - 45.0) / fps_ratio)} --> {fmt_srt_t((bs + bd - 45.0) / fps_ratio)}\nSpeech {cno}\n\n")
                    cno += 1
                    f.write(f"{cno}\n{fmt_srt_t((bs - 45.0) / fps_ratio + 4.5)} --> {fmt_srt_t((bs - 45.0) / fps_ratio + 6.5)}\n(Footsteps)\n\n")
                    cno += 1
                    f.write(f"{cno}\n{fmt_srt_t((bs - 45.0) / fps_ratio + 8.0)} --> {fmt_srt_t((bs - 45.0) / fps_ratio + 9.5)}\n[Heavy Metal] ♪\n\n")
                    cno += 1

        # Loopback mock server for OpenSubtitles.com REST v1 + Stremio Cinemeta/v3
        mock_state = {"login_calls": 0, "dl_calls": 0, "os_search_hdrs": {}, "os_dl_hdrs": {}, "base": ""}
        class MockSubsHandler(http.server.BaseHTTPRequestHandler):
            def log_message(self, fmt, *args):
                pass
            def _send_json(self, code, obj):
                raw = json.dumps(obj).encode("utf-8")
                self.send_response(code)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)
            def do_POST(self):
                ln = int(self.headers.get("Content-Length", "0"))
                body = json.loads(self.rfile.read(ln).decode("utf-8") or "{}")
                if self.path == "/api/v1/login":
                    mock_state["login_calls"] += 1
                    assert body.get("username") == "testuser" and body.get("password") == "secretpw"
                    self._send_json(200, {"token": "mock-jwt-token-123"})
                elif self.path == "/api/v1/download":
                    mock_state["dl_calls"] += 1
                    mock_state["os_dl_hdrs"] = dict(self.headers)
                    assert body.get("file_id") == 998877
                    self._send_json(200, {"link": mock_state["base"] + "/dl/mock_os.srt", "remaining": 19})
                else:
                    self._send_json(404, {"error": "not_found"})
            def do_GET(self):
                if self.path.startswith("/api/v1/subtitles"):
                    mock_state["os_search_hdrs"] = dict(self.headers)
                    self._send_json(200, {"data": [{
                        "attributes": {
                            "language": "en",
                            "release": "LegacyTest.XviD-TEST",
                            "fps": 25.0,
                            "ratings": 9.5,
                            "download_count": 1234,
                            "moviehash_match": legacy_hash in self.path,
                            "hearing_impaired": False,
                            "files": [{"file_id": 998877, "file_name": "LegacyTest.en.srt"}]
                        }
                    }]})
                elif self.path == "/dl/mock_os.srt":
                    srt = b"1\n00:00:00,500 --> 00:00:02,500\nMock OpenSubtitles Line\n"
                    self.send_response(200)
                    self.send_header("Content-Type", "text/plain")
                    self.send_header("Content-Length", str(len(srt)))
                    self.end_headers()
                    self.wfile.write(srt)
                elif self.path == "/dl/mock_os_crlf.srt":
                    srt = b"\xef\xbb\xbf1\r\n00:00:00,500 --> 00:00:02,500\r\nMock OpenSubtitles Line\r\n"
                    self.send_response(200)
                    self.send_header("Content-Type", "text/plain")
                    self.send_header("Content-Length", str(len(srt)))
                    self.end_headers()
                    self.wfile.write(srt)
                elif self.path.startswith("/catalog/movie/top/search="):
                    self._send_json(200, {"metas": [{"imdb_id": "tt0123456", "name": "LegacyTest"}]})
                elif self.path.startswith("/subtitles/movie/tt0123456"):
                    self._send_json(200, {"subtitles": [{
                        "url": mock_state["base"] + "/dl/mock_stremio.srt",
                        "lang": "eng",
                        "movieReleaseName": "LegacyTest.Stremio",
                        "subtitleFileName": "stremio.srt",
                        "fpsMilli": 25000
                    }]})
                elif self.path == "/dl/mock_stremio.srt":
                    srt = b"1\n00:00:00,200 --> 00:00:02,000\nMock Stremio Line\n"
                    self.send_response(200)
                    self.send_header("Content-Type", "text/plain")
                    self.send_header("Content-Length", str(len(srt)))
                    self.end_headers()
                    self.wfile.write(srt)
                else:
                    self._send_json(404, {"error": "not_found"})

        mock_srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), MockSubsHandler)
        mock_port = mock_srv.server_address[1]
        mock_state["base"] = f"http://127.0.0.1:{mock_port}"
        mock_thr = threading.Thread(target=mock_srv.serve_forever, daemon=True)
        mock_thr.start()

        env = os.environ.copy()
        env["KORRA_SUBS_API_BASE"] = mock_state["base"]

        port = find_free_port()
        proc = subprocess.Popen([
            WEBD_BIN, "--port", str(port), "--tls-port", "0",
            "--web-root", WEBUI_DIR, "--data-root", data_root, "--cfg-dir", cfg_dir
        ], stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)

        try:
            for _ in range(50):
                try:
                    st, _, _ = req(port, "GET", "/api/auth/status")
                    if st == 200:
                        break
                except OSError:
                    time.sleep(0.05)

            # 0. CSP includes media-src 'self' blob: and nav tab renamed to Videos
            st, hdrs, idx_html = req(port, "GET", "/")
            assert st == 200, st
            assert "media-src 'self' blob:" in hdrs.get("content-security-policy", ""), hdrs
            assert b">Videos<" in idx_html, "Expected nav tab label Videos"

            # 1. Unauthenticated access blocked (401)
            for p in ["/api/video/list", "/api/video/probe?path=Show/Ep%202.mkv", "/api/video/direct?path=Show/Ep%202.mkv"]:
                st, _, _ = req(port, "GET", p)
                assert st == 401, (p, st)

            # Login with default admin password (fresh cfg_dir)
            st, hdrs, body = req(port, "POST", "/api/auth/login", {"username": "admin", "password": "korra"})
            assert st == 200, (st, body)
            cookie = hdrs["set-cookie"].split(";")[0]
            auth = {"Cookie": cookie}

            # 2. Strict ~/Videos jail tests
            bad_paths = [
                "../Music/secret.mkv",
                "escape.mkv",
                ".hidden.mkv",
                ".hidden_dir/x.mkv",
                "notes.txt",
            ]
            for bp in bad_paths:
                q = urllib.parse.quote(bp)
                st, _, _ = req(port, "GET", f"/api/video/probe?path={q}", headers=auth)
                assert st in (400, 403, 404), (bp, st)
                st, _, _ = req(port, "GET", f"/api/video/direct?path={q}", headers=auth)
                assert st in (400, 403, 404), (bp, st)
            st, _, _ = req(port, "GET", "/api/video/list?dir=../Music", headers=auth)
            assert st in (400, 403, 404), st

            # 3. Root listing: Show & BDMovie visible, .hidden_dir & pure-sidecar folders hidden
            st, _, body = req(port, "GET", "/api/video/list", headers=auth)
            assert st == 200, (st, body)
            root_j = json.loads(body)
            assert root_j["ok"] and root_j["exists"] and root_j["ffmpeg_available"]
            fnames = [f["name"] for f in root_j["folders"]]
            assert "Show" in fnames and "BDMovie" in fnames, fnames
            assert ".hidden_dir" not in fnames and "Other" not in fnames, fnames
            show_f = [f for f in root_j["folders"] if f["name"] == "Show"][0]
            assert show_f["video_count"] == 2 and show_f["poster"] == "Show/poster.png", show_f

            # Poster serving
            st, hdrs, pbody = req(port, "GET", "/api/video/poster?path=Show/poster.png", headers=auth)
            assert st == 200 and hdrs.get("content-type") == "image/png" and len(pbody) > 20, (st, hdrs)

            # BDMV surfacing: picks largest m2ts (00000.m2ts)
            st, _, body = req(port, "GET", "/api/video/list?dir=BDMovie", headers=auth)
            bd_j = json.loads(body)
            assert len(bd_j["items"]) == 1 and bd_j["items"][0]["bdmv"] is True
            assert bd_j["items"][0]["path"] == "BDMovie/BDMV/STREAM/00000.m2ts", bd_j

            # Show listing: Sound rus / Subs hidden; Ep 2 sorted before Ep 10!
            st, _, body = req(port, "GET", "/api/video/list?dir=Show", headers=auth)
            sh_j = json.loads(body)
            assert len(sh_j["folders"]) == 0, sh_j["folders"]
            item_names = [i["name"] for i in sh_j["items"]]
            assert item_names == ["Ep 2.mkv", "Ep 10.mp4"], item_names

            # Search filter
            st, _, body = req(port, "GET", "/api/video/list?q=ep%2010", headers=auth)
            sq_j = json.loads(body)
            assert [i["name"] for i in sq_j["items"]] == ["Ep 10.mp4"], sq_j

            # 4. Probe MKV (H.264 + AC3 + embedded SRT + chapters + external .srt/.vtt/.mka)
            st, _, body = req(port, "GET", "/api/video/probe?path=Show/Ep%202.mkv", headers=auth)
            assert st == 200, (st, body)
            pr = json.loads(body)
            assert pr["ok"] and pr["probed"] and pr["direct_play_possible"] is False, pr
            assert pr["video"]["codec"] == "h264" and pr["video"]["width"] == 160 and pr["video"]["height"] == 120
            assert pr["video"]["codec_string"].startswith("avc1."), pr["video"]
            assert len(pr["audio"]) == 2, pr["audio"]
            assert pr["audio"][0]["codec"] == "ac3" and pr["audio"][0]["can_copy"] is False
            assert pr["audio"][1]["external"] == "Show/Sound rus/Ep 2.mka", pr["audio"]
            assert len(pr["subtitles"]) == 3, pr["subtitles"]
            sub_exts = {s["external"] for s in pr["subtitles"]}
            assert "" in sub_exts and "Show/Ep 2.srt" in sub_exts and "Show/Subs/Ep 2.vtt" in sub_exts, sub_exts
            assert len(pr["chapters"]) == 2 and pr["chapters"][1]["title"] == "Main", pr["chapters"]

            # Probe MP4 (direct_play_possible: True)
            st, _, body = req(port, "GET", "/api/video/probe?path=Show/Ep%2010.mp4", headers=auth)
            pr_mp4 = json.loads(body)
            assert pr_mp4["direct_play_possible"] is True, pr_mp4

            # 5. Direct Play HEAD + Range 206
            st, hdrs, body = req(port, "HEAD", "/api/video/direct?path=Show/Ep%2010.mp4", headers=auth)
            assert st == 200 and hdrs.get("accept-ranges") == "bytes" and int(hdrs["content-length"]) > 1000 and body == b"", (st, hdrs)
            st, hdrs, body = req(port, "GET", "/api/video/direct?path=Show/Ep%2010.mp4", headers={**auth, "Range": "bytes=0-127"})
            assert st == 206 and len(body) == 128 and hdrs.get("content-range", "").startswith("bytes 0-127/"), (st, hdrs)

            # 6. Remux stream (MKV -> fMP4 + seek + external audio .mka + exact 2 streams, no bin_data)
            st, hdrs, body = req(port, "GET", "/api/video/stream?path=Show/Ep%202.mkv&t=4&a=0", headers=auth)
            assert st == 200 and hdrs.get("content-type") == "video/mp4", (st, hdrs)
            assert hdrs.get("accept-ranges") == "none" and hdrs.get("transfer-encoding") == "chunked", hdrs
            assert b"ftyp" in body[:64] and b"moov" in body[:4096] and b"moof" in body, len(body)
            rmx_path = os.path.join(tmp, "remux_check.mp4")
            with open(rmx_path, "wb") as rf:
                rf.write(body)
            pr_rmx = json.loads(subprocess.check_output(
                ["ffprobe", "-v", "error", "-print_format", "json", "-show_streams", rmx_path], text=True
            ))
            rmx_types = sorted(s["codec_type"] for s in pr_rmx["streams"])
            assert rmx_types == ["audio", "video"], f"Expected exactly [audio, video], got {pr_rmx['streams']}"

            # External .mka mux (also verify flac copy on direct FLAC MKV)
            st, hdrs, body = req(port, "GET", "/api/video/stream?path=Show/Ep%202.mkv&t=2&ext_a=Show/Sound%20rus/Ep%202.mka", headers=auth)
            assert st == 200 and b"ftyp" in body[:64] and b"moof" in body, (st, len(body))

            flac_mkv = os.path.join(videos, "flac_test.mkv")
            subprocess.run([
                "ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
                "-f", "lavfi", "-i", "testsrc2=size=160x120:rate=25:duration=3",
                "-f", "lavfi", "-i", "sine=frequency=440:duration=3",
                "-c:v", "libx264", "-g", "25", "-pix_fmt", "yuv420p",
                "-c:a", "flac", "-ac", "2", flac_mkv
            ], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            st, _, fp_body = req(port, "GET", "/api/video/probe?path=flac_test.mkv", headers=auth)
            fpr = json.loads(fp_body)
            assert st == 200 and fpr["audio"][0]["codec"] == "flac" and fpr["audio"][0]["can_copy"] is True, fpr
            st, _, fc_body = req(port, "GET", "/api/video/stream?path=flac_test.mkv&t=0&a=0&acopy=1", headers=auth)
            assert st == 200 and b"fLaC" in fc_body[:4096], (st, len(fc_body))
            flac_out = os.path.join(tmp, "flac_remux.mp4")
            with open(flac_out, "wb") as ff:
                ff.write(fc_body)
            pr_fl = json.loads(subprocess.check_output(
                ["ffprobe", "-v", "error", "-print_format", "json", "-show_streams", flac_out], text=True
            ))
            assert [(s["codec_type"], s["codec_name"]) for s in pr_fl["streams"]] == [("video", "h264"), ("audio", "flac")], pr_fl["streams"]

            # HEVC hvc1 tag check
            if has_hevc:
                st, _, pbody = req(port, "GET", "/api/video/probe?path=hevc_test.mkv", headers=auth)
                hpr = json.loads(pbody)
                assert hpr["video"]["codec"] == "hevc" and hpr["video"]["bit_depth"] == 10, hpr
                assert hpr["video"]["codec_string"].startswith("hvc1."), hpr["video"]
                st, _, body = req(port, "GET", "/api/video/stream?path=hevc_test.mkv&t=0&a=0&hevc=1", headers=auth)
                assert st == 200 and b"hvc1" in body[:4096], (st, len(body))

            # 6b. B-frame pyramid remux & mid-GOP seek alignment (0 video/audio DTS gaps, X-Video-Start)
            bframe_cases = [
                ("bf_h264.mkv", "libx264", ["-bf", "3", "-x264-params", "b-pyramid=normal", "-g", "48", "-keyint_min", "48", "-sc_threshold", "0", "-pix_fmt", "yuv420p"], ""),
            ]
            if has_hevc:
                bframe_cases.append(
                    ("bf_hevc10.mkv", "libx265", ["-x265-params", "log-level=error:keyint=48:min-keyint=48:scenecut=0:bframes=4:b-pyramid=1", "-pix_fmt", "yuv420p10le"], "&hevc=1")
                )
            for fname, vcodec, vargs, qextra in bframe_cases:
                fpath = os.path.join(videos, fname)
                subprocess.run([
                    "ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
                    "-f", "lavfi", "-i", "testsrc2=size=160x120:rate=24000/1001:duration=10",
                    "-f", "lavfi", "-i", "sine=frequency=440:duration=10",
                    "-c:v", vcodec, *vargs,
                    "-c:a", "ac3", "-ac", "2", fpath
                ], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                st, hdrs, body = req(port, "GET", f"/api/video/stream?path={fname}&t=3.50&a=0&acopy=0{qextra}", headers=auth)
                assert st == 200, (fname, st)
                xvs = hdrs.get("x-video-start")
                assert xvs is not None, (fname, hdrs)
                xvs_f = float(xvs)
                assert 1.5 <= xvs_f <= 3.55, (fname, xvs_f)
                assert body.count(b"moof") >= 5, (fname, "expected sub-GOP 1s fragments, got moof count:", body.count(b"moof"))
                bf_out = os.path.join(tmp, f"out_{fname}.mp4")
                with open(bf_out, "wb") as bf:
                    bf.write(body)
                pkt_lines = subprocess.check_output([
                    "ffprobe", "-v", "error",
                    "-show_entries", "packet=codec_type,pts_time,dts_time",
                    "-of", "csv=p=0", bf_out
                ], text=True).splitlines()
                v_pts, v_dts, a_dts = [], [], []
                for ln in pkt_lines:
                    parts = ln.split(",")
                    if len(parts) < 3:
                        continue
                    try:
                        pt_f, dt_f = float(parts[1]), float(parts[2])
                    except ValueError:
                        continue
                    if parts[0] == "video":
                        v_pts.append(pt_f)
                        v_dts.append(dt_f)
                    elif parts[0] == "audio":
                        a_dts.append(dt_f)
                assert len(v_dts) >= 100, (fname, len(v_dts))
                v_gaps = [(v_dts[i - 1], v_dts[i]) for i in range(1, len(v_dts)) if v_dts[i] < v_dts[i - 1] or v_dts[i] - v_dts[i - 1] >= 0.09]
                assert not v_gaps, (fname, "video DTS gaps:", v_gaps[:5])
                cts_nonzero = sum(1 for p_, d_ in zip(v_pts, v_dts) if abs(p_ - d_) > 1e-4)
                assert cts_nonzero > 0, (fname, "expected non-zero B-frame CTS offsets")
                assert len(a_dts) >= 150, (fname, len(a_dts))
                a_gaps = [(a_dts[i - 1], a_dts[i]) for i in range(1, len(a_dts)) if a_dts[i] < a_dts[i - 1] or a_dts[i] - a_dts[i - 1] >= 0.09]
                assert not a_gaps, (fname, "audio DTS gaps:", a_gaps[:5])

            # 7. Subtitles: pure-C SRT -> WEBVTT, child VTT, embedded MKV stream + -ss -copyts + sub-cache
            st, hdrs, body = req(port, "GET", "/api/video/subtitle?ext=Show/Ep%202.srt", headers=auth)
            txt = body.decode("utf-8")
            assert st == 200 and txt.startswith("WEBVTT") and "00:00:00.500 --> 00:00:02.500" in txt and "Hello external" in txt, txt

            emb_idx = [s["stream_idx"] for s in pr["subtitles"] if not s["external"]][0]
            st, _, body = req(port, "GET", f"/api/video/subtitle?path=Show/Ep%202.mkv&s={emb_idx}&t=4", headers=auth)
            txt_seek = body.decode("utf-8")
            assert st == 200 and "Embedded Two" in txt_seek and "00:05.000" in txt_seek, txt_seek

            # Full extract populates sub-cache
            st, _, body = req(port, "GET", f"/api/video/subtitle?path=Show/Ep%202.mkv&s={emb_idx}&t=0", headers=auth)
            assert st == 200 and b"Embedded One" in body and b"Embedded Two" in body, body
            sc_dir = os.path.join(data_root, ".korraos", "video", "sub-cache")
            for _ in range(40):
                if os.path.isdir(sc_dir) and len(os.listdir(sc_dir)) == 1:
                    break
                time.sleep(0.05)
            assert os.path.isdir(sc_dir) and len(os.listdir(sc_dir)) == 1, os.listdir(sc_dir) if os.path.isdir(sc_dir) else []
            # Cache hit serves instantly
            st, _, body2 = req(port, "GET", f"/api/video/subtitle?path=Show/Ep%202.mkv&s={emb_idx}&t=0", headers=auth)
            assert st == 200 and body2 == body, (st, len(body2))

            # 8. Resume state + Continue Watching + per-video track/sync prefs + global sub_style
            st, _, body = req(port, "POST", "/api/video/state", {
                "path": "Show/Ep 2.mkv", "pos": 120.5, "dur": 1200.0,
                "aud": "a1", "sub": "s0", "sub_off": -0.4
            }, headers=auth)
            assert st == 200, (st, body)
            st, _, body = req(port, "GET", "/api/video/list", headers=auth)
            cw = json.loads(body)["continue_watching"]
            assert len(cw) == 1 and cw[0]["path"] == "Show/Ep 2.mkv" and abs(cw[0]["pos"] - 120.5) < 0.01, cw
            st, _, body = req(port, "GET", "/api/video/probe?path=Show/Ep%202.mkv", headers=auth)
            pr_res = json.loads(body)["resume"]
            assert pr_res["aud"] == "a1" and pr_res["sub"] == "s0" and abs(pr_res["sub_off"] - (-0.4)) < 0.01, pr_res
            # Clear Continue Watching: pos -> 0 removes from strip, while track/sync prefs persist!
            st, _, _ = req(port, "POST", "/api/video/state", {"path": "Show/Ep 2.mkv", "pos": 0, "dur": 1200.0}, headers=auth)
            assert st == 200
            st, _, body = req(port, "GET", "/api/video/list", headers=auth)
            assert json.loads(body)["continue_watching"] == []
            st, _, body = req(port, "GET", "/api/video/probe?path=Show/Ep%202.mkv", headers=auth)
            pr_res2 = json.loads(body)["resume"]
            assert pr_res2["aud"] == "a1" and pr_res2["sub"] == "s0" and abs(pr_res2["sub_off"] - (-0.4)) < 0.01, pr_res2

            # Global subtitle appearance style (shared across all videos, excludes sub_off)
            st, _, body = req(port, "POST", "/api/video/sub-style", {
                "sz": 30, "pos": 14, "col": "#FFE066", "ow": 3, "oc": "#111111",
                "bo": 70, "bc": "#112233", "pad": 12, "b": 0, "f": "rubik", "sub_off": 9.9
            }, headers=auth)
            assert st == 200, (st, body)
            ssj = json.loads(body)
            assert ssj["ok"] and ssj["sub_style"]["col"] == "#ffe066" and ssj["sub_style"]["f"] == "rubik" and "sub_off" not in ssj["sub_style"], ssj
            for vp in ("Show/Ep%202.mkv", "Show/Ep%2010.mp4"):
                st, _, body = req(port, "GET", f"/api/video/probe?path={vp}", headers=auth)
                pj = json.loads(body)
                assert pj["sub_style"] == ssj["sub_style"], (vp, pj.get("sub_style"))
                if "Ep%2010" in vp:
                    assert abs(pj["resume"]["sub_off"]) < 0.01 and pj["resume"]["aud"] == "", pj["resume"]

            # Invalid font key sanitizes safely to "sans"
            st, _, body = req(port, "POST", "/api/video/sub-style", {
                "sz": 22, "f": "bad;font()"
            }, headers=auth)
            assert st == 200, (st, body)
            assert json.loads(body)["sub_style"]["f"] == "sans", body

            # Static self-hosted subtitle fonts served with correct MIME & WOFF2 magic
            st, hdrs, fcss = req(port, "GET", "/fonts/sub.css")
            assert st == 200 and "text/css" in hdrs.get("content-type", "") and b"KorraRubik" in fcss, (st, hdrs)
            st, hdrs, fbin = req(port, "GET", "/fonts/rubik-cyr.woff2")
            assert st == 200 and "font/woff2" in hdrs.get("content-type", "") and fbin[:4] == b"wOF2", (st, hdrs, fbin[:4])

            # 9. Single active PID & POST /api/video/stop
            def hold_stream(out_list):
                try:
                    c = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
                    c.request("GET", "/api/video/stream?path=Show/Ep%202.mkv&t=0&a=0", headers=auth)
                    r = c.getresponse()
                    out_list.append(r.read(64))
                    c.close()
                except Exception:
                    pass
            res = []
            t1 = threading.Thread(target=hold_stream, args=(res,))
            t1.start()
            time.sleep(0.15)
            st, _, body = req(port, "POST", "/api/video/stop", headers=auth)
            assert st == 200 and json.loads(body)["ok"], (st, body)
            t1.join(timeout=3)

            # 10. Single-file play token + M3U + logout invalidation
            st, _, body = req(port, "POST", "/api/video/token", {"path": "Show/Ep 2.mkv"}, headers=auth)
            assert st == 200, (st, body)
            tj = json.loads(body)
            tok = tj["token"]
            assert len(tok) == 48
            # Exact file works without cookie
            st, _, _ = req(port, "HEAD", f"/api/video/direct?path=Show/Ep%202.mkv&tok={tok}")
            assert st == 200, st
            st, hdrs, body = req(port, "GET", f"/api/video/direct?path=Show/Ep%202.mkv&tok={tok}", headers={"Range": "bytes=0-31"})
            assert st == 206 and len(body) == 32, st
            # Same-dir & child-dir subtitle allowed with token; unrelated dir rejected!
            st, _, _ = req(port, "GET", f"/api/video/subtitle?ext=Show/Ep%202.srt&tok={tok}")
            assert st == 200, st
            st, _, _ = req(port, "GET", f"/api/video/subtitle?ext=Show/Subs/Ep%202.vtt&tok={tok}")
            assert st == 200, st
            st, _, _ = req(port, "GET", f"/api/video/subtitle?ext=Other/Other.srt&tok={tok}")
            assert st == 401, st
            # Different video rejected!
            st, _, _ = req(port, "GET", f"/api/video/direct?path=Show/Ep%2010.mp4&tok={tok}")
            assert st == 401, st
            # M3U playlist valid
            st, hdrs, m3u = req(port, "GET", f"/api/video/playlist.m3u?path=Show/Ep%202.mkv&tok={tok}")
            m3u_s = m3u.decode("utf-8")
            assert st == 200 and m3u_s.startswith("#EXTM3U") and tok in m3u_s, m3u_s
            # 11. Legacy codec WASM probe + CSP wasm-unsafe-eval + .wasm MIME
            st, ihdrs, _ = req(port, "GET", "/")
            assert st == 200 and "'wasm-unsafe-eval'" in ihdrs.get("content-security-policy", ""), ihdrs
            st, whdrs, wbin = req(port, "GET", "/video/legacy-dec.wasm")
            assert st == 200 and "application/wasm" in whdrs.get("content-type", "") and wbin[:4] == b"\x00asm", (st, whdrs, wbin[:4])

            st, _, body = req(port, "GET", "/api/video/probe?path=LegacyTest.avi", headers=auth)
            assert st == 200, (st, body)
            lp = json.loads(body)
            assert lp["video"]["wasm_legacy"] is True, lp
            assert not lp["video"].get("browser_warn"), lp
            assert lp["video"]["codec"] == "mpeg4", lp

            # 12. Online subtitles: Stremio auto-fallback, OS REST v1, 0600 masking, backup exclusion, SSRF block
            st, _, body = req(port, "GET", "/api/video/subs-cfg", headers=auth)
            assert st == 200 and json.loads(body)["has_api_key"] is False, (st, body)

            # With no API key + provider=auto, searches fall back to Stremio Cinemeta/v3
            st, _, body = req(port, "POST", "/api/video/subs-search", {
                "path": "LegacyTest.avi", "query": "LegacyTest", "langs": "en"
            }, headers=auth)
            assert st == 200, (st, body)
            ssj = json.loads(body)
            assert ssj["ok"] and ssj["provider"] == "stremio" and len(ssj["items"]) == 1, ssj
            assert ssj["imdb_id"] == "tt0123456" and len(ssj.get("matches", [])) >= 1, ssj
            assert ssj["hash"] == legacy_hash, (ssj["hash"], legacy_hash)

            # Configure OpenSubtitles.com REST v1 credentials (0600, masked in GET)
            st, _, body = req(port, "POST", "/api/video/subs-cfg", {
                "provider": "auto", "api_key": "test-os-key-999",
                "username": "testuser", "password": "secretpw", "langs": "en,ru"
            }, headers=auth)
            assert st == 200, (st, body)
            assert b"test-os-key-999" not in body and b"secretpw" not in body, body
            sc = json.loads(body)
            assert sc["has_api_key"] is True and sc["has_password"] is True and sc["username"] == "testuser", sc
            sub_conf = os.path.join(cfg_dir, "video", "subtitles.conf")
            assert (os.stat(sub_conf).st_mode & 0o777) == 0o600, oct(os.stat(sub_conf).st_mode)

            # Ensure subtitles.conf is excluded from /api/system/backup
            st, _, bk_raw = req(port, "GET", "/api/system/backup", headers=auth)
            if st == 200 and bk_raw[:2] == b"\x1f\x8b":
                with tarfile.open(fileobj=io.BytesIO(bk_raw), mode="r:gz") as tf:
                    names = tf.getnames()
                    assert not any("subtitles.conf" in n for n in names), names

            # Search OpenSubtitles.com REST v1 (verifies Api-Key + JWT login + moviehash_match)
            st, _, body = req(port, "POST", "/api/video/subs-search", {
                "path": "LegacyTest.avi", "query": "LegacyTest", "langs": "en"
            }, headers=auth)
            assert st == 200, (st, body)
            osj = json.loads(body)
            assert osj["ok"] and osj["provider"] == "opensubtitles" and osj["items"][0]["hash_match"] is True, osj
            assert mock_state["login_calls"] == 1
            assert mock_state["os_search_hdrs"].get("Api-Key") == "test-os-key-999"
            assert mock_state["os_search_hdrs"].get("Authorization") == "Bearer mock-jwt-token-123"

            # Download OpenSubtitles subtitle beside video + invalidates probe cache
            st, _, body = req(port, "POST", "/api/video/subs-download", {
                "path": "LegacyTest.avi", "provider": "opensubtitles", "file_id": 998877, "lang": "en"
            }, headers=auth)
            assert st == 200, (st, body)
            dlj = json.loads(body)
            assert dlj["ok"] and dlj["remaining"] == 19 and dlj["sub_path"].endswith(".en.srt"), dlj
            st, _, body = req(port, "GET", "/api/video/probe?path=LegacyTest.avi", headers=auth)
            lp2 = json.loads(body)
            assert any(s.get("external") == dlj["sub_path"] for s in lp2["subtitles"]), lp2["subtitles"]
            assert mock_state["dl_calls"] == 1

            # Dedupe Layer A: re-search marks item downloaded=True, re-download skips /api/v1/download
            st, _, body = req(port, "POST", "/api/video/subs-search", {
                "path": "LegacyTest.avi", "query": "LegacyTest", "langs": "en"
            }, headers=auth)
            assert st == 200
            osj2 = json.loads(body)
            assert osj2["items"][0]["downloaded"] is True and osj2["items"][0]["sub_path"] == dlj["sub_path"], osj2["items"][0]

            st, _, body = req(port, "POST", "/api/video/subs-download", {
                "path": "LegacyTest.avi", "provider": "opensubtitles", "file_id": 998877, "lang": "en"
            }, headers=auth)
            assert st == 200, (st, body)
            dlj2 = json.loads(body)
            assert dlj2["ok"] and dlj2["duplicate"] is True and dlj2["sub_path"] == dlj["sub_path"], dlj2
            assert mock_state["dl_calls"] == 1, f"Expected no repeat /api/v1/download, got {mock_state['dl_calls']}"
            assert not os.path.exists(os.path.join(videos, "LegacyTest.en.2.srt"))

            # Dedupe Layer B: different provider/URL with identical content (BOM + CRLF) returns existing file
            st, _, body = req(port, "POST", "/api/video/subs-download", {
                "path": "LegacyTest.avi", "provider": "stremio",
                "url": mock_state["base"] + "/dl/mock_os_crlf.srt", "lang": "en"
            }, headers=auth)
            assert st == 200, (st, body)
            dlj3 = json.loads(body)
            assert dlj3["ok"] and dlj3["duplicate"] is True and dlj3["sub_path"] == dlj["sub_path"], dlj3
            assert not os.path.exists(os.path.join(videos, "LegacyTest.en.2.srt"))

            # Deleting the subtitle clears downloaded=True on next search
            os.unlink(os.path.join(videos, dlj["sub_path"]))
            st, _, body = req(port, "POST", "/api/video/subs-search", {
                "path": "LegacyTest.avi", "query": "LegacyTest", "langs": "en"
            }, headers=auth)
            assert st == 200
            osj3 = json.loads(body)
            assert osj3["items"][0]["downloaded"] is False, osj3["items"][0]

            # SSRF check: disallowed URL rejected
            st, _, body = req(port, "POST", "/api/video/subs-download", {
                "path": "LegacyTest.avi", "provider": "stremio",
                "url": "http://169.254.169.254/latest/meta-data", "lang": "en"
            }, headers=auth)
            assert st == 400 and b"url_not_allowed" in body, (st, body)

            # 13. Multi-point Auto Subtitle Sync (VAD+FFT) + Apply Sync + Audio Clip + TinyASR status
            st, _, body = req(port, "POST", "/api/video/sub-autosync", {
                "path": "SyncTest.mp4", "ext_sub": "SyncTest.shift.srt", "audio_idx": 0, "duration": sync_dur
            }, headers=auth)
            assert st == 200, (st, body)
            as1 = json.loads(body)
            assert as1["ok"] and abs(as1["offset_s"] - 4.2) <= 0.4, as1

            st, _, body = req(port, "POST", "/api/video/sub-autosync", {
                "path": "SyncTest.mp4", "ext_sub": "SyncTest.drift.srt", "audio_idx": 0, "duration": sync_dur
            }, headers=auth)
            assert st == 200, (st, body)
            as2 = json.loads(body)
            assert as2["ok"] and abs(as2["scale"] - fps_ratio) <= 0.005, as2

            st, _, body = req(port, "POST", "/api/video/sub-autosync", {
                "path": "SyncTest.mp4", "ext_sub": "SyncTest.pal_off.srt", "audio_idx": 0, "duration": sync_dur
            }, headers=auth)
            assert st == 200, (st, body)
            as3 = json.loads(body)
            assert as3["ok"] and abs(as3["scale"] - fps_ratio) < 0.002 and abs(as3["offset_s"] - 45.0) <= 0.5, as3

            st, _, body = req(port, "POST", "/api/video/sub-apply-sync", {
                "path": "SyncTest.mp4", "ext_sub": "SyncTest.shift.srt", "offset_s": as1["offset_s"], "scale": 1.0
            }, headers=auth)
            assert st == 200 and json.loads(body)["ok"], (st, body)
            with open(shift_srt, "r", encoding="utf-8") as f:
                rew = f.read()
            assert "00:00:18," in rew or "00:00:17," in rew, rew[:200]

            # /api/video/subtitle must not be cached across Save .srt overwrites
            st, shdrs, _ = req(port, "GET", "/api/video/subtitle?ext=SyncTest.shift.srt", headers=auth)
            assert st == 200 and "no-store" in shdrs.get("cache-control", "").lower(), (st, shdrs)

            # /api/video/audio-clip returns valid 16 kHz mono WAV
            st, ahdrs, wav_b = req(port, "GET", "/api/video/audio-clip?path=SyncTest.mp4&t=15&dur=5&a=0", headers=auth)
            assert st == 200 and "audio/wav" in ahdrs.get("content-type", ""), (st, ahdrs)
            assert wav_b[:4] == b"RIFF" and wav_b[8:12] == b"WAVE" and len(wav_b) >= 150000, (wav_b[:12], len(wav_b))

            # /api/video/asr-status + invalid pack/asset allowlist rejection
            st, _, body = req(port, "GET", "/api/video/asr-status", headers=auth)
            assert st == 200 and json.loads(body)["ok"] and len(json.loads(body)["packs"]) >= 5, (st, body)
            st, _, _ = req(port, "POST", "/api/video/asr-download", {"pack": "../evil"}, headers=auth)
            assert st == 400, st
            st, _, _ = req(port, "GET", "/api/video/asr-asset?name=../evil.wasm", headers=auth)
            assert st == 404, st

            # /api/video/delete: folder sizes, security negative tests, file & folder delete + state/token cleanup
            del_dir = os.path.join(videos, "DeleteMeDir")
            os.makedirs(del_dir, exist_ok=True)
            del_f1 = os.path.join(del_dir, "clip1.mp4")
            del_f2 = os.path.join(del_dir, "clip2.mp4")
            del_single = os.path.join(videos, "single_del.mp4")
            del_txt = os.path.join(videos, "notes.txt")
            del_sym = os.path.join(videos, "sym_del.mp4")
            sample_mp4 = os.path.join(videos, "SyncTest.mp4")
            for p_dst in (del_f1, del_f2, del_single):
                with open(sample_mp4, "rb") as sf, open(p_dst, "wb") as df:
                    df.write(sf.read())
            with open(del_txt, "w", encoding="utf-8") as tf:
                tf.write("not a video")
            os.symlink(del_single, del_sym)

            st, _, body = req(port, "GET", "/api/video/list", headers=auth)
            jlist = json.loads(body)
            df_entry = [f for f in jlist["folders"] if f["name"] == "DeleteMeDir"][0]
            assert df_entry["size"] > 0 and df_entry["mtime"] > 0, df_entry

            # Security checks on /api/video/delete
            for bad_body, want in [
                ({"path": ""}, 400),
                ({"path": "../secret.mp4"}, 400),
                ({"path": ".korraos/video/state.conf"}, 400),
                ({"path": "notes.txt", "kind": "file"}, 403),
                ({"path": "sym_del.mp4", "kind": "file"}, 403),
                ({"path": "single_del.mp4", "kind": "folder"}, 403),
                ({"path": "DeleteMeDir", "kind": "file"}, 403),
            ]:
                st, _, b = req(port, "POST", "/api/video/delete", bad_body, headers=auth)
                assert st == want, (bad_body, st, b)

            # Save resume state & mint play token for single_del.mp4, then delete file
            assert req(port, "POST", "/api/video/state", {"path": "single_del.mp4", "pos": 45.0, "dur": 120.0}, headers=auth)[0] == 200
            st, _, t_body = req(port, "POST", "/api/video/token", {"path": "single_del.mp4"}, headers=auth)
            del_tok = json.loads(t_body)["token"]
            st, _, d_body = req(port, "POST", "/api/video/delete", {"path": "single_del.mp4", "kind": "file"}, headers=auth)
            dj = json.loads(d_body)
            assert st == 200 and dj["deleted_kind"] == "file" and dj["trashed"] is True and dj["id"], (st, d_body)
            assert not os.path.exists(del_single)
            tl = json.loads(req(port, "GET", "/api/files/trash/list", headers=auth)[2])["items"]
            assert any(it["id"] == dj["id"] and it["path"] == "/Videos/single_del.mp4" for it in tl), tl
            st, _, _ = req(port, "HEAD", f"/api/video/direct?path=single_del.mp4&tok={del_tok}")
            assert st in (401, 404), f"deleted file token should fail: {st}"
            cw_after = json.loads(req(port, "GET", "/api/video/list", headers=auth)[2])["continue_watching"]
            assert all(x["path"] != "single_del.mp4" for x in cw_after), cw_after
            # Restore video file from Trash & confirm it returns to ~/Videos
            st, _, r_body = req(port, "POST", "/api/files/trash/restore", {"id": dj["id"]}, headers=auth)
            assert st == 200 and json.loads(r_body)["ok"] is True and os.path.exists(del_single), (st, r_body)

            # Save resume state for file inside DeleteMeDir, then delete folder -> moved to Trash
            assert req(port, "POST", "/api/video/state", {"path": "DeleteMeDir/clip1.mp4", "pos": 30.0, "dur": 120.0}, headers=auth)[0] == 200
            st, _, d_body = req(port, "POST", "/api/video/delete", {"path": "DeleteMeDir", "kind": "folder"}, headers=auth)
            dfj = json.loads(d_body)
            assert st == 200 and dfj["deleted_kind"] == "folder" and dfj["trashed"] is True and dfj["id"], (st, d_body)
            assert not os.path.exists(del_dir)
            tl2 = json.loads(req(port, "GET", "/api/files/trash/list", headers=auth)[2])["items"]
            assert any(it["id"] == dfj["id"] and it["path"] == "/Videos/DeleteMeDir" for it in tl2), tl2
            cw_after2 = json.loads(req(port, "GET", "/api/video/list", headers=auth)[2])["continue_watching"]
            assert all(not x["path"].startswith("DeleteMeDir/") for x in cw_after2), cw_after2
            os.unlink(del_sym)
            os.unlink(del_txt)

            # Logout invalidates play token!
            st, _, _ = req(port, "POST", "/api/auth/logout", headers=auth)
            assert st == 200
            st, _, _ = req(port, "HEAD", f"/api/video/direct?path=Show/Ep%202.mkv&tok={tok}")
            assert st == 401, st

            print("PASS: all korra_video tests passed")
            return 0
        finally:
            mock_srv.shutdown()
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()


if __name__ == "__main__":
    sys.exit(main())

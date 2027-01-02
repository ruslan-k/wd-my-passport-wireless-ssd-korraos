#!/usr/bin/env python3
"""End-to-end tests for Soulseek Last.fm Recommendations & Unicode/Translit Deduplication."""
import http.client
import http.server
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WEBD_BIN = os.path.join(REPO_ROOT, "src", "korra-webd", "korra-webd")
WEBUI_DIR = os.path.join(REPO_ROOT, "webui")


def find_free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def req(port, method, path, body=None, headers=None):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=15)
    hdrs = dict(headers or {})
    data = None
    if body is not None:
        data = json.dumps(body).encode("utf-8") if isinstance(body, (dict, list)) else body.encode("utf-8")
        hdrs.setdefault("Content-Type", "application/json")
        hdrs.setdefault("Content-Length", str(len(data)))
    conn.request(method, path, body=data, headers=hdrs)
    resp = conn.getresponse()
    raw = resp.read()
    rmap = {k.lower(): v for k, v in resp.getheaders()}
    st = resp.status
    conn.close()
    return st, rmap, raw


def write_tagged_mp3(path, artist, album, title="Track 1"):
    """Write a minimal valid MP3 file with UTF-8 ID3v2.4 TIT2/TPE1/TALB tags."""
    def frame(fid, text):
        payload = b"\x03" + text.encode("utf-8")  # 3 = UTF-8
        sz = len(payload)
        syncsafe = bytes([(sz >> 21) & 0x7F, (sz >> 14) & 0x7F, (sz >> 7) & 0x7F, sz & 0x7F])
        return fid.encode("ascii") + syncsafe + b"\x00\x00" + payload

    frames = frame("TIT2", title) + frame("TPE1", artist) + frame("TALB", album)
    sz = len(frames)
    hdr = b"ID3\x04\x00\x00" + bytes([(sz >> 21) & 0x7F, (sz >> 14) & 0x7F, (sz >> 7) & 0x7F, sz & 0x7F])
    # Append minimal silent MPEG1 Layer3 frame so scanner accepts the file
    mp3_frame = b"\xff\xfb\x90\x00" + b"\x00" * 413
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(hdr + frames + mp3_frame * 8)


def make_mock_lfm_handler(state):
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def do_GET(self):
            parsed = urllib.parse.urlparse(self.path)
            qs = urllib.parse.parse_qs(parsed.query)
            method = (qs.get("method") or [""])[0]
            artist = (qs.get("artist") or [""])[0]
            state["calls"].append((method, artist))

            if method == "user.getTopAlbums":
                data = {"topalbums": {"album": [
                    {
                        "artist": {"url": "https://www.last.fm/music/Holy+Scum", "name": "Holy Scum", "mbid": ""},
                        "image": [{"size": "small", "#text": "https://example.invalid/a.jpg"}],
                        "mbid": "0000", "url": "https://www.last.fm/music/Holy+Scum/Already+Played+Album",
                        "playcount": "77", "@attr": {"rank": "1"}, "name": "Already Played Album",
                    },
                    {"name": "Once Only Album", "playcount": "1", "artist": {"name": "Holy Scum"}},
                ]}}
            elif method == "user.getTopArtists":
                data = {"topartists": {"artist": [
                    {"name": "Massive Attack"},
                    {"name": "Holy Scum"},
                    {"name": "SØS Gunver Ryberg"},
                    {"name": "Bölzer"},
                    {"name": "Æthenor"},
                    {"name": "Yacøpsæ"},
                    {"name": "Sierść"},
                    {"name": "Hélène Breschand"},
                    {"name": "Acción Diplomática"},
                    {"name": "Poison Ruïn"},
                    {"name": "Dälek"},
                    {"name": "SARIN"},
                ]}}
            elif method == "artist.getTopAlbums":
                al_map = {
                    # Should ALL be filtered as already owned (diacritics/homoglyphs/editions/folders/incomplete)
                    "Massive Attack": [
                        {"name": "Mezzanine", "listeners": "1000000"},                         # owned as (2018 Remaster)
                        {"name": "Heligoland", "listeners": "900000"},                         # owned untagged in Soulseek dir
                        {"name": "Blue Lines", "listeners": "800000"},                         # UNOWNED -> KEEP
                        {"name": "Blue Lines (Deluxe Edition)", "listeners": "500000"},        # dup of Blue Lines -> collapse!
                        {"name": "Massive Attack", "listeners": "400000"},                     # self-titled UNOWNED -> KEEP
                    ],
                    "Holy Scum": [
                        {"name": "Already Played Album", "listeners": "5000"},                 # scrobbled pc=15 -> skip
                        {"name": "All We Have Is Never", "listeners": "946"},                  # UNOWNED -> KEEP (live refilter later)
                    ],
                    "SØS Gunver Ryberg": [
                        {"name": "Entangled", "listeners": "2000"},                            # owned as "SOS Gunver Ryberg"
                    ],
                    "Bölzer": [
                        {"name": "Hero", "listeners": "10000"},                                # owned as "Bolzer"
                    ],
                    "Æthenor": [
                        {"name": "Betimes Black Cloudmasses", "listeners": "3000"},            # owned as "Aethenor"
                    ],
                    "Yacøpsæ": [
                        {"name": "Einstweilige Vernichtung", "listeners": "5000"},             # owned as "Yacopsae"
                    ],
                    "Sierść": [
                        {"name": "Czarna", "listeners": "1000"},                               # owned as "Siersc"
                    ],
                    "Hélène Breschand": [
                        {"name": "Le Sommeil", "listeners": "1000"},                           # owned as "Helene Breschand"
                    ],
                    "Acción Diplomática": [
                        {"name": "La Crisis", "listeners": "1000"},                            # owned as "Accion Diplomatica"
                    ],
                    "Poison Ruïn": [
                        {"name": "Harvest", "listeners": "8000"},                              # owned as "Poison Ruin"
                    ],
                    "Dälek": [
                        {"name": "From Filthy Tongue", "listeners": "30000"},                  # owned as NFD "Da\u0308lek"
                    ],
                    "SARIN": [
                        {"name": "Darker", "listeners": "4000"},                               # owned as Greek "SΛRIN"
                    ],
                    # Similar artists testing Cyrillic/archaic/translit/collab/bilingual/incomplete
                    "Vena": [{"name": "Sever", "listeners": "500"}],                           # owned as "ВѢНА - Север"
                    "Bruks": [{"name": "Noir", "listeners": "500"}],                           # owned as "Брӱкс - Noir"
                    "Ugasanie": [
                        {"name": "Ptitsy Naukana", "listeners": "900"},                        # owned as "Птицы Наукана (Birds of Naukan)"
                        {"name": "Birds of Naukan", "listeners": "800"},                       # matches bilingual alt title!
                    ],
                    "Krol": [{"name": "Reki", "listeners": "400"}],                            # owned as "Кроль - Реки"
                    "Oxbow": [{"name": "An Eternal Reminder of Not Today", "listeners": "3000"}],  # collab + (Live at Moers)
                    "Mаssive Аttаck": [{"name": "Mezzanine", "listeners": "9999"}],            # Cyrillic homoglyph 'а'/'А'
                    "Bong": [{"name": "chill++", "listeners": "3954"}],                        # owned in .incomplete/
                    "Kroshka Netopyr": [{"name": "Mertvaya Golova", "listeners": "300"}],      # owned with 'ё' -> 'е'
                    "Chained to the Bottom of the Ocean": [
                        {"name": "Obsession Destruction", "listeners": "22129"},               # UNOWNED -> KEEP
                    ],
                    "Godflesh": [
                        {"name": "A World Lit Only By Fire", "listeners": "50000"},            # artistless .incomplete/ -> FILTER
                    ],
                    "Boris with Merzbow": [
                        {"name": "Sun Baked Snow Cave", "listeners": "20000"},                 # owned as "Boris & Merzbow" -> FILTER
                        {"name": "Rock Dream", "listeners": "30000"},                          # UNOWNED -> KEEP
                    ],
                }
                items = []
                for x in al_map.get(artist, []):
                    items.append({"name": x["name"], "listeners": x["listeners"], "artist": {"name": artist}})
                data = {"topalbums": {"album": items}}
            elif method == "artist.getSimilar":
                sim_map = {
                    "Massive Attack": [
                        {"name": "Vena", "match": "0.95"},
                        {"name": "Bruks", "match": "0.94"},
                        {"name": "Ugasanie", "match": "0.93"},
                        {"name": "Krol", "match": "0.92"},
                        {"name": "Oxbow", "match": "0.91"},
                        {"name": "M\u0430ssive \u0410tt\u0430ck", "match": "0.90"},
                        {"name": "Bong", "match": "0.89"},
                        {"name": "Kroshka Netopyr", "match": "0.88"},
                        {"name": "Chained to the Bottom of the Ocean", "match": "0.87"},
                    ],
                    "Holy Scum": [
                        {"name": "Chained to the Bottom of the Ocean", "match": "0.85"},
                        {"name": "Godflesh", "match": "0.82"},
                        {"name": "Boris with Merzbow", "match": "0.80"},
                    ],
                }
                data = {"similarartists": {"artist": sim_map.get(artist, [])}}
            else:
                data = {"error": 3, "message": "unknown"}

            body = json.dumps(data, ensure_ascii=True).encode("ascii")  # also tests \uXXXX decoding!
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    return Handler


def main():
    if not os.path.isfile(WEBD_BIN):
        print(f"ERROR: {WEBD_BIN} not found", file=sys.stderr)
        return 1

    mock_state = {"calls": []}
    mock_port = find_free_port()
    mock_srv = http.server.ThreadingHTTPServer(("127.0.0.1", mock_port), make_mock_lfm_handler(mock_state))
    mock_thr = threading.Thread(target=mock_srv.serve_forever, daemon=True)
    mock_thr.start()

    with tempfile.TemporaryDirectory(prefix="korra_slsk_recs_") as tmp:
        data_root = os.path.join(tmp, "data")
        cfg_dir = os.path.join(tmp, "cfg")
        music_dir = os.path.join(data_root, "Music")
        slsk_dir = os.path.join(data_root, "Downloads", "Soulseek")
        slsk_inc = os.path.join(slsk_dir, ".incomplete")
        os.makedirs(music_dir)
        os.makedirs(slsk_inc)
        os.makedirs(cfg_dir)

        # Populate owned library testing EVERY Unicode/diacritic/homoglyph/translit/collab/edition edge case
        owned_tracks = [
            ("Albums/Massive Attack/2003 - 100th Window/01.mp3", "Massive Attack", "100th Window"),
            ("Albums/Massive Attack/1998 - Mezzanine/01.mp3", "Massive Attack", "Mezzanine (2018 Remaster)"),
            ("Albums/SOS/01.mp3", "SOS Gunver Ryberg", "Entangled"),
            ("Albums/Bolzer/01.mp3", "Bolzer", "Hero"),
            ("Albums/Aethenor/01.mp3", "Aethenor", "Betimes Black Cloudmasses"),
            ("Albums/Yacopsae/01.mp3", "Yacopsae", "Einstweilige Vernichtung"),
            ("Albums/Siersc/01.mp3", "Siersc", "Czarna"),
            ("Albums/Helene/01.mp3", "Helene Breschand", "Le Sommeil"),
            ("Albums/Accion/01.mp3", "Accion Diplomatica", "La Crisis"),
            ("Albums/Poison/01.mp3", "Poison Ruin", "Harvest"),
            ("Albums/Dalek/01.mp3", "Da\u0308lek", "From Filthy Tongue"),
            ("Albums/SARIN/01.mp3", "S\u039bRIN", "Darker"),
            ("Albums/Vena/01.mp3", "В\u0462НА", "Север"),
            ("Albums/Bruks/01.mp3", "Бр\u04f1кс", "Noir"),
            ("Collabs/Ugasanie/01.mp3", "Creation VI & Угасание", "Птицы Наукана (Birds of Naukan)"),
            ("Collabs/Krol/01.mp3", "Кроль", "Реки"),
            ("Collabs/Oxbow/01.mp3", "Oxbow & Peter Brötzmann", "An Eternal Reminder of Not Today (Live at Moers)"),
            ("Albums/Kroshka/01.mp3", "Kroshka Netopyr", "Мёртвая Голова"),
            ("Collabs/Boris/01.mp3", "Boris & Merzbow", "Sun Baked Snow Cave"),
        ]
        for rel, ar, al in owned_tracks:
            write_tagged_mp3(os.path.join(music_dir, rel), ar, al)

        # Untagged Soulseek folder & in-progress .incomplete folder
        os.makedirs(os.path.join(slsk_dir, "2010 - Massive Attack - Heligoland [FLAC]"))
        with open(os.path.join(slsk_dir, "2010 - Massive Attack - Heligoland [FLAC]", "01.flac"), "wb") as f:
            f.write(b"fLaC")
        os.makedirs(os.path.join(slsk_inc, "Bong - chill++"))
        os.makedirs(os.path.join(slsk_inc, "2014 - A World Lit Only by Fire"))

        port = find_free_port()
        proc = subprocess.Popen([
            WEBD_BIN, "--port", str(port), "--tls-port", "0",
            "--web-root", WEBUI_DIR, "--data-root", data_root, "--cfg-dir", cfg_dir,
            "--music-api-base", f"http://127.0.0.1:{mock_port}",
        ], stdout=subprocess.PIPE, stderr=subprocess.PIPE)

        try:
            for _ in range(50):
                try:
                    st, _, _ = req(port, "GET", "/api/auth/status")
                    if st == 200:
                        break
                except OSError:
                    time.sleep(0.05)

            st, hdrs, _ = req(port, "POST", "/api/auth/login", {"username": "admin", "password": "korra"})
            assert st == 200
            auth = {"Cookie": hdrs["set-cookie"].split(";")[0]}

            # 1. Unauthorized before Last.fm credentials exist
            st, _, body = req(port, "GET", "/api/slsk/recs?probe=1", headers=auth)
            assert st == 200 and json.loads(body)["authorized"] is False, body
            st, _, body = req(port, "POST", "/api/slsk/recs/refresh", {"period": "6month"}, headers=auth)
            assert st == 400 and json.loads(body)["error"] == "lastfm_not_authorized", (st, body)

            # 2. Configure mock Last.fm creds & build music.idx
            mcfg_dir = os.path.join(cfg_dir, "music")
            os.makedirs(mcfg_dir, exist_ok=True)
            with open(os.path.join(mcfg_dir, "music.conf"), "w", encoding="utf-8") as f:
                f.write(
                    f"MUSIC_DIR={music_dir}\n"
                    f"MUSIC_SLSK_DIR={slsk_dir}\n"
                    "MUSIC_LFM_API_KEY=testkey1234567890\n"
                    "MUSIC_LFM_API_SECRET=testsec1234567890\n"
                    "MUSIC_LFM_SK=testsk1234567890\n"
                    "MUSIC_LFM_USER=testuser\n"
                    "MUSIC_LFM_ENABLED=1\n"
                )
            st, _, _ = req(port, "POST", "/api/music/rescan", {}, headers=auth)
            assert st == 200
            for _ in range(40):
                st, _, body = req(port, "GET", "/api/music/status", headers=auth)
                js = json.loads(body)
                if js.get("total_tracks", 0) >= len(owned_tracks) and not js.get("scanning"):
                    break
                time.sleep(0.1)
            assert js.get("total_tracks", 0) >= len(owned_tracks), js

            # 3. Probe authorized -> trigger refresh -> wait via lightweight ?status=1 endpoint
            st, _, body = req(port, "GET", "/api/slsk/recs?probe=1", headers=auth)
            assert st == 200 and json.loads(body)["authorized"] is True, body
            st, _, body = req(port, "POST", "/api/slsk/recs/refresh", {"period": "6month"}, headers=auth)
            assert st == 200, (st, body)
            st, _, body = req(port, "GET", "/api/slsk/recs?period=6month&status=1", headers=auth)
            sjs = json.loads(body)
            assert st == 200 and sjs["ok"] and sjs["authorized"] and "done" in sjs and "total" in sjs and "running" in sjs, (st, body)

            res = None
            for _ in range(80):
                st, _, body = req(port, "GET", "/api/slsk/recs?period=6month&status=1", headers=auth)
                assert st == 200, (st, body)
                if not json.loads(body).get("running"):
                    break
                time.sleep(0.1)
            st, _, body = req(port, "GET", "/api/slsk/recs?period=6month", headers=auth)
            assert st == 200, (st, body)
            res = json.loads(body)
            assert res and not res["running"] and res["updated_at"] > 0, res

            pairs = [(it["artist"], it["album"]) for it in res["items"]]
            print("RETURNED_PAIRS:", pairs)
            print("FILTERED_OWNED:", res["filtered_owned"], "FILTERED_SCROBBLED:", res["filtered_scrobbled"])

            # Verify NONE of the owned/scrobbled/homoglyph/translit/edition/incomplete items leaked
            forbidden = [
                ("Massive Attack", "Mezzanine"),
                ("Massive Attack", "Heligoland"),
                ("Holy Scum", "Already Played Album"),
                ("SØS Gunver Ryberg", "Entangled"),
                ("Bölzer", "Hero"),
                ("Æthenor", "Betimes Black Cloudmasses"),
                ("Yacøpsæ", "Einstweilige Vernichtung"),
                ("Sierść", "Czarna"),
                ("Hélène Breschand", "Le Sommeil"),
                ("Acción Diplomática", "La Crisis"),
                ("Poison Ruïn", "Harvest"),
                ("Dälek", "From Filthy Tongue"),
                ("SARIN", "Darker"),
                ("Vena", "Sever"),
                ("Bruks", "Noir"),
                ("Ugasanie", "Ptitsy Naukana"),
                ("Ugasanie", "Birds of Naukan"),
                ("Krol", "Reki"),
                ("Oxbow", "An Eternal Reminder of Not Today"),
                ("Bong", "chill++"),
                ("Kroshka Netopyr", "Mertvaya Golova"),
                ("Godflesh", "A World Lit Only By Fire"),
                ("Boris with Merzbow", "Sun Baked Snow Cave"),
            ]
            for fp in forbidden:
                assert fp not in pairs, f"OWNED/SCROBBLED LEAKED: {fp} in {pairs}"
            assert res["filtered_scrobbled"] >= 1, res

            # Verify NONE of the unowned albums were falsely filtered (incl. self-titled Massive Attack!)
            expected = [
                ("Massive Attack", "Blue Lines"),
                ("Massive Attack", "Massive Attack"),
                ("Holy Scum", "All We Have Is Never"),
                ("Chained to the Bottom of the Ocean", "Obsession Destruction"),
                ("Boris with Merzbow", "Rock Dream"),
            ]
            for ep in expected:
                assert ep in pairs, f"UNOWNED MISSING: {ep} not in {pairs}"

            # Verify Blue Lines (Deluxe Edition) collapsed with Blue Lines
            bl_cnt = sum(1 for a, b in pairs if a == "Massive Attack" and "blue lines" in b.lower())
            assert bl_cnt == 1, f"Duplicate Blue Lines editions not collapsed: {pairs}"

            # Verify cache does NOT leak secrets
            cache_file = os.path.join(data_root, ".korraos", "slsk", "recs-6month.json")
            with open(cache_file, encoding="utf-8") as f:
                cdata = f.read()
            assert "testkey" not in cdata and "testsec" not in cdata and "testsk" not in cdata

            # 4. Live re-filtering: add new download folder WITHOUT re-fetching Last.fm
            calls_before = len(mock_state["calls"])
            os.makedirs(os.path.join(slsk_dir, "Holy Scum - All We Have Is Never [FLAC]"))
            st, _, body = req(port, "GET", "/api/slsk/recs?period=6month", headers=auth)
            res2 = json.loads(body)
            pairs2 = [(it["artist"], it["album"]) for it in res2["items"]]
            assert ("Holy Scum", "All We Have Is Never") not in pairs2, pairs2
            assert len(mock_state["calls"]) == calls_before, "Should re-filter locally without calling Last.fm"

            # 5. Dismiss & unhide lifecycle
            st, _, body = req(port, "POST", "/api/slsk/recs/dismiss",
                              {"artist": "Massive Attack", "album": "Blue Lines"}, headers=auth)
            assert st == 200 and json.loads(body)["dismissed_count"] == 1, body
            st, _, body = req(port, "GET", "/api/slsk/recs?period=6month", headers=auth)
            pairs3 = [(it["artist"], it["album"]) for it in json.loads(body)["items"]]
            assert ("Massive Attack", "Blue Lines") not in pairs3, pairs3

            st, _, body = req(port, "POST", "/api/slsk/recs/dismiss", {"clear": True}, headers=auth)
            assert st == 200 and json.loads(body)["dismissed_count"] == 0, body
            st, _, body = req(port, "GET", "/api/slsk/recs?period=6month", headers=auth)
            pairs4 = [(it["artist"], it["album"]) for it in json.loads(body)["items"]]
            assert ("Massive Attack", "Blue Lines") in pairs4, pairs4

            print("PASS: all korra_slsk_recs tests passed")
            return 0
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except Exception:
                proc.kill()
            mock_srv.shutdown()


if __name__ == "__main__":
    sys.exit(main())

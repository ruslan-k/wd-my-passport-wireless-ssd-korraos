#!/usr/bin/env python3
"""
End-to-end automated test suite for KorraOS OpenSubsonic 1.16.1 REST API
and Offline Radio Engine (Artist Radio, Style/Era Radio, Mood Radio).
"""

import base64
import hashlib
import http.client
import http.server
import json
import os
import socket
import struct
import subprocess
import tempfile
import threading
import time
import urllib.parse

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WEBD = os.path.join(REPO, "src", "korra-webd", "korra-webd")
WEBUI = os.path.join(REPO, "webui")

FAKE_JPG = (
    b"\xFF\xD8\xFF\xE0\x00\x10JFIF\x00\x01\x01\x00\x00\x01\x00\x01\x00\x00"
    + b"\xCD" * 140
    + b"\xFF\xD9"
)


def encode_syncsafe(n: int) -> bytes:
    return bytes([(n >> 21) & 0x7F, (n >> 14) & 0x7F, (n >> 7) & 0x7F, n & 0x7F])


def id3v24_text_frame(fid: str, text: str) -> bytes:
    payload = b"\x03" + text.encode("utf-8")
    return fid.encode("ascii") + encode_syncsafe(len(payload)) + b"\x00\x00" + payload


def id3v24_apic_frame(mime: str, img: bytes) -> bytes:
    payload = b"\x00" + mime.encode("ascii") + b"\x00\x03\x00" + img
    return b"APIC" + encode_syncsafe(len(payload)) + b"\x00\x00" + payload


def make_mp3(path: str, title: str, artist: str, album: str, year: str,
             track_no: int, genre: str, mood: str = "", bpm: int = 0,
             album_artist: str = "", cover_jpg: bytes = None, seed: int = 0x55,
             tit1: str = "", txxx_style: str = "") -> bytes:
    frames = [
        id3v24_text_frame("TIT2", title),
        id3v24_text_frame("TPE1", artist),
        id3v24_text_frame("TALB", album),
        id3v24_text_frame("TDRC", year),
        id3v24_text_frame("TRCK", str(track_no)),
        id3v24_text_frame("TCON", genre),
    ]
    if album_artist:
        frames.append(id3v24_text_frame("TPE2", album_artist))
    if mood:
        frames.append(id3v24_text_frame("TMOO", mood))
    if tit1:
        frames.append(id3v24_text_frame("TIT1", tit1))
    if txxx_style:
        payload = b"\x03STYLE\x00" + txxx_style.encode("utf-8")
        frames.append(b"TXXX" + encode_syncsafe(len(payload)) + b"\x00\x00" + payload)
    if bpm > 0:
        frames.append(id3v24_text_frame("TBPM", str(bpm)))
    if cover_jpg:
        frames.append(id3v24_apic_frame("image/jpeg", cover_jpg))
    body = b"".join(frames)
    hdr = b"ID3\x04\x00\x00" + encode_syncsafe(len(body)) + body
    frame = b"\xFF\xFB\x90\x00" + bytes([seed]) * (417 - 4)
    audio = frame * 36
    os.makedirs(os.path.dirname(path), exist_ok=True)
    raw = hdr + audio
    with open(path, "wb") as f:
        f.write(raw)
    return raw


def make_flac(path: str, title: str, artist: str, album: str, year: str,
              track_no: int, genre: str, mood: str = "", bpm: int = 0,
              album_artist: str = "") -> bytes:
    sr = 44100
    packed64 = (sr << 44) | (1 << 41) | (15 << 36) | (sr * 180)
    streaminfo = (
        struct.pack(">HH", 4096, 4096)
        + b"\x00\x00\x00\x00\x00\x00"
        + struct.pack(">Q", packed64)
        + b"\x00" * 16
    )
    vendor = b"KorraSubTest"
    comments = [
        f"TITLE={title}",
        f"ARTIST={artist}",
        f"ALBUM={album}",
        f"DATE={year}",
        f"TRACKNUMBER={track_no}",
        f"GENRE={genre}",
    ]
    if album_artist:
        comments.append(f"ALBUMARTIST={album_artist}")
    if mood:
        comments.append(f"MOOD={mood}")
    if bpm > 0:
        comments.append(f"BPM={bpm}")
    vc = struct.pack("<I", len(vendor)) + vendor + struct.pack("<I", len(comments))
    for c in comments:
        cb = c.encode("utf-8")
        vc += struct.pack("<I", len(cb)) + cb
    b0 = bytes([0x00]) + struct.pack(">I", len(streaminfo))[1:] + streaminfo
    b1 = bytes([0x84]) + struct.pack(">I", len(vc))[1:] + vc
    audio = b"\xFF\xF8\x69\x0C" + b"\x42" * 4096
    os.makedirs(os.path.dirname(path), exist_ok=True)
    raw = b"fLaC" + b0 + b1 + audio
    with open(path, "wb") as f:
        f.write(raw)
    return raw


def free_port() -> int:
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def req(port: int, method: str, path: str, body: bytes = None, headers: dict = None):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    hdrs = dict(headers or {})
    if body is not None and "Content-Type" not in hdrs:
        hdrs["Content-Type"] = "application/json"
    conn.request(method, path, body=body, headers=hdrs)
    r = conn.getresponse()
    data = r.read()
    resp_hdrs = {k.lower(): v for k, v in r.getheaders()}
    conn.close()
    return r.status, resp_hdrs, data


def req_json(port: int, method: str, path: str, body=None, headers: dict = None):
    b = json.dumps(body).encode("utf-8") if isinstance(body, (dict, list)) else body
    st, hdrs, data = req(port, method, path, body=b, headers=headers)
    return st, hdrs, json.loads(data.decode("utf-8"))


def sub_get(port: int, op: str, params: dict = None, headers: dict = None):
    q = dict(params or {})
    q.setdefault("f", "json")
    q.setdefault("v", "1.16.1")
    q.setdefault("c", "test")
    qs = urllib.parse.urlencode(q, doseq=True)
    st, hdrs, js = req_json(port, "GET", f"/rest/{op}?{qs}", headers=headers)
    assert st == 200, f"/rest/{op} HTTP {st}: {js}"
    assert "subsonic-response" in js, f"missing subsonic-response: {js}"
    return js["subsonic-response"]


def main():
    assert os.path.exists(WEBD), f"Build {WEBD} first (make -C src/korra-webd)"
    port = free_port()

    with tempfile.TemporaryDirectory(prefix="korra_sub_test_") as td:
        cfg_dir = os.path.join(td, "cfg")
        data_dir = os.path.join(td, "data")
        music_dir = os.path.join(data_dir, "Music")
        slsk_dir = os.path.join(data_dir, "Downloads", "Soulseek")
        os.makedirs(cfg_dir, exist_ok=True)
        os.makedirs(music_dir, exist_ok=True)
        os.makedirs(slsk_dir, exist_ok=True)

        # Build a realistic multi-cluster music library to test OpenSubsonic + Radio similarity:
        # Cluster A: Electronic / Ambient / Chill (~2018-2021, 82-92 BPM)
        boc_raw = make_mp3(
            os.path.join(music_dir, "Boards of Canada", "2019 - Tomorrow", "01 - Reach.mp3"),
            "Reach for the Dead", "Boards of Canada", "Tomorrow", "2019", 1,
            "Ambient; Downtempo; Electronic", mood="Chill; Atmospheric", bpm=84,
            album_artist="Boards of Canada", cover_jpg=FAKE_JPG, seed=0x11,
        )
        make_mp3(
            os.path.join(music_dir, "Boards of Canada", "2019 - Tomorrow", "02 - Palace.mp3"),
            "Palace Posy", "Boards of Canada", "Tomorrow", "2019", 2,
            "Ambient; Downtempo; Electronic", mood="Chill", bpm=88,
            album_artist="Boards of Canada", cover_jpg=FAKE_JPG, seed=0x12,
        )
        make_mp3(
            os.path.join(music_dir, "Boards of Canada", "2020 - Geogaddi", "01 - Dawn.mp3"),
            "Dawn Chorus", "Boards of Canada", "Geogaddi", "2020", 1,
            "Ambient; Electronic", mood="Melancholic; Chill", bpm=82,
            album_artist="Boards of Canada", seed=0x13,
        )
        make_flac(
            os.path.join(music_dir, "Tycho", "2018 - Awake", "01 - Awake.flac"),
            "Awake", "Tycho", "Awake", "2018", 1,
            "Ambient; Downtempo; Electronic", mood="Chill; Focus", bpm=90,
            album_artist="Tycho",
        )
        make_flac(
            os.path.join(music_dir, "Tycho", "2018 - Awake", "02 - Montana.flac"),
            "Montana", "Tycho", "Awake", "2018", 2,
            "Ambient; Electronic", mood="Chill; Atmospheric", bpm=86,
            album_artist="Tycho",
        )
        make_mp3(
            os.path.join(music_dir, "Carbon Based Lifeforms", "2021 - Interloper", "01 - Photosynthesis.mp3"),
            "Photosynthesis", "Carbon Based Lifeforms", "Interloper", "2021", 1,
            "Ambient; Downtempo; Psybient", mood="Chill; Late Night", bpm=85,
            album_artist="Carbon Based Lifeforms", seed=0x21,
        )
        make_mp3(
            os.path.join(music_dir, "Carbon Based Lifeforms", "2021 - Interloper", "02 - Frog.mp3"),
            "Frog", "Carbon Based Lifeforms", "Interloper", "2021", 2,
            "Ambient; Electronic", mood="Focus; Late Night", bpm=88,
            album_artist="Carbon Based Lifeforms", seed=0x22,
        )

        # Cluster B: Industrial / Heavy Metal / Workout (~1994-1998, 152-160 BPM)
        # Also include numeric ID3v1/Winamp genres ((138)=Black Metal, 9=Metal, Other=dropped)
        # and dirty TIT1/TXXX:STYLE tags to prove Mood Radio stays 100% mood-only!
        make_mp3(
            os.path.join(music_dir, "Nine Inch Nails", "1994 - Downward Spiral", "01 - March.mp3"),
            "March of the Pigs", "Nine Inch Nails", "Downward Spiral", "1994", 1,
            "Industrial; 9; Other", mood="Dark; Aggressive; Stoner Rock", bpm=158,
            album_artist="Nine Inch Nails", seed=0x31,
            tit1="26. October 2021", txxx_style="Doom Metal",
        )
        make_mp3(
            os.path.join(music_dir, "Nine Inch Nails", "1994 - Downward Spiral", "02 - Closer.mp3"),
            "Closer", "Nine Inch Nails", "Downward Spiral", "1994", 2,
            "Industrial; Metal", mood="Dark; Energetic; Stoner Rock", bpm=152,
            album_artist="Nine Inch Nails", seed=0x32,
            tit1="Altare Productions Lp002", txxx_style="Doom Metal",
        )
        make_mp3(
            os.path.join(music_dir, "Rammstein", "1997 - Sehnsucht", "01 - Du Hast.mp3"),
            "Du Hast", "Rammstein", "Sehnsucht", "1997", 1,
            "Industrial; (138); 9", mood="Workout; Energetic", bpm=160,
            album_artist="Rammstein", seed=0x41,
        )

        # Cluster C: Jazz / Custom Mood Tag ("Nocturnal") inside Music root
        make_flac(
            os.path.join(music_dir, "Miles Davis", "1959 - Kind of Blue", "01 - So What.flac"),
            "So What", "Miles Davis", "Kind of Blue", "1959", 1,
            "Jazz; Acoustic", mood="Nocturnal; Chill", bpm=96,
            album_artist="Miles Davis",
        )
        make_flac(
            os.path.join(music_dir, "Miles Davis", "1959 - Kind of Blue", "02 - Blue in Green.flac"),
            "Blue in Green", "Miles Davis", "Kind of Blue", "1959", 2,
            "Jazz; Acoustic", mood="Nocturnal; Melancholic", bpm=72,
            album_artist="Miles Davis",
        )

        # Downloads/Soulseek inbox track (MUST be indexed by Web UI Music tab,
        # but strictly EXCLUDED from OpenSubsonic, Radio & Album-First Enricher!)
        make_mp3(
            os.path.join(slsk_dir, "Soulseek Inbox Artist", "2023 - Unsorted Inbox", "01 - Inbox Track.mp3"),
            "Inbox Track", "Soulseek Inbox Artist", "Unsorted Inbox", "2023", 1,
            "Vaporwave; Synthwave", mood="Haunting", bpm=110,
            album_artist="Soulseek Inbox Artist", cover_jpg=FAKE_JPG, seed=0x77,
        )

        proc = subprocess.Popen(
            [WEBD, "--port", str(port), "--tls-port", "0", "--webroot", WEBUI,
             "--cfg-dir", cfg_dir, "--data-root", data_dir],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
        )
        try:
            # Wait for HTTP readiness
            for _ in range(50):
                try:
                    st, _, _ = req(port, "GET", "/api/auth/status")
                    if st == 200:
                        break
                except Exception:
                    time.sleep(0.1)
            else:
                raise RuntimeError("korra-webd failed to start")

            # Login as admin via Web UI
            st, hdrs, js = req_json(port, "POST", "/api/auth/login", {"password": "korra"})
            assert st == 200 and js.get("ok"), f"login failed: {st} {js}"
            cookie = hdrs["set-cookie"].split(";")[0]
            auth_h = {"Cookie": cookie}

            # Trigger music scan (default music_dir=<data_dir>/Music, slsk_dir=<data_dir>/Downloads/Soulseek)
            st, _, js = req_json(port, "POST", "/api/music/rescan", headers=auth_h)
            assert st == 200 and js.get("ok"), f"rescan failed: {st} {js}"
            for _ in range(60):
                st, _, stjs = req_json(port, "GET", "/api/music/status", headers=auth_h)
                if not stjs.get("scanning") and stjs.get("total_tracks", 0) >= 13:
                    break
                time.sleep(0.1)
            assert stjs["total_tracks"] == 13, f"expected 13 tracks (12 Music + 1 Soulseek), got {stjs}"

            # Confirm Web UI /api/music/tracks still sees the Soulseek inbox track (for tagging & moving)
            st, _, slsk_tr = req_json(port, "GET", "/api/music/tracks?root=1&limit=20", headers=auth_h)
            assert st == 200 and len(slsk_tr["tracks"]) == 1
            slsk_track = slsk_tr["tracks"][0]
            assert slsk_track["artist"] == "Soulseek Inbox Artist" and slsk_track["root"] == 1

            # ---- T1: OpenSubsonic Discovery, Scoped Auth, Code 41 Negotiation & Revocation ----
            ext = sub_get(port, "getOpenSubsonicExtensions")
            assert ext["status"] == "ok" and ext["openSubsonic"] is True
            ext_names = {e["name"] for e in ext["openSubsonicExtensions"]}
            assert "apiKeyAuthentication" in ext_names and "formPost" in ext_names

            # Create subsonic token AND an abs token (for scope isolation test)
            st, _, sub_tok = req_json(port, "POST", "/api/system/app-passwords",
                                      {"label": "FiiO M6", "scope": "subsonic"}, headers=auth_h)
            assert st == 200 and sub_tok["ok"] and sub_tok["scope"] == "subsonic"
            sub_user = sub_tok["username"]
            sub_pass = sub_tok["password"]
            sub_id = sub_tok["id"]

            st, _, abs_tok = req_json(port, "POST", "/api/system/app-passwords",
                                      {"label": "ABS Only", "scope": "abs"}, headers=auth_h)
            assert st == 200 and abs_tok["ok"]

            # Legacy MD5 t+s MUST return Subsonic error 41 so GabagoolOS auto-upgrades to apiKeyAuthentication!
            r41 = sub_get(port, "ping.view", {"u": sub_user, "t": "deadbeef" * 4, "s": "abc123"})
            assert r41["status"] == "failed" and r41["error"]["code"] == 41, f"expected 41, got {r41}"

            # Wrong scope (abs token) and admin password rejected (code 40)
            r_abs = sub_get(port, "ping", {"apiKey": abs_tok["password"]})
            assert r_abs["status"] == "failed" and r_abs["error"]["code"] == 40
            r_adm = sub_get(port, "ping", {"u": "admin", "p": "korra"})
            assert r_adm["status"] == "failed" and r_adm["error"]["code"] == 40

            # Valid auth methods: raw apiKey, user:pw apiKey, u+p, enc:hex, Basic, POST formPost
            assert sub_get(port, "ping", {"apiKey": sub_pass})["status"] == "ok"
            assert sub_get(port, "ping.view", {"apiKey": f"{sub_user}:{sub_pass}"})["status"] == "ok"
            assert sub_get(port, "ping", {"u": sub_user, "p": sub_pass})["status"] == "ok"
            assert sub_get(port, "ping", {"u": sub_user, "p": "enc:" + sub_pass.encode().hex()})["status"] == "ok"
            b64 = base64.b64encode(f"{sub_user}:{sub_pass}".encode()).decode()
            assert sub_get(port, "ping", {}, headers={"Authorization": f"Basic {b64}"})["status"] == "ok"
            st, _, post_js = req_json(
                port, "POST", "/rest/ping",
                body=urllib.parse.urlencode({"apiKey": sub_pass, "f": "json", "v": "1.16.1", "c": "m6"}).encode(),
                headers={"Content-Type": "application/x-www-form-urlencoded"},
            )
            assert st == 200 and post_js["subsonic-response"]["status"] == "ok"
            print("  [PASS] T1: OpenSubsonic discovery, code 41 apiKey negotiation & scoped auth")

            ap = {"apiKey": sub_pass}

            # ---- T2: Core OpenSubsonic Browse, Search, Album Lists, Stream Range & Cover Art ----
            assert sub_get(port, "getLicense", ap)["license"]["valid"] is True
            assert sub_get(port, "getUser", ap)["user"]["streamRole"] is True
            assert len(sub_get(port, "getMusicFolders", ap)["musicFolders"]["musicFolder"]) >= 1

            artists_r = sub_get(port, "getArtists", ap)["artists"]["index"]
            all_artists = [a for idx in artists_r for a in idx["artist"]]
            by_name = {a["name"]: a for a in all_artists}
            assert len(all_artists) == 6, f"expected 6 artists, got {list(by_name.keys())}"
            assert "Boards of Canada" in by_name and "Tycho" in by_name and "Miles Davis" in by_name

            boc_id = by_name["Boards of Canada"]["id"]
            boc_detail = sub_get(port, "getArtist", {**ap, "id": boc_id})["artist"]
            assert boc_detail["albumCount"] == 2 and len(boc_detail["album"]) == 2
            tom_al = [a for a in boc_detail["album"] if a["name"] == "Tomorrow"][0]

            al_detail = sub_get(port, "getAlbum", {**ap, "id": tom_al["id"]})["album"]
            assert len(al_detail["song"]) == 2
            reach_song = [s for s in al_detail["song"] if "Reach" in s["title"]][0]
            assert reach_song["bpm"] == 84 and "Chill" in reach_song["moods"]

            one_song = sub_get(port, "getSong", {**ap, "id": reach_song["id"]})["song"]
            assert one_song["id"] == reach_song["id"] and one_song["artistId"] == boc_id

            for sort_t in ("alphabeticalByName", "newest", "random", "byYear", "byGenre"):
                q = {**ap, "type": sort_t, "size": "20"}
                if sort_t == "byYear":
                    q.update({"fromYear": "1990", "toYear": "2000"})
                if sort_t == "byGenre":
                    q["genre"] = "Ambient"
                als = sub_get(port, "getAlbumList2", q)["albumList2"]["album"]
                assert len(als) >= 1, f"getAlbumList2 type={sort_t} empty"
                if sort_t == "byYear":
                    assert all(1990 <= a["year"] <= 2000 for a in als)

            sr = sub_get(port, "search3", {**ap, "query": "Boards"})["searchResult3"]
            assert len(sr["artist"]) == 1 and len(sr["album"]) == 2 and len(sr["song"]) == 3, f"unexpected search3: {sr}"

            # Stream 200, 206 Range, 416
            st, sh, sdata = req(port, "GET", f"/rest/stream?id={reach_song['id']}&apiKey={sub_pass}")
            assert st == 200 and sdata == boc_raw, f"stream mismatch: {st} len={len(sdata)} vs {len(boc_raw)}"
            st, sh, rdata = req(port, "GET", f"/rest/stream?id={reach_song['id']}&apiKey={sub_pass}",
                                headers={"Range": "bytes=100-299"})
            assert st == 206 and rdata == boc_raw[100:300]
            st, _, _ = req(port, "GET", f"/rest/stream?id={reach_song['id']}&apiKey={sub_pass}",
                           headers={"Range": f"bytes={len(boc_raw) + 100}-"})
            assert st == 416

            # Cover Art (embedded JPEG)
            st, ch, cdata = req(port, "GET", f"/rest/getCoverArt?id={reach_song['coverArt']}&apiKey={sub_pass}")
            assert st == 200 and cdata == FAKE_JPG and "image/jpeg" in ch.get("content-type", "")

            # Strict Music-only isolation: Downloads/Soulseek MUST NEVER appear in OpenSubsonic!
            assert "Soulseek Inbox Artist" not in by_name
            sr_slsk = sub_get(port, "search3", {**ap, "query": "Inbox"})["searchResult3"]
            assert not sr_slsk["artist"] and not sr_slsk["album"] and not sr_slsk["song"], f"Soulseek leaked in search3: {sr_slsk}"
            als_all = sub_get(port, "getAlbumList2", {**ap, "type": "alphabeticalByName", "size": "50"})["albumList2"]["album"]
            assert all(a["name"] != "Unsorted Inbox" for a in als_all), f"Soulseek leaked in albumList2: {als_all}"
            r_slsk_song = sub_get(port, "getSong", {**ap, "id": slsk_track["id"]})
            assert r_slsk_song["status"] == "failed" and r_slsk_song["error"]["code"] == 70
            r_slsk_al = sub_get(port, "getAlbum", {**ap, "id": f"al-{slsk_track['folder_id']}"})
            assert r_slsk_al["status"] == "failed" and r_slsk_al["error"]["code"] == 70
            r_slsk_st = sub_get(port, "stream", {**ap, "id": slsk_track["id"]})
            assert r_slsk_st["status"] == "failed" and r_slsk_st["error"]["code"] == 70
            for cov_id in (slsk_track["cover_id"], slsk_track["id"], f"al-{slsk_track['folder_id']}"):
                st_c, _, _ = req(port, "GET", f"/rest/getCoverArt?id={cov_id}&apiKey={sub_pass}")
                assert st_c == 404, f"Soulseek cover leaked for {cov_id}: HTTP {st_c}"
            slsk_pl = sub_get(port, "createPlaylist", {**ap, "name": "SlskReject", "songId": slsk_track["id"]})["playlist"]
            assert slsk_pl["songCount"] == 0
            assert sub_get(port, "deletePlaylist", {**ap, "id": slsk_pl["id"]})["status"] == "ok"
            print("  [PASS] T2: Artists/Albums/Songs/Search3, Range Stream, Cover Art & Soulseek exclusion")

            # ---- T3: Offline Artist Radio, Style Radio & Mood Radio ----
            info = sub_get(port, "getArtistInfo2", {**ap, "id": boc_id, "count": "10"})["artistInfo2"]
            sim_names = [a["name"] for a in info["similarArtist"]]
            assert "Tycho" in sim_names[:2] and "Carbon Based Lifeforms" in sim_names[:2], (
                f"expected Tycho & CBL as top similar artists for BoC, got {sim_names}"
            )

            sim_songs = sub_get(port, "getSimilarSongs2", {**ap, "id": boc_id, "count": "20"})["similarSongs2"]["song"]
            assert len(sim_songs) >= 6
            top5_artists = {s["artist"] for s in sim_songs[:5]}
            assert "Boards of Canada" in top5_artists or "Tycho" in top5_artists or "Carbon Based Lifeforms" in top5_artists
            # Diversity check: never >2 identical artists back-to-back in top 6
            for i in range(len(sim_songs) - 2):
                assert not (sim_songs[i]["artist"] == sim_songs[i + 1]["artist"] == sim_songs[i + 2]["artist"]), (
                    f"artist diversity violated: {[s['artist'] for s in sim_songs]}"
                )

            genres = sub_get(port, "getGenres", ap)["genres"]["genre"]
            g_names = [g["value"] for g in genres]
            assert g_names == sorted(g_names, key=str.lower), f"getGenres not alphabetical: {g_names}"
            g_map = {g["value"]: g["songCount"] for g in genres}
            assert g_map.get("Ambient", 0) == 7 and g_map.get("Industrial", 0) == 3 and g_map.get("Jazz", 0) == 2
            assert g_map.get("Metal", 0) == 3 and g_map.get("Black Metal", 0) == 1 and g_map.get("Doom Metal", 0) == 2, f"ID3v1/STYLE decode failed: {g_map}"
            assert "Other" not in g_map and "9" not in g_map and "(138)" not in g_map, f"dirty genre leaked: {g_map}"
            assert "Vaporwave" not in g_map and "Synthwave" not in g_map, f"Soulseek genre leaked: {g_map}"
            assert not sub_get(port, "getSongsByGenre", {**ap, "genre": "Vaporwave", "count": "10"})["songsByGenre"]["song"]
            assert not sub_get(port, "getRandomSongs", {**ap, "genre": "Mood:haunting", "size": "10"})["randomSongs"]["song"]

            by_g = sub_get(port, "getSongsByGenre", {**ap, "genre": "Industrial", "count": "10"})["songsByGenre"]["song"]
            assert len(by_g) == 3 and all("Industrial" in s["genre"] for s in by_g)

            # Mood Radio via OpenSubsonic getRandomSongs?genre=Mood:<slug>
            chill_songs = sub_get(port, "getRandomSongs", {**ap, "genre": "Mood:chill", "size": "20"})["randomSongs"]["song"]
            assert len(chill_songs) >= 5
            assert all(s["artist"] != "Rammstein" for s in chill_songs[:5]), f"Rammstein leaked into chill top: {chill_songs}"

            wk_songs = sub_get(port, "getRandomSongs", {**ap, "genre": "Mood:workout", "size": "20"})["randomSongs"]["song"]
            assert len(wk_songs) >= 1 and any(s["artist"] in ("Rammstein", "Nine Inch Nails") for s in wk_songs)

            # Custom TMOO/MOOD tag ("Nocturnal") works in Mood Radio too!
            noc_songs = sub_get(port, "getRandomSongs", {**ap, "genre": "Mood:nocturnal", "size": "10"})["randomSongs"]["song"]
            assert len(noc_songs) == 2 and all(s["artist"] == "Miles Davis" for s in noc_songs)

            # Era radio via fromYear/toYear
            era_songs = sub_get(port, "getRandomSongs", {**ap, "fromYear": "1950", "toYear": "1970", "size": "10"})["randomSongs"]["song"]
            assert len(era_songs) == 2 and all(s["artist"] == "Miles Davis" for s in era_songs)

            # Web UI /api/music/radio/options & /api/music/radio (Music-only, alphabetical styles, mood-only!)
            st, _, ropt = req_json(port, "GET", "/api/music/radio/options", headers=auth_h)
            assert st == 200 and ropt["ok"]
            assert "has_lastfm_key" not in ropt
            opt_genres = [g["name"] for g in ropt["genres"]]
            assert opt_genres == sorted(opt_genres, key=str.lower), f"radio options genres not alphabetical: {opt_genres}"
            mood_slugs = {m["slug"] for m in ropt["moods"]}
            mood_labels = {m["label"].lower() for m in ropt["moods"]}
            assert "chill" in mood_slugs and "nocturnal" in mood_slugs and "haunting" not in mood_slugs
            assert "acoustic" not in mood_slugs and "retro" not in mood_slugs, f"non-mood preset in Mood Radio: {mood_slugs}"
            for bad_mood in ("stoner rock", "doom metal", "26. october 2021", "altare productions lp002"):
                assert bad_mood not in mood_labels, f"style/junk leaked into Mood Radio: {mood_labels}"
            assert all(a["name"] != "Soulseek Inbox Artist" for a in ropt["artists"])
            assert all(g["name"] != "Vaporwave" for g in ropt["genres"])
            st, _, slsk_rad = req_json(port, "GET", f"/api/music/radio?mode=artist&seed={slsk_track['id']}&limit=10", headers=auth_h)
            assert st == 200 and slsk_rad["ok"] and len(slsk_rad["tracks"]) == 0
            st, _, ar_rad = req_json(port, "GET", f"/api/music/radio?mode=artist&seed={boc_id}&limit=10", headers=auth_h)
            assert st == 200 and ar_rad["ok"] and len(ar_rad["tracks"]) >= 5 and len(ar_rad["similar_artists"]) >= 2
            assert ar_rad["similar_artists"][0]["name"] in ("Tycho", "Carbon Based Lifeforms")
            assert all(t["root"] == 0 for t in ar_rad["tracks"])
            print("  [PASS] T3: Artist/Style/Mood Radio (alphabetical styles, ID3v1 decode, mood-only & Music-only)")

            # ---- T4: Virtual Mood Playlists, User .m3u8 Playlists, Starred Sync & Scrobble ----
            pls = sub_get(port, "getPlaylists", ap)["playlists"]["playlist"]
            virt_chill = [p for p in pls if p["id"] == "pl-mood-chill"]
            assert len(virt_chill) == 1, f"virtual mood playlist missing: {pls}"
            vp_detail = sub_get(port, "getPlaylist", {**ap, "id": "pl-mood-chill"})["playlist"]
            assert len(vp_detail["entry"]) >= 5
            del_virt = sub_get(port, "deletePlaylist", {**ap, "id": "pl-mood-chill"})
            assert del_virt["status"] == "failed" and del_virt["error"]["code"] == 50

            # User playlist CRUD
            tycho_song = sub_get(port, "search3", {**ap, "query": "Awake"})["searchResult3"]["song"][0]
            cpl = sub_get(port, "createPlaylist", {**ap, "name": "Road Trip", "songId": [reach_song["id"], tycho_song["id"]]})["playlist"]
            assert cpl["songCount"] == 2 and len(cpl["entry"]) == 2
            upl = sub_get(port, "updatePlaylist", {**ap, "playlistId": cpl["id"], "songIndexToRemove": "0"})
            assert upl["status"] == "ok"
            cpl2 = sub_get(port, "getPlaylist", {**ap, "id": cpl["id"]})["playlist"]
            assert len(cpl2["entry"]) == 1 and cpl2["entry"][0]["id"] == tycho_song["id"]
            assert sub_get(port, "deletePlaylist", {**ap, "id": cpl["id"]})["status"] == "ok"

            # Starred sync between OpenSubsonic & Web UI
            assert sub_get(port, "star", {**ap, "id": reach_song["id"], "albumId": tom_al["id"], "artistId": boc_id})["status"] == "ok"
            st, _, wstar = req_json(port, "POST", "/api/music/star", {"id": tycho_song["id"], "starred": True}, headers=auth_h)
            assert st == 200 and wstar["ok"] and wstar["starred"] is True
            st2 = sub_get(port, "getStarred2", ap)["starred2"]
            starred_song_ids = {s["id"] for s in st2["song"]}
            assert reach_song["id"] in starred_song_ids and tycho_song["id"] in starred_song_ids
            assert any(a["id"] == tom_al["id"] for a in st2["album"])
            assert any(a["id"] == boc_id for a in st2["artist"])
            assert sub_get(port, "unstar", {**ap, "id": reach_song["id"]})["status"] == "ok"
            st2_after = sub_get(port, "getStarred2", ap)["starred2"]
            assert reach_song["id"] not in {s["id"] for s in st2_after["song"]}

            # Scrobble updates recent/frequent album lists
            assert sub_get(port, "scrobble", {**ap, "id": reach_song["id"], "submission": "true"})["status"] == "ok"
            freq = sub_get(port, "getAlbumList2", {**ap, "type": "frequent", "size": "5"})["albumList2"]["album"]
            assert len(freq) >= 1 and freq[0]["id"] == tom_al["id"]

            # korraSyncManifest: fast incremental library sync manifest (Music only, optional path filter)
            st, _, raw_m = req(port, "GET", f"/rest/korraSyncManifest.view?{urllib.parse.urlencode(ap)}")
            assert st == 200, f"korraSyncManifest failed: {st} {raw_m[:120]}"
            mlines = [ln for ln in raw_m.decode("utf-8").splitlines() if ln.strip()]
            hdr_cols = mlines[0].split("\t")
            assert hdr_cols[0] == "KSM1" and int(hdr_cols[1]) == len(mlines) - 1 and int(hdr_cols[1]) >= 10
            m_rels = [ln.split("\t")[5] for ln in mlines[1:]]
            assert all("Soulseek" not in p and "soulseek" not in p.lower() for p in m_rels), f"Soulseek leaked into sync manifest: {m_rels}"
            assert any("Boards of Canada" in p for p in m_rels)
            # Leading "Music" maps cleanly to full Music root
            st, _, raw_m2 = req(port, "GET", f"/rest/korraSyncManifest.view?{urllib.parse.urlencode({**ap, 'path': '/Music'})}")
            assert st == 200 and raw_m2 == raw_m
            # Subfolder filter strips prefix cleanly
            st, _, raw_sub = req(port, "GET", f"/rest/korraSyncManifest.view?{urllib.parse.urlencode({**ap, 'path': 'Boards of Canada'})}")
            assert st == 200
            slines = [ln for ln in raw_sub.decode("utf-8").splitlines() if ln.strip()]
            assert slines[0].startswith("KSM1\t") and int(slines[0].split("\t")[1]) == len(slines) - 1 and len(slines) >= 3
            assert all(not ln.split("\t")[5].startswith("Boards of Canada/") for ln in slines[1:])
            # Traversal rejected
            bad_m = sub_get(port, "korraSyncManifest", {**ap, "path": "../Downloads"})
            assert bad_m["status"] == "failed" and bad_m["error"]["code"] == 10

            # Revoke subsonic App Password -> immediately rejected!
            st, _, rev = req_json(port, "POST", "/api/system/app-passwords/revoke", {"id": sub_id}, headers=auth_h)
            assert st == 200 and rev["ok"]
            r_rev = sub_get(port, "ping", ap)
            assert r_rev["status"] == "failed" and r_rev["error"]["code"] == 40
            print("  [PASS] T4: Virtual Mood playlists, .m3u8 CRUD, Starred sync, Scrobble & token revocation")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except Exception:
                proc.kill()

    test_homonym_enricher()
    test_listenbrainz_scrobbling()
    test_lastfm_scrobbling()
    print("ALL OPENSUBSONIC, RADIO, LISTENBRAINZ & LAST.FM TESTS PASSED (7/7)!")


def test_homonym_enricher():
    """T5: Album-First Enricher + Homonym Separation (Celeste Metal vs Pop, Whitehorse Sludge vs Folk)."""
    mock_port = free_port()
    req_log = []

    class MockMetaHandler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def _send_json(self, obj, code=200):
            body = json.dumps(obj).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            u = urllib.parse.urlparse(self.path)
            qs = urllib.parse.parse_qs(u.query)
            req_log.append(u.path)

            # ---- Deezer Album Search / Details / Related / Track BPM ----
            if u.path == "/deezer/search/album":
                q = (qs.get("q", [""])[0]).lower()
                if "celeste" in q and "assassine" in q:
                    return self._send_json({"data": [
                        {"id": 267847462, "title": "Assassine(s)", "nb_tracks": 2,
                         "artist": {"id": 9470236, "name": "Celeste"}},
                    ]})
                if "celeste" in q and "not your muse" in q:
                    return self._send_json({"data": [
                        {"id": 203344, "title": "Not Your Muse (Deluxe)", "nb_tracks": 2,
                         "artist": {"id": 361250, "name": "Celeste"}},
                    ]})
                if "whitehorse" in q and "raised into darkness" in q:
                    return self._send_json({"data": [
                        {"id": 888010, "title": "Raised into Darkness", "nb_tracks": 2,
                         "artist": {"id": 888001, "name": "Whitehorse"}},
                    ]})
                if "whitehorse" in q and "leave no bridge" in q:
                    return self._send_json({"data": [
                        {"id": 155850, "title": "Leave No Bridge Unburned", "nb_tracks": 2,
                         "artist": {"id": 155853, "name": "Whitehorse"}},
                    ]})
                if "amenra" in q:
                    return self._send_json({"data": [
                        {"id": 777010, "title": "Mass VI", "nb_tracks": 2,
                         "artist": {"id": 777001, "name": "Amenra"}},
                    ]})
                if "lianne la havas" in q:
                    return self._send_json({"data": [
                        {"id": 666010, "title": "Blood", "nb_tracks": 2,
                         "artist": {"id": 666001, "name": "Lianne La Havas"}},
                    ]})
                return self._send_json({"data": []})

            if u.path.startswith("/deezer/album/"):
                aid = u.path.rsplit("/", 1)[-1]
                albums = {
                    "267847462": ("2022-01-28", ["Metal"], [{"id": 1001, "title": "Des torrents de coups"}]),
                    "203344":    ("2021-01-29", ["Soul", "Pop"], [{"id": 1002, "title": "Stop This Flame"}]),
                    "888010":    ("2014-05-01", ["Metal"], [{"id": 1003, "title": "Fire to Light the Way"}]),
                    "155850":    ("2015-02-17", ["Folk", "Country"], [{"id": 1004, "title": "Baby What's Wrong"}]),
                    "777010":    ("2017-10-20", ["Metal"], [{"id": 1005, "title": "Children of the Eye"}]),
                    "666010":    ("2015-07-31", ["Soul"], [{"id": 1006, "title": "Unstoppable"}]),
                }
                if aid in albums:
                    rd, gs, trs = albums[aid]
                    return self._send_json({
                        "release_date": rd,
                        "genres": {"data": [{"name": g} for g in gs]},
                        "tracks": {"data": trs},
                    })
                return self._send_json({}, 404)

            if u.path.startswith("/deezer/track/"):
                tid = u.path.rsplit("/", 1)[-1]
                bpms = {"1001": 152, "1002": 96, "1003": 144, "1004": 108, "1005": 140, "1006": 94}
                return self._send_json({"bpm": bpms.get(tid, 0)})

            if u.path.startswith("/deezer/artist/") and u.path.endswith("/related"):
                ar_id = u.path.split("/")[3]
                rels = {
                    # Deliberately include "Whitehorse" in Metal Celeste's related list
                    # to verify Tag-Coherence Gate links ONLY Whitehorse (Sludge) and BLOCKS Whitehorse (Folk/Country)!
                    "9470236": ["Amenra", "Whitehorse", "Regarde Les Hommes Tomber"],
                    "361250":  ["Lianne La Havas", "Joy Crookes", "Arlo Parks"],
                    "888001":  ["Celeste", "Amenra", "Neurosis"],
                    "155853":  ["The Tallest Man on Earth", "Shakey Graves"],
                    "777001":  ["Celeste", "Whitehorse", "Cult of Luna"],
                    "666001":  ["Celeste", "Michael Kiwanuka"],
                }
                return self._send_json({"data": [{"name": x} for x in rels.get(ar_id, [])]})

            # ---- MusicBrainz release-group & MBID artist ----
            if u.path == "/mb/ws/2/release-group/":
                q = (qs.get("query", [""])[0]).lower()
                if "celeste" in q and "assassine" in q:
                    return self._send_json({"release-groups": [{
                        "id": "rg-cel-metal", "title": "Assassine(s)", "first-release-date": "2022",
                        "artist-credit": [{"artist": {"id": "11111111-1111-1111-1111-111111111111", "name": "Celeste", "disambiguation": "French post-metal band"}}],
                        "tags": [{"name": "black metal", "count": 5}, {"name": "sludge metal", "count": 4}, {"name": "dark", "count": 3}],
                    }]})
                if "celeste" in q and "not your muse" in q:
                    return self._send_json({"release-groups": [{
                        "id": "rg-cel-soul", "title": "Not Your Muse", "first-release-date": "2021",
                        "artist-credit": [{"artist": {"id": "22222222-2222-2222-2222-222222222222", "name": "Celeste", "disambiguation": "British soul singer"}}],
                        "tags": [{"name": "soul", "count": 6}, {"name": "pop", "count": 4}, {"name": "chill", "count": 2}],
                    }]})
                if "whitehorse" in q and "raised into darkness" in q:
                    return self._send_json({"release-groups": [{
                        "id": "rg-wh-sludge", "title": "Raised into Darkness", "first-release-date": "2014",
                        "artist-credit": [{"artist": {"id": "33333333-3333-3333-3333-333333333333", "name": "Whitehorse", "disambiguation": "Australian sludge band"}}],
                        "tags": [{"name": "sludge metal", "count": 5}, {"name": "doom metal", "count": 4}, {"name": "dark", "count": 3}],
                    }]})
                if "whitehorse" in q and "leave no bridge" in q:
                    return self._send_json({"release-groups": [{
                        "id": "rg-wh-folk", "title": "Leave No Bridge Unburned", "first-release-date": "2015",
                        "artist-credit": [{"artist": {"id": "44444444-4444-4444-4444-444444444444", "name": "Whitehorse", "disambiguation": "Canadian folk duo"}}],
                        "tags": [{"name": "indie folk", "count": 5}, {"name": "alt-country", "count": 4}],
                    }]})
                if "amenra" in q:
                    # Simulate MusicBrainz 503 outage on Amenra to verify TheAudioDB MBID + ListenBrainz keyless fallback!
                    return self._send_json({"error": "busy"}, 503)
                if "lianne la havas" in q:
                    return self._send_json({"release-groups": [{
                        "id": "rg-lh", "title": "Blood", "first-release-date": "2015",
                        "artist-credit": [{"artist": {"id": "66666666-6666-6666-6666-666666666666", "name": "Lianne La Havas", "disambiguation": "British singer"}}],
                        "tags": [{"name": "neo-soul", "count": 7}, {"name": "soul", "count": 6}, {"name": "chill", "count": 3}],
                    }]})
                return self._send_json({"release-groups": []})

            if u.path.startswith("/mb/ws/2/artist/"):
                mbid = u.path.rsplit("/", 1)[-1]
                mt = {
                    "11111111-1111-1111-1111-111111111111": ([{"name": "post-metal", "count": 5}], [{"name": "blackened hardcore", "count": 4}]),
                    "22222222-2222-2222-2222-222222222222": ([{"name": "neo-soul", "count": 5}], [{"name": "r&b", "count": 4}]),
                    "33333333-3333-3333-3333-333333333333": ([{"name": "sludge metal", "count": 4}], [{"name": "noise", "count": 3}]),
                    "44444444-4444-4444-4444-444444444444": ([{"name": "country", "count": 4}], [{"name": "americana", "count": 3}]),
                    "55555555-5555-5555-5555-555555555555": ([{"name": "sludge metal", "count": 6}], [{"name": "doom metal", "count": 5}]),
                    "66666666-6666-6666-6666-666666666666": ([{"name": "soul", "count": 6}], [{"name": "r&b", "count": 5}]),
                }
                g, t = mt.get(mbid, ([], []))
                return self._send_json({"genres": g, "tags": t})

            # ---- ListenBrainz Similar Artists + Keyless Artist Metadata Tags Fallback ----
            if u.path == "/lb-api/1/metadata/artist/":
                mbid = qs.get("artist_mbids", [""])[0]
                if mbid == "55555555-5555-5555-5555-555555555555":
                    return self._send_json([{
                        "artist_mbid": mbid, "name": "Amenra",
                        "tag": {"artist": [
                            {"tag": "post-metal", "count": 12},
                            {"tag": "sludge metal", "count": 10},
                            {"tag": "dark", "count": 5},
                        ]},
                    }])
                return self._send_json([])

            if u.path == "/lb/similar-artists/json":
                mbid = qs.get("artist_mbids", [""])[0]
                lbs = {
                    "11111111-1111-1111-1111-111111111111": [{"name": "Amenra", "score": 900}, {"name": "Whitehorse", "score": 700}],
                    "22222222-2222-2222-2222-222222222222": [{"name": "Lianne La Havas", "score": 950}],
                    "55555555-5555-5555-5555-555555555555": [{"name": "Celeste", "score": 880}, {"name": "Whitehorse", "score": 710}],
                }
                return self._send_json(lbs.get(mbid, []))

            # ---- Bandcamp Free Keyless Album Search + tralbum_details (with isloc & noise tags!) ----
            if u.path == "/bandcamp/api/fuzzysearch/2/app_autocomplete":
                q = (qs.get("q", [""])[0]).lower()
                if "celeste" in q and "assassine" in q:
                    return self._send_json({"results": [
                        {"type": "a", "band_name": "CELESTE", "name": "Assassine(s)", "band_id": 3245, "id": 2444},
                    ]})
                if "whitehorse" in q and "raised into darkness" in q:
                    return self._send_json({"results": [
                        {"type": "a", "band_name": "Whitehorse", "name": "Raised Into Darkness", "band_id": 1805, "id": 3391},
                    ]})
                if "whitehorse" in q and "leave no bridge" in q:
                    return self._send_json({"results": [
                        {"type": "a", "band_name": "Whitehorse", "name": "Leave No Bridge Unburned", "band_id": 1691, "id": 2591},
                    ]})
                return self._send_json({"results": []})

            if u.path == "/bandcamp/api/mobile/24/tralbum_details":
                aid = qs.get("tralbum_id", [""])[0]
                bc_albums = {
                    "2444": (1643328000, [{"title": "Des torrents de coups"}], [
                        {"name": "Blackened Hardcore", "isloc": False},
                        {"name": "Aggressive", "isloc": False},
                        {"name": "Lyon", "isloc": True, "geoname": {"name": "Lyon"}},
                        {"name": "cassette", "isloc": False},
                    ]),
                    "3391": (1400112000, [{"title": "Fire to Light the Way"}], [
                        {"name": "Sludge Metal", "isloc": False},
                        {"name": "Grindcore", "isloc": False},
                        {"name": "Melbourne", "isloc": True, "geoname": {"name": "Melbourne"}},
                    ]),
                    "2591": (1424131200, [{"title": "Baby What's Wrong"}], [
                        {"name": "Indie Folk", "isloc": False},
                        {"name": "Toronto", "isloc": True, "geoname": {"name": "Toronto"}},
                    ]),
                }
                if aid in bc_albums:
                    rd, trs, tgs = bc_albums[aid]
                    return self._send_json({"release_date": rd, "tracks": trs, "tags": tgs})
                return self._send_json({}, 404)

            # ---- TheAudioDB Free Public Key Album Genre/Style/Mood + MBID Fallback ----
            if u.path == "/tadb/searchalbum.php":
                ar = (qs.get("s", [""])[0]).lower()
                al = (qs.get("a", [""])[0]).lower()
                if ar == "celeste" and "not your muse" in al:
                    return self._send_json({"album": [{
                        "strArtist": "Celeste", "strAlbum": "Not Your Muse", "intYearReleased": "2021",
                        "strGenre": "Soul", "strStyle": "Rock/Pop", "strMood": "Dreamy",
                        "strMusicBrainzArtistID": "22222222-2222-2222-2222-222222222222",
                    }]})
                if ar == "amenra" and "mass vi" in al:
                    return self._send_json({"album": [{
                        "strArtist": "Amenra", "strAlbum": "Mass VI", "intYearReleased": "2017",
                        "strGenre": "Post-Metal", "strStyle": "Metal", "strMood": "Confrontational",
                        "strMusicBrainzArtistID": "55555555-5555-5555-5555-555555555555",
                    }]})
                return self._send_json({"album": None})

            # ---- Discogs release styles ----
            if u.path == "/discogs/database/search":
                ar = qs.get("artist", [""])[0]
                rt = qs.get("release_title", [""])[0]
                if ar.lower() == "celeste" and "assassine" in rt.lower():
                    return self._send_json({"results": [{"title": "Celeste - Assassine(s)", "year": "2022", "style": ["Sludge Metal", "Black Metal"], "genre": ["Rock"]}]})
                if ar.lower() == "whitehorse" and "leave" in rt.lower():
                    return self._send_json({"results": [{"title": "Whitehorse - Leave No Bridge Unburned", "year": "2015", "style": ["Alt-Country", "Indie Folk"], "genre": ["Folk, World, & Country"]}]})
                return self._send_json({"results": []})

            self.send_response(404)
            self.end_headers()

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", mock_port), MockMetaHandler)
    thr = threading.Thread(target=srv.serve_forever, daemon=True)
    thr.start()

    port = free_port()
    try:
        with tempfile.TemporaryDirectory(prefix="korra_homonym_test_") as td:
            cfg_dir = os.path.join(td, "cfg")
            data_dir = os.path.join(td, "data")
            music_dir = os.path.join(data_dir, "Music")
            slsk_dir = os.path.join(data_dir, "Downloads", "Soulseek")
            os.makedirs(cfg_dir)
            os.makedirs(music_dir)
            os.makedirs(slsk_dir)

            # ALL 6 ALBUMS HAVE EMPTY GENRE / MOOD / BPM TAGS!
            # Only Artist, Album, Year, Title are present — testing pure Album-First Enrichment!
            p_cel_m = os.path.join(music_dir, "Celeste-FR", "2022 - Assassine(s)", "01 - Des torrents de coups.mp3")
            make_mp3(p_cel_m, "Des torrents de coups", "Celeste", "Assassine(s)", "2022", 1, "", album_artist="Celeste", seed=0x51)
            make_mp3(os.path.join(music_dir, "Celeste-FR", "2022 - Assassine(s)", "02 - De sorte.mp3"),
                     "De sorte que plus jamais", "Celeste", "Assassine(s)", "2022", 2, "", album_artist="Celeste", seed=0x52)

            p_cel_p = os.path.join(music_dir, "Celeste-UK", "2021 - Not Your Muse", "01 - Stop This Flame.mp3")
            make_mp3(p_cel_p, "Stop This Flame", "Celeste", "Not Your Muse", "2021", 1, "", album_artist="Celeste", seed=0x53)
            make_mp3(os.path.join(music_dir, "Celeste-UK", "2021 - Not Your Muse", "02 - Strange.mp3"),
                     "Strange", "Celeste", "Not Your Muse", "2021", 2, "", album_artist="Celeste", seed=0x54)

            make_mp3(os.path.join(music_dir, "Whitehorse-AU", "2014 - Raised into Darkness", "01 - Fire.mp3"),
                     "Fire to Light the Way", "Whitehorse", "Raised into Darkness", "2014", 1, "", album_artist="Whitehorse", seed=0x55)
            make_mp3(os.path.join(music_dir, "Whitehorse-AU", "2014 - Raised into Darkness", "02 - Salt.mp3"),
                     "Salt in the Wound", "Whitehorse", "Raised into Darkness", "2014", 2, "", album_artist="Whitehorse", seed=0x56)

            make_mp3(os.path.join(music_dir, "Whitehorse-CA", "2015 - Leave No Bridge Unburned", "01 - Baby.mp3"),
                     "Baby What's Wrong", "Whitehorse", "Leave No Bridge Unburned", "2015", 1, "", album_artist="Whitehorse", seed=0x57)
            make_mp3(os.path.join(music_dir, "Whitehorse-CA", "2015 - Leave No Bridge Unburned", "02 - Sweet.mp3"),
                     "Sweet Disaster", "Whitehorse", "Leave No Bridge Unburned", "2015", 2, "", album_artist="Whitehorse", seed=0x58)

            make_mp3(os.path.join(music_dir, "Amenra", "2017 - Mass VI", "01 - Children.mp3"),
                     "Children of the Eye", "Amenra", "Mass VI", "2017", 1, "", album_artist="Amenra", seed=0x59)
            make_mp3(os.path.join(music_dir, "Amenra", "2017 - Mass VI", "02 - Edelkroone.mp3"),
                     "Edelkroone", "Amenra", "Mass VI", "2017", 2, "", album_artist="Amenra", seed=0x5A)

            make_mp3(os.path.join(music_dir, "Lianne La Havas", "2015 - Blood", "01 - Unstoppable.mp3"),
                     "Unstoppable", "Lianne La Havas", "Blood", "2015", 1, "", album_artist="Lianne La Havas", seed=0x5B)
            make_mp3(os.path.join(music_dir, "Lianne La Havas", "2015 - Blood", "02 - Green.mp3"),
                     "Green & Gold", "Lianne La Havas", "Blood", "2015", 2, "", album_artist="Lianne La Havas", seed=0x5C)

            # Soulseek album MUST be ignored by the Radio Metadata Enricher!
            make_mp3(os.path.join(slsk_dir, "Soulseek Only", "2022 - Never Enrich", "01 - Skip Me.mp3"),
                     "Skip Me", "Soulseek Only", "Never Enrich", "2022", 1, "", album_artist="Soulseek Only", seed=0x5D)

            mtime_before = os.stat(p_cel_m).st_mtime_ns

            proc = subprocess.Popen(
                [WEBD, "--port", str(port), "--tls-port", "0", "--webroot", WEBUI,
                 "--cfg-dir", cfg_dir, "--data-root", data_dir,
                 "--music-api-base", f"http://127.0.0.1:{mock_port}"],
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
            )
            try:
                for _ in range(50):
                    try:
                        if req(port, "GET", "/api/auth/status")[0] == 200:
                            break
                    except Exception:
                        time.sleep(0.1)

                st, hdrs, js = req_json(port, "POST", "/api/auth/login", {"password": "korra"})
                assert st == 200 and js.get("ok")
                auth_h = {"Cookie": hdrs["set-cookie"].split(";")[0]}

                # Save optional free Discogs token (100% free pipeline!)
                st, _, cfg_js = req_json(port, "POST", "/api/music/config",
                                         {"discogs_token": "dc_secret_888"},
                                         headers=auth_h)
                assert st == 200 and cfg_js["has_discogs_token"] is True and "has_lastfm_key" not in cfg_js
                assert "dc_secret_888" not in json.dumps(cfg_js)

                # Scan 13 untagged tracks (12 Music across 6 albums + 1 Soulseek album)
                req_json(port, "POST", "/api/music/rescan", headers=auth_h)
                for _ in range(60):
                    _, _, stjs = req_json(port, "GET", "/api/music/status", headers=auth_h)
                    if not stjs.get("scanning") and stjs.get("total_tracks", 0) == 13:
                        break
                    time.sleep(0.1)
                assert stjs["total_tracks"] == 13

                # Run Album-First Radio Metadata Enricher! Must process ONLY the 6 Music albums (skip Soulseek!)
                st, _, ej = req_json(port, "POST", "/api/music/radio/enrich", {}, headers=auth_h)
                assert st == 200 and ej["ok"]
                for _ in range(80):
                    _, _, est = req_json(port, "GET", "/api/music/radio/enrich/status", headers=auth_h)
                    if not est.get("active") and not est.get("running") and est.get("done", 0) == 6:
                        break
                    time.sleep(0.1)
                assert est["total"] == 6 and est["done"] == 6 and est["enriched"] == 6 and est["cached_albums"] == 6, f"enrich status: {est}"
                assert "/bandcamp/api/mobile/24/tralbum_details" in req_log
                assert "/tadb/searchalbum.php" in req_log
                assert "/lb-api/1/metadata/artist/" in req_log  # Amenra MB-503 -> TheAudioDB MBID -> LB keyless tags fallback!
                # Audio files MUST NEVER be modified!
                assert os.stat(p_cel_m).st_mtime_ns == mtime_before

                # Incremental second run must skip all 6 cached albums (0 new API calls!)
                calls_before = len(req_log)
                req_json(port, "POST", "/api/music/radio/enrich", {}, headers=auth_h)
                for _ in range(60):
                    _, _, est2 = req_json(port, "GET", "/api/music/radio/enrich/status", headers=auth_h)
                    if not est2.get("active") and not est2.get("running") and est2.get("skipped", 0) == 6:
                        break
                    time.sleep(0.05)
                assert est2["skipped"] == 6 and len(req_log) == calls_before, f"incremental re-fetched! {est2}"

                # Check homonym splitting in /api/music/radio/options & Bandcamp/TheAudioDB tag filtering!
                _, _, ropt = req_json(port, "GET", "/api/music/radio/options", headers=auth_h)
                assert ropt["enriched_albums"] == 6 and ropt["total_albums"] == 6
                cel_opts = [a for a in ropt["artists"] if a["name"].startswith("Celeste")]
                wh_opts = [a for a in ropt["artists"] if a["name"].startswith("Whitehorse")]
                assert len(cel_opts) == 2 and cel_opts[0]["id"] != cel_opts[1]["id"], f"Celeste not split: {cel_opts}"
                assert len(wh_opts) == 2 and wh_opts[0]["id"] != wh_opts[1]["id"], f"Whitehorse not split: {wh_opts}"
                assert all(a["name"] != "Soulseek Only" for a in ropt["artists"])
                genre_names_low = {g["name"].lower() for g in ropt["genres"]}
                assert "lyon" not in genre_names_low and "melbourne" not in genre_names_low and "cassette" not in genre_names_low
                assert "rock/pop" not in genre_names_low
                assert "sludge metal" in genre_names_low and "neo-soul" in genre_names_low and "indie folk" in genre_names_low
                assert "grindcore" in genre_names_low and "blackened hardcore" in genre_names_low
                assert "post-metal" in genre_names_low  # from TheAudioDB + ListenBrainz fallback when MB returned 503!
                mood_slugs = {m["slug"] for m in ropt["moods"]}
                assert "chill" in mood_slugs and "dark" in mood_slugs

                # Create subsonic token & test song/album-anchored Artist Radio against homonyms!
                _, _, stok = req_json(port, "POST", "/api/system/app-passwords",
                                      {"label": "M6 Homonym", "scope": "subsonic"}, headers=auth_h)
                ap = {"apiKey": stok["password"]}
                all_songs = sub_get(port, "search3", {**ap, "query": "", "songCount": "50"})["searchResult3"]["song"]
                by_title = {s["title"]: s for s in all_songs}
                cel_metal_song = by_title["Des torrents de coups"]
                cel_pop_song = by_title["Stop This Flame"]
                assert cel_metal_song["bpm"] == 152 and cel_pop_song["bpm"] == 96
                assert "Dreamy" in cel_pop_song.get("moods", []), f"TheAudioDB mood missing: {cel_pop_song}"
                assert "Confrontational" in by_title["Children of the Eye"].get("moods", [])

                # 1. Artist Radio seeded from Celeste — Assassine(s) (song ID & album ID)
                for seed_id in (cel_metal_song["id"], cel_metal_song["albumId"]):
                    m_rad = sub_get(port, "getSimilarSongs2", {**ap, "id": seed_id, "count": "20"})["similarSongs2"]["song"]
                    m_albums = {s["album"] for s in m_rad}
                    assert "Assassine(s)" in m_albums and "Mass VI" in m_albums and "Raised into Darkness" in m_albums, (
                        f"Expected metal cluster for {seed_id}, got {m_albums}"
                    )
                    assert "Not Your Muse" not in m_albums, f"Celeste (Pop) leaked into Celeste (Metal) radio! {m_albums}"
                    assert "Leave No Bridge Unburned" not in m_albums, f"Whitehorse (Folk) bypassed Tag-Coherence Gate! {m_albums}"
                    assert "Blood" not in m_albums, f"Lianne La Havas leaked into Metal radio! {m_albums}"

                # 2. Artist Radio seeded from Celeste — Not Your Muse (Pop/Soul)
                p_rad = sub_get(port, "getSimilarSongs2", {**ap, "id": cel_pop_song["id"], "count": "20"})["similarSongs2"]["song"]
                p_albums = {s["album"] for s in p_rad}
                assert "Not Your Muse" in p_albums and "Blood" in p_albums, f"Expected soul cluster, got {p_albums}"
                assert "Assassine(s)" not in p_albums and "Mass VI" not in p_albums and "Raised into Darkness" not in p_albums, (
                    f"Metal leaked into Celeste (Pop) radio! {p_albums}"
                )

                # 3. Style Radio separation on homonymous albums
                sludge_rad = sub_get(port, "getRandomSongs", {**ap, "genre": "Sludge Metal", "size": "20"})["randomSongs"]["song"]
                sludge_als = {s["album"] for s in sludge_rad}
                assert sludge_als == {"Assassine(s)", "Raised into Darkness", "Mass VI"}, f"Sludge Radio leaked: {sludge_als}"

                folk_rad = sub_get(port, "getRandomSongs", {**ap, "genre": "Indie Folk", "size": "20"})["randomSongs"]["song"]
                folk_als = {s["album"] for s in folk_rad}
                assert folk_als == {"Leave No Bridge Unburned"}, f"Indie Folk Radio leaked: {folk_als}"

                soul_rad = sub_get(port, "getRandomSongs", {**ap, "genre": "Soul", "size": "20"})["randomSongs"]["song"]
                soul_als = {s["album"] for s in soul_rad}
                assert soul_als == {"Not Your Muse", "Blood"}, f"Soul Radio leaked: {soul_als}"

                # 4. Auto-resume after daemon restart + resumable Re-enrich All (force_before_ts)
                want_file = os.path.join(data_dir, ".korraos", "music", ".enrich-want")
                tsv_file = os.path.join(data_dir, ".korraos", "music", "radio-meta.tsv")
                assert not os.path.exists(want_file), ".enrich-want should be cleared after completion"

                # Stop daemon, age 3 rows in radio-meta.tsv, plant .enrich-want with force_before_ts, restart daemon
                proc.terminate()
                proc.wait(timeout=5)
                now_ts = int(time.time())
                with open(tsv_file, "r", encoding="utf-8") as tf:
                    lines = tf.readlines()
                out_lines = []
                data_i = 0
                for ln in lines:
                    if ln.startswith("#") or not ln.strip():
                        out_lines.append(ln)
                        continue
                    cols = ln.rstrip("\n").split("\t")
                    cols[-1] = str(1000 if data_i < 3 else now_ts + 120)
                    out_lines.append("\t".join(cols) + "\n")
                    data_i += 1
                with open(tsv_file, "w", encoding="utf-8") as tf:
                    tf.writelines(out_lines)
                with open(want_file, "w", encoding="utf-8") as wf:
                    wf.write(f"force_before_ts={now_ts}\n")

                proc = subprocess.Popen(
                    [WEBD, "--port", str(port), "--tls-port", "0", "--webroot", WEBUI,
                     "--cfg-dir", cfg_dir, "--data-root", data_dir,
                     "--music-api-base", f"http://127.0.0.1:{mock_port}"],
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                )
                for _ in range(50):
                    try:
                        if req(port, "GET", "/api/auth/status")[0] == 200:
                            break
                    except Exception:
                        time.sleep(0.1)
                st, hdrs, js = req_json(port, "POST", "/api/auth/login", {"password": "korra"})
                assert st == 200 and js.get("ok")
                auth_h = {"Cookie": hdrs["set-cookie"].split(";")[0]}

                # WITHOUT calling POST /api/music/radio/enrich, daemon MUST auto-resume & finish only the 3 older albums!
                resumed = None
                for _ in range(80):
                    _, _, est_r = req_json(port, "GET", "/api/music/radio/enrich/status", headers=auth_h)
                    if (not est_r.get("active") and not est_r.get("pending_resume")
                            and est_r.get("reason") == "completed" and est_r.get("enriched") == 3
                            and est_r.get("skipped") == 3):
                        resumed = est_r
                        break
                    time.sleep(0.1)
                assert resumed is not None, f"auto-resume did not complete expected 3/3 split: {est_r}"
                assert not os.path.exists(want_file), ".enrich-want must be removed after auto-resume completes"

                # Cancel clears pending auto-resume marker cleanly
                with open(want_file, "w", encoding="utf-8") as wf:
                    wf.write("force_before_ts=0\n")
                _, _, stop_js = req_json(port, "POST", "/api/music/radio/enrich/stop", {}, headers=auth_h)
                assert stop_js["ok"] and stop_js["pending_resume"] is False
                assert not os.path.exists(want_file)

                print("  [PASS] T5: Album-First Enricher, Homonym Split, Tag-Coherence Gate & Auto-Resume")
            finally:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except Exception:
                    proc.kill()
    finally:
        srv.shutdown()
        srv.server_close()


def test_listenbrainz_scrobbling():
    """T6: ListenBrainz scrobbling (Music root ONLY, Downloads/Soulseek excluded, offline queue & batch flush)."""
    mock_port = free_port()
    state = {"fail_503": False, "submits": [], "lock": threading.Lock()}
    valid_tok = "lb-test-secret-token-12345"

    class MockLBHandler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def _send_json(self, obj, code=200):
            body = json.dumps(obj).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            u = urllib.parse.urlparse(self.path)
            if u.path == "/lb-api/1/validate-token":
                auth = self.headers.get("Authorization", "")
                if auth == f"Token {valid_tok}":
                    return self._send_json({"code": 200, "message": "Token valid.", "valid": True, "user_name": "ruslan_lb"})
                return self._send_json({"code": 200, "message": "Token invalid.", "valid": False})
            self.send_response(404)
            self.end_headers()

        def do_POST(self):
            u = urllib.parse.urlparse(self.path)
            cl = int(self.headers.get("Content-Length", "0"))
            raw = self.rfile.read(cl) if cl > 0 else b""
            if u.path == "/lb-api/1/submit-listens":
                auth = self.headers.get("Authorization", "")
                if auth != f"Token {valid_tok}":
                    return self._send_json({"code": 401, "error": "unauthorized"}, 401)
                with state["lock"]:
                    if state["fail_503"]:
                        return self._send_json({"code": 503, "error": "busy"}, 503)
                    js = json.loads(raw.decode("utf-8"))
                    state["submits"].append(js)
                return self._send_json({"status": "ok"})
            self.send_response(404)
            self.end_headers()

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", mock_port), MockLBHandler)
    thr = threading.Thread(target=srv.serve_forever, daemon=True)
    thr.start()

    port = free_port()
    try:
        with tempfile.TemporaryDirectory(prefix="korra_lb_test_") as td:
            cfg_dir = os.path.join(td, "cfg")
            data_dir = os.path.join(td, "data")
            music_dir = os.path.join(data_dir, "Music")
            slsk_dir = os.path.join(data_dir, "Downloads", "Soulseek")
            os.makedirs(cfg_dir)
            os.makedirs(music_dir)
            os.makedirs(slsk_dir)

            make_flac(
                os.path.join(music_dir, "Neurosis", "1996 - Through Silver in Blood", "01 - Aeon.flac"),
                "Aeon", "Neurosis", "Through Silver in Blood", "1996", 1, "Sludge Metal",
                album_artist="Neurosis",
            )
            make_flac(
                os.path.join(music_dir, "Napalm Death", "1987 - Scum", "01 - You Suffer.flac"),
                "You Suffer", "Napalm Death", "Scum", "1987", 1, "Grindcore",
                album_artist="Napalm Death",
            )
            make_flac(
                os.path.join(music_dir, "Bathory", "2001 - Destroyer", "01 - Destroyer of Worlds.flac"),
                "Destroyer of Worlds", "Bathory", "Destroyer", "2001", 1, "Black Metal",
                album_artist="Bathory",
            )
            make_flac(
                os.path.join(slsk_dir, "Unsorted Band", "2024 - Inbox", "01 - Do Not Scrobble.flac"),
                "Do Not Scrobble", "Unsorted Band", "Inbox", "2024", 1, "Noise",
                album_artist="Unsorted Band",
            )

            proc = subprocess.Popen(
                [WEBD, "--port", str(port), "--tls-port", "0", "--webroot", WEBUI,
                 "--cfg-dir", cfg_dir, "--data-root", data_dir,
                 "--music-api-base", f"http://127.0.0.1:{mock_port}"],
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
            )
            try:
                for _ in range(50):
                    try:
                        if req(port, "GET", "/api/auth/status")[0] == 200:
                            break
                    except Exception:
                        time.sleep(0.1)

                st, hdrs, js = req_json(port, "POST", "/api/auth/login", {"password": "korra"})
                assert st == 200 and js.get("ok")
                auth_h = {"Cookie": hdrs["set-cookie"].split(";")[0]}

                req_json(port, "POST", "/api/music/rescan", headers=auth_h)
                for _ in range(60):
                    _, _, stjs = req_json(port, "GET", "/api/music/status", headers=auth_h)
                    if not stjs.get("scanning") and stjs.get("total_tracks", 0) == 4:
                        break
                    time.sleep(0.1)
                assert stjs["total_tracks"] == 4

                _, _, m_tr = req_json(port, "GET", "/api/music/tracks?root=0&limit=20", headers=auth_h)
                _, _, s_tr = req_json(port, "GET", "/api/music/tracks?root=1&limit=20", headers=auth_h)
                by_title = {t["title"]: t for t in m_tr["tracks"]}
                t_aeon = by_title["Aeon"]
                t_suffer = by_title["You Suffer"]
                t_bath = by_title["Destroyer of Worlds"]
                t_slsk = s_tr["tracks"][0]
                assert t_slsk["root"] == 1 and t_slsk["title"] == "Do Not Scrobble"

                # 1. Initial status
                st, _, lst = req_json(port, "GET", "/api/music/scrobble/status", headers=auth_h)
                assert st == 200 and lst["ok"] and not lst["has_token"] and not lst["enabled"] and lst["queued"] == 0

                # 2. Invalid token rejected and not saved
                st, _, bad = req_json(port, "POST", "/api/music/scrobble/config",
                                      {"token": "wrong-token-99999"}, headers=auth_h)
                assert st == 400 and not bad["ok"] and bad["error"] == "invalid_token"

                # 3. Valid token verified & saved, NEVER leaked in JSON
                st, _, cfg_r = req_json(port, "POST", "/api/music/scrobble/config",
                                        {"token": valid_tok}, headers=auth_h)
                assert st == 200 and cfg_r["ok"] and cfg_r["has_token"] and cfg_r["enabled"]
                assert cfg_r["user"] == "ruslan_lb" and cfg_r["subsonic_fwd"] is False
                assert valid_tok not in json.dumps(cfg_r)

                # 4. playing_now for Music track
                st, _, pn = req_json(port, "POST", "/api/music/scrobble",
                                     {"id": t_aeon["id"], "submission": False}, headers=auth_h)
                assert st == 200 and pn["ok"] and pn["mode"] == "playing_now" and not pn["ignored"]
                for _ in range(40):
                    with state["lock"]:
                        if len(state["submits"]) >= 1:
                            break
                    time.sleep(0.05)
                with state["lock"]:
                    assert len(state["submits"]) == 1
                    p0 = state["submits"][0]
                    assert p0["listen_type"] == "playing_now"
                    assert "listened_at" not in p0["payload"][0]
                    tm0 = p0["payload"][0]["track_metadata"]
                    assert tm0["artist_name"] == "Neurosis" and tm0["track_name"] == "Aeon"
                    assert tm0["release_name"] == "Through Silver in Blood"
                    assert tm0["additional_info"]["duration_ms"] == 180000

                # 5. single scrobble for Music track
                ts1 = int(time.time()) - 120
                st, _, sc1 = req_json(port, "POST", "/api/music/scrobble",
                                      {"id": t_aeon["id"], "submission": True, "ts": ts1}, headers=auth_h)
                assert st == 200 and sc1["ok"] and sc1["mode"] == "scrobble" and not sc1["ignored"]
                for _ in range(40):
                    _, _, lst = req_json(port, "GET", "/api/music/scrobble/status", headers=auth_h)
                    if lst["sent"] == 1 and lst["queued"] == 0 and not lst["flushing"]:
                        break
                    time.sleep(0.05)
                assert lst["sent"] == 1 and lst["queued"] == 0 and lst["error"] == "", f"unexpected status: {lst}"
                with state["lock"]:
                    p1 = state["submits"][-1]
                    assert p1["listen_type"] == "single" and p1["payload"][0]["listened_at"] == ts1

                # 6. STRICT exclusion of Downloads/Soulseek (playing_now AND submission!)
                cnt_before = len(state["submits"])
                for subm in (False, True):
                    st, _, ig = req_json(port, "POST", "/api/music/scrobble",
                                         {"id": t_slsk["id"], "submission": subm, "ts": int(time.time())}, headers=auth_h)
                    assert st == 200 and ig["ok"] and ig["ignored"] is True and ig["reason"] == "excluded_root"
                time.sleep(0.2)
                with state["lock"]:
                    assert len(state["submits"]) == cnt_before, "Soulseek track leaked to ListenBrainz!"

                # 7. Offline outage (503) -> persistent queue -> recovery batch "import" flush!
                with state["lock"]:
                    state["fail_503"] = True
                ts2 = int(time.time()) - 60
                ts3 = int(time.time()) - 30
                req_json(port, "POST", "/api/music/scrobble", {"id": t_suffer["id"], "submission": True, "ts": ts2}, headers=auth_h)
                for _ in range(40):
                    _, _, lst = req_json(port, "GET", "/api/music/scrobble/status", headers=auth_h)
                    if not lst["flushing"] and lst["error"] == "http_503":
                        break
                    time.sleep(0.05)
                assert lst["queued"] == 1 and lst["error"] == "http_503", f"expected queued 503: {lst}"

                req_json(port, "POST", "/api/music/scrobble", {"id": t_bath["id"], "submission": True, "ts": ts3}, headers=auth_h)
                _, _, lst = req_json(port, "GET", "/api/music/scrobble/status", headers=auth_h)
                assert lst["queued"] == 2, f"expected 2 queued offline listens: {lst}"

                # Recover ListenBrainz & flush -> single batch "import" with both listens!
                with state["lock"]:
                    state["fail_503"] = False
                req_json(port, "POST", "/api/music/scrobble/flush", {}, headers=auth_h)
                for _ in range(40):
                    _, _, lst = req_json(port, "GET", "/api/music/scrobble/status", headers=auth_h)
                    if lst["sent"] == 3 and lst["queued"] == 0 and not lst["flushing"]:
                        break
                    time.sleep(0.05)
                assert lst["sent"] == 3 and lst["queued"] == 0 and lst["error"] == "", f"flush failed: {lst}"
                with state["lock"]:
                    p_imp = state["submits"][-1]
                    assert p_imp["listen_type"] == "import" and len(p_imp["payload"]) == 2
                    names = [x["track_metadata"]["track_name"] for x in p_imp["payload"]]
                    assert names == ["You Suffer", "Destroyer of Worlds"]

                # 8. OpenSubsonic scrobble forwarding (default OFF -> ON; Soulseek STILL excluded)
                _, _, stok = req_json(port, "POST", "/api/system/app-passwords",
                                      {"label": "M6 LB", "scope": "subsonic"}, headers=auth_h)
                ap = {"apiKey": stok["password"]}
                cnt_before = len(state["submits"])
                sub_get(port, "scrobble", {**ap, "id": t_aeon["id"], "submission": "true", "time": str((int(time.time()) - 10) * 1000)})
                time.sleep(0.2)
                with state["lock"]:
                    assert len(state["submits"]) == cnt_before, "Subsonic scrobble forwarded while subsonic_fwd=false!"

                st, _, cfg_fwd = req_json(port, "POST", "/api/music/scrobble/config",
                                          {"subsonic_fwd": True}, headers=auth_h)
                assert st == 200 and cfg_fwd["subsonic_fwd"] is True
                sub_get(port, "scrobble", {**ap, "id": t_slsk["id"], "submission": "true"})
                sub_get(port, "scrobble", {**ap, "id": t_aeon["id"], "submission": "true", "time": str((int(time.time()) - 5) * 1000)})
                for _ in range(40):
                    _, _, lst = req_json(port, "GET", "/api/music/scrobble/status", headers=auth_h)
                    if lst["sent"] == 4 and lst["queued"] == 0 and not lst["flushing"]:
                        break
                    time.sleep(0.05)
                assert lst["sent"] == 4 and lst["queued"] == 0
                with state["lock"]:
                    assert all(x["track_metadata"]["artist_name"] != "Unsorted Band"
                               for s in state["submits"] for x in s["payload"])

                # 9. Clear token
                st, _, clr = req_json(port, "POST", "/api/music/scrobble/config",
                                      {"clear_token": True}, headers=auth_h)
                assert st == 200 and not clr["has_token"] and not clr["enabled"] and clr["user"] == ""

                print("  [PASS] T6: ListenBrainz scrobbling (Music-only, Soulseek exclusion, offline batch queue, Subsonic fwd)")
            finally:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except Exception:
                    proc.kill()
    finally:
        srv.shutdown()
        srv.server_close()


def test_lastfm_scrobbling():
    """T7: Direct Last.fm API 2.0 scrobbling (RFC 1321 MD5 api_sig, session auth, Music-only, batch queue)."""
    mock_port = free_port()
    api_key = "a1b2c3d4e5f60718293a4b5c6d7e8f90"
    api_secret = "908f7e6d5c4b3a291807f6e5d4c3b2a1"
    auth_tok = "11223344556677889900aabbccddeeff"
    session_key = "ffeeddccbbaa00998877665544332211"
    state = {"approved": False, "fail_16": False, "calls": [], "lock": threading.Lock()}

    def verify_sig(params: dict) -> bool:
        got = params.get("api_sig", "")
        raw = "".join(f"{k}{params[k]}" for k in sorted(params.keys()) if k not in ("api_sig", "format", "callback"))
        raw += api_secret
        exp = hashlib.md5(raw.encode("utf-8")).hexdigest()
        return got == exp

    class MockLFMHandler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def _send_json(self, obj, code=200):
            body = json.dumps(obj).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def _handle(self, params: dict):
            if params.get("api_key") != api_key:
                return self._send_json({"error": 10, "message": "Invalid API key"}, 403)
            if not verify_sig(params):
                return self._send_json({"error": 13, "message": "Invalid method signature supplied"}, 403)
            meth = params.get("method", "")
            with state["lock"]:
                if meth == "auth.getToken":
                    return self._send_json({"token": auth_tok})
                if meth == "auth.getSession":
                    if params.get("token") != auth_tok:
                        return self._send_json({"error": 15, "message": "Invalid token"}, 403)
                    if not state["approved"]:
                        return self._send_json({"error": 14, "message": "This token has not been authorized"}, 403)
                    return self._send_json({"session": {"name": "ruslan_lfm", "key": session_key, "subscriber": 0}})
                if params.get("sk") != session_key:
                    return self._send_json({"error": 9, "message": "Invalid session key"}, 403)
                if state["fail_16"] and meth == "track.scrobble":
                    return self._send_json({"error": 16, "message": "Service temporarily unavailable"}, 200)
                state["calls"].append((meth, dict(params)))
                if meth == "track.updateNowPlaying":
                    return self._send_json({"nowplaying": {"artist": {"#text": params.get("artist", "")}}})
                if meth == "track.scrobble":
                    return self._send_json({"scrobbles": {"@attr": {"accepted": 1, "ignored": 0}}})
            return self._send_json({"error": 3, "message": "Invalid method"}, 400)

        def do_GET(self):
            u = urllib.parse.urlparse(self.path)
            if u.path == "/lfm-api/2.0/":
                qs = {k: v[0] for k, v in urllib.parse.parse_qs(u.query, keep_blank_values=True).items()}
                return self._handle(qs)
            self.send_response(404)
            self.end_headers()

        def do_POST(self):
            u = urllib.parse.urlparse(self.path)
            cl = int(self.headers.get("Content-Length", "0"))
            raw = self.rfile.read(cl).decode("utf-8") if cl > 0 else ""
            if u.path == "/lfm-api/2.0/":
                qs = {k: v[0] for k, v in urllib.parse.parse_qs(raw, keep_blank_values=True).items()}
                return self._handle(qs)
            self.send_response(404)
            self.end_headers()

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", mock_port), MockLFMHandler)
    thr = threading.Thread(target=srv.serve_forever, daemon=True)
    thr.start()

    port = free_port()
    try:
        with tempfile.TemporaryDirectory(prefix="korra_lfm_test_") as td:
            cfg_dir = os.path.join(td, "cfg")
            data_dir = os.path.join(td, "data")
            music_dir = os.path.join(data_dir, "Music")
            slsk_dir = os.path.join(data_dir, "Downloads", "Soulseek")
            os.makedirs(cfg_dir)
            os.makedirs(music_dir)
            os.makedirs(slsk_dir)

            # Include UTF-8 non-ASCII artist/title to verify UTF-8 MD5 api_sig!
            make_flac(
                os.path.join(music_dir, "Бронекот", "2020 - Шум", "01 - Пепел.flac"),
                "Пепел", "Бронекот", "Шум", "2020", 1, "Noise Rock",
                album_artist="Бронекот",
            )
            make_flac(
                os.path.join(music_dir, "Ulcerate", "2020 - Stare", "01 - Visceral Ends.flac"),
                "Visceral Ends", "Ulcerate", "Stare Into Death And Be Still", "2020", 1, "Death Metal",
                album_artist="Ulcerate",
            )
            make_flac(
                os.path.join(music_dir, "Totalitär", "1994 - Sin Egen", "01 - Sin Egen Motståndare.flac"),
                "Sin Egen Motståndare", "Totalitär", "Sin Egen", "1994", 1, "Crust Punk",
                album_artist="Totalitär",
            )
            make_flac(
                os.path.join(slsk_dir, "Soulseek Leak", "2024 - Temp", "01 - Hidden.flac"),
                "Hidden", "Soulseek Leak", "Temp", "2024", 1, "Noise",
                album_artist="Soulseek Leak",
            )

            proc = subprocess.Popen(
                [WEBD, "--port", str(port), "--tls-port", "0", "--webroot", WEBUI,
                 "--cfg-dir", cfg_dir, "--data-root", data_dir,
                 "--music-api-base", f"http://127.0.0.1:{mock_port}"],
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
            )
            try:
                for _ in range(50):
                    try:
                        if req(port, "GET", "/api/auth/status")[0] == 200:
                            break
                    except Exception:
                        time.sleep(0.1)

                st, hdrs, js = req_json(port, "POST", "/api/auth/login", {"password": "korra"})
                assert st == 200 and js.get("ok")
                auth_h = {"Cookie": hdrs["set-cookie"].split(";")[0]}

                req_json(port, "POST", "/api/music/rescan", headers=auth_h)
                for _ in range(60):
                    _, _, stjs = req_json(port, "GET", "/api/music/status", headers=auth_h)
                    if not stjs.get("scanning") and stjs.get("total_tracks", 0) == 4:
                        break
                    time.sleep(0.1)
                assert stjs["total_tracks"] == 4

                _, _, m_tr = req_json(port, "GET", "/api/music/tracks?root=0&limit=20", headers=auth_h)
                _, _, s_tr = req_json(port, "GET", "/api/music/tracks?root=1&limit=20", headers=auth_h)
                by_t = {t["title"]: t for t in m_tr["tracks"]}
                t_utf = by_t["Пепел"]
                t_ulc = by_t["Visceral Ends"]
                t_tot = by_t["Sin Egen Motståndare"]
                t_slsk = s_tr["tracks"][0]

                # 1. Start Last.fm desktop session auth
                st, _, a1 = req_json(port, "POST", "/api/music/lastfm/auth-start",
                                     {"api_key": api_key, "api_secret": api_secret}, headers=auth_h)
                assert st == 200 and a1["ok"] and a1["token"] == auth_tok
                assert f"api_key={api_key}&token={auth_tok}" in a1["auth_url"]
                assert api_secret not in json.dumps(a1)

                # 2. Unapproved token -> clean error 14 ("token_not_authorized") even over HTTP 403!
                st, _, a2_bad = req_json(port, "POST", "/api/music/lastfm/auth-finish",
                                         {"token": auth_tok}, headers=auth_h)
                assert st == 400 and not a2_bad["ok"] and a2_bad["error"] == "token_not_authorized", f"got {a2_bad}"

                # 3. Approve on Last.fm -> complete session -> secrets NEVER echoed!
                with state["lock"]:
                    state["approved"] = True
                st, _, a2 = req_json(port, "POST", "/api/music/lastfm/auth-finish",
                                     {"token": auth_tok}, headers=auth_h)
                assert st == 200 and a2["ok"] and a2["has_session"] and a2["enabled"] and a2["user"] == "ruslan_lfm"
                assert api_secret not in json.dumps(a2) and session_key not in json.dumps(a2)

                # 4. UTF-8 playing_now + single scrobble for Music track
                st, _, pn = req_json(port, "POST", "/api/music/scrobble",
                                     {"id": t_utf["id"], "submission": False}, headers=auth_h)
                assert st == 200 and pn["ok"] and pn["lastfm"] is True and not pn["ignored"]
                for _ in range(40):
                    with state["lock"]:
                        if len(state["calls"]) >= 1:
                            break
                    time.sleep(0.05)
                with state["lock"]:
                    m0, p0 = state["calls"][0]
                    assert m0 == "track.updateNowPlaying" and p0["artist"] == "Бронекот" and p0["track"] == "Пепел"

                ts1 = int(time.time()) - 180
                st, _, sc1 = req_json(port, "POST", "/api/music/scrobble",
                                      {"id": t_utf["id"], "submission": True, "ts": ts1}, headers=auth_h)
                assert st == 200 and sc1["ok"] and sc1["lastfm"] is True
                for _ in range(40):
                    _, _, lst = req_json(port, "GET", "/api/music/lastfm/status", headers=auth_h)
                    if lst["sent"] == 1 and lst["queued"] == 0 and not lst["flushing"]:
                        break
                    time.sleep(0.05)
                assert lst["sent"] == 1 and lst["queued"] == 0 and lst["error"] == "", f"status: {lst}"
                with state["lock"]:
                    m1, p1 = state["calls"][-1]
                    assert m1 == "track.scrobble" and p1["artist[0]"] == "Бронекот" and p1["timestamp[0]"] == str(ts1)

                # 5. STRICT exclusion of Downloads/Soulseek!
                cnt_before = len(state["calls"])
                for subm in (False, True):
                    st, _, ig = req_json(port, "POST", "/api/music/scrobble",
                                         {"id": t_slsk["id"], "submission": subm, "ts": int(time.time())}, headers=auth_h)
                    assert st == 200 and ig["ignored"] is True and ig["reason"] == "excluded_root"
                time.sleep(0.2)
                with state["lock"]:
                    assert len(state["calls"]) == cnt_before, "Soulseek leaked to Last.fm!"

                # 6. Transient Last.fm error 16 -> offline queue -> recovery signed batch (2 tracks)!
                with state["lock"]:
                    state["fail_16"] = True
                ts2 = int(time.time()) - 90
                ts3 = int(time.time()) - 45
                req_json(port, "POST", "/api/music/scrobble", {"id": t_ulc["id"], "submission": True, "ts": ts2}, headers=auth_h)
                for _ in range(40):
                    _, _, lst = req_json(port, "GET", "/api/music/lastfm/status", headers=auth_h)
                    if not lst["flushing"] and lst["error"] == "lfm_err_16":
                        break
                    time.sleep(0.05)
                assert lst["queued"] == 1 and lst["error"] == "lfm_err_16", f"expected queued err 16: {lst}"

                req_json(port, "POST", "/api/music/scrobble", {"id": t_tot["id"], "submission": True, "ts": ts3}, headers=auth_h)
                _, _, lst = req_json(port, "GET", "/api/music/lastfm/status", headers=auth_h)
                assert lst["queued"] == 2

                with state["lock"]:
                    state["fail_16"] = False
                req_json(port, "POST", "/api/music/lastfm/flush", {}, headers=auth_h)
                for _ in range(40):
                    _, _, lst = req_json(port, "GET", "/api/music/lastfm/status", headers=auth_h)
                    if lst["sent"] == 3 and lst["queued"] == 0 and not lst["flushing"]:
                        break
                    time.sleep(0.05)
                assert lst["sent"] == 3 and lst["queued"] == 0 and lst["error"] == "", f"batch flush failed: {lst}"
                with state["lock"]:
                    mb, pb = state["calls"][-1]
                    assert mb == "track.scrobble"
                    assert pb["artist[0]"] == "Ulcerate" and pb["artist[1]"] == "Totalitär"
                    assert pb["track[1]"] == "Sin Egen Motståndare"

                # 7. OpenSubsonic scrobble forwarding (default OFF -> ON; Soulseek STILL blocked)
                _, _, stok = req_json(port, "POST", "/api/system/app-passwords",
                                      {"label": "M6 LFM", "scope": "subsonic"}, headers=auth_h)
                ap = {"apiKey": stok["password"]}
                cnt_before = len(state["calls"])
                sub_get(port, "scrobble", {**ap, "id": t_ulc["id"], "submission": "true", "time": str((int(time.time()) - 10) * 1000)})
                time.sleep(0.2)
                with state["lock"]:
                    assert len(state["calls"]) == cnt_before

                st, _, cf = req_json(port, "POST", "/api/music/lastfm/config", {"subsonic_fwd": True}, headers=auth_h)
                assert st == 200 and cf["subsonic_fwd"] is True
                sub_get(port, "scrobble", {**ap, "id": t_slsk["id"], "submission": "true"})
                sub_get(port, "scrobble", {**ap, "id": t_ulc["id"], "submission": "true", "time": str((int(time.time()) - 5) * 1000)})
                for _ in range(40):
                    _, _, lst = req_json(port, "GET", "/api/music/lastfm/status", headers=auth_h)
                    if lst["sent"] == 4 and lst["queued"] == 0 and not lst["flushing"]:
                        break
                    time.sleep(0.05)
                assert lst["sent"] == 4 and lst["queued"] == 0
                with state["lock"]:
                    assert all(v != "Soulseek Leak" for _, p in state["calls"] for v in p.values())

                # 8. Disconnect clears credentials cleanly
                st, _, clr = req_json(port, "POST", "/api/music/lastfm/config", {"clear": True}, headers=auth_h)
                assert st == 200 and not clr["has_key"] and not clr["has_secret"] and not clr["has_session"] and not clr["enabled"]

                print("  [PASS] T7: Last.fm API 2.0 (UTF-8 MD5 api_sig, session auth, Music-only, batch queue, Subsonic fwd)")
            finally:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except Exception:
                    proc.kill()
    finally:
        srv.shutdown()
        srv.server_close()


if __name__ == "__main__":
    main()

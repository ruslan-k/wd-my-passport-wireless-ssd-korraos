#!/usr/bin/env python3
"""
End-to-end automated test suite for KorraOS OpenSubsonic 1.16.1 REST API
and Plex-style Offline Radio Engine (Artist Radio, Style/Era Radio, Mood Radio).
"""

import base64
import http.client
import json
import os
import socket
import struct
import subprocess
import tempfile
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
             album_artist: str = "", cover_jpg: bytes = None, seed: int = 0x55) -> bytes:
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
        make_mp3(
            os.path.join(music_dir, "Nine Inch Nails", "1994 - Downward Spiral", "01 - March.mp3"),
            "March of the Pigs", "Nine Inch Nails", "Downward Spiral", "1994", 1,
            "Industrial; Metal", mood="Dark; Aggressive", bpm=158,
            album_artist="Nine Inch Nails", seed=0x31,
        )
        make_mp3(
            os.path.join(music_dir, "Nine Inch Nails", "1994 - Downward Spiral", "02 - Closer.mp3"),
            "Closer", "Nine Inch Nails", "Downward Spiral", "1994", 2,
            "Industrial; Metal", mood="Dark; Energetic", bpm=152,
            album_artist="Nine Inch Nails", seed=0x32,
        )
        make_mp3(
            os.path.join(music_dir, "Rammstein", "1997 - Sehnsucht", "01 - Du Hast.mp3"),
            "Du Hast", "Rammstein", "Sehnsucht", "1997", 1,
            "Industrial; Metal", mood="Workout; Energetic", bpm=160,
            album_artist="Rammstein", seed=0x41,
        )

        # Cluster C: Jazz / Custom Mood Tag ("Nocturnal") + Soulseek root
        make_flac(
            os.path.join(slsk_dir, "Miles Davis", "1959 - Kind of Blue", "01 - So What.flac"),
            "So What", "Miles Davis", "Kind of Blue", "1959", 1,
            "Jazz; Acoustic", mood="Nocturnal; Chill", bpm=96,
            album_artist="Miles Davis",
        )
        make_flac(
            os.path.join(slsk_dir, "Miles Davis", "1959 - Kind of Blue", "02 - Blue in Green.flac"),
            "Blue in Green", "Miles Davis", "Kind of Blue", "1959", 2,
            "Jazz; Acoustic", mood="Nocturnal; Melancholic", bpm=72,
            album_artist="Miles Davis",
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
                if not stjs.get("scanning") and stjs.get("total_tracks", 0) >= 12:
                    break
                time.sleep(0.1)
            assert stjs["total_tracks"] == 12, f"expected 12 tracks, got {stjs}"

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
            print("  [PASS] T2: Artists/Albums/Songs/Search3, 200/206/416 Range Stream & Cover Art")

            # ---- T3: Plex-Style Artist Radio, Style Radio & Mood Radio ----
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
            g_map = {g["value"]: g["songCount"] for g in genres}
            assert g_map.get("Ambient", 0) == 7 and g_map.get("Industrial", 0) == 3 and g_map.get("Jazz", 0) == 2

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

            # Web UI /api/music/radio/options & /api/music/radio
            st, _, ropt = req_json(port, "GET", "/api/music/radio/options", headers=auth_h)
            assert st == 200 and ropt["ok"]
            mood_slugs = {m["slug"] for m in ropt["moods"]}
            assert "chill" in mood_slugs and "nocturnal" in mood_slugs
            st, _, ar_rad = req_json(port, "GET", f"/api/music/radio?mode=artist&seed={boc_id}&limit=10", headers=auth_h)
            assert st == 200 and ar_rad["ok"] and len(ar_rad["tracks"]) >= 5 and len(ar_rad["similar_artists"]) >= 2
            assert ar_rad["similar_artists"][0]["name"] in ("Tycho", "Carbon Based Lifeforms")
            print("  [PASS] T3: Plex-style Artist Radio, Style/Era Radio & Mood Radio (built-in + custom TMOO)")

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

            # Revoke subsonic App Password -> immediately rejected!
            st, _, rev = req_json(port, "POST", "/api/system/app-passwords/revoke", {"id": sub_id}, headers=auth_h)
            assert st == 200 and rev["ok"]
            r_rev = sub_get(port, "ping", ap)
            assert r_rev["status"] == "failed" and r_rev["error"]["code"] == 40
            print("  [PASS] T4: Virtual Mood playlists, .m3u8 CRUD, Starred sync, Scrobble & token revocation")
            print("ALL OPENSUBSONIC & RADIO TESTS PASSED (4/4)!")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except Exception:
                proc.kill()


if __name__ == "__main__":
    main()

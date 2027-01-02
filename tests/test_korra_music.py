#!/usr/bin/env python3
"""
End-to-end automated test suite for KorraOS Native Music Player,
Tag Editor (ID3v2 + FLAC Vorbis Comments), Online Metadata Lookup
(MusicBrainz / Discogs / iTunes), Shuffle (Tracks & Folders),
Range Streaming, and Tag-Based File/Folder Renaming.
"""

import http.client
import http.server
import io
import json
import os
import socket
import struct
import subprocess
import tarfile
import tempfile
import threading
import time
import urllib.parse

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WEBD = os.path.join(REPO, "src", "korra-webd", "korra-webd")
WEBUI = os.path.join(REPO, "webui")

# Valid minimal JPEG & PNG (>= 64 bytes so cover validators accept them)
FAKE_JPG = (
    b"\xFF\xD8\xFF\xE0\x00\x10JFIF\x00\x01\x01\x00\x00\x01\x00\x01\x00\x00"
    + b"\xAB" * 120
    + b"\xFF\xD9"
)
FAKE_PNG = (
    b"\x89PNG\r\n\x1a\n"
    + b"\x00\x00\x00\rIHDR\x00\x00\x00\x01\x00\x00\x00\x01\x08\x02\x00\x00\x00"
    + b"\x90wS\xDE"
    + b"\x00" * 96
)


def encode_syncsafe(n: int) -> bytes:
    return bytes([
        (n >> 21) & 0x7F,
        (n >> 14) & 0x7F,
        (n >> 7) & 0x7F,
        n & 0x7F,
    ])


def id3v23_text_frame(fid: str, text: str) -> bytes:
    # UTF-16 with BOM (encoding=1) to exercise UTF-16 + Cyrillic decoding too
    payload = b"\x01" + text.encode("utf-16")
    return fid.encode("ascii") + struct.pack(">IH", len(payload), 0) + payload


def id3v23_apic_frame(mime: str, img: bytes) -> bytes:
    payload = b"\x00" + mime.encode("ascii") + b"\x00\x03\x00" + img
    return b"APIC" + struct.pack(">IH", len(payload), 0) + payload


def make_mp3_audio_frames(num_frames: int = 40, seed_byte: int = 0x55) -> bytes:
    # Valid MPEG1 Layer3 128 kbps 44100 Hz stereo frame:
    # Header: 0xFF 0xFB 0x90 0x00 -> frame size = floor(144 * 128000 / 44100) = 417 bytes
    hdr = b"\xFF\xFB\x90\x00"
    frame = hdr + bytes([seed_byte]) * (417 - 4)
    return frame * num_frames


def make_mp3(path: str, title: str, artist: str, album: str, year: str,
             track_no: int, genre: str = "Electronic", album_artist: str = "",
             cover_jpg: bytes = None, seed_byte: int = 0x55) -> bytes:
    frames = [
        id3v23_text_frame("TIT2", title),
        id3v23_text_frame("TPE1", artist),
        id3v23_text_frame("TALB", album),
        id3v23_text_frame("TYER", year),
        id3v23_text_frame("TRCK", str(track_no)),
        id3v23_text_frame("TCON", genre),
    ]
    if album_artist:
        frames.append(id3v23_text_frame("TPE2", album_artist))
    if cover_jpg:
        frames.append(id3v23_apic_frame("image/jpeg", cover_jpg))
    tag_body = b"".join(frames)
    id3_hdr = b"ID3\x03\x00\x00" + encode_syncsafe(len(tag_body)) + tag_body
    audio = make_mp3_audio_frames(40, seed_byte=seed_byte)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(id3_hdr + audio)
    return audio


def make_flac(path: str, title: str, artist: str, album: str, year: str,
              track_no: int, genre: str = "Ambient", album_artist: str = "") -> bytes:
    # STREAMINFO: 34 bytes; sample_rate=44100 (20 bits), channels=2 (3 bits -> ch-1=1),
    # bps=16 (5 bits -> bps-1=15), total_samples=44100*120 (36 bits -> 120s)
    sr = 44100
    ch_m1 = 1
    bps_m1 = 15
    total_samples = sr * 120
    # Pack 8 bytes at offset 10..17 of STREAMINFO:
    # 20b sr | 3b ch_m1 | 5b bps_m1 | 36b total_samples = 64 bits
    packed64 = (sr << 44) | (ch_m1 << 41) | (bps_m1 << 36) | total_samples
    streaminfo = (
        struct.pack(">HH", 4096, 4096)
        + b"\x00\x00\x00"
        + b"\x00\x00\x00"
        + struct.pack(">Q", packed64)
        + b"\x00" * 16
    )
    assert len(streaminfo) == 34

    vendor = b"KorraTest"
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
    vc = struct.pack("<I", len(vendor)) + vendor + struct.pack("<I", len(comments))
    for c in comments:
        cb = c.encode("utf-8")
        vc += struct.pack("<I", len(cb)) + cb

    b0 = bytes([0x00]) + struct.pack(">I", len(streaminfo))[1:] + streaminfo
    b1 = bytes([0x84]) + struct.pack(">I", len(vc))[1:] + vc  # last-metadata-block + VORBIS_COMMENT(4)
    audio = b"\xFF\xF8\x69\x0C" + b"\x33" * 4096

    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(b"fLaC" + b0 + b1 + audio)
    return audio


def free_port() -> int:
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def req(port: int, method: str, path: str, body=None, headers=None):
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=15)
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
    c.request(method, path, body=data, headers=hdrs)
    r = c.getresponse()
    raw = r.read()
    resp_hdrs = {k.lower(): v for k, v in r.getheaders()}
    c.close()
    return r.status, resp_hdrs, raw


class MockMetaHandler(http.server.BaseHTTPRequestHandler):
    seen_discogs_auth = None

    def log_message(self, format, *args):
        pass

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        host = f"127.0.0.1:{self.server.server_port}"
        if parsed.path == "/search":
            body = json.dumps({
                "resultCount": 1,
                "results": [{
                    "collectionId": 99112233,
                    "trackCount": 12,
                    "trackName": "Paranoid Android",
                    "artistName": "Radiohead",
                    "collectionName": "OK Computer",
                    "primaryGenreName": "Alternative",
                    "releaseDate": "1997-05-21T07:00:00Z",
                    "trackNumber": 2,
                    "artworkUrl100": f"http://{host}/cover.png",
                }],
            }).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif parsed.path == "/lookup":
            body = json.dumps({
                "resultCount": 3,
                "results": [
                    {"wrapperType": "collection", "collectionId": 99112233, "collectionName": "OK Computer", "trackCount": 2},
                    {"wrapperType": "track", "discNumber": 1, "trackNumber": 1, "trackName": "Airbag", "artistName": "Radiohead", "trackTimeMillis": 284000},
                    {"wrapperType": "track", "discNumber": 1, "trackNumber": 2, "trackName": "Paranoid Android", "artistName": "Radiohead", "trackTimeMillis": 383000},
                ],
            }).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif parsed.path == "/ws/2/recording":
            body = json.dumps({
                "recordings": [{
                    "title": "Xtal",
                    "artist-credit": [{"name": "Aphex Twin"}],
                    "releases": [{
                        "id": "11111111-2222-3333-4444-555555555555",
                        "title": "Selected Ambient Works 85-92",
                        "date": "1992-11-09",
                        "track-count": 13,
                    }],
                    "tags": [{"name": "ambient"}],
                }],
            }).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif parsed.path == "/ws/2/release":
            body = json.dumps({
                "releases": [
                    {
                        "id": "99999999-aaaa-bbbb-cccc-dddddddddddd",
                        "title": "Who Loves The Sun",
                        "artist-credit": [{"name": "The Velvet Underground"}],
                        "date": "1971-04-30",
                        "track-count": 10,
                    },
                    {
                        "id": "b1111111-aa7e-48bb-9798-8bdf85015487",
                        "title": "Who Loves the Sun",
                        "artist-credit": [{"name": "Chat Pile"}],
                        "date": "2026-09-04",
                        "track-count": 9,
                    },
                    {
                        "id": "a022f9af-aa7e-48bb-9798-8bdf85015487",
                        "title": "Who Loves the Sun",
                        "artist-credit": [{"name": "Chat Pile"}],
                        "date": "2026-09-04",
                        "track-count": 12,
                    },
                ],
            }).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif parsed.path == "/ws/2/release/a022f9af-aa7e-48bb-9798-8bdf85015487":
            body = json.dumps({
                "id": "a022f9af-aa7e-48bb-9798-8bdf85015487",
                "title": "Who Loves the Sun",
                "media": [
                    {
                        "position": 1,
                        "track-count": 1,
                        "tracks": [
                            {
                                "position": 1, "number": "1", "title": "Opening Hymn", "length": 185400,
                                "artist-credit": [{"name": "Chat Pile", "joinphrase": " feat. "}, {"name": "Guest"}],
                                "recording": {"title": "Wrong Rec Title", "length": 999000},
                            },
                        ],
                    },
                    {
                        "position": 2,
                        "track-count": 1,
                        "tracks": [
                            {
                                "position": 1, "number": "1", "title": "", "length": 0,
                                "recording": {
                                    "title": "Final Sun", "length": 240200,
                                    "artist-credit": [{"name": "Chat Pile"}],
                                },
                            },
                        ],
                    },
                ],
            }).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif parsed.path == "/search/album":
            body = json.dumps({
                "data": [{
                    "id": 777123,
                    "title": "Who Loves The Sun",
                    "nb_tracks": 2,
                    "cover_big": f"http://{host}/cover.jpg",
                    "artist": {"name": "Chat Pile"},
                }],
            }).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif parsed.path == "/album/777123":
            body = json.dumps({
                "id": 777123,
                "nb_tracks": 2,
                "release_date": "2026-09-04",
                "genres": {"data": [{"name": "Rock"}]},
            }).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif parsed.path == "/album/777123/tracks":
            body = json.dumps({
                "data": [
                    {"track_position": 1, "disk_number": 1, "title": "Sun One", "duration": 201, "artist": {"name": "Chat Pile"}},
                    {"track_position": 2, "disk_number": 1, "title": "Sun Two", "duration": 310, "artist": {"name": "Chat Pile"}},
                ],
            }).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif parsed.path == "/api/fuzzysearch/2/app_autocomplete":
            body = json.dumps({
                "results": [
                    {
                        "type": "a", "id": 3543734916, "band_id": 1349082205,
                        "name": "Who Loves The Sun", "band_name": "Chat Pile",
                        "img": f"http://{host}/cover_3.jpg",
                    },
                ],
            }).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif parsed.path == "/api/mobile/24/tralbum_details":
            body = json.dumps({
                "id": 3543734916,
                "tralbum_artist": "Chat Pile",
                "release_date": 1788480000,
                "tags": [{"name": "Oklahoma City", "isloc": True}, {"name": "Noise Rock", "isloc": False}],
                "tracks": [
                    {"track_num": 1, "title": "Creature", "duration": 182.6},
                    {"track_num": 2, "title": "Wretch", "duration": 244.2, "band_name": "Chat Pile"},
                ],
            }).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif parsed.path == "/~cddb/cddb.cgi":
            qs = urllib.parse.parse_qs(parsed.query)
            cmd = (qs.get("cmd") or [""])[0]
            if cmd.startswith("search"):
                txt = "200 Found 1 matches, list follows\r\nrock 920b8189 Radiohead / OK Computer\r\n.\r\n"
            else:
                txt = (
                    "210 rock 920b8189 CD database entry follows\r\n"
                    "# Track frame offsets:\r\n"
                    "#       150\r\n"
                    "#       21450\r\n"
                    "# Disc length: 669 seconds\r\n"
                    "DTITLE=Radiohead / OK Computer\r\n"
                    "DYEAR=1997\r\n"
                    "DGENRE=Alternative Rock\r\n"
                    "TTITLE0=Airbag \r\n"
                    "TTITLE0=(Extended)\r\n"
                    "TTITLE1=Paranoid Android\r\n"
                    ".\r\n"
                )
            body = txt.encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "text/plain; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif parsed.path == "/database/search":
            MockMetaHandler.seen_discogs_auth = self.headers.get("Authorization")
            body = json.dumps({
                "results": [{
                    "id": 555444,
                    "title": "Boards of Canada - Music Has the Right to Children",
                    "year": "1998",
                    "genre": ["Electronic"],
                    "cover_image": f"http://{host}/cover.jpg",
                }],
            }).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif parsed.path == "/releases/555444":
            MockMetaHandler.seen_discogs_auth = self.headers.get("Authorization")
            body = json.dumps({
                "id": 555444,
                "tracklist": [
                    {"type_": "heading", "position": "", "title": "Disc One", "duration": ""},
                    {"type_": "track", "position": "1-1", "title": "Wildlife Analysis", "duration": "1:17", "artists": [{"name": "Boards of Canada"}]},
                    {"type_": "track", "position": "2-1", "title": "An Eagle in Your Mind", "duration": "4:23", "artists": [{"name": "BoC"}, {"name": "Guest"}]},
                ],
            }).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif parsed.path == "/cover.png":
            self.send_response(200)
            self.send_header("Content-Type", "image/png")
            self.send_header("Content-Length", str(len(FAKE_PNG)))
            self.end_headers()
            self.wfile.write(FAKE_PNG)
        elif parsed.path == "/cover.jpg":
            self.send_response(200)
            self.send_header("Content-Type", "image/jpeg")
            self.send_header("Content-Length", str(len(FAKE_JPG)))
            self.end_headers()
            self.wfile.write(FAKE_JPG)
        else:
            self.send_response(404)
            self.end_headers()


def wait_scan_done(port: int, timeout: float = 15.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        st, _, raw = req(port, "GET", "/api/music/status")
        assert st == 200, f"status failed: {st} {raw}"
        j = json.loads(raw)
        if not j["scanning"] and j["built_at"] > 0:
            return j
        time.sleep(0.1)
    raise AssertionError("Music scan did not complete in time")


def main():
    assert os.path.exists(WEBD), f"Missing binary: {WEBD}"

    mock_port = free_port()
    mock_srv = http.server.ThreadingHTTPServer(("127.0.0.1", mock_port), MockMetaHandler)
    mock_thr = threading.Thread(target=mock_srv.serve_forever, daemon=True)
    mock_thr.start()

    tmp = tempfile.mkdtemp(prefix="korra-music-test-")
    proc = None
    try:
        data_root = os.path.join(tmp, "data")
        cfg_dir = os.path.join(tmp, "cfg")
        music_dir = os.path.join(data_root, "Music")
        slsk_dir = os.path.join(data_root, "Downloads", "Soulseek")
        os.makedirs(music_dir, exist_ok=True)
        os.makedirs(slsk_dir, exist_ok=True)
        os.makedirs(cfg_dir, exist_ok=True)

        # Album 1 in Music (2 MP3s, Cyrillic tags + embedded JPEG cover)
        mp3_a1_path = os.path.join(music_dir, "Kino", "Gruppa Krovi", "01 - Gruppa Krovi.mp3")
        mp3_a1_audio = make_mp3(
            mp3_a1_path, "Группа крови", "Кино", "Группа крови", "1988", 1,
            genre="Post-Punk", album_artist="Кино", cover_jpg=FAKE_JPG, seed_byte=0x41,
        )
        make_mp3(
            os.path.join(music_dir, "Kino", "Gruppa Krovi", "02 - Zakroy.mp3"),
            "Закрой за мной дверь", "Кино", "Группа крови", "1988", 2,
            genre="Post-Punk", album_artist="Кино", cover_jpg=FAKE_JPG, seed_byte=0x42,
        )

        # Album 2 in Music (2 MP3s)
        make_mp3(
            os.path.join(music_dir, "Daft Punk", "Discovery", "01 - One More Time.mp3"),
            "One More Time", "Daft Punk", "Discovery", "2001", 1,
            genre="House", album_artist="Daft Punk", seed_byte=0x43,
        )
        make_mp3(
            os.path.join(music_dir, "Daft Punk", "Discovery", "02 - Aerodynamic.mp3"),
            "Aerodynamic", "Daft Punk", "Discovery", "2001", 2,
            genre="House", album_artist="Daft Punk", seed_byte=0x44,
        )

        # Album 3 in Downloads/Soulseek (FLAC + MP3)
        flac_path = os.path.join(slsk_dir, "Incoming", "raw_track.flac")
        flac_audio = make_flac(
            flac_path, "Untitled Track", "Unknown Artist", "Raw Album", "1992", 1,
            genre="Ambient", album_artist="Unknown Artist",
        )
        make_mp3(
            os.path.join(slsk_dir, "Incoming", "raw_track2.mp3"),
            "Track Two", "Unknown Artist", "Raw Album", "1992", 2,
            genre="Ambient", album_artist="Unknown Artist", seed_byte=0x45,
        )

        # Hidden files, hidden folders, .incomplete, and symlinks — MUST ALL BE EXCLUDED!
        make_mp3(os.path.join(music_dir, ".secret.mp3"), "Secret", "Hidden", "Hidden", "2020", 1)
        make_mp3(os.path.join(music_dir, ".hidden_album", "01.mp3"), "Sneaky", "Hidden", "Hidden", "2020", 1)
        make_mp3(os.path.join(slsk_dir, ".incomplete", "partial.mp3"), "Partial", "Slsk", "Inc", "2020", 1)
        os.symlink(mp3_a1_path, os.path.join(music_dir, "symlink_track.mp3"))

        web_port = free_port()
        proc = subprocess.Popen(
            [
                WEBD,
                "--port", str(web_port),
                "--tls-port", "0",
                "--webroot", WEBUI,
                "--data-root", data_root,
                "--cfg-dir", cfg_dir,
                "--no-auth",
                "--music-api-base", f"http://127.0.0.1:{mock_port}",
            ],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )

        # Wait for korra-webd HTTP listener
        for _ in range(50):
            try:
                st, _, _ = req(web_port, "GET", "/api/music/status")
                if st == 200:
                    break
            except Exception:
                time.sleep(0.1)

        # T1: Scan indexes both Music & Downloads/Soulseek, excludes hidden/symlink, extracts cover
        status = wait_scan_done(web_port)
        idx = os.path.join(data_root, '.korraos', 'music', 'music.idx')
        before = os.stat(idx)
        assert req(web_port, 'POST', '/api/music/rescan')[0] == 200
        wait_scan_done(web_port)
        assert os.stat(idx).st_ino == before.st_ino, 'unchanged scan replaced index'
        assert status["total_tracks"] == 6, f"Expected 6 tracks, got {status}"
        assert status["total_folders"] == 3, f"Expected 3 folders, got {status}"
        assert status["fmt_mp3"] == 5 and status["fmt_flac"] == 1, f"Unexpected formats: {status}"

        st, _, raw = req(web_port, "GET", "/api/music/tracks?limit=50")
        assert st == 200
        tracks = json.loads(raw)["tracks"]
        assert len(tracks) == 6
        names = [t["title"] for t in tracks]
        assert "Secret" not in names and "Sneaky" not in names and "Partial" not in names
        assert "Группа крови" in names, f"Cyrillic ID3v2 decode failed: {names}"

        kino_t1 = [t for t in tracks if t["title"] == "Группа крови"][0]
        assert kino_t1["root"] == 0 and kino_t1["root_name"] == "Music"
        assert kino_t1["artist"] == "Кино" and kino_t1["year"] == "1988"
        assert kino_t1["bitrate"] == 128 and kino_t1["sample_rate"] == 44100
        assert kino_t1["has_cover"] is True and len(kino_t1["cover_id"]) == 16

        # Cover endpoint serves extracted embedded JPEG
        st, hdrs, cov_bytes = req(web_port, "GET", f"/api/music/cover?id={kino_t1['cover_id']}")
        assert st == 200 and hdrs["content-type"] == "image/jpeg"
        assert cov_bytes == FAKE_JPG

        # Folders listing & root filter
        st, _, raw = req(web_port, "GET", "/api/music/folders?root=1")
        assert st == 200
        slsk_folders = json.loads(raw)["folders"]
        assert len(slsk_folders) == 1 and slsk_folders[0]["root_name"] == "Soulseek"
        assert slsk_folders[0]["track_count"] == 2
        print("  [PASS] T1: Scan (Music + Soulseek, hidden/symlink exclusion, MP3/FLAC tags, cover)")

        # T2: Streaming full + Range 206 + 416
        with open(mp3_a1_path, "rb") as f:
            mp3_full = f.read()
        st, hdrs, body = req(web_port, "GET", f"/api/music/stream?id={kino_t1['id']}")
        assert st == 200 and hdrs["accept-ranges"] == "bytes"
        assert hdrs["content-type"] == "audio/mpeg"
        assert body == mp3_full

        st, hdrs, slice_body = req(
            web_port, "GET", f"/api/music/stream?id={kino_t1['id']}",
            headers={"Range": "bytes=100-599"},
        )
        assert st == 206
        assert hdrs["content-range"] == f"bytes 100-599/{len(mp3_full)}"
        assert slice_body == mp3_full[100:600]

        st, _, _ = req(
            web_port, "GET", f"/api/music/stream?id={kino_t1['id']}",
            headers={"Range": f"bytes={len(mp3_full) + 100}-{len(mp3_full) + 200}"},
        )
        assert st == 416
        print("  [PASS] T2: Forked HTTP Range streaming (200, 206 Partial Content, 416)")

        # T3: Shuffle Tracks & Shuffle Folders
        st, _, raw = req(web_port, "GET", "/api/music/shuffle?mode=tracks&limit=50")
        assert st == 200
        sh_t = json.loads(raw)["tracks"]
        assert len(sh_t) == 6 and len({t["id"] for t in sh_t}) == 6

        st, _, raw = req(web_port, "GET", "/api/music/shuffle?mode=folders&limit=50")
        assert st == 200
        sh_f = json.loads(raw)["tracks"]
        assert len(sh_f) == 6
        # Verify folders are contiguous and each folder's track_no is ascending
        seen_folders = []
        last_fid = None
        last_tn = 0
        for t in sh_f:
            if t["folder_id"] != last_fid:
                assert t["folder_id"] not in seen_folders, "Folder tracks were split!"
                seen_folders.append(t["folder_id"])
                last_fid = t["folder_id"]
                last_tn = t["track_no"]
            else:
                assert t["track_no"] >= last_tn, "Folder tracks out of track_no order!"
                last_tn = t["track_no"]
        print("  [PASS] T3: Shuffle Tracks & Shuffle Folders (contiguous album order)")

        # T4: Online metadata lookup (iTunes, MusicBrainz, Discogs with token)
        st, _, raw = req(web_port, "POST", "/api/music/config", {
            "discogs_token": "test_discogs_secret_tok_12345",
        })
        assert st == 200
        cfg_st = json.loads(raw)
        assert cfg_st["has_discogs_token"] is True
        assert "test_discogs_secret_tok_12345" not in raw.decode("utf-8")

        st, _, raw = req(web_port, "POST", "/api/music/lookup", {
            "source": "itunes", "artist": "Radiohead", "title": "Paranoid Android",
        })
        assert st == 200
        m = json.loads(raw)["matches"]
        assert len(m) == 1 and m[0]["title"] == "Paranoid Android" and m[0]["year"] == "1997"
        assert m[0]["cover_url"].endswith("/cover.png")

        st, _, raw = req(web_port, "POST", "/api/music/lookup", {
            "source": "musicbrainz", "artist": "Aphex Twin", "title": "Xtal",
        })
        assert st == 200
        m = json.loads(raw)["matches"]
        assert len(m) == 1 and m[0]["title"] == "Xtal" and m[0]["album"] == "Selected Ambient Works 85-92"
        assert m[0]["year"] == "1992"

        st, _, raw = req(web_port, "POST", "/api/music/lookup", {
            "source": "musicbrainz", "mode": "album", "query": "Chat Pile - Who Loves The Sun",
        })
        assert st == 200
        m = json.loads(raw)["matches"]
        assert len(m) >= 1 and m[0]["artist"] == "Chat Pile" and m[0]["year"] == "2026", f"Bad MB ranking: {m}"

        st, _, raw = req(web_port, "POST", "/api/music/lookup", {
            "source": "deezer", "mode": "album", "query": "Chat Pile Who Loves The Sun",
        })
        assert st == 200
        m = json.loads(raw)["matches"]
        assert len(m) == 1 and m[0]["artist"] == "Chat Pile" and m[0]["year"] == "2026" and m[0]["genre"] == "Rock", f"Bad Deezer: {m}"

        st, _, raw = req(web_port, "POST", "/api/music/lookup", {
            "source": "bandcamp", "mode": "album", "query": "Chat Pile Who Loves The Sun",
        })
        assert st == 200
        m = json.loads(raw)["matches"]
        assert len(m) == 1 and m[0]["artist"] == "Chat Pile" and m[0]["year"] == "2026" and m[0]["genre"] == "Noise Rock", f"Bad Bandcamp: {m}"
        assert m[0]["cover_url"].endswith("_16.jpg")

        st, _, raw = req(web_port, "POST", "/api/music/lookup", {
            "source": "freedb", "mode": "album", "query": "Radiohead - OK Computer",
        })
        assert st == 200
        m = json.loads(raw)["matches"]
        assert len(m) == 1 and m[0]["artist"] == "Radiohead" and m[0]["album"] == "OK Computer" and m[0]["year"] == "1997" and m[0]["genre"] == "Alternative Rock", f"Bad FreeDB: {m}"

        st, _, raw = req(web_port, "POST", "/api/music/lookup", {
            "source": "discogs", "query": "Boards of Canada",
        })
        assert st == 200
        m = json.loads(raw)["matches"]
        assert len(m) == 1 and m[0]["artist"] == "Boards of Canada" and m[0]["year"] == "1998"
        assert MockMetaHandler.seen_discogs_auth == "Discogs token=test_discogs_secret_tok_12345"
        print("  [PASS] T4: Online metadata lookup (Bandcamp, Deezer, iTunes, MusicBrainz, FreeDB, Discogs)")

        # T5: Tag writing (MP3 ID3v2.4 + FLAC Vorbis Comments + cover embedding + batch folder edit)
        st, _, raw = req(web_port, "POST", "/api/music/tags", {
            "id": kino_t1["id"],
            "title": "Группа крови (Remastered)",
            "artist": "Кино",
            "album_artist": "Кино",
            "album": "Группа крови",
            "year": "1988",
            "genre": "Russian Rock",
            "track_no": 1,
            "disc_no": 1,
            "cover_url": f"http://127.0.0.1:{mock_port}/cover.png",
        })
        assert st == 200 and json.loads(raw)["ok"] is True

        # Verify MP3 audio frames remain byte-for-byte intact after ID3v2.4 rewrite!
        with open(mp3_a1_path, "rb") as f:
            new_mp3 = f.read()
        assert new_mp3.startswith(b"ID3\x04\x00"), "Expected ID3v2.4 header"
        assert new_mp3.endswith(mp3_a1_audio), "MP3 audio payload was altered!"

        # Edit FLAC track from Soulseek + embed JPEG cover
        flac_t = [t for t in tracks if t["fmt"] == "flac"][0]
        st, _, raw = req(web_port, "POST", "/api/music/tags", {
            "id": flac_t["id"],
            "title": "Xtal",
            "artist": "Aphex Twin",
            "album_artist": "Aphex Twin",
            "album": "Selected Ambient Works 85-92",
            "year": "1992",
            "genre": "Ambient",
            "track_no": 1,
            "cover_url": f"http://127.0.0.1:{mock_port}/cover.jpg",
        })
        assert st == 200 and json.loads(raw)["ok"] is True
        with open(flac_path, "rb") as f:
            new_flac = f.read()
        assert new_flac.startswith(b"fLaC")
        assert new_flac.endswith(flac_audio), "FLAC audio payload was altered!"

        # Batch folder edit on Daft Punk Discovery: updates year/genre without clobbering titles/tracks
        dp_t = [t for t in tracks if t["artist"] == "Daft Punk"][0]
        st, _, raw = req(web_port, "POST", "/api/music/tags", {
            "folder_id": dp_t["folder_id"],
            "genre": "French House",
            "year": "2001",
            "title": "SHOULD_NOT_OVERWRITE",
        })
        assert st == 200 and json.loads(raw)["updated"] == 2

        # Trigger full rescan to prove tags & embedded covers persisted ON DISK inside audio files!
        st, _, _ = req(web_port, "POST", "/api/music/rescan")
        assert st == 200
        time.sleep(0.2)
        wait_scan_done(web_port)

        st, _, raw = req(web_port, "GET", "/api/music/tracks?limit=50")
        tracks2 = json.loads(raw)["tracks"]
        kino_after = [t for t in tracks2 if t["id"] == kino_t1["id"]][0]
        assert kino_after["title"] == "Группа крови (Remastered)"
        assert kino_after["genre"] == "Russian Rock"

        flac_after = [t for t in tracks2 if t["fmt"] == "flac"][0]
        assert flac_after["title"] == "Xtal" and flac_after["artist"] == "Aphex Twin"
        assert flac_after["album"] == "Selected Ambient Works 85-92"
        assert flac_after["has_cover"] is True
        st, hdrs, fc = req(web_port, "GET", f"/api/music/cover?id={flac_after['cover_id']}")
        assert st == 200 and fc == FAKE_JPG

        dp_after = [t for t in tracks2 if t["artist"] == "Daft Punk"]
        assert {t["title"] for t in dp_after} == {"One More Time", "Aerodynamic"}
        assert all(t["genre"] == "French House" for t in dp_after)
        print("  [PASS] T5: MP3 ID3v2.4 & FLAC Vorbis tag write, cover embed, batch folder edit, rescan verify")

        # T6: Tag-based rename preview + execute (in-place within Soulseek root)
        st, _, raw = req(web_port, "POST", "/api/music/rename", {
            "id": flac_after["id"],
            "dir_fmt": "{album_artist}/{year} - {album}",
            "file_fmt": "{track:02d} - {title}",
            "preview": 1,
        })
        assert st == 200
        pv = json.loads(raw)
        assert pv["preview"] is True and pv["items"][0]["ok"] is True
        expected_rel = "Aphex Twin/1992 - Selected Ambient Works 85-92/01 - Xtal.flac"
        assert pv["items"][0]["new"] == expected_rel, f"Got {pv}"
        assert os.path.exists(flac_path), "Preview must not move files!"

        st, _, raw = req(web_port, "POST", "/api/music/rename", {
            "id": flac_after["id"],
            "dir_fmt": "{album_artist}/{year} - {album}",
            "file_fmt": "{track:02d} - {title}",
            "preview": 0,
        })
        assert st == 200
        ex = json.loads(raw)
        assert ex["renamed"] == 1 and ex["items"][0]["ok"] is True
        dst_path = os.path.join(slsk_dir, expected_rel)
        assert os.path.exists(dst_path) and not os.path.exists(flac_path)

        # Rename the remaining MP3 in Soulseek/Incoming -> old empty Incoming dir gets pruned!
        slsk_mp3 = [t for t in tracks2 if t["root"] == 1 and t["fmt"] == "mp3"][0]
        st, _, raw = req(web_port, "POST", "/api/music/rename", {
            "id": slsk_mp3["id"],
            "dir_fmt": "{album_artist}/{year} - {album}",
            "file_fmt": "{track:02d} - {title}",
            "preview": 0,
        })
        assert st == 200 and json.loads(raw)["renamed"] == 1
        assert not os.path.exists(os.path.join(slsk_dir, "Incoming")), "Empty old dir should be pruned!"

        # Streaming renamed FLAC works immediately from updated index
        st, _, raw = req(web_port, "GET", "/api/music/tracks?q=Xtal")
        moved = json.loads(raw)["tracks"][0]
        assert moved["root"] == 1 and moved["rel_path"] == expected_rel
        st, hdrs, body = req(web_port, "GET", f"/api/music/stream?id={moved['id']}")
        assert st == 200 and hdrs["content-type"] == "audio/flac" and body == new_flac
        print("  [PASS] T6: Tag-based rename preview, execute, empty dir prune, live stream")

        # T7: Security — music.conf is 0600 and excluded from system backup
        mconf = os.path.join(cfg_dir, "music", "music.conf")
        mode = os.stat(mconf).st_mode & 0o777
        assert mode == 0o600, f"Expected 0600 on music.conf, got {oct(mode)}"

        st, _, bkup_raw = req(web_port, "GET", "/api/system/backup")
        assert st == 200
        with tarfile.open(fileobj=io.BytesIO(bkup_raw), mode="r:gz") as tf:
            members = tf.getnames()
            assert not any("music" in m for m in members), f"music.conf leaked into backup: {members}"
        print("  [PASS] T7: Security (0600 music.conf, excluded from backup, no token leak)")

        # T8: Zero-idle inotify auto-rescan + incremental index update on external create/delete
        auto_dir = os.path.join(slsk_dir, "AutoWatchAlbum")
        os.makedirs(auto_dir, exist_ok=True)
        auto_mp3 = os.path.join(auto_dir, "01 - AutoDetected.mp3")
        make_mp3(auto_mp3, "AutoDetected", "Watcher Band", "Watch Album", "2026", 1)
        found_auto = False
        for _ in range(30):
            time.sleep(0.25)
            st, _, raw = req(web_port, "GET", "/api/music/tracks?q=AutoDetected")
            if st == 200 and json.loads(raw)["total"] == 1:
                found_auto = True
                break
        assert found_auto, "inotify failed to auto-index newly added track in Downloads/Soulseek"

        # Now delete directly from filesystem (simulating SMB/SSH/File Manager) -> auto-removed
        os.unlink(auto_mp3)
        removed_auto = False
        for _ in range(30):
            time.sleep(0.25)
            st, _, raw = req(web_port, "GET", "/api/music/tracks?q=AutoDetected")
            if st == 200 and json.loads(raw)["total"] == 0:
                removed_auto = True
                break
        assert removed_auto, "inotify failed to auto-remove deleted track from index"
        # Existing unchanged tracks must remain intact (incremental cache hit)
        st, _, raw = req(web_port, "GET", "/api/music/tracks?q=Xtal")
        assert st == 200 and json.loads(raw)["total"] == 1

        # T8b: Rename format auto-persistence & CSP-safe /api/music/cover-proxy (+ SSRF guard)
        st, _, raw = req(web_port, "POST", "/api/music/rename", {
            "id": moved["id"],
            "dir_fmt": "{artist}/{album}",
            "file_fmt": "{track} - {title}",
            "preview": 1,
        })
        assert st == 200
        st, _, raw = req(web_port, "GET", "/api/music/status")
        st_json = json.loads(raw)
        assert st_json["dir_fmt"] == "{artist}/{album}" and st_json["file_fmt"] == "{track} - {title}", st_json

        cov_q = urllib.parse.quote(f"http://127.0.0.1:{mock_port}/cover.jpg", safe="")
        st, hdrs, cbody = req(web_port, "GET", f"/api/music/cover-proxy?url={cov_q}")
        assert st == 200 and "image/jpeg" in hdrs.get("content-type", "") and cbody.startswith(b"\xff\xd8\xff"), (st, hdrs)
        ssrf_q = urllib.parse.quote("http://169.254.169.254/latest/meta-data/", safe="")
        st, _, _ = req(web_port, "GET", f"/api/music/cover-proxy?url={ssrf_q}")
        assert st == 403, f"Expected 403 SSRF block, got {st}"
        # C-2: POST /api/music/tags must reject arbitrary cover_url (SSRF / CRLF)
        st, _, raw = req(web_port, "POST", "/api/music/tags", {
            "id": moved["id"], "cover_url": "http://127.0.0.1:80/api/system/backup"
        })
        assert st == 403 and b"cover_url_forbidden" in raw, (st, raw)
        st, _, raw = req(web_port, "POST", "/api/music/tags", {
            "id": moved["id"], "cover_url": f"http://127.0.0.1:{mock_port}/cover.jpg\r\nCookie: x=1"
        })
        assert st == 403 and b"cover_url_forbidden" in raw, (st, raw)
        print("  [PASS] T8: inotify auto-rescan, incremental cache, rename format persistence & cover-proxy (+ C-2 SSRF guard)")

        # T9: 8-bit ID3v2 (enc=0) Latin-1/Windows-1252 European diacritics vs legacy CP1251 Russian
        def make_mp3_8bit(path: str, title_b: bytes, artist_b: bytes, album_b: bytes):
            def f8(fid: str, raw_b: bytes) -> bytes:
                pl = b"\x00" + raw_b
                return fid.encode("ascii") + struct.pack(">IH", len(pl), 0) + pl
            tb = f8("TIT2", title_b) + f8("TPE1", artist_b) + f8("TALB", album_b)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as fp:
                fp.write(b"ID3\x03\x00\x00" + encode_syncsafe(len(tb)) + tb + make_mp3_audio_frames(40, seed_byte=0x71))

        enc_dir = os.path.join(music_dir, "EncodingTest")
        make_mp3_8bit(
            os.path.join(enc_dir, "01 - Backahasten.mp3"),
            "Bäckahästen".encode("latin-1"),
            b"Forndom",
            "Dauðra Dura".encode("latin-1"),
        )
        make_mp3_8bit(
            os.path.join(enc_dir, "02 - For Varldarna.mp3"),
            "För Världarna Nio".encode("latin-1"),
            "Röyksopp".encode("latin-1"),
            "Återkomst — Don’t Stop".encode("cp1252"),
        )
        make_mp3_8bit(
            os.path.join(enc_dir, "03 - CP1251.mp3"),
            "Ёлка №1 (Remix)".encode("cp1251"),
            "Би-2".encode("cp1251"),
            "Ночь и тишина".encode("cp1251"),
        )
        assert req(web_port, "POST", "/api/music/rescan")[0] == 200
        wait_scan_done(web_port)
        st, _, raw = req(web_port, "GET", "/api/music/tracks?limit=100")
        assert st == 200
        by_file = {os.path.basename(t["rel_path"]): t for t in json.loads(raw)["tracks"]}
        t_se = by_file["01 - Backahasten.mp3"]
        assert t_se["title"] == "Bäckahästen", f"Latin-1 misdecoded: {t_se}"
        assert t_se["album"] == "Dauðra Dura", f"Icelandic Latin-1 misdecoded: {t_se}"
        t_no = by_file["02 - For Varldarna.mp3"]
        assert t_no["title"] == "För Världarna Nio", f"Swedish Latin-1 misdecoded: {t_no}"
        assert t_no["artist"] == "Röyksopp", f"Norwegian Latin-1 misdecoded: {t_no}"
        assert t_no["album"] == "Återkomst — Don’t Stop", f"Windows-1252 misdecoded: {t_no}"
        t_ru = by_file["03 - CP1251.mp3"]
        assert t_ru["title"] == "Ёлка №1 (Remix)", f"CP1251 mixed title misdecoded: {t_ru}"
        assert t_ru["artist"] == "Би-2", f"CP1251 artist misdecoded: {t_ru}"
        assert t_ru["album"] == "Ночь и тишина", f"CP1251 album misdecoded: {t_ru}"
        print("  [PASS] T9: 8-bit ID3v2 Latin-1/Windows-1252 diacritics vs legacy CP1251 Russian")

        # T10: Online release ref_id, track_count, multi-edition dedup, /api/music/lookup/tracks (all 6 providers) & batch per-track tag fill
        # 1) MusicBrainz preserves two editions of same album+year with different track counts & ranks expected track_count first
        st, _, raw = req(web_port, "POST", "/api/music/lookup", {
            "source": "musicbrainz", "mode": "album", "query": "Chat Pile - Who Loves The Sun", "track_count": 12,
        })
        assert st == 200
        mb_ms = json.loads(raw)["matches"]
        cp_editions = [x for x in mb_ms if x["artist"] == "Chat Pile"]
        assert len(cp_editions) == 2, f"Expected 2 Chat Pile editions, got: {mb_ms}"
        assert {x["track_count"] for x in cp_editions} == {9, 12}, cp_editions
        assert cp_editions[0]["track_count"] == 12 and cp_editions[0]["ref_id"] == "a022f9af-aa7e-48bb-9798-8bdf85015487", cp_editions

        # Verify ref_id + track_count on other 5 sources
        st, _, raw = req(web_port, "POST", "/api/music/lookup", {"source": "itunes", "mode": "album", "query": "Radiohead OK Computer"})
        it_m = json.loads(raw)["matches"][0]
        assert it_m["ref_id"] == "99112233" and it_m["track_count"] == 12, it_m

        st, _, raw = req(web_port, "POST", "/api/music/lookup", {"source": "deezer", "mode": "album", "query": "Chat Pile Who Loves The Sun"})
        dz_m = json.loads(raw)["matches"][0]
        assert dz_m["ref_id"] == "777123" and dz_m["track_count"] == 2, dz_m

        st, _, raw = req(web_port, "POST", "/api/music/lookup", {"source": "bandcamp", "mode": "album", "query": "Chat Pile Who Loves The Sun"})
        bc_m = json.loads(raw)["matches"][0]
        assert bc_m["ref_id"] == "1349082205:3543734916" and bc_m["track_count"] == 2, bc_m

        st, _, raw = req(web_port, "POST", "/api/music/lookup", {"source": "freedb", "mode": "album", "query": "Radiohead - OK Computer"})
        fb_m = json.loads(raw)["matches"][0]
        assert fb_m["ref_id"] == "rock/920b8189" and fb_m["track_count"] == 2, fb_m

        st, _, raw = req(web_port, "POST", "/api/music/lookup", {"source": "discogs", "query": "Boards of Canada"})
        dc_m = json.loads(raw)["matches"][0]
        assert dc_m["ref_id"] == "555444", dc_m

        # 2) Tracklist endpoint for ALL 6 providers
        st, _, raw = req(web_port, "POST", "/api/music/lookup/tracks", {"source": "musicbrainz", "ref_id": "a022f9af-aa7e-48bb-9798-8bdf85015487"})
        j = json.loads(raw)
        assert st == 200 and j["ok"] and j["track_count"] == 2, j
        assert j["tracks"][0] == {"track_no": 1, "disc_no": 1, "title": "Opening Hymn", "artist": "Chat Pile feat. Guest", "duration": 185}, j
        assert j["tracks"][1] == {"track_no": 1, "disc_no": 2, "title": "Final Sun", "artist": "Chat Pile", "duration": 240}, j

        st, _, raw = req(web_port, "POST", "/api/music/lookup/tracks", {"source": "deezer", "ref_id": "777123"})
        j = json.loads(raw)
        assert st == 200 and j["ok"] and len(j["tracks"]) == 2 and j["tracks"][0]["title"] == "Sun One" and j["tracks"][1]["duration"] == 310, j

        st, _, raw = req(web_port, "POST", "/api/music/lookup/tracks", {"source": "itunes", "ref_id": "99112233"})
        j = json.loads(raw)
        assert st == 200 and j["ok"] and len(j["tracks"]) == 2 and j["tracks"][0]["title"] == "Airbag" and j["tracks"][1]["duration"] == 383, j

        st, _, raw = req(web_port, "POST", "/api/music/lookup/tracks", {"source": "bandcamp", "ref_id": "1349082205:3543734916"})
        j = json.loads(raw)
        assert st == 200 and j["ok"] and len(j["tracks"]) == 2 and j["tracks"][0]["duration"] == 183 and j["tracks"][1]["title"] == "Wretch", j

        st, _, raw = req(web_port, "POST", "/api/music/lookup/tracks", {"source": "freedb", "ref_id": "rock/920b8189"})
        j = json.loads(raw)
        assert st == 200 and j["ok"] and len(j["tracks"]) == 2, j
        assert j["tracks"][0]["title"] == "Airbag (Extended)" and j["tracks"][0]["duration"] == 284, j
        assert j["tracks"][1]["title"] == "Paranoid Android" and j["tracks"][1]["duration"] == 383, j

        MockMetaHandler.seen_discogs_auth = None
        st, _, raw = req(web_port, "POST", "/api/music/lookup/tracks", {"source": "discogs", "ref_id": "555444"})
        j = json.loads(raw)
        assert st == 200 and j["ok"] and len(j["tracks"]) == 2, j
        assert j["tracks"][0]["disc_no"] == 1 and j["tracks"][0]["track_no"] == 1 and j["tracks"][0]["duration"] == 77, j
        assert j["tracks"][1]["disc_no"] == 2 and j["tracks"][1]["track_no"] == 1 and j["tracks"][1]["duration"] == 263, j
        assert MockMetaHandler.seen_discogs_auth == "Discogs token=test_discogs_secret_tok_12345"

        # 3) Strict ref_id validation rejects traversal/injection/SSRF
        for src, bad_ref in [
            ("musicbrainz", "../ws/2/artist/1"),
            ("deezer", "123/../../etc"),
            ("itunes", "abc"),
            ("bandcamp", "12:34:56"),
            ("freedb", "rock/../../bad"),
            ("discogs", "555?foo=bar"),
        ]:
            st, _, raw = req(web_port, "POST", "/api/music/lookup/tracks", {"source": src, "ref_id": bad_ref})
            j = json.loads(raw)
            assert st == 200 and j["ok"] is False and j["error"] == "invalid_ref_id", (src, bad_ref, j)

        # 4) Batch POST /api/music/tags with per-track overrides (MP3 + FLAC, folder jail, top-level isolation, rescan + ordering)
        bt_dir = os.path.join(music_dir, "BatchTrackTest")
        bt_mp3_audio = make_mp3(os.path.join(bt_dir, "a.mp3"), "Old A", "KeepArtist", "Old Album", "1999", 1, seed_byte=0x61)
        bt_flac_audio = make_flac(os.path.join(bt_dir, "b.flac"), "Old B", "OrigB", "Old Album", "1999", 2)
        assert req(web_port, "POST", "/api/music/rescan")[0] == 200
        wait_scan_done(web_port)
        st, _, raw = req(web_port, "GET", "/api/music/tracks?q=Old%20Album")
        bt_tracks = json.loads(raw)["tracks"]
        assert len(bt_tracks) == 2
        bt_fid = bt_tracks[0]["folder_id"]
        bt_mp3 = [t for t in bt_tracks if t["fmt"] == "mp3"][0]
        bt_flac = [t for t in bt_tracks if t["fmt"] == "flac"][0]
        other_track = [t for t in tracks2 if t["folder_id"] != bt_fid][0]

        # Omit top-level artist & disc_no; pass artist only inside bt_flac override (verifies top-level JSON isolation)
        # Swap disc/track order so bt_flac comes before bt_mp3, and inject other_track from another folder (must be ignored!)
        st, _, raw = req(web_port, "POST", "/api/music/tags", {
            "folder_id": bt_fid,
            "album": "New Album Name",
            "year": "2024",
            "title": "TOP_LEVEL_IGNORED",
            "track_no": 99,
            "tracks": [
                {"id": bt_flac["id"], "title": "First Song FLAC", "artist": "New Guest", "track_no": 1, "disc_no": 1},
                {"id": bt_mp3["id"], "title": "Second Song MP3", "track_no": 2, "disc_no": 2},
                {"id": other_track["id"], "title": "HIJACKED_OTHER_FOLDER", "track_no": 77, "disc_no": 9},
            ],
        })
        res = json.loads(raw)
        assert st == 200 and res["ok"] and res["updated"] == 2 and res["tracks_updated"] == 2 and res["failed"] == 0, res

        # Immediate query by folder returns updated order (disc 1 track 1 before disc 2 track 2)
        st, _, raw = req(web_port, "GET", f"/api/music/tracks?folder={bt_fid}&limit=50")
        ord_bt = json.loads(raw)["tracks"]
        assert [t["title"] for t in ord_bt] == ["First Song FLAC", "Second Song MP3"], ord_bt
        assert ord_bt[0]["artist"] == "New Guest" and ord_bt[1]["artist"] == "KeepArtist", ord_bt

        # Audio payloads remain byte-for-byte intact
        with open(os.path.join(bt_dir, "a.mp3"), "rb") as f:
            assert f.read().endswith(bt_mp3_audio), "Batch MP3 audio corrupted"
        with open(os.path.join(bt_dir, "b.flac"), "rb") as f:
            assert f.read().endswith(bt_flac_audio), "Batch FLAC audio corrupted"

        # Other folder's track must remain completely untouched
        st, _, raw = req(web_port, "GET", "/api/music/tracks?limit=100")
        other_after = [t for t in json.loads(raw)["tracks"] if t["id"] == other_track["id"]][0]
        assert other_after["title"] == other_track["title"] and other_after["title"] != "HIJACKED_OTHER_FOLDER"

        # Full rescan confirms persistence on disk
        assert req(web_port, "POST", "/api/music/rescan")[0] == 200
        wait_scan_done(web_port)
        st, _, raw = req(web_port, "GET", f"/api/music/tracks?folder={bt_fid}&limit=50")
        disk_bt = json.loads(raw)["tracks"]
        assert [(t["disc_no"], t["track_no"], t["title"], t["artist"], t["album"]) for t in disk_bt] == [
            (1, 1, "First Song FLAC", "New Guest", "New Album Name"),
            (2, 2, "Second Song MP3", "KeepArtist", "New Album Name"),
        ], disk_bt
        print("  [PASS] T10: Online tracklist lookup (6 sources), ref_id validation & batch per-track tag fill")

        # T11: Music album folder delete (instant index update, cover cleanup, empty parent prune, root guard)
        # 1) Reject bad/missing folder_id
        st, _, raw = req(web_port, "POST", "/api/music/folder/delete", {"folder_id": "bad"})
        assert st == 400, (st, raw)
        st, _, raw = req(web_port, "POST", "/api/music/folder/delete", {"folder_id": "0000000000000000"})
        assert st == 404, (st, raw)

        # 2) Root-level folder (folder == "") must NEVER be deleted
        root_mp3 = os.path.join(music_dir, "loose_root_track.mp3")
        make_mp3(root_mp3, "Loose Root", "Solo", "Root Single", "2025", 1, seed_byte=0x77)
        assert req(web_port, "POST", "/api/music/rescan")[0] == 200
        wait_scan_done(web_port)
        st, _, raw = req(web_port, "GET", "/api/music/folders?root=0&limit=50")
        root_flds = [f for f in json.loads(raw)["folders"] if f["folder"] == ""]
        assert len(root_flds) == 1, root_flds
        st, _, raw = req(web_port, "POST", "/api/music/folder/delete", {"folder_id": root_flds[0]["folder_id"]})
        assert st == 403 and b"cannot_delete_root" in raw, (st, raw)
        assert os.path.isdir(music_dir) and os.path.exists(root_mp3)

        # 3) Delete Kino/Gruppa Krovi under Music (verifies empty parent Kino/ pruned, Music/ kept, cover removed, instant index update)
        st, _, raw = req(web_port, "GET", "/api/music/folders?limit=50")
        all_flds = json.loads(raw)["folders"]
        kino_fld = [f for f in all_flds if f["folder"] == "Kino/Gruppa Krovi"][0]
        kino_cov = os.path.join(data_root, ".korraos", "music", "covers", f"{kino_fld['folder_id']}.jpg")
        st_before = json.loads(req(web_port, "GET", "/api/music/status")[2])
        st, _, raw = req(web_port, "POST", "/api/music/folder/delete", {"folder_id": kino_fld["folder_id"]})
        j = json.loads(raw)
        assert st == 200 and j["ok"] and j["deleted_tracks"] == 2 and j["trashed"] is True and j["id"], (st, raw)
        assert not os.path.exists(os.path.join(music_dir, "Kino", "Gruppa Krovi"))
        assert not os.path.exists(os.path.join(music_dir, "Kino")), "Empty parent artist dir should be pruned"
        assert os.path.isdir(music_dir)
        assert not os.path.exists(kino_cov), "Cached cover should be removed"
        # Instant index update without calling rescan
        st, _, raw = req(web_port, "GET", "/api/music/folders?limit=50")
        assert all(f["folder_id"] != kino_fld["folder_id"] for f in json.loads(raw)["folders"])
        st, _, raw = req(web_port, "GET", f"/api/music/tracks?folder={kino_fld['folder_id']}")
        assert json.loads(raw)["total"] == 0
        st_after = json.loads(req(web_port, "GET", "/api/music/status")[2])
        assert st_after["total_tracks"] == st_before["total_tracks"] - 2
        assert st_after["total_folders"] == st_before["total_folders"] - 1
        # Verify album is in Files Trash and restoring recreates parent dir + triggers rescan
        tl = json.loads(req(web_port, "GET", "/api/files/trash/list")[2])["items"]
        assert any(it["id"] == j["id"] and it["path"] == "/Music/Kino/Gruppa Krovi" for it in tl), tl
        st, _, rraw = req(web_port, "POST", "/api/files/trash/restore", {"id": j["id"]})
        assert st == 200 and json.loads(rraw)["ok"] is True, (st, rraw)
        assert os.path.isdir(os.path.join(music_dir, "Kino", "Gruppa Krovi"))
        wait_scan_done(web_port)
        restored_t = 0
        for _ in range(30):
            restored_t = json.loads(req(web_port, "GET", f"/api/music/tracks?folder={kino_fld['folder_id']}")[2])["total"]
            if restored_t == 2:
                break
            time.sleep(0.1)
        assert restored_t == 2, f"Expected restored album tracks re-indexed, got {restored_t}"

        # 4) Delete Aphex Twin album under Soulseek root (verifies root1 works, trashed, & empty parent pruned while slsk_dir kept)
        slsk_fld = [f for f in all_flds if f["root"] == 1 and "Aphex Twin" in f["folder"]][0]
        st, _, raw = req(web_port, "POST", "/api/music/folder/delete", {"folder_id": slsk_fld["folder_id"]})
        j = json.loads(raw)
        assert st == 200 and j["ok"] and j["deleted_tracks"] >= 1 and j["trashed"] is True, (st, raw)
        assert not os.path.exists(os.path.join(slsk_dir, slsk_fld["folder"]))
        assert os.path.isdir(slsk_dir)
        os.unlink(root_mp3)
        print("  [PASS] T11: Music album folder delete to Trash, restore + auto-rescan, cover cleanup, parent prune & root guard")

        print("ALL MUSIC PLAYER TESTS PASSED (11/11)!")
    finally:
        if proc:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
        mock_srv.shutdown()
        mock_srv.server_close()
        subprocess.run(["rm", "-rf", tmp], check=False)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""
End-to-end protocol, security, and 20,000-file scale benchmark tests for korra-slskd.
"""
import hashlib
import json
import os
import shutil
import socket
import struct
import subprocess
import tempfile
import threading
import time
import zlib

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.path.join(REPO, "src", "korra-slskd", "korra-slskd")


def pack_str(s: str) -> bytes:
    b = s.encode("utf-8")
    return struct.pack("<I", len(b)) + b


def pack_srv(code: int, payload: bytes) -> bytes:
    body = struct.pack("<I", code) + payload
    return struct.pack("<I", len(body)) + body


def pack_pinit(code: int, payload: bytes) -> bytes:
    body = struct.pack("<B", code) + payload
    return struct.pack("<I", len(body)) + body


def pack_peer(code: int, payload: bytes) -> bytes:
    body = struct.pack("<I", code) + payload
    return struct.pack("<I", len(body)) + body


def recv_exact(sock: socket.socket, n: int) -> bytes:
    out = bytearray()
    while len(out) < n:
        chunk = sock.recv(n - len(out))
        if not chunk:
            raise EOFError("short read")
        out.extend(chunk)
    return bytes(out)


def recv_frame(sock: socket.socket) -> bytes:
    mlen = struct.unpack("<I", recv_exact(sock, 4))[0]
    return recv_exact(sock, mlen)


def read_str(buf: bytes, pos: int):
    slen = struct.unpack_from("<I", buf, pos)[0]
    pos += 4
    return buf[pos:pos + slen].decode("utf-8", "replace"), pos + slen


def ipc_cmd(sock_path: str, cmd: str) -> dict:
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(5.0)
    s.connect(sock_path)
    s.sendall((cmd + "\n").encode("utf-8"))
    chunks = []
    while True:
        d = s.recv(65536)
        if not d:
            break
        chunks.append(d)
    s.close()
    return json.loads(b"".join(chunks).decode("utf-8"))


def make_valid_flac(path: str, sample_rate=44100, bps=16, duration_sec=200, extra_bytes=4096):
    """Build a minimal file with a valid FLAC STREAMINFO header."""
    total_samples = sample_rate * duration_sec
    # STREAMINFO is 34 bytes: min/max block(4), min/max frame(6), sr(20b)+ch(3b)+bps(5b)+samples(36b) = 8 bytes, md5(16)
    packed64 = ((sample_rate & 0xFFFFF) << 44) | ((1 & 0x7) << 41) | (((bps - 1) & 0x1F) << 36) | (total_samples & 0xFFFFFFFFF)
    si = struct.pack(">HH", 4096, 4096) + b"\x00" * 6 + struct.pack(">Q", packed64) + b"\x00" * 16
    hdr = b"fLaC" + bytes([0x80, 0x00, 0x00, 34]) + si
    with open(path, "wb") as f:
        f.write(hdr + os.urandom(extra_bytes))


class MockSlskPeer:
    """Simulates a remote SoulseekQt/Nicotine+ peer for search results, downloads, and uploads."""
    def __init__(self, username: str, file_vpath: str, file_data: bytes):
        self.username = username
        self.file_vpath = file_vpath
        self.file_data = file_data
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.port = self.sock.getsockname()[1]
        self.sock.listen(8)
        self.stop_ev = threading.Event()
        self.daemon_listen_port = 0
        self.retry_attempts = 0
        self.received_search_hits = []
        self.downloaded_from_daemon = bytearray()
        self.thread = threading.Thread(target=self._serve, daemon=True)
        self.thread.start()

    def _serve(self):
        self.sock.settimeout(0.2)
        while not self.stop_ev.is_set():
            try:
                c, _ = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            threading.Thread(target=self._handle_conn, args=(c,), daemon=True).start()

    def _handle_conn(self, c: socket.socket):
        c.settimeout(5.0)
        try:
            frame = recv_frame(c)
            if frame[0] != 1:  # PeerInit
                return
            user, pos = read_str(frame, 1)
            ctype, pos = read_str(frame, pos)
            if ctype == "P":
                while not self.stop_ev.is_set():
                    f2 = recv_frame(c)
                    code = struct.unpack_from("<I", f2, 0)[0]
                    pl = f2[4:]
                    if code == 4:  # SharesRequest from daemon -> send compressed SharesResponse (Peer Code 5)
                        dpath = "@@remote\\Boards of Canada\\Music Has the Right"
                        raw = (
                            struct.pack("<I", 1)
                            + pack_str(dpath)
                            + struct.pack("<I", 2)
                            + b"\x01" + pack_str("01 Wildlife Analysis.flac") + struct.pack("<Q", 12345) + pack_str("") + struct.pack("<III", 1, 0, 920)
                            + b"\x01" + pack_str("02 Roygbiv.flac") + struct.pack("<Q", len(self.file_data)) + pack_str("") + struct.pack("<III", 1, 0, 950)
                            + struct.pack("<II", 0, 0)
                        )
                        c.sendall(pack_peer(5, zlib.compress(raw)))
                    elif code == 43:  # QueueUpload from daemon -> reply TransferRequest(dir=1)
                        vpath, _ = read_str(pl, 0)
                        if vpath == self.file_vpath:
                            tok = 7777
                            c.sendall(pack_peer(40, struct.pack("<II", 1, tok) + pack_str(vpath) + struct.pack("<Q", len(self.file_data))))
                        elif vpath.endswith("01 Wildlife Analysis.flac"):
                            tok = 7778
                            c.sendall(pack_peer(40, struct.pack("<II", 1, tok) + pack_str(vpath) + struct.pack("<Q", 12345)))
                        elif vpath.endswith("Retry.flac"):
                            self.retry_attempts += 1
                            if self.retry_attempts == 1:
                                return  # P socket lost before a transfer offer or queue position
                            c.sendall(pack_peer(40, struct.pack("<II", 1, 7777) + pack_str(vpath) + struct.pack("<Q", len(self.file_data))))
                        elif vpath.endswith("Changed.flac"):
                            c.sendall(pack_peer(40, struct.pack("<II", 1, 7779) + pack_str(vpath) + struct.pack("<Q", len(self.file_data)+1)))
                        elif vpath.endswith("Busy.flac"):
                            c.sendall(pack_peer(50, pack_str(vpath) + pack_str("Queue full")))
                        elif vpath.endswith("Private.flac"):
                            c.sendall(pack_peer(50, pack_str(vpath) + pack_str("File not shared")))
                        elif vpath.endswith("Flaky Track.mp3"):
                            # Simulate UploadFailed (Peer Code 46)
                            c.sendall(pack_peer(46, pack_str(vpath)))
                    elif code == 41:  # TransferResponse from daemon
                        tok, allowed = struct.unpack_from("<IB", pl, 0)
                        if allowed == 1 and tok in (7777, 7778):
                            payload = self.file_data if tok == 7777 else (b"W" * 12345)
                            # Open F connection to daemon and upload from requested offset!
                            fs = socket.create_connection(("127.0.0.1", self.daemon_listen_port), timeout=5.0)
                            fs.sendall(pack_pinit(1, pack_str(self.username) + pack_str("F") + struct.pack("<I", 0)))
                            fs.sendall(struct.pack("<I", tok))
                            off = struct.unpack("<Q", recv_exact(fs, 8))[0]
                            fs.sendall(payload[off:])
                            # Wait for downloader to close
                            try:
                                fs.recv(16)
                            except Exception:
                                pass
                            fs.close()
                    elif code == 9:  # FileSearchResponse from daemon
                        raw = zlib.decompress(pl)
                        u, p = read_str(raw, 0)
                        tok, cnt = struct.unpack_from("<II", raw, p)
                        p += 8
                        for _ in range(cnt):
                            p += 1
                            vp, p = read_str(raw, p)
                            sz = struct.unpack_from("<Q", raw, p)[0]
                            p += 8
                            _, p = read_str(raw, p)
                            na = struct.unpack_from("<I", raw, p)[0]
                            p += 4 + na * 8
                            self.received_search_hits.append((u, tok, vp, sz))
                    elif code == 40:  # Upload TransferRequest from daemon (dir=1)
                        d, tok = struct.unpack_from("<II", pl, 0)
                        vp, p = read_str(pl, 8)
                        if d == 1:
                            c.sendall(pack_peer(41, struct.pack("<IB", tok, 1)))
            elif ctype == "F":
                # Daemon uploading file to us!
                tok = struct.unpack("<I", recv_exact(c, 4))[0]
                c.sendall(struct.pack("<Q", 0))  # offset 0
                while True:
                    d = c.recv(32768)
                    if not d:
                        break
                    self.downloaded_from_daemon.extend(d)
        except Exception:
            pass
        finally:
            try:
                c.close()
            except Exception:
                pass

    def send_search_result_to_daemon(self, token: int):
        raw = (
            pack_str(self.username)
            + struct.pack("<II", token, 1)
            + b"\x01"
            + pack_str(self.file_vpath)
            + struct.pack("<Q", len(self.file_data))
            + pack_str("")
            + struct.pack("<I", 2)
            + struct.pack("<IIII", 0, 950, 1, 240)
            + struct.pack("<BIIII", 1, 2000000, 0, 0, 0)
        )
        z = zlib.compress(raw)
        s = socket.create_connection(("127.0.0.1", self.daemon_listen_port), timeout=5.0)
        s.sendall(pack_pinit(1, pack_str(self.username) + pack_str("P") + struct.pack("<I", 0)))
        s.sendall(pack_peer(9, z))
        time.sleep(0.2)
        s.close()

    def browse_daemon_shares(self) -> bytes:
        s = socket.create_connection(("127.0.0.1", self.daemon_listen_port), timeout=5.0)
        s.settimeout(5.0)
        s.sendall(pack_pinit(1, pack_str(self.username) + pack_str("P") + struct.pack("<I", 0)))
        s.sendall(pack_peer(4, b""))  # SharesRequest
        frame = recv_frame(s)
        s.close()
        code = struct.unpack_from("<I", frame, 0)[0]
        assert code == 5, code
        return zlib.decompress(frame[4:])

    def request_upload_from_daemon(self, vpath: str):
        s = socket.create_connection(("127.0.0.1", self.daemon_listen_port), timeout=5.0)
        s.settimeout(5.0)
        s.sendall(pack_pinit(1, pack_str(self.username) + pack_str("P") + struct.pack("<I", 0)))
        s.sendall(pack_peer(43, pack_str(vpath)))  # QueueUpload
        # Read PlaceInQueueResponse & TransferRequest or UploadDenied
        denied_reason = None
        deadline = time.time() + 4.0
        while time.time() < deadline:
            try:
                frame = recv_frame(s)
            except Exception:
                break
            code = struct.unpack_from("<I", frame, 0)[0]
            pl = frame[4:]
            if code == 50:  # UploadDenied
                _, p = read_str(pl, 0)
                denied_reason, _ = read_str(pl, p)
                break
            elif code == 40:  # TransferRequest (dir=1)
                d, tok = struct.unpack_from("<II", pl, 0)
                if d == 1:
                    s.sendall(pack_peer(41, struct.pack("<IB", tok, 1)))
                    time.sleep(0.8)
                    break
        s.close()
        return denied_reason

    def close(self):
        self.stop_ev.set()
        self.sock.close()


class MockSlskServer:
    def __init__(self, expected_user: str, expected_pass: str, peer: MockSlskPeer):
        self.expected_user = expected_user
        self.expected_pass = expected_pass
        self.peer = peer
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.port = self.sock.getsockname()[1]
        self.sock.listen(4)
        self.stop_ev = threading.Event()
        self.logged_in = False
        self.wait_port = 0
        self.shared_counts = (0, 0)
        self.accept_children = None
        self.last_search = None
        self.last_wishlist = None
        self.acked_pms = []
        self.sent_pms = []
        self.client_sock = None
        self.thread = threading.Thread(target=self._serve, daemon=True)
        self.thread.start()

    def _serve(self):
        self.sock.settimeout(0.2)
        while not self.stop_ev.is_set():
            try:
                c, _ = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            self.client_sock = c
            threading.Thread(target=self._handle, args=(c,), daemon=True).start()

    def _handle(self, c: socket.socket):
        c.settimeout(1.0)
        while not self.stop_ev.is_set():
            try:
                frame = recv_frame(c)
            except socket.timeout:
                continue
            except Exception:
                break
            code = struct.unpack_from("<I", frame, 0)[0]
            pl = frame[4:]
            if code == 1:  # Login
                u, p = read_str(pl, 0)
                pw, p = read_str(pl, p)
                ver = struct.unpack_from("<I", pl, p)[0]
                p += 4
                md5_got, p = read_str(pl, p)
                md5_exp = hashlib.md5((u + pw).encode()).hexdigest()
                assert u == self.expected_user and pw == self.expected_pass and md5_got == md5_exp and ver == 177, (u, md5_got, md5_exp, ver)
                self.logged_in = True
                ip_le = (127 << 24) | 1
                resp = struct.pack("<B", 1) + pack_str("Welcome MockSlsk") + struct.pack("<I", ip_le) + pack_str(hashlib.md5(pw.encode()).hexdigest()) + b"\x00"
                c.sendall(pack_srv(1, resp))
                # Send WishlistInterval (104) = 1s for fast automated test
                c.sendall(pack_srv(104, struct.pack("<I", 1)))
            elif code == 2:  # SetWaitPort
                self.wait_port = struct.unpack_from("<I", pl, 0)[0]
                self.peer.daemon_listen_port = self.wait_port
            elif code == 35:  # SharedFoldersFiles
                self.shared_counts = struct.unpack_from("<II", pl, 0)
            elif code == 100:  # AcceptChildren
                self.accept_children = pl[0]
            elif code == 26:  # FileSearch
                tok = struct.unpack_from("<I", pl, 0)[0]
                q, _ = read_str(pl, 4)
                self.last_search = (tok, q)
                threading.Thread(target=self.peer.send_search_result_to_daemon, args=(tok,), daemon=True).start()
            elif code == 103:  # WishlistSearch
                tok = struct.unpack_from("<I", pl, 0)[0]
                q, _ = read_str(pl, 4)
                self.last_wishlist = (tok, q)
                threading.Thread(target=self.peer.send_search_result_to_daemon, args=(tok,), daemon=True).start()
            elif code == 22:  # Outgoing MessageUser (PM)
                u, p = read_str(pl, 0)
                m, _ = read_str(pl, p)
                self.sent_pms.append((u, m))
            elif code == 23:  # MessageAcked
                mid = struct.unpack_from("<I", pl, 0)[0]
                self.acked_pms.append(mid)
            elif code == 3:  # GetPeerAddress
                u, _ = read_str(pl, 0)
                ip_le = (127 << 24) | 1
                c.sendall(pack_srv(3, pack_str(u) + struct.pack("<IIIH", ip_le, self.peer.port, 0, 0)))

    def trigger_incoming_search(self, requester: str, token: int, query: str):
        self.client_sock.sendall(pack_srv(26, pack_str(requester) + struct.pack("<I", token) + pack_str(query)))

    def send_incoming_pm(self, msg_id: int, sender: str, text: str):
        self.client_sock.sendall(pack_srv(22, struct.pack("<II", msg_id, int(time.time())) + pack_str(sender) + pack_str(text) + b"\x01"))

    def close(self):
        self.stop_ev.set()
        self.sock.close()


def run_tests():
    tmpd = tempfile.mkdtemp(prefix="korra_slskd_test_")
    try:
        share_dir = os.path.join(tmpd, "Music")
        dl_dir = os.path.join(tmpd, "Downloads")
        data_dir = os.path.join(tmpd, "idx")
        os.makedirs(os.path.join(share_dir, "Pink Floyd", "Wish You Were Here"))
        os.makedirs(os.path.join(share_dir, "Aphex Twin", "SAW 85-92"))

        flac_path = os.path.join(share_dir, "Pink Floyd", "Wish You Were Here", "01 Shine On.flac")
        make_valid_flac(flac_path, sample_rate=44100, bps=16, duration_sec=811, extra_bytes=128 * 1024)
        flac_sha = hashlib.sha256(open(flac_path, "rb").read()).hexdigest()
        flac_size = os.path.getsize(flac_path)

        mp3_path = os.path.join(share_dir, "Aphex Twin", "SAW 85-92", "01 Xtal.mp3")
        with open(mp3_path, "wb") as f:
            f.write(b"\xFF\xFB\xE0\x00" + os.urandom(32768))

        # Symlink, hidden files/folders & OS metadata MUST NOT be indexed
        os.symlink("/etc/passwd", os.path.join(share_dir, "evil_link.flac"))
        with open(os.path.join(share_dir, ".hidden_track.flac"), "wb") as f:
            f.write(b"hidden")
        os.makedirs(os.path.join(share_dir, ".incomplete", "HiddenAlbum"), exist_ok=True)
        with open(os.path.join(share_dir, ".incomplete", "HiddenAlbum", "01.flac"), "wb") as f:
            f.write(b"hidden-dir")
        os.makedirs(os.path.join(share_dir, "@eaDir"), exist_ok=True)
        with open(os.path.join(share_dir, "@eaDir", "meta.flac"), "wb") as f:
            f.write(b"nas-meta")
        with open(os.path.join(share_dir, "Thumbs.db"), "wb") as f:
            f.write(b"thumbs")

        # Prepare mock peer & server
        remote_blob = os.urandom(256 * 1024 + 777)
        remote_sha = hashlib.sha256(remote_blob).hexdigest()
        remote_vpath = "@@remote\\Boards of Canada\\Music Has the Right\\02 Roygbiv.flac"
        peer = MockSlskPeer("remote_peer", remote_vpath, remote_blob)
        srv = MockSlskServer("korra_user", "secret_pass", peer)

        hwd_state = os.path.join(tmpd, "hwd.json")
        with open(hwd_state, "w") as f:
            f.write('{"battery_percent":95,"charging":true}')

        # Pick free listen port
        ts = socket.socket()
        ts.bind(("127.0.0.1", 0))
        listen_port = ts.getsockname()[1]
        ts.close()

        cfg_path = os.path.join(tmpd, "slsk.conf")
        sock_path = os.path.join(tmpd, "slsk.sock")
        with open(cfg_path, "w") as f:
            f.write(
                f"SLSK_ENABLED=1\n"
                f"SLSK_USERNAME=korra_user\n"
                f"SLSK_PASSWORD=secret_pass\n"
                f"SLSK_SERVER=127.0.0.1\n"
                f"SLSK_PORT={srv.port}\n"
                f"SLSK_LISTEN_PORT={listen_port}\n"
                f"SLSK_SHARE_DIR={share_dir}\n"
                f"SLSK_DOWNLOAD_DIR={dl_dir}\n"
                f"SLSK_DATA_DIR={data_dir}\n"
                f"SLSK_UPLOAD_SLOTS=2\n"
                f"SLSK_PAUSE_ON_BATTERY=1\n"
            )

        proc = subprocess.Popen([BIN, "--config", cfg_path, "--sock", sock_path, "--hwd-state", hwd_state], umask=0o002)
        try:
            # 1. Wait for login + initial index scan
            st = None
            for _ in range(50):
                if os.path.exists(sock_path):
                    st = ipc_cmd(sock_path, "status")
                    if st.get("logged_in") and not st.get("scanning") and st.get("shared_files") == 2:
                        break
                time.sleep(0.1)
            assert st and st["logged_in"] is True, st
            assert 0 <= st['connecting_peers'] <= st['peers'] <= st['peer_limit'] == 64
            assert st['connect_timeouts'] >= 0
            for _ in range(8):
                cli = subprocess.check_output([BIN, '--sock', sock_path, '--cmd', 'status'], timeout=6)
                assert json.loads(cli)['logged_in']
            assert st["shared_dirs"] == 2 and st["shared_files"] == 2, st
            assert "password" not in st and st["has_password"] is True
            assert st["rapid_disconnects"] == 0 and st["reconnect_in"] == 0, st
            assert srv.accept_children == 0, srv.accept_children
            assert srv.shared_counts == (2, 2), srv.shared_counts
            print(f"1. Login MD5, index (2 dirs, 2 files, symlink excluded), AcceptChildren=0, RSS={st['rss_kb']} KiB: PASS")

            # 1b. CLI strict arg validation + single-instance flock lock + self-test
            st_self = subprocess.run([BIN, "--self-test"], capture_output=True, text=True, timeout=5)
            assert st_self.returncode == 0 and "self-test PASS" in st_self.stdout, (st_self.returncode, st_self.stdout, st_self.stderr)
            for bad_args in (["status"], ["--bogus"], ["--config"]):
                bad = subprocess.run([BIN] + bad_args, capture_output=True, text=True, timeout=5)
                assert bad.returncode == 2 and "Usage:" in bad.stderr, (bad_args, bad.returncode, bad.stderr)
            dup = subprocess.run(
                [BIN, "--config", cfg_path, "--sock", sock_path, "--hwd-state", hwd_state],
                capture_output=True, text=True, timeout=5
            )
            assert dup.returncode != 0 and "already running" in dup.stderr, (dup.returncode, dup.stderr)
            assert ipc_cmd(sock_path, "status")["logged_in"] is True
            print("1b. Self-test backoff ladder, strict CLI arg rejection, and single-instance flock lock: PASS")

            # 2. Browse Shares (streaming pre-compressed shares.zlib -> Peer Code 5)
            shares_raw = peer.browse_daemon_shares()
            ndirs = struct.unpack_from("<I", shares_raw, 0)[0]
            assert ndirs == 2, ndirs
            assert b"evil_link.flac" not in shares_raw
            assert b"01 Shine On.flac" in shares_raw
            print(f"2. Pre-compressed streaming SharesResponse (shares.zlib={st['shares_zlib_bytes']} B): PASS")

            # 3. Incoming search query -> on-disk index lookup -> FileSearchResponse to peer
            srv.trigger_incoming_search("remote_peer", 4242, "pink floyd -aphex")
            for _ in range(30):
                if peer.received_search_hits:
                    break
                time.sleep(0.1)
            assert len(peer.received_search_hits) == 1, peer.received_search_hits
            assert peer.received_search_hits[0][1] == 4242
            assert peer.received_search_hits[0][2].endswith("01 Shine On.flac")
            print("3. Incoming search query + on-disk inverted index + FileSearchResponse: PASS")

            # 4. Outbound search + result collection
            sr = ipc_cmd(sock_path, "search boards of canada")
            assert sr["ok"] is True and sr["token"] > 0
            res = None
            for _ in range(30):
                res = ipc_cmd(sock_path, f"results {sr['token']}")
                if res.get("results"):
                    break
                time.sleep(0.1)
            assert res and len(res["results"]) == 1 and res["results"][0]["bitrate"] == 950, res
            print("4. Outbound FileSearch + compressed SearchResponse parsing: PASS")

            # 5. Download with RESUME from existing .part file in .incomplete/ (first 65536 bytes already present!)
            assert st["incomplete_dir"] == os.path.join(dl_dir, ".incomplete"), st
            inc_part_dir = os.path.join(dl_dir, ".incomplete", "Music Has the Right")
            os.makedirs(inc_part_dir, exist_ok=True)
            part_file = os.path.join(inc_part_dir, "02 Roygbiv.flac.part")
            with open(part_file, "wb") as f:
                f.write(remote_blob[:65536])
            dl = ipc_cmd(sock_path, f"download remote_peer\t{len(remote_blob)}\t{remote_vpath}")
            assert dl["ok"] is True
            done_dl = False
            for _ in range(50):
                xf = ipc_cmd(sock_path, "transfers")
                if xf["downloads"] and xf["downloads"][0]["state"] == "completed":
                    done_dl = True
                    break
                time.sleep(0.1)
            assert done_dl, xf
            final_file = os.path.join(dl_dir, "Music Has the Right", "02 Roygbiv.flac")
            assert os.path.exists(final_file) and not os.path.exists(part_file)
            assert hashlib.sha256(open(final_file, "rb").read()).hexdigest() == remote_sha
            print("5. P2P Download into .incomplete + uint64 FileOffset resume (64 KiB) + atomic move + SHA-256: PASS")

            # 5b. Wishlist Search (WishlistInterval 104 + WishlistSearch 103 + persistent wishlist.conf 0600)
            wa = ipc_cmd(sock_path, "wish_add boards of canada")
            assert wa["ok"] is True and wa["id"] > 0, wa
            wconf = os.path.join(tmpd, "wishlist.conf")
            assert (os.stat(wconf).st_mode & 0o777) == 0o600
            assert "boards of canada" in open(wconf).read()
            wres = None
            for _ in range(40):
                wres = ipc_cmd(sock_path, f"wish_results {wa['id']}")
                if wres.get("results"):
                    break
                time.sleep(0.1)
            assert wres and len(wres["results"]) == 1 and srv.last_wishlist and srv.last_wishlist[1] == "boards of canada", (wres, srv.last_wishlist)
            assert ipc_cmd(sock_path, f"wish_del {wa['id']}")["ok"] is True
            print("5b. Wishlist Search (WishlistInterval + WishlistSearch 103 + 0600 persistence + hits): PASS")

            # 5c. User-to-user Private Messages (22/23 ack, PM-only — no public chat rooms)
            srv.send_incoming_pm(991, "remote_peer", "hello from soulseek")
            assert ipc_cmd(sock_path, "pm_send remote_peer\treply from korra")["ok"] is True
            chat = None
            for _ in range(30):
                chat = ipc_cmd(sock_path, "chat_list")
                if len(chat.get("pm", [])) >= 2 and 991 in srv.acked_pms and ("remote_peer", "reply from korra") in srv.sent_pms:
                    break
                time.sleep(0.1)
            assert chat and len(chat["pm"]) >= 2 and "rooms" not in chat and 991 in srv.acked_pms, (chat, srv.acked_pms)
            assert ("remote_peer", "reply from korra") in srv.sent_pms, srv.sent_pms
            print("5c. User-to-user Private Messages (PM recv/ack/send, no public rooms): PASS")

            # 5d. Browse remote peer shares (SharesRequest 4 -> SharesResponse 5) + filter + Download Folder
            br_start = ipc_cmd(sock_path, "browse remote_peer")
            assert br_start["ok"] is True
            br = None
            for _ in range(30):
                br = ipc_cmd(sock_path, "browse_get")
                if br.get("ready"):
                    break
                time.sleep(0.1)
            assert br and br["ready"] is True and br["total_dirs"] == 1 and br["total_files"] == 2 and len(br["files"]) == 2, br
            br_flt = ipc_cmd(sock_path, "browse_get wildlife")
            assert len(br_flt["files"]) == 1 and br_flt["files"][0]["name"] == "01 Wildlife Analysis.flac", br_flt
            dl_dir_res = ipc_cmd(sock_path, "download_dir remote_peer\t@@remote\\Boards of Canada\\Music Has the Right")
            # 02 Roygbiv.flac already exists on disk from test 5 -> skipped=1, only 01 Wildlife Analysis.flac queued!
            assert dl_dir_res["ok"] is True and dl_dir_res["queued"] == 1 and dl_dir_res["skipped"] == 1, dl_dir_res
            dup_dl = ipc_cmd(sock_path, f"download remote_peer\t{len(remote_blob)}\t{remote_vpath}")
            assert dup_dl["ok"] is True and dup_dl.get("skipped") is True and dup_dl.get("reason") == "already_exists", dup_dl
            # Regression: 2nd track in same album folder must succeed even though track 1 deleted empty .incomplete/<album>
            f1 = os.path.join(dl_dir, "Music Has the Right", "01 Wildlife Analysis.flac")
            for _ in range(50):
                if os.path.exists(f1) and os.path.getsize(f1) == 12345:
                    break
                time.sleep(0.1)
            assert os.path.exists(f1) and os.path.getsize(f1) == 12345, ipc_cmd(sock_path, "transfers")
            assert os.stat(os.path.dirname(f1)).st_mode & 0o070 == 0o070
            assert os.stat(f1).st_mode & 0o060 == 0o060
            print("5d. Browse User Shares + Skip already-downloaded + Multi-track same-album Download Folder: PASS")

            # 5d2. Regression: 'clear dl' removes ONLY completed downloads, preserving cancelled/queued
            q1 = ipc_cmd(sock_path, "download ghost_peer\t999\t@@ghost\\Album\\01 Stay Queued.mp3")
            q2 = ipc_cmd(sock_path, "download ghost_peer\t999\t@@ghost\\Album\\02 Stay Cancelled.mp3")
            assert q1["ok"] and q2["ok"]
            assert ipc_cmd(sock_path, f"cancel {q2['id']}")["ok"]
            assert ipc_cmd(sock_path, "clear dl")["ok"]
            xf_after = ipc_cmd(sock_path, "transfers")["downloads"]
            states_after = {x["id"]: x["state"] for x in xf_after}
            assert "completed" not in states_after.values(), xf_after
            assert states_after.get(q1["id"]) == "queued", xf_after
            assert states_after.get(q2["id"]) == "cancelled", xf_after
            assert ipc_cmd(sock_path, "clear dl_failed")["ok"]
            xf_after2 = ipc_cmd(sock_path, "transfers")["downloads"]
            states_after2 = {x["id"]: x["state"] for x in xf_after2}
            assert q2["id"] not in states_after2 and states_after2.get(q1["id"]) == "queued", xf_after2
            assert ipc_cmd(sock_path, f"cancel {q1['id']}")["ok"]
            assert ipc_cmd(sock_path, "clear dl_failed")["ok"]
            print("5d2. Scoped Clear Finished (completed-only vs clear dl_failed): PASS")

            # 5d3. UploadFailed (46) must be logged, NOT deleted, and schedule auto-retry (1/3)
            fl = ipc_cmd(sock_path, "download remote_peer\t54321\t@@remote\\Album\\Flaky Track.mp3")
            assert fl["ok"] is True, fl
            fl_row = None
            for _ in range(30):
                dls = ipc_cmd(sock_path, "transfers")["downloads"]
                fl_row = next((x for x in dls if x["id"] == fl["id"]), None)
                if fl_row and fl_row.get("retries", 0) >= 1:
                    break
                time.sleep(0.1)
            assert fl_row is not None, "UploadFailed entry was unexpectedly deleted!"
            assert fl_row["state"] == "queued" and fl_row["error"] == "upload_failed" and fl_row["retries"] == 1 and fl_row["retry_in"] > 0, fl_row
            lg_uf = ipc_cmd(sock_path, "logs")["lines"]
            assert any("upload_failed" in x["msg"] and "auto-retry 1/3" in x["msg"] for x in lg_uf), lg_uf
            assert ipc_cmd(sock_path, f"cancel {fl['id']}")["ok"]
            assert ipc_cmd(sock_path, "clear dl_failed")["ok"]
            print("5d3. UploadFailed (46) logged + kept in Downloads + auto-retry scheduled: PASS")

            for name, expected in [('Private', 'denied'), ('Busy', 'queued'), ('Retry', 'queued'), ('Changed', 'failed')]:
                item = ipc_cmd(sock_path, f"download remote_peer\t{len(remote_blob)}\t@@remote\\Album\\{name}.flac")
                for _ in range(130):
                    row = next(x for x in ipc_cmd(sock_path, 'transfers')['downloads'] if x['id']==item['id'])
                    if row['error']:
                        break
                    time.sleep(.1)
                assert row['state']==expected and row['retries']==int(expected=='queued'), row
                if name=='Retry':
                    retry_id = item['id']
                if name=='Busy':
                    assert ipc_cmd(sock_path, f"cancel {item['id']}")['ok']
            for _ in range(260):
                row = next(x for x in ipc_cmd(sock_path,'transfers')['downloads'] if x['id']==retry_id)
                if row['state']=='completed':
                    break
                time.sleep(.1)
            assert row['state']=='completed' and row['retries']==1 and peer.retry_attempts==2, row
            with open(os.path.join(dl_dir,'Album','Retry.flac'),'rb') as f:
                assert hashlib.sha256(f.read()).hexdigest()==remote_sha
            assert ipc_cmd(sock_path,'clear dl_failed')['ok']
            print('5d4. Denial vs busy, lost P socket, auto-reconnect + SHA-256: PASS')

            # 5e. Daemon ring-buffer logs & clear
            lg = ipc_cmd(sock_path, "logs")
            assert lg["ok"] is True and len(lg["lines"]) >= 3, lg
            assert any("Logged in" in x["msg"] for x in lg["lines"]), lg
            assert ipc_cmd(sock_path, "logs_clear")["ok"] is True
            assert len(ipc_cmd(sock_path, "logs")["lines"]) == 0
            print("5e. Daemon ring-buffer Logs & Clear: PASS")

            # 6. Upload from daemon's shared library + SHA-256 match
            vpath_share = "@@korra\\Pink Floyd\\Wish You Were Here\\01 Shine On.flac"
            denied = peer.request_upload_from_daemon(vpath_share)
            assert denied is None, denied
            for _ in range(30):
                if len(peer.downloaded_from_daemon) == flac_size:
                    break
                time.sleep(0.1)
            assert len(peer.downloaded_from_daemon) == flac_size, (len(peer.downloaded_from_daemon), flac_size)
            assert hashlib.sha256(bytes(peer.downloaded_from_daemon)).hexdigest() == flac_sha
            st_inb = ipc_cmd(sock_path, "status")
            assert st_inb["listen_open"] is True and st_inb["inbound_peers"] >= 1 and st_inb["port_status"] == "open", st_inb
            print(f"6. P2P Upload + SHA-256 + listen_open/inbound_peers ({st_inb['inbound_peers']}) verified: PASS")

            # 7. Battery auto-pause upload guard
            with open(hwd_state, "w") as f:
                f.write('{"battery_percent":40,"charging":false}')
            # Force battery check by waiting or restarting; let's verify via fresh daemon with battery=false
            proc.terminate()
            proc.wait(timeout=5)
            proc2 = subprocess.Popen([BIN, "--config", cfg_path, "--sock", sock_path, "--hwd-state", hwd_state])
            try:
                for _ in range(40):
                    if os.path.exists(sock_path):
                        st2 = ipc_cmd(sock_path, "status")
                        if st2.get("logged_in"):
                            break
                    time.sleep(0.1)
                assert st2["battery_paused"] is True, st2
                denied2 = peer.request_upload_from_daemon(vpath_share)
                assert denied2 == "Paused on battery", denied2
                print("7. Battery-aware upload auto-pause (UploadDenied): PASS")
            finally:
                proc2.terminate()
                proc2.wait(timeout=5)

            # 8. 20,000-file scale benchmark (simulating ~500 GB FLAC library!)
            big_share = os.path.join(tmpd, "BigMusic")
            big_idx = os.path.join(tmpd, "BigIdx")
            for a in range(200):
                adir = os.path.join(big_share, f"Artist_{a:03d}", f"Album_{a:03d}_Lossless_2025")
                os.makedirs(adir, exist_ok=True)
                for t in range(100):
                    with open(os.path.join(adir, f"{t+1:02d}_Track_Title_{a}_{t}.flac"), "wb") as f:
                        f.write(b"x")
            with open(cfg_path, "w") as f:
                f.write(
                    f"SLSK_ENABLED=0\n"
                    f"SLSK_SHARE_DIR={big_share}\n"
                    f"SLSK_DOWNLOAD_DIR={dl_dir}\n"
                    f"SLSK_DATA_DIR={big_idx}\n"
                )
            t0 = time.monotonic()
            proc3 = subprocess.Popen([BIN, "--config", cfg_path, "--sock", sock_path, "--hwd-state", hwd_state])
            try:
                st3 = None
                for _ in range(200):
                    if os.path.exists(sock_path):
                        st3 = ipc_cmd(sock_path, "status")
                        if not st3.get("scanning") and st3.get("shared_files") == 20000:
                            break
                    time.sleep(0.1)
                elapsed = time.monotonic() - t0
                assert st3 and st3["shared_files"] == 20000 and st3["shared_dirs"] == 200, st3
                idx_kb = os.path.getsize(os.path.join(big_idx, "shares.idx")) // 1024
                z_kb = st3["shares_zlib_bytes"] // 1024
                assert st3["rss_kb"] < 10240, f"RSS too high: {st3['rss_kb']} KiB"
                print(
                    f"8. 20,000-file (~500 GB FLAC equiv) scale benchmark: PASS "
                    f"(scan={elapsed:.2f}s, daemon_RSS={st3['rss_kb']} KiB, shares.idx={idx_kb} KiB, shares.zlib={z_kb} KiB)"
                )
            finally:
                proc3.terminate()
                proc3.wait(timeout=5)

            # 9. Poll ordering: drain POLLIN before POLLHUP on immediate Login rejection + FIN,
            #    and inspect SO_ERROR on ECONNREFUSED instead of generic server_disconnected.
            rej_sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            rej_sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            rej_sock.bind(("127.0.0.1", 0))
            rej_port = rej_sock.getsockname()[1]
            rej_sock.listen(4)
            rej_stop = threading.Event()

            def _serve_reject():
                rej_sock.settimeout(0.2)
                while not rej_stop.is_set():
                    try:
                        c, _ = rej_sock.accept()
                    except socket.timeout:
                        continue
                    except OSError:
                        break
                    try:
                        c.settimeout(2.0)
                        _ = recv_frame(c)  # Login request
                        c.sendall(pack_srv(1, struct.pack("<B", 0) + pack_str("INVALIDPASS")))
                    except Exception:
                        pass
                    finally:
                        c.close()

            rej_thr = threading.Thread(target=_serve_reject, daemon=True)
            rej_thr.start()
            sock_rej = os.path.join(tmpd, "slsk_rej.sock")
            cfg_rej = os.path.join(tmpd, "slsk_rej.conf")
            with open(cfg_rej, "w") as f:
                f.write(
                    f"SLSK_ENABLED=1\n"
                    f"SLSK_USERNAME=korra_user\n"
                    f"SLSK_PASSWORD=wrong_pass\n"
                    f"SLSK_SERVER=127.0.0.1\n"
                    f"SLSK_PORT={rej_port}\n"
                    f"SLSK_LISTEN_PORT=0\n"
                    f"SLSK_SHARE_DIR={share_dir}\n"
                    f"SLSK_DOWNLOAD_DIR={dl_dir}\n"
                    f"SLSK_DATA_DIR={data_dir}\n"
                )
            proc4 = subprocess.Popen([BIN, "--config", cfg_rej, "--sock", sock_rej, "--hwd-state", hwd_state])
            try:
                st4 = None
                for _ in range(40):
                    if os.path.exists(sock_rej):
                        st4 = ipc_cmd(sock_rej, "status")
                        if st4.get("last_error") == "INVALIDPASS":
                            break
                    time.sleep(0.1)
                assert st4 and st4["last_error"] == "INVALIDPASS", st4
                assert st4["rapid_disconnects"] >= 1 and st4["reconnect_in"] > 0, st4
            finally:
                proc4.terminate()
                proc4.wait(timeout=5)
                rej_stop.set()
                rej_sock.close()
                rej_thr.join(timeout=2)

            # Closed local port -> SO_ERROR yields explicit connect_error reason
            closed_s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            closed_s.bind(("127.0.0.1", 0))
            closed_port = closed_s.getsockname()[1]
            closed_s.close()
            with open(cfg_rej, "w") as f:
                f.write(
                    f"SLSK_ENABLED=1\n"
                    f"SLSK_USERNAME=korra_user\n"
                    f"SLSK_PASSWORD=secret_pass\n"
                    f"SLSK_SERVER=127.0.0.1\n"
                    f"SLSK_PORT={closed_port}\n"
                    f"SLSK_LISTEN_PORT=0\n"
                    f"SLSK_SHARE_DIR={share_dir}\n"
                    f"SLSK_DOWNLOAD_DIR={dl_dir}\n"
                    f"SLSK_DATA_DIR={data_dir}\n"
                )
            proc5 = subprocess.Popen([BIN, "--config", cfg_rej, "--sock", sock_rej, "--hwd-state", hwd_state])
            try:
                st5 = None
                for _ in range(40):
                    if os.path.exists(sock_rej):
                        st5 = ipc_cmd(sock_rej, "status")
                        if st5.get("last_error"):
                            break
                    time.sleep(0.1)
                assert st5 and st5["last_error"].startswith("connect_error:"), st5
                assert st5["rapid_disconnects"] >= 1 and st5["reconnect_in"] > 0, st5
                print(f"9. POLLIN-before-POLLHUP login rejection (INVALIDPASS) + SO_ERROR ({st5['last_error']}): PASS")
            finally:
                proc5.terminate()
                proc5.wait(timeout=5)

            # 10. Persistent download queue across SIGTERM restart (0600, .part offset resume, cleanup)
            qp_dir = os.path.join(tmpd, "qpersist")
            qp_dl = os.path.join(qp_dir, "dl")
            qp_data = os.path.join(qp_dir, "data")
            os.makedirs(qp_dl, exist_ok=True)
            os.makedirs(qp_data, exist_ok=True)
            qp_cfg = os.path.join(qp_dir, "slsk.conf")
            qp_sock = os.path.join(qp_dir, "slsk.sock")
            qp_qfile = os.path.join(qp_dir, "downloads.tsv")
            with open(qp_cfg, "w") as f:
                f.write(
                    f"SLSK_ENABLED=1\n"
                    f"SLSK_USERNAME=korra_user\n"
                    f"SLSK_PASSWORD=secret_pass\n"
                    f"SLSK_SERVER=127.0.0.1\n"
                    f"SLSK_PORT={srv.port}\n"
                    f"SLSK_LISTEN_PORT=0\n"
                    f"SLSK_SHARE_DIR={share_dir}\n"
                    f"SLSK_DOWNLOAD_DIR={qp_dl}\n"
                    f"SLSK_DATA_DIR={qp_data}\n"
                )
            qp_vpath = "@@remote\\Boards of Canada\\Music Has the Right\\02 Roygbiv.flac"
            qp_part_dir = os.path.join(qp_dl, ".incomplete", "Music Has the Right")
            os.makedirs(qp_part_dir, exist_ok=True)
            qp_part = os.path.join(qp_part_dir, "02 Roygbiv.flac.part")
            half_len = len(peer.file_data) // 2
            with open(qp_part, "wb") as f:
                f.write(peer.file_data[:half_len])
            with open(qp_qfile, "w") as f:
                f.write(f"# korra-slskd downloads v1\n{len(peer.file_data)}\t{peer.username}\t{qp_vpath}\n")
            os.chmod(qp_qfile, 0o600)
            # First run offline (closed port) -> daemon must preserve downloads.tsv across SIGTERM!
            qp_cfg_off = os.path.join(qp_dir, "slsk_off.conf")
            with open(qp_cfg_off, "w") as f:
                f.write(
                    f"SLSK_ENABLED=1\n"
                    f"SLSK_USERNAME=korra_user\n"
                    f"SLSK_PASSWORD=secret_pass\n"
                    f"SLSK_SERVER=127.0.0.1\n"
                    f"SLSK_PORT={closed_port}\n"
                    f"SLSK_LISTEN_PORT=0\n"
                    f"SLSK_SHARE_DIR={share_dir}\n"
                    f"SLSK_DOWNLOAD_DIR={qp_dl}\n"
                    f"SLSK_DATA_DIR={qp_data}\n"
                )
            proc6a = subprocess.Popen([BIN, "--config", qp_cfg_off, "--sock", qp_sock, "--hwd-state", hwd_state])
            try:
                for _ in range(30):
                    if os.path.exists(qp_sock):
                        break
                    time.sleep(0.05)
                xf = ipc_cmd(qp_sock, "transfers")["downloads"]
                assert len(xf) == 1 and xf[0]["state"] == "queued" and xf[0]["done"] == half_len, xf
            finally:
                proc6a.terminate()
                proc6a.wait(timeout=5)
            assert os.path.exists(qp_qfile) and (os.stat(qp_qfile).st_mode & 0o777) == 0o600
            assert "02 Roygbiv.flac" in open(qp_qfile).read()

            # Second run online -> daemon auto-resumes from half_len, completes with valid SHA-256, and cleans downloads.tsv!
            proc6b = subprocess.Popen([BIN, "--config", qp_cfg, "--sock", qp_sock, "--hwd-state", hwd_state])
            try:
                for _ in range(40):
                    if os.path.exists(qp_sock):
                        st6 = ipc_cmd(qp_sock, "status")
                        if st6.get("logged_in"):
                            peer.daemon_listen_port = st6["listen_port"]
                            break
                    time.sleep(0.1)
                done_ok = False
                for _ in range(60):
                    xf = ipc_cmd(qp_sock, "transfers")["downloads"]
                    if xf and xf[0]["state"] == "completed":
                        done_ok = True
                        break
                    time.sleep(0.1)
                assert done_ok, ipc_cmd(qp_sock, "transfers")
                out_qp = os.path.join(qp_dl, "Music Has the Right", "02 Roygbiv.flac")
                assert os.path.isfile(out_qp)
                assert hashlib.sha256(open(out_qp, "rb").read()).hexdigest() == hashlib.sha256(peer.file_data).hexdigest()
                assert not os.path.exists(qp_qfile), "downloads.tsv should be removed once queue is empty"
                print("10. Persistent Soulseek download queue (0600, SIGTERM preserve, .part resume, cleanup): PASS")
            finally:
                proc6b.terminate()
                proc6b.wait(timeout=5)

            print("ALL 10 KORRA-SLSKD PROTOCOL, SECURITY, HARDENING & 20K-FILE SCALE TESTS PASSED!")
        finally:
            if proc.poll() is None:
                proc.terminate()
                proc.wait(timeout=5)
            srv.close()
            peer.close()
    finally:
        shutil.rmtree(tmpd, ignore_errors=True)


if __name__ == "__main__":
    run_tests()

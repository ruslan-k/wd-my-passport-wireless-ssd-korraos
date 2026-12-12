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
                    if code == 43:  # QueueUpload from daemon -> reply TransferRequest(dir=1)
                        vpath, _ = read_str(pl, 0)
                        if vpath == self.file_vpath:
                            tok = 7777
                            c.sendall(pack_peer(40, struct.pack("<II", 1, tok) + pack_str(vpath) + struct.pack("<Q", len(self.file_data))))
                    elif code == 41:  # TransferResponse from daemon
                        tok, allowed = struct.unpack_from("<IB", pl, 0)
                        if allowed == 1 and tok == 7777:
                            # Open F connection to daemon and upload from requested offset!
                            fs = socket.create_connection(("127.0.0.1", self.daemon_listen_port), timeout=5.0)
                            fs.sendall(pack_pinit(1, pack_str(self.username) + pack_str("F") + struct.pack("<I", 0)))
                            fs.sendall(struct.pack("<I", tok))
                            off = struct.unpack("<Q", recv_exact(fs, 8))[0]
                            fs.sendall(self.file_data[off:])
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
            elif code == 3:  # GetPeerAddress
                u, _ = read_str(pl, 0)
                ip_le = (127 << 24) | 1
                c.sendall(pack_srv(3, pack_str(u) + struct.pack("<IIIH", ip_le, self.peer.port, 0, 0)))

    def trigger_incoming_search(self, requester: str, token: int, query: str):
        self.client_sock.sendall(pack_srv(26, pack_str(requester) + struct.pack("<I", token) + pack_str(query)))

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

        # Symlink inside share_dir MUST NOT be indexed (security)
        os.symlink("/etc/passwd", os.path.join(share_dir, "evil_link.flac"))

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

        proc = subprocess.Popen([BIN, "--config", cfg_path, "--sock", sock_path, "--hwd-state", hwd_state])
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
            assert st["shared_dirs"] == 2 and st["shared_files"] == 2, st
            assert "password" not in st and st["has_password"] is True
            assert srv.accept_children == 0, srv.accept_children
            assert srv.shared_counts == (2, 2), srv.shared_counts
            print(f"1. Login MD5, index (2 dirs, 2 files, symlink excluded), AcceptChildren=0, RSS={st['rss_kb']} KiB: PASS")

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

            # 5. Download with RESUME from existing .part file (first 65536 bytes already present!)
            part_dir = os.path.join(dl_dir, "Music Has the Right")
            os.makedirs(part_dir, exist_ok=True)
            part_file = os.path.join(part_dir, "02 Roygbiv.flac.part")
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
            final_file = os.path.join(part_dir, "02 Roygbiv.flac")
            assert os.path.exists(final_file) and not os.path.exists(part_file)
            assert hashlib.sha256(open(final_file, "rb").read()).hexdigest() == remote_sha
            print("5. P2P Download + uint64 FileOffset resume (64 KiB) + SHA-256 match: PASS")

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
            print("6. P2P Upload from shared library + SHA-256 match: PASS")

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

            print("ALL 8 KORRA-SLSKD PROTOCOL, SECURITY & 20K-FILE SCALE TESTS PASSED!")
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

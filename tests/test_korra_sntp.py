#!/usr/bin/env python3
"""Unit tests for korra-sntp (SNTPv4 client + RFC 8536 TZif2 writer)."""
import json
import os
import socket
import struct
import subprocess
import tempfile
import threading

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.path.join(REPO, "src", "korra-sntp", "korra-sntp")
NTP_UNIX_OFFSET = 2208988800


def test_sntp_mock():
    srv = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    srv.bind(("127.0.0.1", 0))
    port = srv.getsockname()[1]
    target_epoch = 1797172000  # 2026-12-13

    def serve():
        data, addr = srv.recvfrom(128)
        assert len(data) == 48 and (data[0] & 0x07) == 3
        rsp = bytearray(48)
        rsp[0] = (0 << 6) | (4 << 3) | 4  # LI=0, VN=4, Mode=4 (server)
        rsp[1] = 2  # stratum 2
        rsp[24:32] = data[40:48]  # echo Originate Timestamp
        struct.pack_into("!II", rsp, 40, target_epoch + NTP_UNIX_OFFSET, 0x80000000)
        srv.sendto(bytes(rsp), addr)

    t = threading.Thread(target=serve, daemon=True)
    t.start()
    out = subprocess.check_output([BIN, "sync", "127.0.0.1", "--port", str(port), "--dry-run"], text=True)
    t.join(timeout=2)
    srv.close()
    res = json.loads(out)
    assert res["ok"] is True and res["epoch"] == target_epoch and res["stratum"] == 2
    print("1. SNTPv4 client query & stratum/timestamp parse: PASS")

    # 1b. MITM clock-jump guard (--max-step) rejects huge skew when host clock is valid
    srv2 = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    srv2.bind(("127.0.0.1", 0))
    port2 = srv2.getsockname()[1]
    far_epoch = 1710000000  # 2024-03 (far from current clock)

    def serve2():
        data, addr = srv2.recvfrom(128)
        rsp = bytearray(48)
        rsp[0] = (0 << 6) | (4 << 3) | 4
        rsp[1] = 2
        rsp[24:32] = data[40:48]
        struct.pack_into("!II", rsp, 40, far_epoch + NTP_UNIX_OFFSET, 0)
        srv2.sendto(bytes(rsp), addr)

    t2 = threading.Thread(target=serve2, daemon=True)
    t2.start()
    p2 = subprocess.run([BIN, "sync", "127.0.0.1", "--port", str(port2), "--max-step", "3600", "--dry-run"],
                        capture_output=True, text=True)
    t2.join(timeout=2)
    srv2.close()
    assert p2.returncode != 0 and "ntp_step_too_large" in p2.stderr, (p2.returncode, p2.stderr)
    print("1b. SNTPv4 --max-step MITM clock-jump guard: PASS")

    # 1c. Spoofed Originate Timestamp rejected
    srv3 = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    srv3.bind(("127.0.0.1", 0))
    port3 = srv3.getsockname()[1]

    def serve3():
        data, addr = srv3.recvfrom(128)
        rsp = bytearray(48)
        rsp[0] = (0 << 6) | (4 << 3) | 4
        rsp[1] = 2
        rsp[24:32] = b"\xde\xad\xbe\xef" * 2  # mismatched nonce
        struct.pack_into("!II", rsp, 40, target_epoch + NTP_UNIX_OFFSET, 0)
        srv3.sendto(bytes(rsp), addr)

    t3 = threading.Thread(target=serve3, daemon=True)
    t3.start()
    p3 = subprocess.run([BIN, "sync", "127.0.0.1", "--port", str(port3), "--dry-run"],
                        capture_output=True, text=True)
    t3.join(timeout=2)
    srv3.close()
    assert p3.returncode != 0, "Spoofed SNTP response with wrong Originate Timestamp was accepted!"
    print("1c. SNTPv4 Originate Timestamp anti-spoofing check: PASS")


def test_tzif2_writer():
    with tempfile.TemporaryDirectory() as td:
        # Fixed +04:00 (GST-4)
        p1 = os.path.join(td, "localtime_gst")
        subprocess.check_call([BIN, "write-tzif", "GST-4", p1])
        d1 = subprocess.check_output(
            ["date", "-d", "2026-12-13 12:00:00 UTC", "+%H:%M %Z"],
            env={**os.environ, "TZ": f":{p1}"},
            text=True,
        ).strip()
        assert d1 == "16:00 GST", f"Expected '16:00 GST', got {d1!r}"
        print("2. TZif2 fixed offset (GST-4 -> 16:00 GST): PASS")

        # DST rule (CET-1CEST,M3.5.0,M10.5.0/3)
        p2 = os.path.join(td, "localtime_cet")
        subprocess.check_call([BIN, "write-tzif", "CET-1CEST,M3.5.0,M10.5.0/3", p2])
        dw = subprocess.check_output(
            ["date", "-d", "2026-12-13 12:00:00 UTC", "+%H:%M %Z"],
            env={**os.environ, "TZ": f":{p2}"},
            text=True,
        ).strip()
        ds = subprocess.check_output(
            ["date", "-d", "2026-07-13 12:00:00 UTC", "+%H:%M %Z"],
            env={**os.environ, "TZ": f":{p2}"},
            text=True,
        ).strip()
        assert dw == "13:00 CET" and ds == "14:00 CEST", f"Got winter={dw!r} summer={ds!r}"
        print("3. TZif2 DST rule (winter 13:00 CET / summer 14:00 CEST): PASS")

        # Invalid TZ rejected
        rc = subprocess.call([BIN, "write-tzif", "BAD;rm -rf /", p1], stderr=subprocess.DEVNULL)
        assert rc != 0
        print("4. Invalid POSIX TZ injection rejected: PASS")


if __name__ == "__main__":
    test_sntp_mock()
    test_tzif2_writer()
    print("ALL KORRA-SNTP TESTS PASSED (4/4)!")

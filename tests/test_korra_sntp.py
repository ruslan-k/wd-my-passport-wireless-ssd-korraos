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

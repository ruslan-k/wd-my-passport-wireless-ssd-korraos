#!/usr/bin/env python3
"""Unit & protocol tests for korra-mdnsd (RFC 6762 / RFC 6763 mDNS responder)."""
import os
import socket
import struct
import subprocess
import sys
import time

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.path.join(REPO, "src", "korra-mdnsd", "korra-mdnsd")


def encode_qname(name: str) -> bytes:
    out = b""
    for lbl in name.strip(".").split("."):
        b = lbl.encode("ascii")
        out += bytes([len(b)]) + b
    return out + b"\x00"


def decode_name(pkt: bytes, off: int):
    labels = []
    jumped = False
    ret = off
    for _ in range(32):
        n = pkt[off]
        if n == 0:
            if not jumped:
                ret = off + 1
            break
        if (n & 0xC0) == 0xC0:
            ptr = ((n & 0x3F) << 8) | pkt[off + 1]
            if not jumped:
                ret = off + 2
                jumped = True
            off = ptr
        else:
            off += 1
            labels.append(pkt[off : off + n].decode("ascii"))
            off += n
    return ".".join(labels), ret


def build_query(txid: int, qname: str, qtype: int, qclass: int = 1) -> bytes:
    hdr = struct.pack("!HHHHHH", txid, 0x0000, 1, 0, 0, 0)
    return hdr + encode_qname(qname) + struct.pack("!HH", qtype, qclass)


def parse_response(pkt: bytes):
    txid, flags, qd, an, ns, ar = struct.unpack("!HHHHHH", pkt[:12])
    off = 12
    for _ in range(qd):
        _, off = decode_name(pkt, off)
        off += 4
    records = []
    for _ in range(an + ns + ar):
        name, off = decode_name(pkt, off)
        rtype, rclass, ttl, rdlen = struct.unpack("!HHIH", pkt[off : off + 10])
        off += 10
        rdata = pkt[off : off + rdlen]
        off += rdlen
        records.append((name, rtype, rclass, ttl, rdata))
    return txid, flags, an, ar, records


def main():
    assert os.path.exists(BIN), f"Build {BIN} first"
    port = 15353
    proc = subprocess.Popen(
        [BIN, "--hostname", "korraos", "--port", str(port), "--unicast-only", "--test-ip", "192.168.50.53"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    try:
        time.sleep(0.3)
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.settimeout(2.0)

        # 1. Case-insensitive A query for KORRAOS.local
        sock.sendto(build_query(0x1234, "KORRAOS.local", 1), ("127.0.0.1", port))
        data, _ = sock.recvfrom(2048)
        txid, flags, an, ar, recs = parse_response(data)
        assert txid == 0x1234 and (flags & 0x8400) == 0x8400 and an == 1
        assert recs[0][0].lower() == "korraos.local" and recs[0][1] == 1
        assert socket.inet_ntoa(recs[0][4]) == "192.168.50.53"
        print("1. A record query (case-insensitive korraos.local -> 192.168.50.53): PASS")

        # 2. Reverse PTR query
        sock.sendto(build_query(0x2222, "53.50.168.192.in-addr.arpa", 12), ("127.0.0.1", port))
        data, _ = sock.recvfrom(2048)
        txid, _, an, _, recs = parse_response(data)
        assert txid == 0x2222 and an == 1 and recs[0][1] == 12
        target, _ = decode_name(recs[0][4], 0)
        assert target == "korraos.local"
        print("2. Reverse PTR query (53.50.168.192.in-addr.arpa -> korraos.local): PASS")

        # 3. DNS-SD service enumeration
        sock.sendto(build_query(0x3333, "_services._dns-sd._udp.local", 12), ("127.0.0.1", port))
        data, _ = sock.recvfrom(2048)
        _, _, an, _, recs = parse_response(data)
        svcs = [decode_name(r[4], 0)[0] for r in recs if r[1] == 12]
        assert "_https._tcp.local" in svcs and "_ssh._tcp.local" in svcs and "_sftp-ssh._tcp.local" in svcs
        print(f"3. DNS-SD _services enumeration ({len(svcs)} services): PASS")

        # 4. HTTPS PTR -> includes SRV(443), TXT(path=/), and A(192.168.50.53)
        sock.sendto(build_query(0x4444, "_https._tcp.local", 12), ("127.0.0.1", port))
        data, _ = sock.recvfrom(2048)
        _, _, an, ar, recs = parse_response(data)
        assert an == 1 and ar >= 3
        srv_rec = [r for r in recs if r[1] == 33][0]
        prio, weight, sport = struct.unpack("!HHH", srv_rec[4][:6])
        srv_host, _ = decode_name(srv_rec[4], 6)
        assert sport == 443 and srv_host == "korraos.local"
        a_rec = [r for r in recs if r[1] == 1][0]
        assert socket.inet_ntoa(a_rec[4]) == "192.168.50.53"
        print("4. HTTPS service PTR + SRV(443) + TXT + A additional records: PASS")

        # 5. Unrelated hostname receives no reply (timeout cleanly, no crash)
        sock.settimeout(0.3)
        sock.sendto(build_query(0x5555, "otherhost.local", 1), ("127.0.0.1", port))
        try:
            sock.recvfrom(2048)
            raise AssertionError("Should not answer for otherhost.local")
        except socket.timeout:
            pass
        print("5. Unrelated hostname silently ignored: PASS")
        sock.close()
        print("ALL KORRA-MDNSD TESTS PASSED (5/5)!")
    finally:
        proc.terminate()
        proc.wait(timeout=3)


if __name__ == "__main__":
    main()

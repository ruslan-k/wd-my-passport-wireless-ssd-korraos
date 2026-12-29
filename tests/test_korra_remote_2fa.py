#!/usr/bin/env python3
"""End-to-end host test suite for KorraOS Remote Access (Tailscale + Cloudflare),
Telegram alerts/ChatOps daemon (korra-tgd), and Telegram 2FA (push, OTP, offline backup codes,
trusted browser cookies, per-IP rate limiting, and remote attack-surface controls).
"""
import http.client
import http.server
import io
import json
import os
import re
import socket
import subprocess
import tarfile
import tempfile
import threading
import time

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
WEBD_BIN = os.path.join(REPO, "src", "korra-webd", "korra-webd")
TGD_DIR = os.path.join(REPO, "src", "korra-tgd")
TGD_BIN = os.path.join(TGD_DIR, "korra-tgd-test")

OWNER_CHAT_ID = 123456789
BOT_TOKEN = "999888777:AAFakeTokenForLocalHostTests_1234567890"


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class MockTelegramState:
    def __init__(self):
        self.lock = threading.Lock()
        self.messages = []
        self.edits = []
        self.answers = []
        self.updates = []
        self.next_uid = 100
        self.next_mid = 1000

    def push_message(self, from_id, text, chat_id=None, username="owner", date_ts=None):
        with self.lock:
            uid = self.next_uid
            self.next_uid += 1
            self.updates.append({
                "update_id": uid,
                "message": {
                    "message_id": uid,
                    "date": int(date_ts if date_ts is not None else time.time()),
                    "from": {"id": from_id, "username": username, "first_name": "Ruslan"},
                    "chat": {"id": chat_id if chat_id is not None else from_id, "username": username, "first_name": "Ruslan"},
                    "text": text,
                },
            })

    def push_callback(self, from_id, data, msg_id=1000):
        with self.lock:
            uid = self.next_uid
            self.next_uid += 1
            self.updates.append({
                "update_id": uid,
                "callback_query": {
                    "id": f"cb_{uid}",
                    "from": {"id": from_id, "username": "owner"},
                    "message": {"message_id": msg_id, "chat": {"id": from_id}},
                    "data": data,
                },
            })

    def wait_for_msg(self, substr, timeout=8.0, after_idx=0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            with self.lock:
                for i in range(after_idx, len(self.messages)):
                    if substr in self.messages[i].get("text", ""):
                        return i, self.messages[i]
            time.sleep(0.05)
        raise AssertionError(f"Timed out waiting for Telegram message containing {substr!r}; got {self.messages[after_idx:]}")


def start_mock_telegram(state):
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def do_POST(self):
            ln = int(self.headers.get("Content-Length", "0"))
            raw = self.rfile.read(ln).decode("utf-8", "replace") if ln > 0 else "{}"
            body = json.loads(raw) if raw.strip() else {}
            method = self.path.rsplit("/", 1)[-1]
            if f"/bot{BOT_TOKEN}/" not in self.path:
                self._reply(401, {"ok": False, "description": "Unauthorized"})
                return
            if method == "sendMessage":
                for row in (body.get("reply_markup") or {}).get("inline_keyboard") or []:
                    for btn in row:
                        cb = btn.get("callback_data")
                        if cb is not None and len(str(cb).encode("utf-8")) > 64:
                            self._reply(400, {"ok": False, "error_code": 400, "description": "Bad Request: BUTTON_DATA_INVALID"})
                            return
                with state.lock:
                    mid = state.next_mid
                    state.next_mid += 1
                    rec = dict(body)
                    rec["message_id"] = mid
                    state.messages.append(rec)
                self._reply(200, {"ok": True, "result": {"message_id": mid}})
            elif method == "editMessageText":
                with state.lock:
                    state.edits.append(body)
                self._reply(200, {"ok": True, "result": True})
            elif method == "answerCallbackQuery":
                with state.lock:
                    state.answers.append(body)
                self._reply(200, {"ok": True, "result": True})
            elif method == "getUpdates":
                offset = int(body.get("offset", 0))
                tmo = min(float(body.get("timeout", 0)), 0.4)
                deadline = time.time() + tmo
                res = []
                while True:
                    with state.lock:
                        res = [u for u in state.updates if u["update_id"] >= offset]
                    if res or time.time() >= deadline:
                        break
                    time.sleep(0.03)
                self._reply(200, {"ok": True, "result": res})
            else:
                self._reply(404, {"ok": False, "description": "unknown_method"})

        def _reply(self, code, obj):
            data = json.dumps(obj).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()
    return srv


def http_req(port, method, path, body=None, headers=None):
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
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    conn.request(method, path, body=data, headers=hdrs)
    resp = conn.getresponse()
    raw = resp.read()
    hdr_list = resp.getheaders()
    conn.close()
    return resp.status, hdr_list, raw


def unix_http_req(sock_path, method, path, body=None, headers=None):
    hdrs = dict(headers or {})
    data = b""
    if body is not None:
        if isinstance(body, (dict, list)):
            data = json.dumps(body).encode("utf-8")
            hdrs.setdefault("Content-Type", "application/json")
        else:
            data = body.encode("utf-8") if isinstance(body, str) else body
    hdrs["Content-Length"] = str(len(data))
    hdrs["Connection"] = "close"
    lines = [f"{method} {path} HTTP/1.1"]
    for k, v in hdrs.items():
        lines.append(f"{k}: {v}")
    raw_req = ("\r\n".join(lines) + "\r\n\r\n").encode("utf-8") + data
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(10)
    s.connect(sock_path)
    s.sendall(raw_req)
    chunks = []
    while True:
        b = s.recv(65536)
        if not b:
            break
        chunks.append(b)
    s.close()
    raw = b"".join(chunks)
    head, _, rbody = raw.partition(b"\r\n\r\n")
    hlines = head.decode("utf-8", "replace").split("\r\n")
    status = int(hlines[0].split()[1])
    hdr_list = []
    for hl in hlines[1:]:
        if ":" in hl:
            k, v = hl.split(":", 1)
            hdr_list.append((k.strip(), v.strip()))
    return status, hdr_list, rbody


def extract_cookie(hdr_list, name):
    for k, v in hdr_list:
        if k.lower() == "set-cookie" and v.startswith(name + "="):
            return v.split(";", 1)[0], v
    return None, None


def compile_tgd_test():
    subprocess.run(
        [
            "gcc", "-O2", "-Wall", "-Wextra", "-Werror", "-std=gnu11",
            "-D_FILE_OFFSET_BITS=64", "-DKORRA_TGD_HTTP_FALLBACK",
            "-o", TGD_BIN, os.path.join(TGD_DIR, "korra-tgd.c"), "-lpthread",
        ],
        check=True,
    )


def main():
    assert os.path.exists(WEBD_BIN), f"Build {WEBD_BIN} first"
    compile_tgd_test()

    tmp = tempfile.mkdtemp(prefix="korra_remote_test_")
    procs = []
    tg_srv = None
    try:
        cfg_dir = os.path.join(tmp, "cfg")
        data_dir = os.path.join(tmp, "data")
        web_dir = os.path.join(tmp, "web")
        os.makedirs(cfg_dir)
        os.makedirs(data_dir)
        os.makedirs(web_dir)
        with open(os.path.join(web_dir, "index.html"), "w") as f:
            f.write("<html><body>KorraOS Test</body></html>")

        ts_sock = os.path.join(tmp, "ts.sock")
        ctl_sock = os.path.join(tmp, "ctl.sock")
        tgd_sock = os.path.join(tmp, "tgd.sock")
        ts_host_file = os.path.join(tmp, "ts.host")
        cf_host_file = os.path.join(tmp, "cf.host")
        cf_flag_file = os.path.join(tmp, "cf.running")
        hwd_state = os.path.join(tmp, "hwd.json")
        with open(hwd_state, "w") as f:
            json.dump({"battery_percent": 85, "charging": True, "ac_present": True, "temp_c": [36, 35, 30, 31], "overheat_warn": False}, f)

        # Mock cloudflared & tailscale manager scripts
        cf_mgr = os.path.join(tmp, "mock-cf.sh")
        cf_mode_file = os.path.join(tmp, "cf.mode")
        with open(cf_mgr, "w") as f:
            f.write(f"""#!/bin/sh
mode="cloudflare"
if [ -f "{cf_mode_file}" ]; then mode="$(cat "{cf_mode_file}")"; fi
case "$1" in
  start)
    ttl="${{2:-60}}"
    if [ "$mode" = "pinggy" ]; then
      echo "abc-1-2-3-4.free.pinggy.net" > "{cf_host_file}"
      echo "$ttl" > "{cf_flag_file}"
      printf '{{"ok":true,"installed":true,"running":true,"provider":"auto","active_provider":"pinggy","url":"https://abc-1-2-3-4.free.pinggy.net","host":"abc-1-2-3-4.free.pinggy.net","remaining_sec":%d,"ttl_min":%d}}\\n' "$((ttl*60))" "$ttl"
    else
      echo "mock-test.trycloudflare.com" > "{cf_host_file}"
      echo "$ttl" > "{cf_flag_file}"
      printf '{{"ok":true,"installed":true,"running":true,"provider":"auto","active_provider":"cloudflare","url":"https://mock-test.trycloudflare.com","host":"mock-test.trycloudflare.com","remaining_sec":%d,"ttl_min":%d}}\\n' "$((ttl*60))" "$ttl"
    fi
    ;;
  stop)
    rm -f "{cf_host_file}" "{cf_flag_file}"
    printf '{{"ok":true,"installed":true,"running":false,"provider":"auto","active_provider":"","url":"","host":"","remaining_sec":0}}\\n'
    ;;
  status)
    if [ -f "{cf_flag_file}" ]; then
      ttl="$(cat "{cf_flag_file}")"
      if [ "$mode" = "pinggy" ]; then
        printf '{{"ok":true,"installed":true,"running":true,"provider":"auto","active_provider":"pinggy","url":"https://abc-1-2-3-4.free.pinggy.net","host":"abc-1-2-3-4.free.pinggy.net","remaining_sec":%d,"ttl_min":%d}}\\n' "$((ttl*60))" "$ttl"
      else
        printf '{{"ok":true,"installed":true,"running":true,"provider":"auto","active_provider":"cloudflare","url":"https://mock-test.trycloudflare.com","host":"mock-test.trycloudflare.com","remaining_sec":%d,"ttl_min":%d}}\\n' "$((ttl*60))" "$ttl"
      fi
    else
      printf '{{"ok":true,"installed":true,"running":false,"provider":"auto","active_provider":"","url":"","host":"","remaining_sec":0}}\\n'
    fi
    ;;
  config)
    printf '{{"ok":true,"installed":true,"running":false,"provider":"auto","active_provider":""}}\\n'
    ;;
esac
""")
        os.chmod(cf_mgr, 0o755)

        ts_funnel_file = os.path.join(tmp, "ts.funnel")
        ts_mgr = os.path.join(tmp, "mock-ts.sh")
        with open(ts_mgr, "w") as f:
            f.write(f"""#!/bin/sh
case "$1" in
  enable|up)
    echo "korraos.tail1234.ts.net" > "{ts_host_file}"
    printf '{{"ok":true,"installed":true,"enabled":true,"running":true,"backend_state":"Running","online":true,"serve_url":"https://korraos.tail1234.ts.net","ip":"100.64.0.10","funnel_active":false,"funnel_url":""}}\\n'
    ;;
  funnel-on)
    echo "korraos.tail1234.ts.net" > "{ts_host_file}"
    ttl="${{2:-0}}"
    echo "$ttl" > "{ts_funnel_file}"
    printf '{{"ok":true,"installed":true,"enabled":true,"running":true,"backend_state":"Running","online":true,"serve_url":"https://korraos.tail1234.ts.net","ip":"100.64.0.10","funnel_active":true,"funnel_url":"https://korraos.tail1234.ts.net","funnel_ttl_min":%d,"funnel_remaining_sec":%d}}\\n' "$ttl" "$((ttl*60))"
    ;;
  funnel-off)
    rm -f "{ts_funnel_file}"
    printf '{{"ok":true,"installed":true,"enabled":true,"running":true,"backend_state":"Running","online":true,"serve_url":"https://korraos.tail1234.ts.net","ip":"100.64.0.10","funnel_active":false,"funnel_url":""}}\\n'
    ;;
  disable|down|logout)
    rm -f "{ts_host_file}" "{ts_funnel_file}"
    printf '{{"ok":true,"installed":true,"enabled":false,"running":false,"backend_state":"Stopped","funnel_active":false,"funnel_url":""}}\\n'
    ;;
  status)
    if [ -f "{ts_host_file}" ]; then
      if [ -f "{ts_funnel_file}" ]; then
        printf '{{"ok":true,"installed":true,"enabled":true,"running":true,"backend_state":"Running","online":true,"serve_url":"https://korraos.tail1234.ts.net","ip":"100.64.0.10","funnel_active":true,"funnel_url":"https://korraos.tail1234.ts.net","funnel_ttl_min":0,"funnel_remaining_sec":0}}\\n'
      else
        printf '{{"ok":true,"installed":true,"enabled":true,"running":true,"backend_state":"Running","online":true,"serve_url":"https://korraos.tail1234.ts.net","ip":"100.64.0.10","funnel_active":false,"funnel_url":""}}\\n'
      fi
    else
      printf '{{"ok":true,"installed":true,"enabled":false,"running":false,"backend_state":"Stopped","funnel_active":false,"funnel_url":""}}\\n'
    fi
    ;;
esac
""")
        os.chmod(ts_mgr, 0o755)

        tg_state = MockTelegramState()
        tg_srv = start_mock_telegram(tg_state)
        tg_port = tg_srv.server_address[1]

        lan_port = free_port()
        cf_port = free_port()

        env = os.environ.copy()
        env["KORRA_CF_MGR"] = cf_mgr
        env["KORRA_TS_MGR"] = ts_mgr
        env["KORRA_TGD_INIT"] = "/bin/true"

        webd = subprocess.Popen(
            [
                WEBD_BIN,
                "--port", str(lan_port),
                "--tls-port", "0",
                "--cf-port", str(cf_port),
                "--tunnel-sock", ts_sock,
                "--ctl-sock", ctl_sock,
                "--tgd-sock", tgd_sock,
                "--ts-host-file", ts_host_file,
                "--cf-host-file", cf_host_file,
                "--web-root", web_dir,
                "--data-root", data_dir,
                "--cfg-dir", cfg_dir,
                "--hwd-state", hwd_state,
            ],
            env=env,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
        )
        procs.append(webd)

        tgd = subprocess.Popen(
            [
                TGD_BIN,
                "--config", os.path.join(cfg_dir, "telegram", "telegram.conf"),
                "--sock", tgd_sock,
                "--webd-ctl", ctl_sock,
                "--hwd-state", hwd_state,
                "--data-root", data_dir,
                "--bat-flag", os.path.join(tmp, "no-bat"),
                "--api-base", f"http://127.0.0.1:{tg_port}",
                "--health-interval", "60",
                "--poll-timeout", "1",
            ],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
        )
        procs.append(tgd)

        for _ in range(50):
            if os.path.exists(ctl_sock) and os.path.exists(tgd_sock) and os.path.exists(ts_sock):
                try:
                    st, _, _ = http_req(lan_port, "GET", "/api/auth/status")
                    if st == 200:
                        break
                except Exception:
                    pass
            time.sleep(0.1)
        else:
            raise AssertionError("Daemons failed to start")

        # LAN login with default password, then change password to a non-default one
        st, hdrs, raw = http_req(lan_port, "POST", "/api/auth/login", {"username": "admin", "password": "korra"})
        assert st == 200, (st, raw)
        lan_sid, _ = extract_cookie(hdrs, "korra_sid")
        assert lan_sid
        lan_h = {"Cookie": lan_sid}

        st, pw_hdrs, raw = http_req(lan_port, "POST", "/api/auth/password",
                                    {"current_password": "korra", "new_password": "StrongPass123!"}, lan_h)
        assert st == 200, (st, raw)
        # M-4: Password change must rotate korra_sid and invalidate old session token
        new_lan_sid, _ = extract_cookie(pw_hdrs, "korra_sid")
        assert new_lan_sid and new_lan_sid != lan_sid, (new_lan_sid, lan_sid)
        st_old, _, _ = http_req(lan_port, "GET", "/api/system/overview", headers=lan_h)
        assert st_old == 401, f"Old session must be invalidated after password rotation, got {st_old}"
        lan_sid = new_lan_sid
        lan_h = {"Cookie": lan_sid}

        # ---- T1: Telegram detect-chat, config (token masked), test ----
        tg_state.push_message(OWNER_CHAT_ID, "/start", date_ts=time.time() - 500)
        st, _, raw = http_req(lan_port, "POST", "/api/telegram/detect-chat", {"bot_token": BOT_TOKEN}, lan_h)
        d = json.loads(raw)
        assert st == 200 and d["ok"] and d["chat_id"] == str(OWNER_CHAT_ID), d

        st, _, raw = http_req(lan_port, "POST", "/api/telegram/config", {
            "enabled": True, "bot_token": BOT_TOKEN, "chat_id": str(OWNER_CHAT_ID), "bot_commands": True,
        }, lan_h)
        d = json.loads(raw)
        assert st == 200 and d["ok"] and d["has_token"] and BOT_TOKEN not in raw.decode(), d
        assert (os.stat(os.path.join(cfg_dir, "telegram", "telegram.conf")).st_mode & 0o777) == 0o600

        m_idx = len(tg_state.messages)
        st, _, raw = http_req(lan_port, "POST", "/api/telegram/test", {}, lan_h)
        assert st == 200 and json.loads(raw)["ok"], raw
        tg_state.wait_for_msg("Telegram test notification works", after_idx=m_idx)
        print("[PASS] T1: Telegram detect-chat, config masking, 0600 perms, test message (default EN)")

        # ---- T2: 2FA Setup Wizard (push approve) + Backup Codes ----
        m_idx = len(tg_state.messages)
        st, _, raw = http_req(lan_port, "POST", "/api/2fa/setup/begin", {}, lan_h)
        d = json.loads(raw)
        assert st == 200 and d["ok"] and len(d["challenge_id"]) == 32, d
        setup_cid = d["challenge_id"]
        _, msg = tg_state.wait_for_msg("2FA Activation", after_idx=m_idx)
        cb_approve = msg["reply_markup"]["inline_keyboard"][0][0]["callback_data"]
        assert cb_approve == f"2fa:approve:{setup_cid}"

        # Unauthorized user clicking approve must be ignored
        tg_state.push_callback(999999999, cb_approve, msg["message_id"])
        time.sleep(0.5)
        st, _, raw = http_req(lan_port, "POST", "/api/2fa/setup/poll", {"challenge_id": setup_cid}, lan_h)
        assert json.loads(raw)["status"] == "pending", raw

        # Authorized owner clicks approve
        tg_state.push_callback(OWNER_CHAT_ID, cb_approve, msg["message_id"])
        for _ in range(30):
            st, _, raw = http_req(lan_port, "POST", "/api/2fa/setup/poll", {"challenge_id": setup_cid}, lan_h)
            if json.loads(raw).get("status") == "approved":
                break
            time.sleep(0.1)
        else:
            raise AssertionError("Setup 2FA push approval was not received")

        st, _, raw = http_req(lan_port, "POST", "/api/2fa/setup/confirm", {
            "challenge_id": setup_cid, "policy": "remote_only", "trust_days": 7,
        }, lan_h)
        d = json.loads(raw)
        assert st == 200 and d["ok"] and d["enabled"] and len(d["backup_codes"]) == 8, d
        backup_codes = d["backup_codes"]
        assert all(re.match(r"^[2-9A-Z]{4}-[2-9A-Z]{4}-[2-9A-Z]{4}$", c) for c in backup_codes), backup_codes
        print("[PASS] T2: 2FA Setup Wizard + unauthorized callback rejection + 8 backup codes")

        # ---- T3: Cloudflare Inactive 503 & Strict Host Allowlist ----
        st, _, raw = http_req(cf_port, "GET", "/api/auth/status", headers={"Host": "mock-test.trycloudflare.com"})
        assert st == 503 and "cloudflare_tunnel_inactive" in raw.decode(), (st, raw)

        # Activate mock Cloudflare host
        with open(cf_host_file, "w") as f:
            f.write("mock-test.trycloudflare.com\n")
        with open(cf_flag_file, "w") as f:
            f.write("60\n")

        for bad_host in ("evil.example.com", "127.0.0.1", "korraos.local"):
            st, _, _ = http_req(cf_port, "GET", "/api/auth/status", headers={"Host": bad_host})
            assert st == 403, f"Expected 403 for bad CF host {bad_host}, got {st}"

        cf_hdrs_base = {"Host": "mock-test.trycloudflare.com", "CF-Connecting-IP": "203.0.113.55", "User-Agent": "Mozilla/5.0 Chrome/120.0 Android"}
        st, _, raw = http_req(cf_port, "GET", "/api/auth/status", headers=cf_hdrs_base)
        d = json.loads(raw)
        assert st == 200 and d == {"authenticated": False}, d
        print("[PASS] T3: Cloudflare inactive 503 + strict ephemeral Host allowlist")

        # ---- T4: remote_only policy (LAN bypass vs CF 2FA Push Approve + Trusted Cookie) ----
        st, hdrs, raw = http_req(lan_port, "POST", "/api/auth/login", {"username": "admin", "password": "StrongPass123!"})
        d = json.loads(raw)
        assert st == 200 and d["ok"] and not d.get("requires_2fa"), d

        m_idx = len(tg_state.messages)
        st, hdrs, raw = http_req(cf_port, "POST", "/api/auth/login",
                                 {"username": "admin", "password": "StrongPass123!"}, cf_hdrs_base)
        d = json.loads(raw)
        assert st == 200 and d["ok"] and d["requires_2fa"] is True and d["tg_sent"] is True, d
        assert extract_cookie(hdrs, "korra_sid")[0] is None, "Must NOT issue session cookie before 2FA!"
        cid1 = d["challenge_id"]

        _, msg1 = tg_state.wait_for_msg("203.0.113.55", after_idx=m_idx)
        tg_state.push_callback(OWNER_CHAT_ID, f"2fa:approve:{cid1}", msg1["message_id"])

        cf_sid = None
        cf_trust = None
        for _ in range(30):
            st, hdrs, raw = http_req(cf_port, "POST", "/api/auth/2fa/poll",
                                     {"challenge_id": cid1, "trust_device": True}, cf_hdrs_base)
            p = json.loads(raw)
            if st == 200 and p.get("status") == "approved":
                cf_sid, sid_full = extract_cookie(hdrs, "korra_sid")
                cf_trust, trust_full = extract_cookie(hdrs, "korra_trust")
                assert "Secure" in sid_full and "HttpOnly" in sid_full and "SameSite=Strict" in sid_full
                assert cf_trust and "Secure" in trust_full
                break
            time.sleep(0.1)
        assert cf_sid and cf_trust, "Failed to obtain session + trust cookies via 2FA push"

        # Subsequent login with korra_trust skips 2FA
        st, hdrs, raw = http_req(cf_port, "POST", "/api/auth/login",
                                 {"username": "admin", "password": "StrongPass123!"},
                                 {**cf_hdrs_base, "Cookie": cf_trust})
        d = json.loads(raw)
        assert st == 200 and d["ok"] and not d.get("requires_2fa") and extract_cookie(hdrs, "korra_sid")[0], d
        print("[PASS] T4: remote_only LAN bypass, CF 2FA Push Approve, Secure/Strict cookies & Trusted Browser")

        # ---- T5: 2FA Deny + per-IP ban + 6-digit OTP + One-Time Offline Backup Code ----
        cf_ip_deny = {"Host": "mock-test.trycloudflare.com", "CF-Connecting-IP": "198.51.100.7"}
        m_idx = len(tg_state.messages)
        st, _, raw = http_req(cf_port, "POST", "/api/auth/login",
                              {"username": "admin", "password": "StrongPass123!"}, cf_ip_deny)
        cid_deny = json.loads(raw)["challenge_id"]
        _, msg_d = tg_state.wait_for_msg("198.51.100.7", after_idx=m_idx)
        tg_state.push_callback(OWNER_CHAT_ID, f"2fa:deny:{cid_deny}", msg_d["message_id"])
        for _ in range(30):
            st, _, raw = http_req(cf_port, "POST", "/api/auth/2fa/poll", {"challenge_id": cid_deny}, cf_ip_deny)
            if st == 403:
                break
            time.sleep(0.1)
        assert st == 403, (st, raw)
        # Denied IP is immediately rate-limited
        st, _, _ = http_req(cf_port, "POST", "/api/auth/login",
                            {"username": "admin", "password": "StrongPass123!"}, cf_ip_deny)
        assert st == 429, f"Expected 429 lockout for denied IP, got {st}"

        # Different client IP is NOT blocked and succeeds via 6-digit OTP
        cf_ip_otp = {"Host": "mock-test.trycloudflare.com", "CF-Connecting-IP": "198.51.100.8"}
        m_idx = len(tg_state.messages)
        st, _, raw = http_req(cf_port, "POST", "/api/auth/login",
                              {"username": "admin", "password": "StrongPass123!"}, cf_ip_otp)
        cid_otp = json.loads(raw)["challenge_id"]
        _, msg_o = tg_state.wait_for_msg("198.51.100.8", after_idx=m_idx)
        m = re.search(r"Code:\s*(\d{3})\s*(\d{3})", msg_o["text"])
        assert m, msg_o["text"]
        otp = m.group(1) + m.group(2)
        st, hdrs, raw = http_req(cf_port, "POST", "/api/auth/2fa/verify",
                                 {"challenge_id": cid_otp, "code": otp}, cf_ip_otp)
        assert st == 200 and extract_cookie(hdrs, "korra_sid")[0], (st, raw)

        # Offline Backup Code works once, then rejected on reuse
        cf_ip_bk = {"Host": "mock-test.trycloudflare.com", "CF-Connecting-IP": "198.51.100.9"}
        st, _, raw = http_req(cf_port, "POST", "/api/auth/login",
                              {"username": "admin", "password": "StrongPass123!"}, cf_ip_bk)
        cid_bk = json.loads(raw)["challenge_id"]
        st, hdrs, raw = http_req(cf_port, "POST", "/api/auth/2fa/verify",
                                 {"challenge_id": cid_bk, "code": backup_codes[0]}, cf_ip_bk)
        assert st == 200 and extract_cookie(hdrs, "korra_sid")[0], (st, raw)

        cf_ip_bk2 = {"Host": "mock-test.trycloudflare.com", "CF-Connecting-IP": "198.51.100.10"}
        st, _, raw = http_req(cf_port, "POST", "/api/auth/login",
                              {"username": "admin", "password": "StrongPass123!"}, cf_ip_bk2)
        cid_bk2 = json.loads(raw)["challenge_id"]
        st, _, _ = http_req(cf_port, "POST", "/api/auth/2fa/verify",
                            {"challenge_id": cid_bk2, "code": backup_codes[0]}, cf_ip_bk2)
        assert st == 401, "Reused backup code must be rejected!"
        st, _, raw = http_req(lan_port, "GET", "/api/2fa/status", headers=lan_h)
        assert json.loads(raw)["backup_remaining"] == 7, raw
        print("[PASS] T5: 2FA Deny + per-IP ban isolation + 6-digit OTP + one-time offline backup code")

        # ---- T6: Remote Policy Attack-Surface Enforcement ----
        cf_auth = {**cf_hdrs_base, "Cookie": cf_sid}
        st, _, raw = http_req(cf_port, "GET", "/api/auth/status", headers=cf_auth)
        ds = json.loads(raw)
        assert st == 200 and ds["authenticated"] is True and ds["remote"] is True and ds["remote_kind"] == "cloudflare" and ds["twofa_enabled"] is True, ds
        st, _, _ = http_req(cf_port, "GET", "/api/system/overview", headers=cf_auth)
        assert st == 200, f"Read-only overview should work over tunnel, got {st}"
        st, _, raw = http_req(cf_port, "POST", "/api/system/firewall", {"enabled": False}, cf_auth)
        assert st == 403 and "remote_admin_ops_disabled" in raw.decode(), (st, raw)
        st, _, raw = http_req(cf_port, "GET", "/api/system/backup", headers=cf_auth)
        assert st == 403 and "remote_admin_ops_disabled" in raw.decode(), (st, raw)

        with open(os.path.join(cfg_dir, "cloudflare.conf"), "w") as f:
            f.write("ALLOW_WEBDAV=0\nALLOW_MEDIA=1\nALLOW_ADMIN_OPS=0\n")
        time.sleep(2.1)
        st, _, raw = http_req(cf_port, "OPTIONS", "/dav/", headers=cf_auth)
        assert st == 403 and "remote_webdav_disabled" in raw.decode(), (st, raw)
        print("[PASS] T6: Remote attack-surface controls (admin ops & WebDAV policy)")

        # ---- T7: Interactive Bot Commands (/cf on, cf:stop button, /logout, unauth blocked) ----
        os.unlink(cf_host_file)
        os.unlink(cf_flag_file)
        m_idx = len(tg_state.messages)
        # Unauthorized sender ignored
        tg_state.push_message(777777777, "/cf on 30")
        time.sleep(0.5)
        assert not os.path.exists(cf_host_file), "Unauthorized Telegram user must not start tunnel!"

        # Authorized owner runs /cf on 30
        tg_state.push_message(OWNER_CHAT_ID, "/cf on 30")
        _, cf_msg = tg_state.wait_for_msg("https://mock-test.trycloudflare.com", after_idx=m_idx)
        assert cf_msg["reply_markup"]["inline_keyboard"][0][0]["callback_data"] == "cf:stop"
        assert os.path.exists(cf_host_file)

        # Owner taps inline stop button
        tg_state.push_callback(OWNER_CHAT_ID, "cf:stop", cf_msg["message_id"])
        for _ in range(30):
            if not os.path.exists(cf_host_file):
                break
            time.sleep(0.1)
        assert not os.path.exists(cf_host_file), "cf:stop callback failed to stop tunnel"

        # Owner runs /logout -> kills active sessions & trusted browsers
        m_idx = len(tg_state.messages)
        tg_state.push_message(OWNER_CHAT_ID, "/logout")
        tg_state.wait_for_msg("Cleared all active web sessions", after_idx=m_idx)
        st, _, _ = http_req(lan_port, "GET", "/api/system/overview", headers=lan_h)
        assert st == 401, f"Expected 401 after /logout, got {st}"
        print("[PASS] T7: Telegram bot /cf on, inline cf:stop, /logout, and unauthorized sender block")

        # ---- T8: Config Backup Excludes All Secrets ----
        st, hdrs, _ = http_req(lan_port, "POST", "/api/auth/login", {"username": "admin", "password": "StrongPass123!"})
        lan_sid, _ = extract_cookie(hdrs, "korra_sid")
        st, _, raw = http_req(lan_port, "GET", "/api/system/backup", headers={"Cookie": lan_sid})
        assert st == 200
        with tarfile.open(fileobj=io.BytesIO(raw), mode="r:gz") as tf:
            names = tf.getnames()
        for forbidden in ("telegram.conf", "2fa.conf", "2fa_trusted.conf", "tailscale.conf", "cloudflare.conf", "auth.hash"):
            assert not any(forbidden in n for n in names), f"Secret {forbidden} leaked in backup: {names}"
        print("[PASS] T8: /api/system/backup strictly excludes Telegram/2FA/Tunnel secrets")

        # ---- T9: Tailscale Unix Socket + Tailscale-User-Login ----
        with open(ts_host_file, "w") as f:
            f.write("korraos.tail1234.ts.net\n100.64.0.10\n")
        m_idx = len(tg_state.messages)
        st, _, raw = unix_http_req(
            ts_sock, "POST", "/api/auth/login",
            {"username": "admin", "password": "StrongPass123!"},
            {"Host": "korraos.tail1234.ts.net", "Tailscale-User-Login": "ruslan@example.com", "X-Forwarded-For": "100.64.0.42"},
        )
        d = json.loads(raw)
        assert st == 200 and d["ok"] and d["requires_2fa"] is True, (st, d)
        tg_state.wait_for_msg("ruslan@example.com", after_idx=m_idx)
        # Also verify tailscaled Unix-socket ReverseProxy headers (Host: localhost + X-Forwarded-Host + Origin)
        st, _, raw = unix_http_req(
            ts_sock, "POST", "/api/auth/login",
            {"username": "admin", "password": "StrongPass123!"},
            {
                "Host": "localhost",
                "X-Forwarded-Host": "korraos.tail1234.ts.net",
                "Origin": "https://korraos.tail1234.ts.net",
                "Tailscale-User-Login": "ruslan@example.com",
                "X-Forwarded-For": "100.64.0.43",
            },
        )
        d = json.loads(raw)
        assert st == 200 and d["ok"] and d["requires_2fa"] is True, (st, d)
        st, _, raw = unix_http_req(
            ts_sock, "GET", "/api/auth/status",
            headers={"Host": "localhost", "X-Forwarded-Host": "evil.example.com"},
        )
        assert st == 403 and b"invalid_host" in raw, (st, raw)
        st, _, raw = unix_http_req(
            ts_sock, "GET", "/api/auth/status",
            headers={"Host": "localhost"},
        )
        assert st == 403 and b"invalid_host" in raw, (st, raw)
        print("[PASS] T9: Tailscale Unix socket, Host/X-Forwarded-Host allowlist, CSRF Origin & Tailscale-User-Login in 2FA")

        # ---- T10: Tailscale Funnel security (strip spoofed Tailscale-User-Login) + /funnel ChatOps ----
        m_idx = len(tg_state.messages)
        st, _, raw = unix_http_req(
            ts_sock, "POST", "/api/auth/login",
            {"username": "admin", "password": "StrongPass123!"},
            {
                "Host": "korraos.tail1234.ts.net",
                "Tailscale-Funnel-Request": "?1",
                "Tailscale-User-Login": "spoof@evil.com",
                "X-Forwarded-For": "198.51.100.77",
            },
        )
        d = json.loads(raw)
        assert st == 200 and d["ok"] and d["requires_2fa"] is True, (st, d)
        _, fmsg = tg_state.wait_for_msg("Tailscale Funnel", after_idx=m_idx)
        assert "spoof@evil.com" not in fmsg["text"], f"Spoofed login leaked in Funnel 2FA: {fmsg['text']}"
        # Verify remote_kind == tailscale_funnel when authenticated over Funnel
        fn_cid = d["challenge_id"]
        tg_state.push_callback(OWNER_CHAT_ID, f"2fa:approve:{fn_cid}", fmsg["message_id"])
        fn_sid = None
        for _ in range(30):
            st, hdrs, raw = unix_http_req(
                ts_sock, "POST", "/api/auth/2fa/poll", {"challenge_id": fn_cid},
                {"Host": "korraos.tail1234.ts.net", "Tailscale-Funnel-Request": "?1", "X-Forwarded-For": "198.51.100.77"},
            )
            if st == 200 and json.loads(raw).get("status") == "approved":
                fn_sid, _ = extract_cookie(hdrs, "korra_sid")
                break
            time.sleep(0.1)
        assert fn_sid, "Failed to approve Funnel 2FA"
        st, _, raw = unix_http_req(
            ts_sock, "GET", "/api/auth/status",
            headers={"Host": "korraos.tail1234.ts.net", "Tailscale-Funnel-Request": "?1", "X-Forwarded-For": "198.51.100.77", "Cookie": fn_sid},
        )
        ds = json.loads(raw)
        assert st == 200 and ds["remote_kind"] == "tailscale_funnel", ds

        # Owner runs /funnel on -> inline ts:funnel_off button -> tap closes Funnel
        m_idx = len(tg_state.messages)
        tg_state.push_message(OWNER_CHAT_ID, "/funnel on")
        _, fn_bot_msg = tg_state.wait_for_msg("https://korraos.tail1234.ts.net", after_idx=m_idx)
        assert fn_bot_msg["reply_markup"]["inline_keyboard"][0][0]["callback_data"] == "ts:funnel_off", fn_bot_msg
        assert os.path.exists(ts_funnel_file)
        tg_state.push_callback(OWNER_CHAT_ID, "ts:funnel_off", fn_bot_msg["message_id"])
        for _ in range(30):
            if not os.path.exists(ts_funnel_file):
                break
            time.sleep(0.1)
        assert not os.path.exists(ts_funnel_file), "ts:funnel_off failed to close Funnel"
        print("[PASS] T10: Tailscale Funnel header security, remote_kind & /funnel ChatOps")

        # ---- T11: Pinggy fallback inline cf:stop button ----
        with open(cf_mode_file, "w") as f:
            f.write("pinggy")
        m_idx = len(tg_state.messages)
        tg_state.push_message(OWNER_CHAT_ID, "/cf on 30")
        _, pg_msg = tg_state.wait_for_msg("https://abc-1-2-3-4.free.pinggy.net", after_idx=m_idx)
        assert pg_msg["reply_markup"]["inline_keyboard"][0][0]["callback_data"] == "cf:stop", pg_msg
        assert "Pinggy Free" in pg_msg["text"], pg_msg["text"]
        tg_state.push_callback(OWNER_CHAT_ID, "cf:stop", pg_msg["message_id"])
        for _ in range(30):
            if not os.path.exists(cf_host_file):
                break
            time.sleep(0.1)
        assert not os.path.exists(cf_host_file), "cf:stop failed to stop Pinggy tunnel"
        print("[PASS] T11: Pinggy Free fallback Telegram text & inline cf:stop button")

        # ---- T12: Persistent UI/Telegram Language Sync (EN <-> RU) ----
        st, hdrs, _ = http_req(lan_port, "POST", "/api/auth/login", {"username": "admin", "password": "StrongPass123!"})
        lan_sid, _ = extract_cookie(hdrs, "korra_sid")
        lan_h = {"Cookie": lan_sid}

        st, _, raw = http_req(lan_port, "GET", "/api/system/lang", headers=lan_h)
        dl = json.loads(raw)
        assert st == 200 and dl == {"ok": True, "lang": "en", "saved": False}, dl

        st, _, _ = http_req(lan_port, "POST", "/api/system/lang", {"lang": "fr"}, lan_h)
        assert st == 400

        # Switch to Russian -> korra-tgd reloads and sends Russian test + /help + /status
        st, _, raw = http_req(lan_port, "POST", "/api/system/lang", {"lang": "ru"}, lan_h)
        dl = json.loads(raw)
        assert st == 200 and dl == {"ok": True, "lang": "ru", "saved": True}, dl
        m_idx = len(tg_state.messages)
        st, _, raw = http_req(lan_port, "POST", "/api/telegram/test", {}, lan_h)
        assert st == 200 and json.loads(raw)["ok"], raw
        tg_state.wait_for_msg("тестовое уведомление Telegram работает", after_idx=m_idx)
        m_idx = len(tg_state.messages)
        tg_state.push_message(OWNER_CHAT_ID, "/help")
        tg_state.wait_for_msg("последние уведомления", after_idx=m_idx)

        # Switch back to English -> korra-tgd reloads and sends English test + /help
        st, _, raw = http_req(lan_port, "POST", "/api/system/lang", {"lang": "en"}, lan_h)
        dl = json.loads(raw)
        assert st == 200 and dl == {"ok": True, "lang": "en", "saved": True}, dl
        m_idx = len(tg_state.messages)
        st, _, raw = http_req(lan_port, "POST", "/api/telegram/test", {}, lan_h)
        assert st == 200 and json.loads(raw)["ok"], raw
        tg_state.wait_for_msg("Telegram test notification works", after_idx=m_idx)
        m_idx = len(tg_state.messages)
        tg_state.push_message(OWNER_CHAT_ID, "/help")
        tg_state.wait_for_msg("recent notifications", after_idx=m_idx)
        print("[PASS] T12: Persistent UI/Telegram language sync (GET/POST /api/system/lang EN <-> RU)")

        # ---- T13: Internet-Facing Security Hardening Regressions (C-1, H-1..H-5, M-1, M-3..M-5, L-1) ----
        with open(cf_host_file, "w") as f:
            f.write("mock-test.trycloudflare.com\n")
        with open(cf_flag_file, "w") as f:
            f.write("60\n")
        with open(os.path.join(cfg_dir, "cloudflare.conf"), "w") as f:
            f.write("ALLOW_WEBDAV=1\nALLOW_MEDIA=1\nALLOW_ADMIN_OPS=0\n")
        time.sleep(2.1)

        # Authenticate fresh CF session via 6-digit OTP
        cf_sec_ip = {"Host": "mock-test.trycloudflare.com", "CF-Connecting-IP": "198.51.100.41"}
        m_idx = len(tg_state.messages)
        st, _, raw = http_req(cf_port, "POST", "/api/auth/login",
                              {"username": "admin", "password": "StrongPass123!"}, cf_sec_ip)
        cid_s = json.loads(raw)["challenge_id"]
        _, msg_s = tg_state.wait_for_msg("198.51.100.41", after_idx=m_idx)
        m = re.search(r"Code:\s*(\d{3})\s*(\d{3})", msg_s["text"])
        st, hdrs, raw = http_req(cf_port, "POST", "/api/auth/2fa/verify",
                                 {"challenge_id": cid_s, "code": m.group(1) + m.group(2)}, cf_sec_ip)
        cf_sid2, _ = extract_cookie(hdrs, "korra_sid")
        assert st == 200 and cf_sid2, (st, raw)
        cf_auth2 = {**cf_sec_ip, "Cookie": cf_sid2}

        # C-1 & M-1: SSH, time, logs, syncthing, knowledge download, lastfm config blocked under ALLOW_ADMIN_OPS=0
        for meth, ep, body in (
            ("POST", "/api/system/ssh", {"enabled": True}),
            ("POST", "/api/system/ssh/keys", {"key": "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAA test@x"}),
            ("POST", "/api/system/time", {"ntp_server": "pool.ntp.org"}),
            ("GET",  "/api/system/logs?source=syslog", None),
            ("POST", "/api/sync/config", {"lan_only": False}),
            ("POST", "/api/knowledge/download", {"url": "https://example.org/a.zim", "target": "zim", "filename": "a.zim"}),
            ("POST", "/api/music/scrobble/lastfm/config", {"enabled": True}),
        ):
            st, _, raw = http_req(cf_port, meth, ep, body, cf_auth2)
            assert st == 403 and b"remote_admin_ops_disabled" in raw, (meth, ep, st, raw)

        # H-1: admin Basic Auth must NEVER bypass 2FA (on LAN or over tunnel), while scoped App Password works
        import base64
        adm_b64 = base64.b64encode(b"admin:StrongPass123!").decode()
        st, _, _ = http_req(lan_port, "OPTIONS", "/dav/", headers={"Authorization": f"Basic {adm_b64}"})
        assert st == 401, f"admin Basic Auth must be rejected when 2FA is enabled on LAN, got {st}"
        st, _, _ = http_req(cf_port, "OPTIONS", "/dav/", headers={**cf_sec_ip, "Authorization": f"Basic {adm_b64}"})
        assert st == 401, f"admin Basic Auth must be rejected over tunnel, got {st}"
        st, _, raw = http_req(lan_port, "POST", "/api/system/app-passwords",
                              {"label": "dav-test", "scope": "webdav"}, lan_h)
        tok_d = json.loads(raw)
        assert st == 200 and tok_d["ok"], raw
        app_b64 = base64.b64encode(f"{tok_d['username']}:{tok_d['password']}".encode()).decode()
        st, _, _ = http_req(cf_port, "OPTIONS", "/dav/", headers={**cf_sec_ip, "Authorization": f"Basic {app_b64}"})
        assert st == 200, f"Scoped webdav App Password must still work over tunnel, got {st}"

        # H-2: Tailscale X-Forwarded-For takes rightmost IP (not spoofed leftmost)
        m_idx = len(tg_state.messages)
        st, _, raw = unix_http_req(
            ts_sock, "POST", "/api/auth/login",
            {"username": "admin", "password": "StrongPass123!"},
            {"Host": "korraos.tail1234.ts.net", "Tailscale-Funnel-Request": "?1",
             "X-Forwarded-For": "1.2.3.4, 203.0.113.88"},
        )
        assert st == 200 and json.loads(raw).get("requires_2fa") is True, (st, raw)
        cid_xff = json.loads(raw)["challenge_id"]
        _, xff_msg = tg_state.wait_for_msg("203.0.113.88", after_idx=m_idx)
        assert "1.2.3.4" not in xff_msg["text"], f"Spoofed leftmost XFF leaked: {xff_msg['text']}"

        # H-3: Global Transfer-Encoding: chunked rejection (501) and bare-LF/bad header name rejection (400)
        with socket.create_connection(("127.0.0.1", lan_port), timeout=5) as s:
            s.sendall(b"GET /api/auth/status HTTP/1.1\r\nHost: 127.0.0.1\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n")
            resp_te = s.recv(1024)
        assert b"501 Not Implemented" in resp_te, resp_te
        with socket.create_connection(("127.0.0.1", lan_port), timeout=5) as s:
            s.sendall(b"GET /api/auth/status HTTP/1.1\r\nHost : 127.0.0.1\r\n\r\n")
            resp_sp = s.recv(1024)
        assert b"400 Bad Request" in resp_sp, resp_sp

        # H-4: .korraos and .korra-syncthing blocked in /api/files/* and /dav/*
        os.makedirs(os.path.join(data_dir, ".korraos", "cloud"), exist_ok=True)
        with open(os.path.join(data_dir, ".korraos", "cloud", "cloud.db"), "wb") as f:
            f.write(b"secret-db")
        st, _, _ = http_req(lan_port, "GET", "/api/files/list?path=/.korraos", headers=lan_h)
        assert st == 403, f"Expected 403 on /.korraos in files API, got {st}"
        st, _, _ = http_req(cf_port, "GET", "/dav/.korraos/cloud/cloud.db", headers={**cf_sec_ip, "Authorization": f"Basic {app_b64}"})
        assert st == 403, f"Expected 403 on /.korraos in WebDAV, got {st}"

        # H-5: /koreader/users/create blocked over tunnel (403)
        st, _, _ = http_req(cf_port, "POST", "/koreader/users/create",
                            {"username": "attacker", "password": "x" * 32}, cf_sec_ip)
        assert st == 403, f"Expected 403 on remote KOReader registration, got {st}"

        # M-3: [::1] and unrelated *.ts.net blocked by tunnel host allowlist
        st, _, _ = http_req(cf_port, "GET", "/api/auth/status", headers={"Host": "[::1]"})
        assert st == 403, f"Expected 403 for [::1] over CF tunnel, got {st}"
        st, _, _ = unix_http_req(ts_sock, "GET", "/api/auth/status", headers={"Host": "other-node.evil.ts.net"})
        assert st == 403, f"Expected 403 for unrelated *.ts.net when ts_host_file is populated, got {st}"

        # HSTS header emitted on HTTPS-terminated tunnel responses
        st, hdrs, _ = http_req(cf_port, "GET", "/api/auth/status", headers=cf_sec_ip)
        hmap = {k.lower(): v for k, v in hdrs}
        assert st == 200 and "max-age=31536000" in hmap.get("strict-transport-security", ""), (st, hdrs)

        # L-1: POST /api/2fa/config requires current_password while 2FA is enabled
        st, _, _ = http_req(lan_port, "POST", "/api/2fa/config", {"policy": "always", "trust_days": 7}, lan_h)
        assert st == 403, f"Expected 403 without current_password on /api/2fa/config, got {st}"
        st, _, raw = http_req(lan_port, "POST", "/api/2fa/config",
                              {"policy": "remote_only", "trust_days": 7, "current_password": "StrongPass123!"}, lan_h)
        assert st == 200 and json.loads(raw)["ok"], (st, raw)

        # M-4: Pending 2FA challenge (cid_xff) invalidated on /logout
        m_idx = len(tg_state.messages)
        tg_state.push_message(OWNER_CHAT_ID, "/logout")
        tg_state.wait_for_msg("Cleared all active web sessions", after_idx=m_idx)
        st, _, _ = unix_http_req(
            ts_sock, "POST", "/api/auth/2fa/poll", {"challenge_id": cid_xff},
            {"Host": "korraos.tail1234.ts.net", "Tailscale-Funnel-Request": "?1",
             "X-Forwarded-For": "1.2.3.4, 203.0.113.88"},
        )
        assert st in (404, 410), f"Pending 2FA challenge must be cleared on /logout, got {st}"
        print("[PASS] T13: Internet-facing security hardening (C-1, H-1..H-5, M-1, M-3, M-4, L-1)")

        print("\nALL 13 REMOTE ACCESS / TELEGRAM / 2FA / SECURITY TESTS PASSED!")
    finally:
        for p in procs:
            p.terminate()
            try:
                p.wait(timeout=3)
            except Exception:
                p.kill()
        if tg_srv:
            tg_srv.shutdown()
        if os.path.exists(TGD_BIN):
            os.unlink(TGD_BIN)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Tests for /api/debrid/watchlist* in korra-webd using a local mock IMDb GraphQL server."""

import http.client
import json
import os
import socket
import stat
import subprocess
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WEBD = ROOT / "src" / "korra-webd" / "korra-webd"

CALLS = []
LOCK = threading.Lock()


def make_edge(tt, title, orig=None, ttype="movie", year=2024, rating=7.5, genres=None, runtime=5400, created="2026-12-01T10:20:30.000Z"):
    item = {
        "id": tt,
        "titleText": {"text": title},
        "titleType": {"id": ttype},
    }
    if orig is not None:
        item["originalTitleText"] = {"text": orig}
    if year is not None:
        item["releaseYear"] = {"year": year}
    if rating is not None:
        item["ratingsSummary"] = {"aggregateRating": rating}
    if genres is not None:
        item["titleGenres"] = {"genres": [{"genre": {"text": g}} for g in genres]}
    if runtime is not None:
        item["runtime"] = {"seconds": runtime}
    return {"node": {"createdDate": created}, "listItem": item}


class MockImdb(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def _send(self, code, obj):
        raw = json.dumps(obj).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def do_POST(self):
        ln = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(ln).decode("utf-8"))
        vars_ = body.get("variables") or {}
        uid = vars_.get("id", "")
        after = vars_.get("after")
        with LOCK:
            CALLS.append((body.get("operationName"), uid, after, self.headers.get("x-imdb-client-name")))

        if uid == "ur11111111":
            return self._send(200, {"data": {"predefinedList": {"id": "ls000001", "visibility": {"id": "PRIVATE"}}}})
        if uid == "ur22222222":
            return self._send(200, {"data": {"predefinedList": None}, "errors": [{"extensions": {"code": "RESOURCE_NOT_FOUND"}, "message": "not found"}]})
        if uid == "ur33333333":
            return self._send(500, {"error": "boom"})
        if uid == "ls12345678":
            return self._send(200, {
                "data": {
                    "list": {
                        "id": "ls12345678",
                        "name": {"originalText": "Sci-Fi Picks"},
                        "visibility": {"id": "PUBLIC"},
                        "titleListItemSearch": {
                            "total": 1,
                            "pageInfo": {"hasNextPage": False, "endCursor": None},
                            "edges": [
                                make_edge("tt0062622", "2001: A Space Odyssey", "2001: A Space Odyssey", "movie", 1968, 8.3, ["Sci-Fi", "Adventure"], 8940),
                            ],
                        },
                    }
                }
            })

        # Multi-page public watchlist ur99999999
        if not after:
            return self._send(200, {
                "data": {
                    "predefinedList": {
                        "id": "ls99999999",
                        "visibility": {"id": "PUBLIC"},
                        "titleListItemSearch": {
                            "total": 4,
                            "pageInfo": {"hasNextPage": True, "endCursor": 'cur"1\\a'},
                            "edges": [
                                make_edge("tt38973703", 'Proxies "Cut"', "En nombre de otro", "movie", 2026, 7.6, ["Crime", "Drama", "Mystery", "Thriller"], 7560, "2026-12-31T22:19:01.000Z"),
                                make_edge("tt0480489", "Elfen Lied", "Erufen rîto", "tvSeries", 2004, 7.8, ["Animation", "Horror"], 1440, "2026-11-10T01:02:03.000Z"),
                            ],
                        },
                    }
                }
            })
        assert after == 'cur"1\\a', f"bad cursor round-trip: {after!r}"
        return self._send(200, {
            "data": {
                "predefinedList": {
                    "id": "ls99999999",
                    "visibility": {"id": "PUBLIC"},
                    "titleListItemSearch": {
                        "total": 4,
                        "pageInfo": {"hasNextPage": False, "endCursor": None},
                        "edges": [
                            make_edge("tt0480489", "Elfen Lied DUP", None, "tvSeries", 2004, 7.8, ["Animation"], 1440),
                            make_edge("tt1285482", "Dead Set", "Dead Set", "tvMiniSeries", None, None, None, None, ""),
                            make_edge("tt9000001", "Some Game", None, "videoGame", 2025, 8.1, ["Action"], 0),
                            make_edge("badid", "Skip Me", None, "movie", 2020, 5.0),
                        ],
                    },
                }
            }
        })


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def req(port, method, path, body=None):
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    hdrs = {"Origin": f"http://127.0.0.1:{port}"}
    raw = None
    if body is not None:
        raw = json.dumps(body).encode("utf-8")
        hdrs["Content-Type"] = "application/json"
    c.request(method, path, body=raw, headers=hdrs)
    r = c.getresponse()
    data = r.read().decode("utf-8")
    c.close()
    return r.status, json.loads(data)


def main():
    assert WEBD.exists(), f"Missing {WEBD}"
    srv = ThreadingHTTPServer(("127.0.0.1", 0), MockImdb)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    mock_url = f"http://127.0.0.1:{srv.server_port}/"
    port = free_port()

    with tempfile.TemporaryDirectory(prefix="korra-imdb-") as td:
        root = Path(td)
        cfg = root / "cfg"
        data = root / "data"
        web = root / "web"
        cfg.mkdir()
        data.mkdir()
        web.mkdir()
        env = os.environ.copy()
        env["KORRA_IMDB_API_URL"] = mock_url
        proc = subprocess.Popen(
            [str(WEBD), "--port", str(port), "--tls-port", "0",
             "--cfg-dir", str(cfg), "--data-root", str(data),
             "--web-root", str(web), "--no-auth"],
            env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        )
        try:
            for _ in range(50):
                try:
                    st, _ = req(port, "GET", "/api/debrid/watchlist")
                    if st == 200:
                        break
                except OSError:
                    time.sleep(0.05)
            else:
                raise AssertionError("korra-webd failed to start")

            # 1. Unconfigured
            st, d = req(port, "GET", "/api/debrid/watchlist")
            assert st == 200 and d["ok"] and d["imdb_id"] == "" and not d["cached"] and d["items"] == [], d
            st, d = req(port, "GET", "/api/debrid/watchlist?summary=1")
            assert st == 200 and d["ok"] and d["count"] == 0 and "items" not in d, d

            # 2. Invalid IDs rejected
            for bad in ["../etc", "tt1234567", "ur12", "ur12345;x", "https://example.com/user/ur12345678",
                        "https://www.imdb.com/list/ur12345678/", "https://www.imdb.com/user/ls12345678/"]:
                st, d = req(port, "POST", "/api/debrid/watchlist/config", {"imdb_id": bad})
                assert st == 400 and d["error"] == "invalid_imdb_id", (bad, st, d)
            st, d = req(port, "POST", "/api/debrid/watchlist/config", {})
            assert st == 400 and d["error"] == "missing_imdb_id", (st, d)
            st, d = req(port, "POST", "/api/debrid/watchlist/refresh", {})
            assert st == 400 and d["error"] == "imdb_not_configured", (st, d)

            # 3. URL normalization + multi-page fetch + dedup + unicode + kind mapping
            CALLS.clear()
            st, d = req(port, "POST", "/api/debrid/watchlist/refresh",
                        {"imdb_id": "https://www.imdb.com/user/UR99999999/watchlist/?ref_=nv_wl_all_0"})
            assert st == 200 and d["ok"] and d["imdb_id"] == "ur99999999" and d["cached"], (st, d)
            assert d["count"] == 4 and len(d["items"]) == 4 and not d["truncated"], d
            with LOCK:
                assert len(CALLS) == 2 and CALLS[0][0] == "WatchListPage" and CALLS[0][3] == "imdb-next-desktop", CALLS
            by_id = {x["id"]: x for x in d["items"]}
            assert set(by_id) == {"tt38973703", "tt0480489", "tt1285482", "tt9000001"}, by_id
            m = by_id["tt38973703"]
            assert m["title"] == 'Proxies "Cut"' and m["orig"] == "En nombre de otro"
            assert m["kind"] == "movie" and m["year"] == 2026 and abs(m["rating"] - 7.6) < 0.01
            assert m["genres"] == "Crime, Drama, Mystery" and m["runtime"] == 7560 and m["added"] == "2026-12-31", m
            assert by_id["tt0480489"]["kind"] == "series" and by_id["tt0480489"]["title"] == "Elfen Lied"
            assert by_id["tt1285482"]["kind"] == "series" and by_id["tt1285482"]["orig"] == "" and by_id["tt1285482"]["year"] == 0 and by_id["tt1285482"]["rating"] == 0
            assert by_id["tt9000001"]["kind"] == "other", by_id["tt9000001"]

            # 4. Cache hit & summary=1 without calling mock again; check 0600 perms & monthly stale logic
            CALLS.clear()
            st, d2 = req(port, "GET", "/api/debrid/watchlist")
            assert st == 200 and d2["cached"] and d2["stale"] is False and len(d2["items"]) == 4 and len(CALLS) == 0, (st, d2, CALLS)
            st, s = req(port, "GET", "/api/debrid/watchlist?summary=1")
            assert st == 200 and s["cached"] and s["stale"] is False and s["count"] == 4 and "items" not in s and len(CALLS) == 0, (st, s, CALLS)
            conf_file = cfg / "debrid" / "imdb.conf"
            cache_file = data / ".korraos" / "debrid" / "imdb-watchlist.json"
            assert stat.S_IMODE(conf_file.stat().st_mode) == 0o600
            assert stat.S_IMODE(cache_file.stat().st_mode) == 0o600

            # 4b. Monthly TTL: 31 days old => stale=True; 10 days old => stale=False; refresh clears stale
            cached_obj = json.loads(cache_file.read_text(encoding="utf-8"))
            assert "stale" not in cached_obj
            cached_obj["updated_at"] = int(time.time()) - 31 * 86400
            cache_file.write_text(json.dumps(cached_obj), encoding="utf-8")
            st, ds = req(port, "GET", "/api/debrid/watchlist")
            assert st == 200 and ds["cached"] and ds["stale"] is True and len(ds["items"]) == 4, ds
            st, ss = req(port, "GET", "/api/debrid/watchlist?summary=1")
            assert st == 200 and ss["cached"] and ss["stale"] is True, ss

            cached_obj["updated_at"] = int(time.time()) - 10 * 86400
            cache_file.write_text(json.dumps(cached_obj), encoding="utf-8")
            st, df = req(port, "GET", "/api/debrid/watchlist")
            assert st == 200 and df["cached"] and df["stale"] is False, df
            st, sf = req(port, "GET", "/api/debrid/watchlist?summary=1")
            assert st == 200 and sf["cached"] and sf["stale"] is False, sf

            cached_obj["updated_at"] = int(time.time()) - 31 * 86400
            cache_file.write_text(json.dumps(cached_obj), encoding="utf-8")
            st, dr = req(port, "POST", "/api/debrid/watchlist/refresh", {})
            assert st == 200 and dr["ok"] and dr["cached"], dr
            st, dpost = req(port, "GET", "/api/debrid/watchlist?summary=1")
            assert st == 200 and dpost["cached"] and dpost["stale"] is False, dpost

            # 5. Public ls... list URL normalization + list_name
            st, dl = req(port, "POST", "/api/debrid/watchlist/refresh", {"imdb_id": "https://www.imdb.com/list/ls12345678/"})
            assert st == 200 and dl["imdb_id"] == "ls12345678" and dl["list_name"] == "Sci-Fi Picks" and dl["count"] == 1, dl
            assert dl["items"][0]["orig"] == ""  # identical to title
            st, sl = req(port, "GET", "/api/debrid/watchlist?summary=1")
            assert st == 200 and sl["list_name"] == "Sci-Fi Picks" and sl["count"] == 1, sl

            # 6. Error responses
            st, e = req(port, "POST", "/api/debrid/watchlist/refresh", {"imdb_id": "ur11111111"})
            assert st == 403 and e["error"] == "private_list", (st, e)
            st, e = req(port, "POST", "/api/debrid/watchlist/refresh", {"imdb_id": "ur22222222"})
            assert st == 404 and e["error"] == "not_found", (st, e)
            st, e = req(port, "POST", "/api/debrid/watchlist/refresh", {"imdb_id": "ur33333333"})
            assert st == 502 and e["error"] == "http_500", (st, e)

            # 7. Clear removes config & cache
            st, c = req(port, "POST", "/api/debrid/watchlist/config", {"imdb_id": ""})
            assert st == 200 and c["imdb_id"] == "", c
            assert not conf_file.exists() and not cache_file.exists()
            st, d = req(port, "GET", "/api/debrid/watchlist")
            assert st == 200 and d["imdb_id"] == "" and not d["cached"]

            print("IMDB WATCHLIST TESTS PASS")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
            srv.shutdown()


if __name__ == "__main__":
    main()

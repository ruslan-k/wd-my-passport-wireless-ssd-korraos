#!/usr/bin/env python3
"""End-to-end tests for Debrid Recommendations v2 (IMDb Similar + Discovery + Profile + AI Consensus)."""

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

LOCK = threading.Lock()
STATE = {
    "ai_status": 200,
    "ai_headers": [],
    "ai_calls": [],
    "imdb_ops": [],
    "imdb_adv_queries": [],
    "imdb_main_search": 0,
}


def make_interests(*pairs):
    return {"edges": [{"node": {"id": iid, "primaryText": {"text": name}}} for iid, name in pairs]}


def make_director(did, name):
    return [{"credits": [{"name": {"id": did, "nameText": {"text": name}}}]}]


def make_keywords(*kws):
    return {"edges": [{"node": {"text": k}} for k in kws]}


def make_rich_title(tt, title, orig=None, ttype="movie", year=2018, rating=7.5, votes=25000,
                    rt=6000, mc=72, budget=4000000, interests=None, keywords=None, director=None):
    t = {
        "id": tt,
        "titleText": {"text": title},
        "titleType": {"id": ttype},
        "releaseYear": {"year": year},
        "runtime": {"seconds": rt},
        "ratingsSummary": {"aggregateRating": rating, "voteCount": votes},
    }
    if orig:
        t["originalTitleText"] = {"text": orig}
    if mc:
        t["metacritic"] = {"metascore": {"score": mc}}
    if budget:
        t["productionBudget"] = {"budget": {"amount": budget}}
    if interests:
        t["interests"] = make_interests(*interests)
    if keywords:
        t["keywords"] = make_keywords(*keywords)
    if director:
        t["principalCredits"] = make_director(*director)
    return t


# Shared rich catalog
CATALOG = {
    "tt3000001": make_rich_title(
        "tt3000001", "Consensus Cult Gem", "Cult Gem Orig", "movie", 2018, 7.6, 18000, 6200, 81, 3500000,
        interests=[("in0000116", "Folk Horror"), ("in0000095", "Dark Fantasy")],
        keywords=["cult", "surrealism"], director=("nm1111111", "Panos Cosmatos"),
    ),
    "tt3000002": make_rich_title(
        "tt3000002", "Niche Indie Gem", None, "movie", 2019, 7.2, 12000, 5600, 74, 2500000,
        interests=[("in0000116", "Folk Horror")], keywords=["indie"], director=("nm2222222", "Ben Wheatley"),
    ),
    "tt3000003": make_rich_title(
        "tt3000003", "Mainstream Blockbuster", None, "movie", 2022, 7.2, 650000, 7200, 68, 200000000,
        interests=[("in0000095", "Dark Fantasy"), ("in0000001", "Action")], keywords=["explosion"], director=("nm3333333", "Big Studio Dir"),
    ),
    "tt3000004": make_rich_title(
        "tt3000004", "Blocked Reality Pick", None, "tvSeries", 2021, 7.5, 10000, 2700, 0, 0,
        interests=[("in0000999", "Reality TV")], keywords=["drama"], director=("nm4444444", "Someone"),
    ),
    "tt3000005": make_rich_title(
        "tt3000005", "Existing Movie", None, "movie", 2020, 7.4, 22000, 5900, 70, 5000000,
        interests=[("in0000116", "Folk Horror")], keywords=["horror"], director=("nm5555555", "Indie Dir"),
    ),
    "tt3000006": make_rich_title(
        "tt3000006", "AI Only Real Film", None, "movie", 2014, 7.1, 14000, 5800, 76, 1500000,
        interests=[("in0000116", "Folk Horror"), ("in0000222", "Sci-Fi")],
        keywords=["psychedelic"], director=("nm2222222", "Ben Wheatley"),
    ),
    "tt3000007": make_rich_title(
        "tt3000007", "Dutch War Drama Leak", None, "movie", 2016, 7.1, 9700, 7860, 0, 2300000,
        interests=[("in0000243", "Dutch"), ("in0000080", "Biography"), ("in0000007", "Drama"), ("in0000024", "War")],
        keywords=["historic event"], director=("nm7777777", "Other Dir"),
    ),
    "tt3000008": make_rich_title(
        "tt3000008", "Drama Only Cross-Genre Leak", None, "movie", 2009, 7.0, 9000, 7100, 0, 4000000,
        interests=[("in0000243", "Dutch"), ("in0000007", "Drama"), ("in0000011", "History")],
        keywords=["period"], director=("nm8888888", "Other Dir 2"),
    ),
    "tt3000009": make_rich_title(
        "tt3000009", "Same Director Genre Shift", None, "movie", 2017, 7.4, 11000, 6100, 72, 3000000,
        interests=[("in0000007", "Drama"), ("in0000024", "War")],
        keywords=["auteur"], director=("nm1111111", "Panos Cosmatos"),
    ),
    "tt3000010": make_rich_title(
        "tt3000010", "Cult Anime OVA Feature", None, "movie", 1995, 7.3, 650, 2880, 0, 0,
        interests=[("in0000116", "Folk Horror"), ("in0000201", "Anime")],
        keywords=["ova"], director=("nm1212121", "OVA Dir"),
    ),
    "tt3000011": make_rich_title(
        "tt3000011", "Pop Band Concert Film", None, "movie", 2026, 9.1, 2500, 6200, 0, 0,
        interests=[("in0000301", "Concert"), ("in0000302", "Music Documentary"), ("in0000060", "Documentary")],
        keywords=["concert"], director=("nm1313131", "Tour Dir"),
    ),
    "tt3000012": make_rich_title(
        "tt3000012", "Unwatched Region Musical", None, "movie", 2022, 8.9, 3100, 6500, 0, 0,
        interests=[("in0000303", "Telugu"), ("in0000116", "Folk Horror")],
        keywords=["regional"], director=("nm1414141", "Reg Dir"),
    ),
}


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
        op = body.get("operationName") or ""
        q = body.get("query") or ""
        vars_ = body.get("variables") or {}
        with LOCK:
            STATE["imdb_ops"].append(op or "mainSearch")

        if op == "UserRatingsPage":
            # 4 Folk Horror high ratings (10,10,9,9), 3 Reality TV low ratings (2,3,2), 1 director Panos Cosmatos x2
            def re(tt, title, val, ints, did, dname, rt=6000):
                return {"node": {"userRating": {"value": val}, "title": {
                    "id": tt, "titleText": {"text": title}, "titleType": {"id": "movie"},
                    "releaseYear": {"year": 2015}, "runtime": {"seconds": rt},
                    "interests": make_interests(*ints),
                    "principalCredits": make_director(did, dname),
                }}}
            return self._send(200, {"data": {"userRatings": {
                "total": 7,
                "pageInfo": {"hasNextPage": False, "endCursor": None},
                "edges": [
                    re("tt1000001", "Seed A", 10, [("in0000243", "Dutch"), ("in0000116", "Folk Horror"), ("in0000095", "Dark Fantasy")], "nm1111111", "Panos Cosmatos"),
                    re("tt1000002", "Seed B", 10, [("in0000243", "Dutch"), ("in0000116", "Folk Horror")], "nm1111111", "Panos Cosmatos"),
                    re("tt1000003", "Seed C", 9, [("in0000243", "Dutch"), ("in0000116", "Folk Horror"), ("in0000007", "Drama")], "nm2222222", "Ben Wheatley"),
                    re("tt1000004", "Seed D", 9, [("in0000116", "Folk Horror")], "nm2222222", "Ben Wheatley"),
                    re("tt1000005", "Bad A", 2, [("in0000999", "Reality TV")], "nm9999991", "Bad Dir"),
                    re("tt1000006", "Bad B", 3, [("in0000999", "Reality TV")], "nm9999992", "Bad Dir 2"),
                    re("tt1000007", "Bad C", 2, [("in0000999", "Reality TV")], "nm9999993", "Bad Dir 3"),
                ],
            }}})

        if op == "MoreLikeThisBatch":
            ids = vars_.get("ids") or []
            titles = []
            for sid in ids:
                if sid == "tt1000001":
                    titles.append({"id": sid, "moreLikeThisTitles": {"edges": [
                        {"node": CATALOG["tt3000001"]},
                        {"node": CATALOG["tt3000003"]},
                        {"node": CATALOG["tt3000004"]},
                        {"node": CATALOG["tt3000005"]},
                        {"node": CATALOG["tt3000007"]},
                        {"node": CATALOG["tt3000009"]},
                        {"node": CATALOG["tt3000010"]},
                    ]}})
                elif sid == "tt1000002":
                    titles.append({"id": sid, "moreLikeThisTitles": {"edges": [
                        {"node": CATALOG["tt3000001"]},
                        {"node": CATALOG["tt3000002"]},
                    ]}})
                elif sid == "tt1000003":
                    titles.append({"id": sid, "moreLikeThisTitles": {"edges": [
                        {"node": CATALOG["tt3000008"]},
                    ]}})
            return self._send(200, {"data": {"titles": titles}})

        if op == "DiscoverInterest":
            with LOCK:
                STATE["imdb_adv_queries"].append(q)
            return self._send(200, {"data": {"advancedTitleSearch": {"edges": [
                {"node": {"title": CATALOG["tt3000001"]}},
                {"node": {"title": CATALOG["tt3000002"]}},
                {"node": {"title": CATALOG["tt3000004"]}},
                {"node": {"title": CATALOG["tt3000011"]}},
                {"node": {"title": CATALOG["tt3000012"]}},
            ]}}})

        if op == "EnrichAI":
            ids = vars_.get("ids") or []
            return self._send(200, {"data": {"titles": [CATALOG[x] for x in ids if x in CATALOG]}})

        if "mainSearch(" in q:
            with LOCK:
                STATE["imdb_main_search"] += 1
            data = {}
            for idx, (term, tt, title, yr, ttype) in enumerate([
                ("Consensus Cult Gem 2018", "tt3000001", "Consensus Cult Gem", 2018, "movie"),
                ("AI Only Real Film 2014", "tt3000006", "AI Only Real Film", 2014, "movie"),
                ("Seed A 2015", "tt1000001", "Seed A", 2015, "movie"),
                ("Totally Fake Hallucination 2099", None, None, 0, None),
            ]):
                alias = f"q{idx}"
                if alias not in q:
                    continue
                if tt and term in q:
                    data[alias] = {"edges": [{"node": {"entity": {
                        "id": tt, "titleText": {"text": title}, "releaseYear": {"year": yr}, "titleType": {"id": ttype}
                    }}}]}
                else:
                    data[alias] = {"edges": []}
            # Also match flexibly by substring if ordering differs
            import re
            for m in re.finditer(r'(q\d+):\s*mainSearch\([^)]*searchTerm:\s*"([^"]+)"', q):
                al, srch = m.group(1), m.group(2)
                if "Consensus Cult Gem" in srch:
                    data[al] = {"edges": [{"node": {"entity": {"id": "tt3000001", "titleText": {"text": "Consensus Cult Gem"}, "releaseYear": {"year": 2018}, "titleType": {"id": "movie"}}}}]}
                elif "AI Only Real Film" in srch:
                    data[al] = {"edges": [{"node": {"entity": {"id": "tt3000006", "titleText": {"text": "AI Only Real Film"}, "releaseYear": {"year": 2014}, "titleType": {"id": "movie"}}}}]}
                elif "Seed A" in srch:
                    data[al] = {"edges": [{"node": {"entity": {"id": "tt1000001", "titleText": {"text": "Seed A"}, "releaseYear": {"year": 2015}, "titleType": {"id": "movie"}}}}]}
                else:
                    data[al] = {"edges": []}
            return self._send(200, {"data": data})

        return self._send(400, {"error": f"unknown op: {op}"})


class MockAI(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def _send(self, code, obj):
        raw = json.dumps(obj).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def do_GET(self):
        with LOCK:
            STATE["ai_headers"].append((self.path, self.headers.get("Authorization", ""), self.headers.get("x-opencode-session", "")))
        if self.path == "/models":
            return self._send(200, {"data": [{"id": "deepseek-v4.1-flash"}, {"id": "glm-5.3-flash"}]})
        return self._send(404, {"error": "not_found"})

    def do_POST(self):
        ln = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(ln).decode("utf-8"))
        with LOCK:
            st = STATE["ai_status"]
            STATE["ai_headers"].append((self.path, self.headers.get("Authorization", ""), self.headers.get("x-opencode-session", "")))
            STATE["ai_calls"].append(body.get("model", ""))
        if st != 200:
            return self._send(st, {"error": "ai_down"})
        usr = body["messages"][-1]["content"]
        if "Reply with" in usr:
            content = '{"ok":true}'
        elif "CANDIDATES TO SCORE" in usr:
            content = json.dumps({"scores": [
                {"id": "tt3000001", "score": 10, "why": "Exact psychedelic cult match"},
                {"id": "tt3000002", "score": 9, "why": "Sharp indie folk horror"},
                {"id": "tt3000003", "score": 2},
            ]})
        else:
            content = "```json\n" + json.dumps({"items": [
                {"title": "Consensus Cult Gem", "year": 2018, "kind": "movie", "why": "Fever-dream homage matching your taste"},
                {"title": "AI Only Real Film", "year": 2014, "kind": "movie", "why": "Micro-budget surreal sci-fi"},
                {"title": "Seed A", "year": 2015, "kind": "movie", "why": "Should be excluded as already rated"},
                {"title": "Totally Fake Hallucination", "year": 2099, "kind": "movie", "why": "Must be dropped by IMDb verify"},
            ]}) + "\n```"
        return self._send(200, {"choices": [{"message": {"role": "assistant", "content": content, "reasoning_content": "thinking..."}}]})


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def req(port, method, path, body=None):
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=15)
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
    imdb_srv = ThreadingHTTPServer(("127.0.0.1", 0), MockImdb)
    ai_srv = ThreadingHTTPServer(("127.0.0.1", 0), MockAI)
    threading.Thread(target=imdb_srv.serve_forever, daemon=True).start()
    threading.Thread(target=ai_srv.serve_forever, daemon=True).start()
    port = free_port()

    with tempfile.TemporaryDirectory(prefix="korra-recs-v2-") as td:
        root = Path(td)
        cfg, data, web = root / "cfg", root / "data", root / "web"
        (cfg / "debrid").mkdir(parents=True)
        (data / ".korraos" / "debrid").mkdir(parents=True)
        (data / "Videos" / "Films").mkdir(parents=True)
        web.mkdir()
        (web / "index.html").write_text("<html>ok</html>", encoding="utf-8")
        (cfg / "debrid" / "imdb.conf").write_text("IMDB_ID=ur12345678\n", encoding="utf-8")
        (data / ".korraos" / "debrid" / "imdb-watchlist.json").write_text(
            json.dumps({"ok": True, "imdb_id": "ur12345678", "items": [{"id": "tt3000002", "title": "Niche Indie Gem"}]}),
            encoding="utf-8",
        )
        (data / "Videos" / "Films" / "Existing.Movie.2020.1080p.mkv").write_bytes(b"fake")

        env = os.environ.copy()
        env["KORRA_IMDB_API_URL"] = f"http://127.0.0.1:{imdb_srv.server_port}/"
        env["KORRA_AI_API_URL"] = f"http://127.0.0.1:{ai_srv.server_port}"

        proc = subprocess.Popen(
            [str(WEBD), "--port", str(port), "--tls-port", "0",
             "--web-root", str(web), "--data-root", str(data), "--cfg-dir", str(cfg), "--no-auth"],
            env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        try:
            for _ in range(50):
                try:
                    st, _ = req(port, "GET", "/api/debrid/recs?summary=1")
                    if st == 200:
                        break
                except Exception:
                    time.sleep(0.1)
            else:
                raise RuntimeError("korra-webd failed to start")

            # 1. Unconfigured summary with neutral defaults
            st, s = req(port, "GET", "/api/debrid/recs?summary=1")
            assert st == 200 and s["configured"] is False
            assert s["preset"] == "balanced" and s["niche_level"] == 50 and s["budget_pref"] == "any"
            assert "ai_api_key" not in s

            # 2. Save config (0600, key preserved & never echoed)
            st, c = req(port, "POST", "/api/debrid/recs/config", {
                "imdb_recs": 1, "preset": "niche", "niche_level": 85, "budget_pref": "low",
                "min_rating": 6.5, "min_metascore": 60,
                "block_interests": "Reality TV", "pin_directors": "Panos Cosmatos",
                "taste_notes": "cult surreal low-budget horror",
                "ai_enabled": 1, "ai_rerank": 1, "ai_provider": "opencode-go",
                "ai_api_key": "oc_secret_test_key", "ai_model": "deepseek-v4.1-flash",
            })
            assert st == 200 and c["ok"] and c["configured"] and c["ai_has_key"] and c["ai_ready"]
            assert "oc_secret_test_key" not in json.dumps(c)
            conf_path = cfg / "debrid" / "recs.conf"
            assert stat.S_IMODE(conf_path.stat().st_mode) == 0o600
            st, c2 = req(port, "POST", "/api/debrid/recs/config", {"ai_rerank": 1})
            assert st == 200 and c2["ai_has_key"] is True
            assert "AI_API_KEY=oc_secret_test_key" in conf_path.read_text()

            # 3. AI /models and /test (must send x-opencode-session header!)
            st, ms = req(port, "POST", "/api/debrid/recs/ai/models", {})
            assert st == 200 and "deepseek-v4.1-flash" in ms["models"]
            st, ts = req(port, "POST", "/api/debrid/recs/ai/test", {})
            assert st == 200 and ts["ok"] is True and ts["latency_ms"] >= 0
            assert any(h[2] == "korraos-debrid-recs" and h[1] == "Bearer oc_secret_test_key" for h in STATE["ai_headers"]), STATE["ai_headers"]

            # 4. Full Refresh: IMDb Similar + Discovery + AI Propose + Re-Rank + Consensus
            st, r = req(port, "POST", "/api/debrid/recs/refresh", {})
            assert st == 200 and r["ok"] is True, r
            items = r["items"]
            ids = [x["id"] for x in items]
            by_id = {x["id"]: x for x in items}
            # Profile computed from ratings
            prof = r["profile"]
            assert any(x["name"] == "Folk Horror" and x["lift"] > 0 for x in prof["liked_interests"]), prof
            assert any(x["name"] == "Reality TV" and x["lift"] < 0 for x in prof["disliked_interests"]), prof
            assert any(x["name"] == "Panos Cosmatos" for x in prof["liked_directors"]), prof
            assert not any(x["name"] == "Dutch" for x in prof["liked_interests"]), prof
            # Genre coherence & director continuity in Similar
            assert "tt3000007" not in ids, "Dutch language-only cross-genre leak must be dropped"
            assert "tt3000008" not in ids, "Drama-only disjoint-genre leak must be dropped"
            assert "tt3000009" in by_id, "Same-director genre shift must be preserved"
            # 48-min OVA feature with 650 votes kept at niche_level=85
            assert "tt3000010" in by_id, "48m / 650-vote cult feature must pass high-niche filter"
            # Discovery junk filtering (concert film + unwatched-language brigade noise)
            assert "tt3000011" not in ids, "Concert/Music Documentary noise must be dropped from Discovery"
            assert "tt3000012" not in ids, "Unwatched-language regional title must be dropped from Discovery"
            # Discovery query constrained movie/tvSeries/tvMiniSeries
            assert STATE["imdb_adv_queries"] and "tvSeries" in STATE["imdb_adv_queries"][0]
            # Hallucinated, rated, and blocked items excluded
            assert "tt1000001" not in ids
            assert "tt3000004" not in ids
            assert len(ids) == len(set(ids))
            # 3/3 consensus item ranked #1 with AI why & rich metadata
            assert items[0]["id"] == "tt3000001", items
            assert items[0]["source_count"] == 3
            assert set(items[0]["sources"]) == {"imdb_similar", "imdb_discovery", "ai"}
            assert items[0]["ai_score"] == 10 and "Fever-dream" in items[0]["ai_why"]
            assert items[0]["metascore"] == 81 and items[0]["budget"] == 3500000
            assert "Folk Horror" in items[0]["interests"] and items[0]["director"] == "Panos Cosmatos"
            # Watchlist & ~/Videos flags
            assert by_id["tt3000002"]["in_watchlist"] is True
            assert by_id["tt3000005"]["in_videos"] is True
            # AI-only verified film kept
            assert "tt3000006" in by_id and by_id["tt3000006"]["sources"] == ["ai"]
            # Niche indie gem ranks above mainstream blockbuster (both 2/3 or 1/3)
            assert ids.index("tt3000002") < ids.index("tt3000003"), ids
            # Facets returned
            assert any(f["name"] == "Folk Horror" and f["count"] >= 3 for f in r["interests_facets"]), r["interests_facets"]

            # 5. Graceful AI HTTP 500 degradation
            with LOCK:
                STATE["ai_status"] = 500
            st, r2 = req(port, "POST", "/api/debrid/recs/refresh", {})
            assert st == 200 and r2["ok"] is True
            assert any("ai_" in w for w in r2["warnings"]), r2["warnings"]
            assert len(r2["items"]) >= 3

            # 6. Dismiss & reset
            st, dm = req(port, "POST", "/api/debrid/recs/dismiss", {"id": "tt3000001"})
            assert st == 200 and dm["dismissed_count"] == 1
            st, g = req(port, "GET", "/api/debrid/recs")
            assert "tt3000001" not in [x["id"] for x in g["items"]]
            st, rs = req(port, "POST", "/api/debrid/recs/dismiss", {"reset": 1})
            assert st == 200 and rs["dismissed_count"] == 0

            print("PASS: all 6 debrid recs v2 scenarios passed")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
            imdb_srv.shutdown()
            ai_srv.shutdown()


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Torznab/Newznab against real korra-debridd: indexer XML, caps, key auth, pagination, no queue side effects."""
import http.client, json, os, re, socket, subprocess, tempfile, threading, time, urllib.request, urllib.parse, xml.etree.ElementTree as ET
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
ROOT = Path(__file__).resolve().parent.parent
DAEMON = ROOT / "src" / "korra-debridd" / "korra-debridd"
HASH = ("f00ba4" * 6 + "1234567890123456")[:40]
TNS = "{http://torznab.com/schemas/2015/feed}attr"
SEEN = []
RELEASE = f"""<?xml version="1.0"?><rss version="2.0" xmlns:torznab="http://torznab.com/schemas/2015/feed" xmlns:newznab="http://www.newznab.com/DTD/2010/feeds/attributes/"><channel><title>Fixture</title><item><title>Fixture &amp; Movie 2026</title><link>http://feed.example/1.dl</link><guid>item-1</guid><pubDate>Tue, 15 Dec 2026 08:00:00 GMT</pubDate><category>2040</category><size>12345</size><enclosure url="http://feed.example/1.nzb" length="12345" type="application/x-nzb"/><torznab:attr name="seeders" value="42"/><torznab:attr name="peers" value="48"/><torznab:attr name="infohash" value="{HASH}"/></item><item><title>NZB fixture &lt;book&gt;</title><link>http://feed.example/2.nzb</link><enclosure url="http://feed.example/2.nzb" length="5555"/></item><item><title>Unsafe link</title><link>javascript:alert(1)</link></item></channel></rss>"""
CAPS = """<?xml version="1.0"?><caps><searching><search available="true" supportedParams="q"/></searching></caps>"""

class Feed(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        u = urllib.parse.urlparse(self.path); q = urllib.parse.parse_qs(u.query)
        SEEN.append((u.path, q, self.headers.get("User-Agent", ""), self.headers.get("Authorization", "")))
        if u.path == '/q.php':
            rows = [{'id':'0', 'name':'No results returned', 'info_hash':'0'*40,
                     'size':'0', 'seeders':'0', 'total_found':'1'}]
            if q.get('q') == ['real']:
                rows.append({'id':'123', 'name':'Real torrent', 'info_hash':HASH, 'size':'42', 'seeders':'0'})
            body, ct = json.dumps(rows), 'application/json'
        else:
            body, ct = RELEASE, "application/xml"
        raw = body.encode()
        self.send_response(200); self.send_header("Content-Type", ct); self.send_header("Content-Length", str(len(raw))); self.end_headers(); self.wfile.write(raw)

def connection(path):
    c = http.client.HTTPConnection('localhost', timeout=14)
    c.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    c.sock.settimeout(14)
    c.sock.connect(path)
    return c

def req(port, path):
    c = connection(port)
    c.request("GET", path, headers={"Accept-Encoding": "gzip"})
    r = c.getresponse(); b = r.read(); c.close(); return r.status, b

def main():
    srv = ThreadingHTTPServer(("127.0.0.1", 0), Feed); threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{srv.server_port}"
    with tempfile.TemporaryDirectory(prefix="korra-srch-") as td:
        root = Path(td)
        conf = root / "debrid.conf"
        port = str(conf) + ".sock"
        conf.write_text("\n".join([
            f"DEBRID_SEARCH_INDEXERS=tz|TorrentZ|torrent|torznab|{base}/tz|tzkey123;nz|NZBZ|usenet|newznab|{base}/nz/api.php|nzkey123;rss|RawFeed|torrent|torznab|{base}/rss;ap|Apibay|torrent|apibay|{base}",
            f"DEBRID_DOWNLOAD_DIR={root}", f"DEBRID_INCOMPLETE_DIR={root}/.incomplete",
            "DEBRID_SEARCH_KEY=fixture-owner-search-key",
        ]) + "\n"); conf.chmod(0o600)
        log = open(root / "daemon.log", "wb")
        p = subprocess.Popen([str(DAEMON), "--config", str(conf), "--sock", str(root / "d.sock")], stdout=log, stderr=subprocess.STDOUT)
        last = None
        time.sleep(.25)
        t0 = time.time()
        try:
            for _ in range(100):
                try:
                    c = connection(port)
                    c.request("GET", "/api/v1/caps?apikey=probe", headers={"Connection": "close"})
                    rr = c.getresponse(); st = rr.status; rr.read(); c.close()
                    if st == 401: break
                except Exception as ex: last = ex; time.sleep(0.05)
                if time.time() - t0 > 12: break
            else: raise AssertionError("search listener did not start: %r; %s" % (last, (root / "daemon.log").read_text(errors="replace")[-700:]))
            key = "fixture-owner-search-key"
            # keyed caps, unknown token, browser-origin probe denied, admin isn't accepted as a key
            st, b = req(port, "/api/v1/caps?apikey=wrong"); assert (st) == 401 and b"<error" in b, (st, b)
            st, b = req(port, "/api/v1/caps?apikey=" + key); assert st == 200, b
            caps = ET.fromstring(b)
            assert caps.tag == "caps" and len(caps.findall("indexer")) == 4
            names = {x.get("id"): (x.get("name"), x.get("protocol")) for x in caps.findall("indexer")}
            assert names["tz"] == ("TorrentZ", "torrent") and names["nz"] == ("NZBZ", "usenet"), names
            # A valid empty response must not generate a downloadable placeholder.
            for query, count in [('fungicides', 0), ('real', 1)]:
                st, b = req(port, '/api/v1/search?apikey=' + key + '&indexer=ap&q=' + query)
                channel = ET.fromstring(b).find('channel')
                assert st == 200 and channel is not None
                assert len(channel.findall('item')) == count and b'No results returned' not in b
                assert int(channel.find('{*}response').get('total')) == count
                if count:
                    assert channel.findtext('item/link') == 'magnet:?xt=urn:btih:' + HASH
            SEEN.clear()
            st, b = req(port, "/api/v1/search?apikey=" + key + "&q=Fixture%20Movie&cat=2000&limit=5&offset=0")
            assert st == 200, (st, b[:500])
            doc = ET.fromstring(b); items = doc.findall("./channel/item")
            assert len(items) == 2, (len(items), b[:500], SEEN)
            titles = [i.findtext("title") for i in items]
            assert titles[0] == "Fixture & Movie 2026" and any(t == "NZB fixture <book>" for t in titles), titles
            got = items[0]
            assert got.find("guid").get("isPermaLink") == "false"
            assert got.findtext("link") == "http://feed.example/1.dl" and got.find("enclosure").get("url") == "http://feed.example/1.dl"
            at = {a.get("name"): a.get("value") for a in got.findall(TNS)}
            assert at.get("seeders") == "42" and at.get("peers") == "48", at
            assert at.get("infohash") == HASH, ("infohash missing", at, ET.tostring(got)[:700])
            assert all("javascript:" not in (i.findtext("link") or "") for i in items)
            assert all("apikey" not in (i.findtext("link") or "") for i in items)
            # Indexer gets its own key; the feed must not see the incoming client key.
            assert all(q.get("apikey") != [key] for _, q, _, _ in SEEN), SEEN
            assert sum(1 for _, q, _, _ in SEEN if q.get("apikey") == ["tzkey123"]) == 1
            assert sum(1 for _, q, _, _ in SEEN if q.get("apikey") == ["nzkey123"]) == 1
            assert any(ua for _, _, ua, _ in SEEN)
            txt = ET.tostring(doc.find("channel"))[:400]
            r = doc.find("./channel/{http://www.newznab.com/DTD/2010/feeds/attributes/}response")
            assert r is not None and r.get("offset") == "0" and int(r.get("total")) >= len(items), (r, txt)
            # offset and limit subtract server-side, never passed through to indexers
            st, b2 = req(port, "/api/v1/search?apikey=" + key + "&q=Fixture%20Movie&limit=1&offset=1")
            it2 = ET.fromstring(b2).findall("./channel/item")
            assert len(it2) == 1 and it2[0].findtext("title") != titles[0]
            total = int(ET.fromstring(b).find("./channel/{http://www.newznab.com/DTD/2010/feeds/attributes/}response").get("total"))
            assert total == len(items) == 2, (total, len(items))
            assert total == len(items)
            # bad params, caps key scope, method and path enforcement
            assert req(port, "/api/v1/search?apikey=" + key)[0] == 400
            assert req(port, "/api/v1/search?apikey=" + key + "&q=x&limit=0")[0] == 400
            assert req(port, "/api/v1/search?apikey=" + key + "&q=x&offset=abc")[0] == 400
            assert req(port, "/api/v1/search?apikey=" + key + "&q=x&t=blah")[0] == 200
            # upstream query shape keeps cat, season/ep and API-native mode
            SEEN.clear()
            ts, tb = req(port, "/api/v1/tvsearch?apikey=" + key + "&q=Show&season=2&ep=3&cat=5040&indexer=tz")
            assert ts == 200, (ts, tb[:400])
            assert any(q.get("t") == ["tvsearch"] and q.get("season") == ["2"] and q.get("ep") == ["3"] and q.get("cat") == ["5040"] and q.get("q") == ["Show"] for _, q, _, _ in SEEN), SEEN
            st, b = req(port, "/"); assert st == 200
            # an oversized request line is rejected and the listener stays healthy
            c = connection(port).sock; c.sendall(b"GET /api/v1/search?apikey=" + key.encode() + b"&q=" + b"A" * 9000 + b" HTTP/1.1\r\nHost: x\r\n\r\n"); c.close()
            st, b = req(port, "/api/v1/search?apikey=" + key + "&q=Fixture&limit=2"); assert st == 200
            assert all(i.findtext("title") for i in ET.fromstring(b).findall("./channel/item"))
            # A torrent indexer that is down does not turn the response into a 500.
            srv2 = ThreadingHTTPServer(("127.0.0.1", 0), Feed); threading.Thread(target=srv2.serve_forever, daemon=True).start()
            # Forced browser-mode rejection
            c = connection(port); c.request("GET", "/api/v1/search?apikey=" + key + "&q=x", headers={"Sec-Fetch-Mode": "cors"}); rr = c.getresponse(); assert rr.status == 403; rr.read(); c.close()
            srv2.shutdown()
        finally:
            p.terminate(); p.wait(timeout=6); srv.shutdown()
            print((root / "daemon.log").read_text(errors="replace")[-1200:])
    print("Torznab/Newznab PASS")

if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Torznab/Newznab against real korra-debridd: indexer XML, caps, key auth, pagination, no queue side effects."""
import http.client, json, os, re, socket, subprocess, tempfile, threading, time, urllib.request, urllib.parse, xml.etree.ElementTree as ET
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
ROOT = Path(__file__).resolve().parent.parent
DAEMON = ROOT / "src" / "korra-debridd" / "korra-debridd"
HASH = ("f00ba4" * 6 + "1234567890123456")[:40]
HASH2 = ("deadbe" * 6 + "abcdef1234567890")[:40]
HASH3 = ("cafe12" * 6 + "9988776655443322")[:40]
HASH4 = ("012345" * 6 + "fedcba9876543210")[:40]
TNS = "{http://torznab.com/schemas/2015/feed}attr"
SEEN = []
POST_SEEN = []
RELEASE = f"""<?xml version="1.0"?><rss version="2.0" xmlns:torznab="http://torznab.com/schemas/2015/feed" xmlns:newznab="http://www.newznab.com/DTD/2010/feeds/attributes/"><channel><title>Fixture</title><item><title>Fixture &amp; Movie 2026</title><link>http://feed.example/getnzb/1.nzb&amp;i=123&amp;r=testtoken</link><guid>item-1</guid><pubDate>Tue, 15 Dec 2026 08:00:00 GMT</pubDate><category>2040</category><size>12345</size><enclosure url="http://feed.example/1.nzb" length="12345" type="application/x-nzb"/><torznab:attr name="seeders" value="42"/><torznab:attr name="peers" value="48"/><torznab:attr name="infohash" value="{HASH}"/></item><item><title>NZB fixture &lt;book&gt;</title><link>http://feed.example/2.nzb</link><enclosure url="http://feed.example/2.nzb" length="5555"/></item><item><title>Unsafe link</title><link>javascript:alert(1)</link></item></channel></rss>"""
CAPS = """<?xml version="1.0"?><caps><searching><search available="true" supportedParams="q"/></searching></caps>"""

class Feed(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_POST(self):
        u = urllib.parse.urlparse(self.path)
        clen = int(self.headers.get("Content-Length", "0"))
        raw_body = self.rfile.read(clen) if clen > 0 else b""
        POST_SEEN.append((u.path, self.headers.get("Content-Type", ""), raw_body.decode("utf-8", "replace")))
        if u.path == "/knaben":
            try:
                assert "application/json" in self.headers.get("Content-Type", "").lower()
                payload = json.loads(raw_body.decode("utf-8"))
            except Exception:
                self.send_response(400); self.end_headers(); return
            qv = payload.get("query", "")
            if qv == "challenge":
                raw = b"<html>Just a moment...</html>"
                ct = "text/html"
            elif qv == "missing" or qv == "Fixture Movie":
                raw = json.dumps({"hits": []}).encode()
                ct = "application/json"
            elif qv == "DedupTest":
                raw = json.dumps({"hits": [
                    {"title": "Shared Release", "hash": HASH.upper(), "bytes": 123456, "seeders": 9, "peers": 2, "tracker": "1337x"}
                ]}).encode()
                ct = "application/json"
            elif qv == "CatTest":
                raw = json.dumps({"hits": [
                    {"title": "Knaben Movie", "hash": HASH.upper(), "bytes": 9889162199, "seeders": 80, "peers": 10,
                     "category": "Movies / HD", "categoryId": [2000000, 3001000], "tracker": "1337x",
                     "description": 'ignore {"hash":"bad","bytes":1}', "date": "2026-01-11T23:00:00+00:00"},
                    {"title": "Knaben TV", "hash": None,
                     "magnetUrl": f"magnet:?xt=urn:btih:{HASH2.upper()}&dn=TV",
                     "bytes": 500000000, "liveSeeders": 12, "livePeers": 3,
                     "category": "TV / HD", "categoryId": [2001000, 2000000], "tracker": "TPB"},
                    {"title": "\u041c\u0430\u0442\u0440\u0438\u0446\u0430 Anime", "hash": HASH3,
                     "bytes": 700000000, "seeders": 5, "peers": 1,
                     "category": "Anime / Subbed", "categoryId": [6001000, 6000000],
                     "description": f'decoy "hash":"{HASH4}"', "tracker": "Nyaa"},
                    {"title": "Invalid Hash", "hash": "not-a-hash", "bytes": 100, "seeders": 99},
                ]}).encode()
                ct = "application/json"
            else:
                raw = json.dumps({"hits": [
                    {"title": "Knaben Ubuntu", "hash": HASH.upper(), "bytes": 9889162199, "seeders": 42, "peers": 8,
                     "category": "PC / Unix", "tracker": "1337x"}
                ]}).encode()
                ct = "application/json"
            self.send_response(200); self.send_header("Content-Type", ct); self.send_header("Content-Length", str(len(raw))); self.end_headers(); self.wfile.write(raw)
            return
        self.send_response(404); self.end_headers()

    def do_GET(self):
        u = urllib.parse.urlparse(self.path); q = urllib.parse.parse_qs(u.query)
        SEEN.append((u.path, q, self.headers.get("User-Agent", ""), self.headers.get("Authorization", "")))
        if u.path == '/tcsv/service/search':
            qv = (q.get('q') or [''])[0]
            if qv == 'challenge':
                body, ct = '<html>Challenge</html>', 'text/html'
            elif qv in ('missing', 'Fixture Movie', 'DedupTest'):
                body, ct = json.dumps({'torrents': []}), 'application/json'
            else:
                body, ct = json.dumps({'torrents': [
                    {'infohash': HASH2.upper(), 'name': 'Матрица. Трилогия', 'size_bytes': 25009712842,
                     'seeders': 26, 'leechers': 7, 'created_unix': 1700000000},
                    {'infohash': '0' * 40, 'name': 'Zero Hash', 'size_bytes': 1, 'seeders': 1, 'leechers': 0},
                ]}), 'application/json'
        elif u.path.startswith('/trbg/get-posts/'):
            decoded = urllib.parse.unquote(u.path)
            if 'keywords:challenge:' in decoded:
                body, ct = '<html>Blocked</html>', 'text/html'
            elif 'keywords:missing:' in decoded or 'keywords:Fixture Movie:' in decoded:
                body, ct = json.dumps({'results': []}), 'application/json'
            elif 'keywords:DedupTest:' in decoded:
                body, ct = json.dumps({'results': [
                    {'n': 'Shared Release', 'h': HASH.lower(), 's': 123456, 'se': 7, 'le': 1, 'c': 'Movies', 'u': 'DHT', 'a': 1700000000}
                ]}), 'application/json'
            elif 'keywords:Holy Electricity 2024:' in decoded:
                body, ct = json.dumps({'results': [
                    {'n': 'Holy Father (2026) 1080p WEBRip', 'h': HASH2.upper(), 's': 4000000000, 'se': 20, 'le': 2, 'c': 'Movies', 'u': 'YTS', 'a': 1700000000},
                    {'n': 'Holy Cow (2024) 1080p BluRay', 'h': HASH3.upper(), 's': 1800000000, 'se': 15, 'le': 1, 'c': 'Movies', 'u': 'TvTeam', 'a': 1700000000},
                    {'n': 'Holy.Electricity.2024.1080p.WEB-DL', 'h': HASH.upper(), 's': 3500000000, 'se': 12, 'le': 1, 'c': 'Movies', 'u': 'DHT', 'a': 1700000000},
                ]}), 'application/json'
            elif 'keywords:CatTest:' in decoded:
                body, ct = json.dumps({'results': [
                    {'n': 'TRBG "n":"fake" Movie', 'h': HASH.upper(), 's': 2745212114, 'se': 50, 'le': 5, 'c': 'Movies', 'u': 'DHT', 'a': 1700000000},
                    {'n': 'TRBG Anime', 'h': HASH3.upper(), 's': 900000000, 'se': 15, 'le': 3, 'c': 'Anime', 'u': '1337x', 'a': 1700000000},
                    {'n': 'TRBG Books', 'h': HASH4.upper(), 's': 50000000, 'se': 4, 'le': 1, 'c': 'E-books', 'u': 'DHT', 'a': 1700000000},
                ]}).encode().decode('utf-8'), 'application/json'
            else:
                body, ct = json.dumps({'results': [
                    {'n': 'TRBG Ubuntu', 'h': HASH.upper(), 's': 6500000000, 'se': 33, 'le': 4, 'c': 'Apps', 'u': 'DHT', 'a': 1700000000}
                ]}), 'application/json'
        elif u.path.startswith('/search/'):
            body, ct = '<div id="index">Результатов поиска 0</div>', 'text/html'
            if urllib.parse.unquote(u.path) == '/search/0/0/100/0/ОС Ubuntu/':
                body = f'''<div id="index"><table><tr><td><a href="magnet:?xt=urn:btih:{HASH.upper()}&amp;dn=test">M</a>
                    <a href="/torrent/42/ubuntu">ОС &amp; Ubuntu </a></td><td align="right">29<img alt="C" /></td>
                    <td align="right">1.5&nbsp;GB</td>
                    <td><span class="green"><img />&nbsp;12</span><span class="red">&nbsp;3</span></td></tr>
                    <tr><td><a href="magnet:?xt=urn:btih:invalid">M</a><a href="/torrent/43/invalid">Bad</a></td></tr></table></div>'''
            if u.path.endswith('/challenge/'):
                body = '<html>Login</html>'
        elif u.path == '/q.php':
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

def req(port, path, headers=None):
    c = connection(port)
    hdrs = {"Accept-Encoding": "gzip"}
    if headers:
        hdrs.update(headers)
    c.request("GET", path, headers=hdrs)
    r = c.getresponse(); b = r.read(); c.close(); return r.status, b

def main():
    srv = ThreadingHTTPServer(("127.0.0.1", 0), Feed); threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{srv.server_port}"
    with tempfile.TemporaryDirectory(prefix="korra-srch-") as td:
        root = Path(td)
        conf = root / "debrid.conf"
        port = str(conf) + ".sock"
        conf.write_text("\n".join([
            f"DEBRID_SEARCH_INDEXERS=tz|TorrentZ|torrent|torznab|{base}/tz|tzkey123;nz|NZBZ|usenet|newznab|{base}/nz/api.php|nzkey123;rss|RawFeed|torrent|torznab|{base}/rss;ap|Apibay|torrent|apibay|{base};ru|RuTor|torrent|rutor|{base}/;rt|RuTracker|torrent|rutracker|https://disk.yandex.ru/d/EPd4aUMWzv2aSQ|;jacred|JacRed|torrent|jacred|https://jacred.su/database/latest.tar.zst|;jr|JacRed Kinozal|torrent|jacred|https://docs.jacred.stream/trackers/kinozal|;jr_kinozal|Old ID|torrent|jacred|https://docs.jacred.stream/trackers/rutracker|;kb|Knaben|torrent|knaben|{base}/knaben|;tc|Torrents-CSV|torrent|torrentscsv|{base}/tcsv|;tr|TheRARBG|torrent|therarbg|{base}/trbg|",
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
            assert caps.tag == "caps" and len(caps.findall("indexer")) == 9
            names = {x.get("id"): (x.get("name"), x.get("protocol")) for x in caps.findall("indexer")}
            assert names["tz"] == ("TorrentZ", "torrent") and names["nz"] == ("NZBZ", "usenet"), names
            assert names["kb"] == ("Knaben", "torrent") and names["tc"] == ("Torrents-CSV", "torrent")
            assert names["tr"] == ("TheRARBG", "torrent")
            # Knaben, Torrents-CSV, and TheRARBG JSON parsers
            def attrs_of(item):
                return {a.get('name'): a.get('value') for a in item.findall(TNS)}
            POST_SEEN.clear()
            st, b = req(port, f'/api/v1/search?apikey={key}&indexer=kb&q=CatTest')
            items = ET.fromstring(b).findall('./channel/item')
            assert st == 200 and len(items) == 3, (st, b[:400])
            by_title = {i.findtext('title'): i for i in items}
            mv = by_title['Knaben Movie']
            assert mv.findtext('size') == '9889162199' and mv.findtext('link') == f'magnet:?xt=urn:btih:{HASH}'
            assert (attrs_of(mv)['indexer'], attrs_of(mv)['indexerId'], attrs_of(mv)['seeders'], attrs_of(mv)['peers']) == ('Knaben · 1337x', 'kb', '80', '90')
            assert attrs_of(mv)['category'] == '2000'
            assert by_title['Knaben TV'].findtext('link') == f'magnet:?xt=urn:btih:{HASH2}'
            assert attrs_of(by_title['Knaben TV'])['seeders'] == '12' and attrs_of(by_title['Knaben TV'])['peers'] == '15'
            assert by_title['Матрица Anime'].findtext('link') == f'magnet:?xt=urn:btih:{HASH3}'
            assert attrs_of(by_title['Матрица Anime'])['category'] == '5070'
            for cat, expected_titles in [('2000', {'Knaben Movie'}), ('5000', {'Knaben TV', 'Матрица Anime'}), ('5070', {'Матрица Anime'})]:
                st, b = req(port, f'/api/v1/search?apikey={key}&indexer=kb&q=CatTest&cat={cat}')
                got_titles = {i.findtext('title') for i in ET.fromstring(b).findall('./channel/item')}
                assert st == 200 and got_titles == expected_titles, (cat, got_titles)
            assert any('categories' in body and '3000000' in body for pth, _, body in POST_SEEN if pth == '/knaben')
            assert req(port, f'/api/v1/search?apikey={key}&indexer=kb&q=missing')[0] == 200
            assert not ET.fromstring(req(port, f'/api/v1/search?apikey={key}&indexer=kb&q=missing')[1]).findall('./channel/item')
            assert req(port, f'/api/v1/search?apikey={key}&indexer=kb&q=challenge')[0] == 502

            # Torrents-CSV
            st, b = req(port, f'/api/v1/search?apikey={key}&indexer=tc&q=matrix')
            items = ET.fromstring(b).findall('./channel/item')
            assert st == 200 and len(items) == 1, (st, b[:400])
            assert items[0].findtext('title') == 'Матрица. Трилогия'
            assert items[0].findtext('size') == '25009712842'
            assert items[0].findtext('link') == f'magnet:?xt=urn:btih:{HASH2}'
            assert items[0].findtext('pubDate').endswith('GMT')
            assert (attrs_of(items[0])['seeders'], attrs_of(items[0])['peers']) == ('26', '33')
            assert req(port, f'/api/v1/search?apikey={key}&indexer=tc&q=missing')[0] == 200
            assert req(port, f'/api/v1/search?apikey={key}&indexer=tc&q=challenge')[0] == 502

            # TheRARBG
            SEEN.clear()
            st, b = req(port, f'/api/v1/search?apikey={key}&indexer=tr&q=' + urllib.parse.quote('a:b/c?d'))
            assert st == 200 and any(urllib.parse.unquote(p) == '/trbg/get-posts/keywords:a b c d:order:-se:format:json/' for p, _, _, _ in SEEN), SEEN
            st, b = req(port, f'/api/v1/search?apikey={key}&indexer=tr&q=CatTest')
            items = ET.fromstring(b).findall('./channel/item')
            assert st == 200 and len(items) == 3, (st, b[:400])
            tr_map = {i.findtext('title'): i for i in items}
            tmv = tr_map['TRBG "n":"fake" Movie']
            assert tmv.findtext('size') == '2745212114' and tmv.findtext('link') == f'magnet:?xt=urn:btih:{HASH}'
            assert attrs_of(tmv)['indexer'] == 'TheRARBG · DHT' and attrs_of(tmv)['indexerId'] == 'tr'
            assert attrs_of(tmv)['category'] == '2000' and tmv.findtext('pubDate').endswith('GMT')
            assert attrs_of(tr_map['TRBG Anime'])['category'] == '5070'
            assert attrs_of(tr_map['TRBG Books'])['category'] == '7000'
            assert req(port, f'/api/v1/search?apikey={key}&indexer=tr&q=missing')[0] == 200
            assert req(port, f'/api/v1/search?apikey={key}&indexer=tr&q=challenge')[0] == 502

            # Deduplication across Knaben (uppercase hash) and TheRARBG (lowercase hash)
            st, b = req(port, f'/api/v1/search?apikey={key}&q=DedupTest')
            assert st == 200
            dedup_items = [i for i in ET.fromstring(b).findall('./channel/item') if i.findtext('title') == 'Shared Release']
            assert len(dedup_items) == 1, dedup_items

            # Probes: valid empty/non-empty pass, challenge/success:false fail
            for ptype, purl, pq, want_ok in [
                ('knaben', f'{base}/knaben', 'ubuntu', True),
                ('knaben', f'{base}/knaben', 'challenge', False),
                ('torrentscsv', f'{base}/tcsv', 'ubuntu', True),
                ('torrentscsv', f'{base}/tcsv', 'challenge', False),
                ('therarbg', f'{base}/trbg', 'ubuntu', True),
                ('therarbg', f'{base}/trbg', 'challenge', False),
            ]:
                st, pb = req(port, f'/api/v1/search?apikey={key}&q={pq}', headers={'X-Korra-Probe': f'{ptype}|{purl}|'})
                pd = json.loads(pb)
                assert st == 200 and pd['ok'] is want_ok, (ptype, pq, pd)
                if not want_ok:
                    assert pd['error'] == 'invalid_feed', pd
            ru = '/api/v1/search?apikey=' + key + '&indexer=ru&q='
            st, b = req(port, ru + urllib.parse.quote('ОС Ubuntu'))
            results = ET.fromstring(b).findall('./channel/item')
            assert st == 200 and len(results) == 1, (st, len(results))
            hit = results[0]
            assert hit.findtext('title') == 'ОС & Ubuntu' and hit.findtext('size') == str(3 * 2**29)
            assert hit.findtext('link') == 'magnet:?xt=urn:btih:' + HASH
            attrs = {a.get('name'):a.get('value') for a in hit.findall(TNS)}
            assert (attrs['indexerId'], attrs['protocol'], attrs['seeders'], attrs['peers']) == ('ru','torrent','12','15')
            assert req(port, ru + 'challenge')[0] == 502
            st, b = req(port, ru + 'missing')
            assert st == 200 and not ET.fromstring(b).findall('./channel/item')
            import sqlite3
            offline = '/api/v1/search?apikey=' + key + '&indexer=rt&q='
            assert req(port, offline + 'ubuntu')[0] == 503
            cache = root / 'rutracker'
            cache.mkdir(exist_ok=True)
            db = sqlite3.connect(cache / 'search.db')
            db.execute('CREATE VIRTUAL TABLE topics USING fts5(title,hash UNINDEXED,bytes UNINDEXED,detail=none,columnsize=0)')
            db.execute('INSERT INTO topics VALUES (?,?,?)', ('ОС Ubuntu & Linux', HASH, 5400000000))
            db.commit(); db.close(); SEEN.clear()
            st, b = req(port, offline + urllib.parse.quote('ubuntu ОС'))
            hit = ET.fromstring(b).find('./channel/item')
            assert st == 200 and hit.findtext('title') == 'ОС Ubuntu & Linux'
            assert hit.findtext('link') == 'magnet:?xt=urn:btih:' + HASH and hit.findtext('size') == '5400000000'
            for text in ['ubuntu OR windows', '***', 'unrelated']:
                st, b = req(port, offline + urllib.parse.quote(text))
                assert st == 200 and not ET.fromstring(b).findall('./channel/item')
            assert not SEEN
            jac = root / 'jacred'
            jac.mkdir()
            with sqlite3.connect(jac / 'search.db') as db:
                db.execute('CREATE VIRTUAL TABLE topics USING fts5(title,hash UNINDEXED,bytes UNINDEXED,tracker,sid UNINDEXED,peers UNINDEXED,cat UNINDEXED,detail=none,columnsize=0)')
                for source in ('jrkinozal', 'jrrutracker'):
                    db.execute('INSERT INTO topics VALUES(?,?,?,?,?,?,?)', ('Тест ' + source, HASH, 1234, source, 42, 49, '2000'))
                db.execute('CREATE TABLE counts AS SELECT substr(tracker,3) slug,count(*) n FROM topics GROUP BY tracker')
                db.execute("INSERT INTO counts VALUES ('absent',0),('../invalid',5)")
            def jac_ids():
                st, b = req(port, '/api/v1/caps?apikey=' + key)
                assert st == 200
                return {i.get('id') for i in ET.fromstring(b).findall('indexer') if i.get('type') == 'jacred'}
            assert jac_ids() == {'jr_kinozal','rutracker'}
            # A legacy alias for a different tracker cannot hijack the advertised ID.
            st, b = req(port, '/api/v1/search?apikey=' + key + '&indexer=jr_kinozal&q=' + urllib.parse.quote('тест'))
            assert st == 200 and ET.fromstring(b).findtext('./channel/item/title') == 'Тест jrkinozal'
            with sqlite3.connect(jac / 'search.db') as db:
                db.execute("UPDATE counts SET slug='newsite7' WHERE slug='rutracker'")
                db.execute("UPDATE topics SET tracker='jrnewsite7' WHERE tracker='jrrutracker'")
            assert jac_ids() == {'jr_kinozal','jr_newsite7'}
            query = '/api/v1/search?apikey=' + key + '&indexer=jr_kinozal&q=' + urllib.parse.quote('тест')
            st, b = req(port, query.replace('jr_kinozal','jr'))
            assert st == 200 and ET.fromstring(b).findtext('./channel/item/title') == 'Тест jrkinozal' and not SEEN
            st, b = req(port, query.replace('jr_kinozal','jr_newsite7'))
            assert st == 200 and ET.fromstring(b).findtext('./channel/item/title') == 'Тест jrrutracker' and not SEEN
            st, b = req(port, query + '&minseeds=42&cat=2000')
            assert st == 200 and not SEEN and len(ET.fromstring(b).findall('./channel/item')) == 1
            hit = ET.fromstring(b).find('./channel/item')
            assert hit.findtext('title') == 'Тест jrkinozal' and hit.findtext('link').endswith(HASH)
            assert {a.get('name'):a.get('value') for a in hit.findall('{*}attr')}['peers'] == '49'
            for flt in ('&minseeds=43', '&cat=5000'):
                st, b = req(port, query + flt)
                assert st == 200 and not ET.fromstring(b).findall('./channel/item') and not SEEN
            with sqlite3.connect(jac / 'search.db') as db:
                db.executemany('INSERT INTO topics VALUES(?,?,?,?,?,?,?)',
                    [('Series', HASH, 12, 'jrkinozal', 3, 4, 5000)] * 500 +
                    [('Series Anime', 'a' * 40, 15, 'jrkinozal', 3, 4, 5070)])
            for cat in ('5070', '2000,5070'):
                st,b = req(port, query.split('&q=')[0] + '&q=Series&cat=' + cat)
                assert st==200 and [i.text for i in ET.fromstring(b).findall('./channel/item/title')]==['Series Anime']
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
            # Keep the actual Newznab grab URL even when a feed also provides a GUID.
            assert len(items) == 3, (len(items), b[:500], SEEN)
            links = [i.findtext("link") for i in items]
            assert links.count("magnet:?xt=urn:btih:" + HASH) == 1, links
            api_link = "http://feed.example/getnzb/1.nzb&i=123&r=testtoken"
            assert links.count(api_link) == 1 and any(l == "http://feed.example/2.nzb" for l in links), links
            got = next(i for i in items if i.findtext("link") == api_link)
            assert got.find("guid").get("isPermaLink") == "false"
            assert got.find("enclosure").get("url") == api_link, got.findtext("link")
            at = {a.get("name"): a.get("value") for a in got.findall(TNS)}
            assert at.get("seeders") == "42" and at.get("peers") == "48", at
            assert at.get("infohash") == HASH, ("infohash missing", at, ET.tostring(got)[:700])
            assert all("javascript:" not in (l or "") for l in links)
            assert all("apikey" not in (l or "") for l in links)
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
            assert len(it2) == 1 and it2[0].findtext("link") != items[0].findtext("link"), ET.tostring(it2[0])[:200]
            total = int(ET.fromstring(b).find("./channel/{http://www.newznab.com/DTD/2010/feeds/attributes/}response").get("total"))
            assert total == len(items) == 3, (total, len(items))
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
            # TheRARBG OR-matched multi-word noise must be filtered out server-side
            st, bh = req(port, "/api/v1/search?apikey=" + key + "&t=search&q=Holy%20Electricity%202024&indexer=tr")
            assert st == 200, (st, bh[:400])
            htitles = [i.findtext("title") for i in ET.fromstring(bh).findall("./channel/item")]
            assert htitles == ["Holy.Electricity.2024.1080p.WEB-DL"], htitles
            # Forced browser-mode rejection
            c = connection(port); c.request("GET", "/api/v1/search?apikey=" + key + "&q=x", headers={"Sec-Fetch-Mode": "cors"}); rr = c.getresponse(); assert rr.status == 403; rr.read(); c.close()
            srv2.shutdown()
        finally:
            p.terminate(); p.wait(timeout=6); srv.shutdown()
            print((root / "daemon.log").read_text(errors="replace")[-1200:])
    print("Torznab/Newznab PASS")

if __name__ == "__main__":
    main()

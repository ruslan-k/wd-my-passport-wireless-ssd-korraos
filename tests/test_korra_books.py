#!/usr/bin/env python3
"""
End-to-end automated test suite for KorraOS Native Books Library,
OPDS 1.2 Catalog, and KOReader Progress Sync Server (korra-webd + korra_books.c).
"""

import base64
import hashlib
import http.client
import io
import json
import os
import shutil
import socket
import struct
import subprocess
import tarfile
import tempfile
import time
import urllib.parse
import xml.etree.ElementTree as ET
import zipfile

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WEBD = os.path.join(REPO, "src", "korra-webd", "korra-webd")
WEBUI = os.path.join(REPO, "webui")

# Valid minimal 1x1 PNG & JPEG headers (>= 64 bytes so cover validator accepts them)
FAKE_PNG = b"\x89PNG\r\n\x1a\n" + b"\x00\x00\x00\rIHDR" + b"\x00" * 80
FAKE_JPG = b"\xFF\xD8\xFF\xE0\x00\x10JFIF\x00\x01\x01\x00\x00\x01\x00\x01\x00\x00" + b"\xAB" * 80 + b"\xFF\xD9"


def make_epub(path: str, title: str, author: str, series: str):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("mimetype", "application/epub+zip", compress_type=zipfile.ZIP_STORED)
        zf.writestr(
            "META-INF/container.xml",
            '<?xml version="1.0"?><container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">'
            '<rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles>'
            "</container>",
        )
        zf.writestr(
            "OEBPS/content.opf",
            f'<?xml version="1.0" encoding="utf-8"?>'
            f'<package xmlns="http://www.idpf.org/2007/opf" version="3.0">'
            f'<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">'
            f"<dc:title>{title}</dc:title>"
            f"<dc:creator>{author}</dc:creator>"
            f"<dc:language>en</dc:language>"
            f'<meta name="calibre:series" content="{series}"/>'
            f'<meta name="cover" content="cov-img"/>'
            f"</metadata>"
            f"<manifest>"
            f'<item id="cov-img" href="images/cover.png" media-type="image/png" properties="cover-image"/>'
            f'<item id="ch1" href="Text/ch1.xhtml" media-type="application/xhtml+xml"/>'
            f'<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>'
            f"</manifest>"
            f'<spine toc="ncx"><itemref idref="ch1"/></spine>'
            f"</package>",
        )
        zf.writestr(
            "OEBPS/toc.ncx",
            '<?xml version="1.0" encoding="utf-8"?>'
            '<ncx><navMap><navPoint id="np1"><navLabel><text>Chapter One</text></navLabel>'
            '<content src="Text/ch1.xhtml"/></navPoint></navMap></ncx>',
        )
        zf.writestr(
            "OEBPS/Text/ch1.xhtml",
            '<?xml version="1.0" encoding="utf-8"?><html xmlns="http://www.w3.org/1999/xhtml">'
            '<body><h1>Chapter One</h1><p>Arrakis desert planet.</p><img src="../images/cover.png"/></body></html>',
        )
        zf.writestr("OEBPS/images/cover.png", FAKE_PNG)


def make_cbz(path: str):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("__MACOSX/._page1.png", b"junk")
        zf.writestr("page10.jpg", FAKE_JPG)
        zf.writestr("page2.jpg", FAKE_JPG)
        zf.writestr("page1.png", FAKE_PNG)


def make_fb2_cp1251_zip(path: str, title: str, first: str, last: str):
    xml = (
        '<?xml version="1.0" encoding="windows-1251"?>'
        '<FictionBook xmlns="http://www.gribuser.ru/xml/fictionbook/2.0">'
        "<description><title-info>"
        f"<author><first-name>{first}</first-name><last-name>{last}</last-name></author>"
        f"<book-title>{title}</book-title><lang>ru</lang>"
        "</title-info></description>"
        "<body><section><title><p>Глава 1</p></title><p>Привет, Корра!</p></section></body>"
        "</FictionBook>"
    ).encode("cp1251")
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("book.fb2", xml)


def make_mobi(path: str, title: str, author: str, html_bytes: bytes, encrypted: bool = False):
    t_bytes = title.encode("utf-8")
    a_bytes = author.encode("utf-8")
    exth_recs = [
        struct.pack(">II", 100, 8 + len(a_bytes)) + a_bytes,
        struct.pack(">II", 503, 8 + len(t_bytes)) + t_bytes,
        struct.pack(">II", 201, 12) + struct.pack(">I", 0),
    ]
    exth_body = b"".join(exth_recs)
    exth = b"EXTH" + struct.pack(">II", 12 + len(exth_body), len(exth_recs)) + exth_body

    rec1 = html_bytes
    comp_type = 1
    if not encrypted and b" World" in html_bytes:
        comp_type = 2
        idx = html_bytes.index(b" World")
        rec1 = html_bytes[:idx] + bytes([0x80 | ord("W")]) + html_bytes[idx + 2:]

    palmdoc = struct.pack(">HHIHHH", comp_type, 0, len(html_bytes), 1, 4096, 2 if encrypted else 0) + b"\x00\x00"
    mobi_hdr = bytearray(232)
    mobi_hdr[0:4] = b"MOBI"
    struct.pack_into(">I", mobi_hdr, 4, 232)
    struct.pack_into(">I", mobi_hdr, 12, 65001)
    struct.pack_into(">I", mobi_hdr, 92, 2)
    struct.pack_into(">I", mobi_hdr, 112, 0x40)
    rec0 = palmdoc + bytes(mobi_hdr) + exth
    rec2 = FAKE_PNG

    recs = [rec0, rec1, rec2]
    pdb = bytearray(78)
    pdb[0:10] = b"KorraMobi\x00"
    pdb[60:68] = b"BOOKMOBI"
    struct.pack_into(">H", pdb, 76, len(recs))
    off = 78 + len(recs) * 8
    tbl = bytearray()
    for i, r in enumerate(recs):
        tbl += struct.pack(">IB3s", off, 0, bytes([0, 0, i]))
        off += len(r)
    with open(path, "wb") as f:
        f.write(pdb + tbl + b"".join(recs))


def make_fb2(path: str, title: str, first: str, last: str, series: str):
    b64 = base64.b64encode(FAKE_JPG).decode("ascii")
    xml = (
        '<?xml version="1.0" encoding="utf-8"?>'
        '<FictionBook xmlns="http://www.gribuser.ru/xml/fictionbook/2.0" xmlns:l="http://www.w3.org/1999/xlink">'
        "<description><title-info>"
        f"<author><first-name>{first}</first-name><last-name>{last}</last-name></author>"
        f"<book-title>{title}</book-title>"
        f'<sequence name="{series}" number="1"/>'
        "<lang>ru</lang>"
        '<coverpage><image l:href="#cover.jpg"/></coverpage>'
        "</title-info></description>"
        "<body><section><p>Hello KorraOS</p></section></body>"
        f'<binary id="cover.jpg" content-type="image/jpeg">{b64}</binary>'
        "</FictionBook>"
    )
    with open(path, "w", encoding="utf-8") as f:
        f.write(xml)


def make_pdf(path: str, title: str, author: str):
    data = (
        f"%PDF-1.4\n1 0 obj\n<< /Title ({title}) /Author ({author}) >>\nendobj\n"
        f"trailer\n<< /Root 1 0 R >>\n%%EOF\n"
    ).encode("utf-8")
    with open(path, "wb") as f:
        f.write(data)


def req(port: int, method: str, path: str, body=None, headers=None):
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    hdrs = dict(headers or {})
    if isinstance(body, (dict, list)):
        body = json.dumps(body).encode("utf-8")
        hdrs.setdefault("Content-Type", "application/json")
    elif isinstance(body, str):
        body = body.encode("utf-8")
    c.request(method, path, body=body, headers=hdrs)
    r = c.getresponse()
    data = r.read()
    res_hdrs = {k.lower(): v for k, v in r.getheaders()}
    c.close()
    return r.status, res_hdrs, data


def main():
    assert os.path.exists(WEBD), f"Missing binary: {WEBD}"
    tmpd = tempfile.mkdtemp(prefix="korra_books_test_")
    try:
        data_root = os.path.join(tmpd, "data")
        cfg_dir = os.path.join(tmpd, "cfg")
        books_dir = os.path.join(data_root, "Books")
        os.makedirs(books_dir, exist_ok=True)
        os.makedirs(cfg_dir, exist_ok=True)

        epub_path = os.path.join(books_dir, "Dune.epub")
        make_epub(epub_path, "Dune &amp; Messiah", "Frank Herbert", "Dune Chronicles")
        epub_sha = hashlib.sha256(open(epub_path, "rb").read()).hexdigest()

        fb2_path = os.path.join(books_dir, "Пикник.fb2")
        make_fb2(fb2_path, "Пикник на обочине", "Аркадий", "Стругацкий", "Мир Полудня")

        pdf_path = os.path.join(books_dir, "C_Programming.pdf")
        make_pdf(pdf_path, "Embedded C Guide", "Korra Author")

        # Hidden files & symlinks MUST be excluded
        make_epub(os.path.join(books_dir, ".hidden.epub"), "Secret", "Nobody", "")
        os.symlink("/etc/passwd", os.path.join(books_dir, "evil.epub"))

        s = socket.socket()
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
        s.close()

        # Stub unrar on PATH that mirrors UNRAR 6.24: -idq silences `lb` output.
        bin_dir = os.path.join(tmpd, "bin")
        os.makedirs(bin_dir, exist_ok=True)
        unrar_stub = os.path.join(bin_dir, "unrar")
        with open(unrar_stub, "w", encoding="utf-8") as uf:
            uf.write(
                "#!/usr/bin/env python3\n"
                "import sys\n"
                "args = sys.argv[1:]\n"
                "if not args:\n"
                "    sys.exit(1)\n"
                "if args[0] == 'lb':\n"
                "    if '-idq' in args:\n"
                "        sys.exit(0)\n"
                "    sys.stdout.write('Issue/page2.jpg\\nIssue/page10.jpg\\nIssue/page1.png\\n')\n"
                "    sys.exit(0)\n"
                "if args[0] == 'p':\n"
                "    want = args[-1]\n"
                f"    data = {FAKE_PNG!r} if want.endswith('.png') else {FAKE_JPG!r}\n"
                "    if want.endswith('.png'): data = data.ljust(8 * 1024 * 1024, b'x')\n"
                "    sys.stdout.buffer.write(data)\n"
                "    sys.exit(0)\n"
                "sys.exit(2)\n"
            )
        os.chmod(unrar_stub, 0o755)
        webd_env = os.environ.copy()
        webd_env["PATH"] = bin_dir + os.pathsep + webd_env.get("PATH", "")

        proc = subprocess.Popen(
            [WEBD, "--port", str(port), "--tls-port", "0", "--web-root", WEBUI, "--data-root", data_root, "--cfg-dir", cfg_dir],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=webd_env,
        )
        try:
            # Wait for server + initial auto-scan
            cookie = None
            for _ in range(40):
                try:
                    st, hdrs, body = req(port, "POST", "/api/auth/login", {"username": "admin", "password": "korra"})
                    if st == 200:
                        cookie = hdrs["set-cookie"].split(";")[0]
                        break
                except Exception:
                    pass
                time.sleep(0.1)
            assert cookie, "Login failed"

            # Wait for initial scan to finish indexing 3 books
            bst = None
            for _ in range(40):
                st, _, body = req(port, "GET", "/api/books/status", headers={"Cookie": cookie})
                assert st == 200
                bst = json.loads(body)
                if not bst["scanning"] and bst["total_books"] == 3:
                    break
                time.sleep(0.1)
            assert bst and bst["total_books"] == 3 and bst["total_authors"] == 3, bst
            assert bst["formats"]["epub"] == 1 and bst["formats"]["fb2"] == 1 and bst["formats"]["pdf"] == 1, bst
            print("1. Auto-scan EPUB/FB2/PDF + exclude hidden/symlink: PASS")

            # 2. List, search, format filter, covers, download SHA-256
            st, _, body = req(port, "GET", "/api/books/list", headers={"Cookie": cookie})
            assert st == 200
            bl = json.loads(body)
            by_fmt = {b["fmt"]: b for b in bl["books"]}
            assert by_fmt["epub"]["title"] == "Dune & Messiah" and by_fmt["epub"]["author"] == "Frank Herbert"
            assert by_fmt["epub"]["series"] == "Dune Chronicles" and by_fmt["epub"]["has_cover"] is True
            assert by_fmt["fb2"]["title"] == "Пикник на обочине" and by_fmt["fb2"]["author"] == "Аркадий Стругацкий"
            assert by_fmt["fb2"]["has_cover"] is True
            assert by_fmt["pdf"]["title"] == "Embedded C Guide" and by_fmt["pdf"]["author"] == "Korra Author"

            # Search Cyrillic + format filter
            st, _, body = req(port, "GET", "/api/books/list?q=" + urllib.parse.quote("Стругацкий"), headers={"Cookie": cookie})
            assert len(json.loads(body)["books"]) == 1
            st, _, body = req(port, "GET", "/api/books/list?fmt=pdf", headers={"Cookie": cookie})
            assert len(json.loads(body)["books"]) == 1

            # Covers
            st, hdrs, cov1 = req(port, "GET", f"/api/books/cover?id={by_fmt['epub']['id']}", headers={"Cookie": cookie})
            assert st == 200 and hdrs["content-type"] == "image/png" and cov1 == FAKE_PNG
            st, hdrs, cov2 = req(port, "GET", f"/api/books/cover?id={by_fmt['fb2']['id']}", headers={"Cookie": cookie})
            assert st == 200 and hdrs["content-type"] == "image/jpeg" and cov2 == FAKE_JPG

            # Download + SHA-256
            st, hdrs, dl_bytes = req(port, "GET", f"/api/books/download?id={by_fmt['epub']['id']}", headers={"Cookie": cookie})
            assert st == 200 and hdrs["content-type"] == "application/epub+zip"
            assert hashlib.sha256(dl_bytes).hexdigest() == epub_sha
            print("2. Metadata, Cyrillic search, PNG/JPEG covers & EPUB download SHA-256: PASS")

            # 3. OPDS 1.2 Catalog + HTTP Basic Auth
            st, hdrs, _ = req(port, "GET", "/opds")
            assert st == 401 and "basic" in hdrs.get("www-authenticate", "").lower(), (st, hdrs)

            basic = "Basic " + base64.b64encode(b"admin:korra").decode("ascii")
            for opds_url in ["/opds", "/opds/opensearch.xml", "/opds/all", "/opds/recent",
                             "/opds/authors", "/opds/formats", "/opds/format?ext=epub",
                             "/opds/search?q=Dune", "/opds/author?name=" + urllib.parse.quote("Frank Herbert")]:
                st, _, xml_body = req(port, "GET", opds_url, headers={"Authorization": basic})
                assert st == 200, (opds_url, st)
                ET.fromstring(xml_body)  # Must be strictly valid XML!

            # OPDS Basic Auth book download + cover
            st, _, dl_basic = req(port, "GET", f"/api/books/download?id={by_fmt['epub']['id']}", headers={"Authorization": basic})
            assert st == 200 and hashlib.sha256(dl_basic).hexdigest() == epub_sha
            st, _, cov_basic = req(port, "GET", f"/api/books/cover?id={by_fmt['epub']['id']}", headers={"Authorization": basic})
            assert st == 200 and cov_basic == FAKE_PNG
            print("3. OPDS 1.2 Atom XML feeds + OpenSearch + HTTP Basic Auth download/cover: PASS")

            # 4. KOReader Progress Sync API (/koreader/*)
            pw_md5 = hashlib.md5(b"readerpass").hexdigest()
            st, _, body = req(port, "POST", "/koreader/users/create", {"username": "reader1", "password": pw_md5})
            assert st == 201 and json.loads(body)["username"] == "reader1", (st, body)
            st, _, _ = req(port, "POST", "/koreader/users/create", {"username": "reader1", "password": pw_md5})
            assert st == 402, st

            st, _, _ = req(port, "GET", "/koreader/users/auth", headers={"x-auth-user": "reader1", "x-auth-key": "wrong"})
            assert st == 401
            ks_hdr = {"x-auth-user": "reader1", "x-auth-key": pw_md5}
            st, _, body = req(port, "GET", "/koreader/users/auth", headers=ks_hdr)
            assert st == 200 and json.loads(body)["authorized"] == "OK"

            doc_hash = "d41d8cd98f00b204e9800998ecf8427e"
            st, _, body = req(port, "PUT", "/koreader/syncs/progress", {
                "document": doc_hash,
                "progress": "/body/DocFragment[3]/body/p[12].0",
                "percentage": 0.425,
                "device": "Kobo Clara",
                "device_id": "dev-01",
            }, headers=ks_hdr)
            assert st == 200 and json.loads(body)["document"] == doc_hash, (st, body)

            st, _, body = req(port, "GET", f"/koreader/syncs/progress/{doc_hash}", headers=ks_hdr)
            assert st == 200
            pr = json.loads(body)
            assert pr["progress"] == "/body/DocFragment[3]/body/p[12].0" and abs(pr["percentage"] - 0.425) < 1e-4, pr

            # Verify kosync_users.conf is 0600, hashed ($6$), and excluded from /api/system/backup
            ks_conf = os.path.join(cfg_dir, "books", "kosync_users.conf")
            assert (os.stat(ks_conf).st_mode & 0o777) == 0o600
            ks_txt = open(ks_conf).read()
            assert "$6$" in ks_txt and pw_md5 not in ks_txt
            st, _, bak = req(port, "GET", "/api/system/backup", headers={"Cookie": cookie})
            assert st == 200
            with tarfile.open(fileobj=io.BytesIO(bak), mode="r:gz") as tf:
                names = tf.getnames()
            assert not any("kosync_users" in n for n in names), names
            print("4. KOReader Sync API (create/auth/PUT/GET + 0600 SHA-512 + backup excluded): PASS")

            # 5. Upload new book + delete book
            up_epub = os.path.join(tmpd, "UploadTest.epub")
            make_epub(up_epub, "Uploaded Novel", "Jane Doe", "")
            raw_up = open(up_epub, "rb").read()
            st, _, body = req(port, "POST", "/api/books/upload?name=UploadTest.epub", body=raw_up, headers={"Cookie": cookie})
            assert st == 200 and json.loads(body)["ok"] is True
            new_id = None
            for _ in range(40):
                st, _, body = req(port, "GET", "/api/books/list?q=Uploaded", headers={"Cookie": cookie})
                items = json.loads(body)["books"]
                if items:
                    new_id = items[0]["id"]
                    break
                time.sleep(0.1)
            assert new_id, "Uploaded book not indexed"
            st, _, body = req(port, "POST", "/api/books/delete", {"id": new_id}, headers={"Cookie": cookie})
            assert st == 200 and json.loads(body)["ok"] is True
            print("5. Book upload + auto-rescan + delete: PASS")

            # 6. Zero-idle inotify auto-rescan on external create/delete + incremental cache hit
            auto_dir = os.path.join(books_dir, "AutoShelf")
            os.makedirs(auto_dir, exist_ok=True)
            auto_epub = os.path.join(auto_dir, "AutoBook.epub")
            make_epub(auto_epub, "Inotify Chronicle", "Auto Author", "")
            found_b = False
            for _ in range(30):
                time.sleep(0.25)
                st, _, body = req(port, "GET", "/api/books/list?q=Inotify", headers={"Cookie": cookie})
                if st == 200 and len(json.loads(body)["books"]) == 1:
                    found_b = True
                    break
            assert found_b, "Books inotify failed to auto-index externally created EPUB"
            os.unlink(auto_epub)
            removed_b = False
            for _ in range(30):
                time.sleep(0.25)
                st, _, body = req(port, "GET", "/api/books/list?q=Inotify", headers={"Cookie": cookie})
                if st == 200 and len(json.loads(body)["books"]) == 0:
                    removed_b = True
                    break
            assert removed_b, "Books inotify failed to auto-remove externally deleted EPUB"
            # Existing unchanged books must remain intact (incremental cache hit)
            st, _, body = req(port, "GET", "/api/books/list?q=Dune", headers={"Cookie": cookie})
            assert st == 200 and len(json.loads(body)["books"]) == 1
            print("6. Books inotify auto-rescan (create + delete) & incremental cache hit: PASS")

            # 7. Hierarchical folder browsing (recursive counts, 1-book folder card, subdirs, traversal guard)
            os.makedirs(os.path.join(books_dir, "SciFi", "SeriesA"), exist_ok=True)
            os.makedirs(os.path.join(books_dir, "SoloFolder"), exist_ok=True)
            os.makedirs(os.path.join(books_dir, "OneBookFolder"), exist_ok=True)
            make_epub(os.path.join(books_dir, "SciFi", "SeriesA", "Book1.epub"), "Series Book 1", "Author S", "SeriesA")
            make_fb2_cp1251_zip(os.path.join(books_dir, "SciFi", "SeriesA", "Book2.fb2.zip"), "Мастер и Маргарита", "Михаил", "Булгаков")
            make_pdf(os.path.join(books_dir, "SciFi", "Standalone.pdf"), "SciFi Standalone", "Author P")
            make_cbz(os.path.join(books_dir, "SoloFolder", "Comic1.cbz"))
            make_cbz(os.path.join(books_dir, "SoloFolder", "ComicZip.cbr"))
            make_pdf(os.path.join(books_dir, "OneBookFolder", "Single.pdf"), "Single Folder Book", "Solo Author")
            make_mobi(os.path.join(books_dir, "MobiNovel.mobi"), "Kindle Test", "Mobi Author",
                      b'<html><body><h1>Hi</h1><p>Hello World!</p><img recindex="00001"/></body></html>')
            make_mobi(os.path.join(books_dir, "MobiDrm.mobi"), "Locked Book", "DRM Author",
                      b"<html><body>Secret</body></html>", encrypted=True)

            st, _, _ = req(port, "POST", "/api/books/rescan", {}, headers={"Cookie": cookie})
            assert st == 200
            for _ in range(50):
                st, _, body = req(port, "GET", "/api/books/status", headers={"Cookie": cookie})
                bst = json.loads(body)
                if not bst["scanning"] and bst["total_books"] == 11:
                    break
                time.sleep(0.1)
            assert bst["total_books"] == 11, bst
            assert bst["formats"]["cbz"] == 1 and bst["formats"]["cbr"] == 1 and bst["formats"]["mobi"] == 2, bst

            st, _, body = req(port, "GET", "/api/books/browse", headers={"Cookie": cookie})
            assert st == 200
            br_root = json.loads(body)
            fmap = {f["name"]: f for f in br_root["folders"]}
            assert "SciFi" in fmap and fmap["SciFi"]["book_count"] == 3 and fmap["SciFi"]["has_subdirs"] is True, fmap
            assert "SoloFolder" in fmap and fmap["SoloFolder"]["book_count"] == 2, fmap
            assert "OneBookFolder" in fmap and fmap["OneBookFolder"]["book_count"] == 1, fmap
            assert fmap["SciFi"]["cover_book_id"], fmap["SciFi"]

            # Navigate into SciFi -> shows child folder SeriesA (2 books) + direct Standalone.pdf
            st, _, body = req(port, "GET", "/api/books/browse?dir=SciFi", headers={"Cookie": cookie})
            assert st == 200
            br_scifi = json.loads(body)
            assert len(br_scifi["folders"]) == 1 and br_scifi["folders"][0]["name"] == "SeriesA"
            assert br_scifi["folders"][0]["book_count"] == 2
            assert len(br_scifi["books"]) == 1 and br_scifi["books"][0]["title"] == "SciFi Standalone"

            # Navigate into SciFi/SeriesA -> shows direct books
            st, _, body = req(port, "GET", "/api/books/browse?dir=SciFi/SeriesA", headers={"Cookie": cookie})
            assert st == 200
            br_ser = json.loads(body)
            assert len(br_ser["folders"]) == 0 and len(br_ser["books"]) == 2
            ser_by_fmt = {b["fmt"]: b for b in br_ser["books"]}
            assert ser_by_fmt["fb2"]["title"] == "Мастер и Маргарита", ser_by_fmt["fb2"]

            # Path traversal rejected
            st, _, _ = req(port, "GET", "/api/books/browse?dir=../etc", headers={"Cookie": cookie})
            assert st == 400
            print("7. Hierarchical folder browsing (recursive counts, 1-book folder, CP1251/CBR/MOBI scan): PASS")

            # 8. Reading progress persistence + folder aggregate + all_finished + backup inclusion
            b1_id = ser_by_fmt["epub"]["id"]
            b2_id = ser_by_fmt["fb2"]["id"]
            b3_id = br_scifi["books"][0]["id"]
            st, _, body = req(port, "POST", "/api/books/progress",
                              {"id": b1_id, "pct": 0.5, "chapter": 1, "pos": 0.4}, headers={"Cookie": cookie})
            assert st == 200 and abs(json.loads(body)["progress"]["pct"] - 0.5) < 1e-3
            st, _, body = req(port, "POST", "/api/books/progress",
                              {"id": b2_id, "pct": 1.0, "finished": True}, headers={"Cookie": cookie})
            assert st == 200 and json.loads(body)["progress"]["finished"] is True

            # SeriesA should now be 75% (0.5 + 1.0)/2, finished_count=1, all_finished=False
            st, _, body = req(port, "GET", "/api/books/browse?dir=SciFi", headers={"Cookie": cookie})
            ser_f = json.loads(body)["folders"][0]
            assert ser_f["progress_pct"] == 75 and ser_f["finished_count"] == 1 and ser_f["all_finished"] is False, ser_f

            # Finish Book1 and Standalone.pdf -> both SeriesA and root SciFi become all_finished=True (100%)
            req(port, "POST", "/api/books/progress", {"id": b1_id, "pct": 0.99}, headers={"Cookie": cookie})
            req(port, "POST", "/api/books/progress", {"id": b3_id, "pct": 1.0, "finished": True}, headers={"Cookie": cookie})
            st, _, body = req(port, "GET", "/api/books/browse", headers={"Cookie": cookie})
            scifi_f = {f["name"]: f for f in json.loads(body)["folders"]}["SciFi"]
            assert scifi_f["all_finished"] is True and scifi_f["progress_pct"] == 100 and scifi_f["finished_count"] == 3, scifi_f

            # Verify progress.json is 0600 and included in config backup
            prog_file = os.path.join(cfg_dir, "books", "progress.json")
            assert (os.stat(prog_file).st_mode & 0o777) == 0o600
            st, _, bak2 = req(port, "GET", "/api/system/backup", headers={"Cookie": cookie})
            assert st == 200
            with tarfile.open(fileobj=io.BytesIO(bak2), mode="r:gz") as tf:
                assert any("progress.json" in n for n in tf.getnames()), tf.getnames()

            # Reset clears progress & all_finished
            st, _, body = req(port, "POST", "/api/books/progress", {"id": b1_id, "reset": True}, headers={"Cookie": cookie})
            assert st == 200 and json.loads(body)["progress"] is None
            st, _, body = req(port, "GET", "/api/books/browse", headers={"Cookie": cookie})
            scifi_f = {f["name"]: f for f in json.loads(body)["folders"]}["SciFi"]
            assert scifi_f["all_finished"] is False and scifi_f["finished_count"] == 2, scifi_f
            print("8. Reading progress API, folder aggregate progress, all_finished & backup: PASS")

            # 9. EPUB reader endpoints + traversal rejection + sandbox CSP
            st, _, body = req(port, "GET", f"/api/books/epub/meta?id={b1_id}", headers={"Cookie": cookie})
            assert st == 200
            emeta = json.loads(body)
            assert len(emeta["chapters"]) == 1 and emeta["chapters"][0]["path"] == "OEBPS/Text/ch1.xhtml", emeta
            assert emeta["toc"][0]["title"] == "Chapter One" and emeta["toc"][0]["chapter"] == 0, emeta
            st, ehdrs, ebody = req(port, "GET", f"/api/books/epub/asset?id={b1_id}&path=OEBPS/Text/ch1.xhtml", headers={"Cookie": cookie})
            assert st == 200 and b"Arrakis desert planet" in ebody
            assert "sandbox" in ehdrs.get("content-security-policy", ""), ehdrs
            st, _, _ = req(port, "GET", f"/api/books/epub/asset?id={b1_id}&path=../etc/passwd", headers={"Cookie": cookie})
            assert st == 404
            print("9. EPUB reader meta, sandboxed chapter asset & traversal guard: PASS")

            # 10. FB2.zip CP1251 -> UTF-8 reader content endpoint
            st, fhdrs, fbody = req(port, "GET", f"/api/books/fb2/content?id={b2_id}", headers={"Cookie": cookie})
            assert st == 200 and "Привет, Корра!" in fbody.decode("utf-8") and 'encoding="utf-8"' in fbody.decode("utf-8")
            assert "sandbox" in fhdrs.get("content-security-policy", "")
            print("10. FB2.zip Windows-1251 -> UTF-8 reader transcoding: PASS")

            # 11. CBZ & CBR comic page list (natural sort + __MACOSX filtered) + page fetch
            st, _, body = req(port, "GET", "/api/books/browse?dir=SoloFolder", headers={"Cookie": cookie})
            solo_by_fmt = {b["fmt"]: b for b in json.loads(body)["books"]}
            for cfmt in ("cbz", "cbr"):
                cid = solo_by_fmt[cfmt]["id"]
                st, _, body = req(port, "GET", f"/api/books/comic/pages?id={cid}", headers={"Cookie": cookie})
                assert st == 200
                pgs = json.loads(body)["pages"]
                assert pgs == ["page1.png", "page2.jpg", "page10.jpg"], (cfmt, pgs)
                st, chdrs, cdata = req(port, "GET", f"/api/books/comic/page?id={cid}&idx=0", headers={"Cookie": cookie})
                assert st == 200 and chdrs["content-type"] == "image/png" and cdata == FAKE_PNG
            print("11. CBZ & CBR comic natural-sorted page listing & image extraction: PASS")

            # 12. MOBI PalmDOC LZ77 decompression, embedded image, DRM rejection & PDF inline Range streaming
            root_books = {b["title"]: b for b in br_root["books"]}
            mobi_id = root_books["Kindle Test"]["id"]
            drm_id = root_books["Locked Book"]["id"]
            assert root_books["Kindle Test"]["author"] == "Mobi Author" and root_books["Kindle Test"]["has_cover"] is True
            st, mhdrs, mbody = req(port, "GET", f"/api/books/mobi/content?id={mobi_id}", headers={"Cookie": cookie})
            assert st == 200 and b"Hello World!" in mbody and "sandbox" in mhdrs.get("content-security-policy", ""), (st, mbody)
            st, mihdrs, midata = req(port, "GET", f"/api/books/mobi/image?id={mobi_id}&idx=1", headers={"Cookie": cookie})
            assert st == 200 and mihdrs["content-type"] == "image/png" and midata == FAKE_PNG
            st, _, drm_body = req(port, "GET", f"/api/books/mobi/content?id={drm_id}", headers={"Cookie": cookie})
            assert st == 422 and json.loads(drm_body)["error"] == "drm_protected", (st, drm_body)

            # PDF inline + Range streaming (for PDF.js)
            st, phdrs, pdata = req(port, "GET", f"/api/books/download?id={b3_id}&inline=1",
                                   headers={"Cookie": cookie, "Range": "bytes=0-7"})
            assert st == 206 and pdata == b"%PDF-1.4", (st, pdata)
            assert phdrs.get("content-disposition", "").startswith("inline;"), phdrs
            assert phdrs.get("accept-ranges") == "bytes" and phdrs.get("content-range", "").startswith("bytes 0-7/"), phdrs
            print("12. MOBI PalmDOC LZ77, embedded image, DRM 422 & PDF inline Range 206: PASS")

            # 13. Real RAR-magic CBR via unrar (must NOT pass -idq which silences UNRAR 6.x `lb`)
            rar_cbr = os.path.join(books_dir, "SoloFolder", "ComicRar.cbr")
            with open(rar_cbr, "wb") as rf:
                rf.write(b"Rar!\x1a\x07\x00\xcf\x90\x73\x00\x00\x0d\x00\x00\x00")
            st, _, _ = req(port, "POST", "/api/books/rescan", {}, headers={"Cookie": cookie})
            assert st == 200
            for _ in range(50):
                st, _, body = req(port, "GET", "/api/books/status", headers={"Cookie": cookie})
                bst = json.loads(body)
                if not bst["scanning"] and bst["total_books"] == 12:
                    break
                time.sleep(0.1)
            assert bst["total_books"] == 12, bst
            st, _, body = req(port, "GET", "/api/books/list?q=ComicRar", headers={"Cookie": cookie})
            rbooks = json.loads(body)["books"]
            assert len(rbooks) == 1 and rbooks[0]["has_cover"] is True, rbooks
            rid = rbooks[0]["id"]
            st, rhdrs, rcov = req(port, "GET", f"/api/books/cover?id={rid}", headers={"Cookie": cookie})
            assert st == 200 and rhdrs["content-type"] == "image/png" and rcov == FAKE_PNG.ljust(8 * 1024 * 1024, b"x")
            st, _, body = req(port, "GET", f"/api/books/comic/pages?id={rid}", headers={"Cookie": cookie})
            assert st == 200 and json.loads(body)["pages"] == ["Issue/page1.png", "Issue/page2.jpg", "Issue/page10.jpg"], body
            st, rhdrs, rpage = req(port, "GET", f"/api/books/comic/page?id={rid}&idx=1", headers={"Cookie": cookie})
            assert st == 200 and rhdrs["content-type"] == "image/jpeg" and rpage == FAKE_JPG
            print("13. RAR-magic CBR via unrar (cover, natural-sorted pages, page extraction): PASS")

            print("ALL 13 KORRA-BOOKS / READER / FOLDERS / PROGRESS / OPDS / KOREADER TESTS PASSED!")
        finally:
            proc.terminate()
            proc.wait(timeout=5)
    finally:
        shutil.rmtree(tmpd, ignore_errors=True)


if __name__ == "__main__":
    main()

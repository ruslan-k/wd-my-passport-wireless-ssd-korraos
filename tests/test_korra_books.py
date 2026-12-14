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
            f"</manifest></package>",
        )
        zf.writestr("OEBPS/images/cover.png", FAKE_PNG)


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

        proc = subprocess.Popen(
            [WEBD, "--port", str(port), "--tls-port", "0", "--web-root", WEBUI, "--data-root", data_root, "--cfg-dir", cfg_dir],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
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

            print("ALL 6 KORRA-BOOKS / OPDS 1.2 / KOREADER SYNC TESTS PASSED!")
        finally:
            proc.terminate()
            proc.wait(timeout=5)
    finally:
        shutil.rmtree(tmpd, ignore_errors=True)


if __name__ == "__main__":
    main()

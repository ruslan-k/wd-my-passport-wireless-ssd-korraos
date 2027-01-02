#!/usr/bin/env python3
"""End-to-end tests for KorraOS Photos & Zero-Copy Camera RAW backend:
  - JPEG with full EXIF (camera, lens, ISO, f-stop, shutter, focal, orientation, GPS, IFD1 thumb)
  - Sony .ARW (TIFF + SubIFD: skips SOF3 Lossless JPEG RAW sensor data, picks SOF0 baseline preview + IFD1 thumb)
  - Fujifilm .RAF (fixed 0x54/0x58 BE offsets + embedded EXIF)
  - Canon .CR3 (ISO-BMFF ftypcrx + moov/uuid/CMT1 + uuid/PRVW)
  - Panasonic .RW2 (II 0x0055 + tag 0x002E JpgFromRaw)
  - PNG (IHDR) & WebP (VP8X) header dimensions, symlink exclusion
  - Cursor pagination, RAW/camera/rating/search filters, geo pins, ETag/304, Zero-Copy preview/thumb/original
  - Culling ratings (-1..5) with Adobe .xmp sidecar creation & batch delete rejected
"""
import http.client
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import tarfile
import tempfile
import time

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WEBD_BIN = os.path.join(REPO_ROOT, "src", "korra-webd", "korra-webd")
WEBUI_DIR = os.path.join(REPO_ROOT, "webui")


def find_free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def make_jpeg(w, h, sof_marker=0xC0, pad_len=2048, app1_exif=b""):
    """Build a minimal valid JPEG (SOF0=0xC0 displayable, or SOF3=0xC3 lossless RAW)."""
    out = bytearray(b"\xFF\xD8")
    if app1_exif:
        seg = b"Exif\x00\x00" + app1_exif
        out += b"\xFF\xE1" + struct.pack(">H", len(seg) + 2) + seg
    # SOF segment: precision=8, height, width, components=3
    sof = struct.pack(">BHHBBBBBBBBBB", 8, h, w, 3, 1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1)
    out += bytes([0xFF, sof_marker]) + struct.pack(">H", len(sof) + 2) + sof
    # Comment padding to exceed min thumb/preview size
    if pad_len > 0:
        out += b"\xFF\xFE" + struct.pack(">H", pad_len + 2) + (b"P" * pad_len)
    out += b"\xFF\xDA\x00\x08\x01\x01\x00\x00\x3F\x00\x00\xFF\xD9"
    return bytes(out)


def build_tiff_exif(make=b"SONY\x00", model=b"ILCE-7M4\x00", lens=b"FE 50mm F1.4 GM\x00",
                    dt=b"2026:12:18 14:30:00\x00", orient=6, iso=400, fnum=(28, 10),
                    expo=(1, 1000), focal=(500, 10), gps=None, thumb_jpg=b"",
                    subifd_blobs=None, rw2_jpg=b"", magic=42):
    """Build a little-endian TIFF/EXIF/RAW blob with optional IFD1 thumb, SubIFDs, GPS, RW2 JpgFromRaw."""
    buf = bytearray()
    buf += b"II" + struct.pack("<HI", magic, 8)

    # Helper to append data at end of buf
    def add_bytes(b):
        off = len(buf)
        buf.extend(b)
        if len(buf) & 1:
            buf.append(0)
        return off

    # Reserve IFD0 entries list; we'll write IFD0 at offset 8 after reserving exact size
    ifd0_entries = []
    if make:
        ifd0_entries.append((0x010F, 2, len(make), make))
    if model:
        ifd0_entries.append((0x0110, 2, len(model), model))
    ifd0_entries.append((0x0112, 3, 1, orient))
    ifd0_entries.append((0x8769, 4, 1, "EXIF_PTR"))
    if gps:
        ifd0_entries.append((0x8825, 4, 1, "GPS_PTR"))
    if subifd_blobs:
        ifd0_entries.append((0x014A, 4, len(subifd_blobs), "SUBIFD_PTR"))
    if rw2_jpg:
        ifd0_entries.append((0x002E, 7, len(rw2_jpg), rw2_jpg))

    ifd0_size = 2 + len(ifd0_entries) * 12 + 4
    buf.extend(b"\x00" * ifd0_size)

    # Write ExifIFD
    exif_entries = [
        (0x9003, 2, len(dt), dt),
        (0x8827, 3, 1, iso),
        (0x829D, 5, 1, struct.pack("<II", *fnum)),
        (0x829A, 5, 1, struct.pack("<II", *expo)),
        (0x920A, 5, 1, struct.pack("<II", *focal)),
        (0xA434, 2, len(lens), lens),
    ]
    exif_off = len(buf)
    buf.extend(b"\x00" * (2 + len(exif_entries) * 12 + 4))
    struct.pack_into("<H", buf, exif_off, len(exif_entries))
    for i, (tag, typ, cnt, val) in enumerate(exif_entries):
        ep = exif_off + 2 + i * 12
        if isinstance(val, int):
            struct.pack_into("<HHII", buf, ep, tag, typ, cnt, val)
        elif len(val) <= 4:
            struct.pack_into("<HHI", buf, ep, tag, typ, cnt)
            buf[ep + 8:ep + 8 + len(val)] = val
        else:
            voff = add_bytes(val)
            struct.pack_into("<HHII", buf, ep, tag, typ, cnt, voff)

    # Write GPS IFD if requested: (lat_ref, (d,m,s), lon_ref, (d,m,s))
    gps_off = 0
    if gps:
        lat_ref, lat_dms, lon_ref, lon_dms = gps
        lat_b = struct.pack("<IIIIII", lat_dms[0], 1, lat_dms[1], 1, lat_dms[2], 1)
        lon_b = struct.pack("<IIIIII", lon_dms[0], 1, lon_dms[1], 1, lon_dms[2], 1)
        gps_entries = [
            (0x0001, 2, 2, lat_ref.encode() + b"\x00"),
            (0x0002, 5, 3, lat_b),
            (0x0003, 2, 2, lon_ref.encode() + b"\x00"),
            (0x0004, 5, 3, lon_b),
        ]
        gps_off = len(buf)
        buf.extend(b"\x00" * (2 + len(gps_entries) * 12 + 4))
        struct.pack_into("<H", buf, gps_off, len(gps_entries))
        for i, (tag, typ, cnt, val) in enumerate(gps_entries):
            ep = gps_off + 2 + i * 12
            if len(val) <= 4:
                struct.pack_into("<HHI", buf, ep, tag, typ, cnt)
                buf[ep + 8:ep + 8 + len(val)] = val
            else:
                voff = add_bytes(val)
                struct.pack_into("<HHII", buf, ep, tag, typ, cnt, voff)

    # Write SubIFDs if requested (each is (compression, jpeg_bytes))
    subifd_offs = []
    if subifd_blobs:
        for comp, blob in subifd_blobs:
            boff = add_bytes(blob)
            soff = len(buf)
            subifd_offs.append(soff)
            # 3 tags: Compression(0x0103), StripOffsets(0x0111), StripByteCounts(0x0117)
            buf.extend(struct.pack("<H", 3))
            buf.extend(struct.pack("<HHII", 0x0103, 3, 1, comp))
            buf.extend(struct.pack("<HHII", 0x0111, 4, 1, boff))
            buf.extend(struct.pack("<HHII", 0x0117, 4, 1, len(blob)))
            buf.extend(struct.pack("<I", 0))

    # Write IFD1 thumbnail if requested
    ifd1_off = 0
    if thumb_jpg:
        toff = add_bytes(thumb_jpg)
        ifd1_off = len(buf)
        buf.extend(struct.pack("<H", 2))
        buf.extend(struct.pack("<HHII", 0x0201, 4, 1, toff))
        buf.extend(struct.pack("<HHII", 0x0202, 4, 1, len(thumb_jpg)))
        buf.extend(struct.pack("<I", 0))

    # Fill IFD0
    struct.pack_into("<H", buf, 8, len(ifd0_entries))
    for i, (tag, typ, cnt, val) in enumerate(ifd0_entries):
        ep = 10 + i * 12
        if val == "EXIF_PTR":
            struct.pack_into("<HHII", buf, ep, tag, typ, cnt, exif_off)
        elif val == "GPS_PTR":
            struct.pack_into("<HHII", buf, ep, tag, typ, cnt, gps_off)
        elif val == "SUBIFD_PTR":
            if len(subifd_offs) == 1:
                struct.pack_into("<HHII", buf, ep, tag, typ, 1, subifd_offs[0])
            else:
                arr_off = add_bytes(struct.pack("<" + "I" * len(subifd_offs), *subifd_offs))
                struct.pack_into("<HHII", buf, ep, tag, typ, len(subifd_offs), arr_off)
        elif isinstance(val, int):
            struct.pack_into("<HHII", buf, ep, tag, typ, cnt, val)
        else:
            voff = add_bytes(val)
            struct.pack_into("<HHII", buf, ep, tag, typ, cnt, voff)
    struct.pack_into("<I", buf, 10 + len(ifd0_entries) * 12, ifd1_off)
    return bytes(buf)


def build_raf(embedded_jpg):
    hdr = bytearray(0x60)
    hdr[0:16] = b"FUJIFILMCCD-RAW "
    struct.pack_into(">II", hdr, 0x54, 0x60, len(embedded_jpg))
    return bytes(hdr) + embedded_jpg + b"\x00" * 512


def build_cr3(cmt1_tiff, prvw_jpg):
    def box(btype, payload):
        return struct.pack(">I4s", 8 + len(payload), btype) + payload

    ftyp = box(b"ftyp", b"crx \x00\x00\x00\x01crx isom")
    uuid_meta = bytes.fromhex("85c0b687820f11e08111f4ce462b6a48")
    uuid_prvw = bytes.fromhex("eaf42b5e1c984b88b9fbb7dc406e4d16")
    moov = box(b"moov", box(b"uuid", uuid_meta + box(b"CMT1", cmt1_tiff)))
    prvw = box(b"PRVW", b"\x00" * 16 + prvw_jpg)
    u_prvw = box(b"uuid", uuid_prvw + b"\x00" * 8 + prvw)
    mdat = box(b"mdat", b"RAW_SENSOR_DATA" * 200)
    return ftyp + moov + u_prvw + mdat


def build_png(w, h):
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + struct.pack(">I", 13) + b"IHDR" + ihdr + b"\x00\x00\x00\x00"


def build_webp_vp8x(w, h):
    w1, h1 = w - 1, h - 1
    vp8x = struct.pack("<I", 0) + bytes([w1 & 0xFF, (w1 >> 8) & 0xFF, (w1 >> 16) & 0xFF,
                                         h1 & 0xFF, (h1 >> 8) & 0xFF, (h1 >> 16) & 0xFF])
    return b"RIFF" + struct.pack("<I", 4 + 8 + len(vp8x)) + b"WEBP" + b"VP8X" + struct.pack("<I", len(vp8x)) + vp8x


def req(port, method, path, body=None, headers=None):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    hdrs = dict(headers or {})
    if body is not None and isinstance(body, (dict, list)):
        body = json.dumps(body).encode("utf-8")
        hdrs.setdefault("Content-Type", "application/json")
    conn.request(method, path, body=body, headers=hdrs)
    resp = conn.getresponse()
    data = resp.read()
    rh = {k.lower(): v for k, v in resp.getheaders()}
    conn.close()
    return resp.status, rh, data


def main():
    if not os.path.exists(WEBD_BIN):
        print("FAIL: korra-webd binary not built", file=sys.stderr)
        return 1

    tmp = tempfile.mkdtemp(prefix="korra-photos-test-")
    proc = None
    try:
        cfg_dir = os.path.join(tmp, "cfg")
        data_dir = os.path.join(tmp, "data")
        sd_dir = os.path.join(tmp, "sd")
        ph_dir = os.path.join(data_dir, "Photos", "Trip_2026")
        imp_dir = os.path.join(data_dir, "Imports", "SD_01")
        sd_dcim = os.path.join(sd_dir, "DCIM", "100_FUJI")
        os.makedirs(cfg_dir, exist_ok=True)
        os.makedirs(ph_dir, exist_ok=True)
        os.makedirs(imp_dir, exist_ok=True)
        os.makedirs(sd_dcim, exist_ok=True)

        # 1. JPEG with full EXIF, GPS (Tbilisi 41.715, 44.827) & IFD1 thumb
        jpg_thumb = make_jpeg(160, 120, sof_marker=0xC0, pad_len=2000)
        jpg_exif = build_tiff_exif(
            make=b"SONY\x00", model=b"ILCE-7M4\x00", lens=b"FE 50mm F1.4 GM\x00",
            dt=b"2026:12:18 14:30:00\x00", orient=6, iso=400, fnum=(28, 10),
            expo=(1, 1000), focal=(500, 10),
            gps=("N", (41, 42, 54), "E", (44, 49, 37)),
            thumb_jpg=jpg_thumb,
        )
        full_jpg = make_jpeg(4000, 3000, sof_marker=0xC0, pad_len=4000, app1_exif=jpg_exif)
        open(os.path.join(ph_dir, "DSC00001.JPG"), "wb").write(full_jpg)

        # 2. Sony .ARW: huge SOF3 Lossless JPEG (must be skipped!) + SOF0 baseline preview + IFD1 thumb
        arw_sof3_raw = make_jpeg(6000, 4000, sof_marker=0xC3, pad_len=16000)
        arw_prev_jpg = make_jpeg(1920, 1280, sof_marker=0xC0, pad_len=8000)
        arw_thumb_jpg = make_jpeg(160, 120, sof_marker=0xC0, pad_len=2500)
        arw_bytes = build_tiff_exif(
            make=b"SONY\x00", model=b"ILCE-7RV\x00", lens=b"FE 35mm F1.4 GM\x00",
            dt=b"2026:12:17 10:00:00\x00", orient=1, iso=100, fnum=(14, 10),
            expo=(1, 2000), focal=(350, 10),
            thumb_jpg=arw_thumb_jpg,
            subifd_blobs=[(7, arw_sof3_raw), (6, arw_prev_jpg)],
        )
        open(os.path.join(ph_dir, "DSC00002.ARW"), "wb").write(arw_bytes)

        # 3. Fujifilm .RAF
        raf_exif = build_tiff_exif(make=b"FUJIFILM\x00", model=b"X-T5\x00", dt=b"2026:12:16 09:00:00\x00", iso=125)
        raf_prev = make_jpeg(2048, 1365, sof_marker=0xC0, pad_len=6000, app1_exif=raf_exif)
        open(os.path.join(imp_dir, "DSCF0003.RAF"), "wb").write(build_raf(raf_prev))

        # 4. Canon .CR3 (ISO-BMFF)
        cr3_cmt1 = build_tiff_exif(make=b"Canon\x00", model=b"Canon EOS R5\x00", dt=b"2026:12:15 08:00:00\x00", iso=200)
        cr3_prev = make_jpeg(1620, 1080, sof_marker=0xC0, pad_len=5000)
        open(os.path.join(imp_dir, "IMG_0004.CR3"), "wb").write(build_cr3(cr3_cmt1, cr3_prev))

        # 5. Panasonic .RW2 (magic 0x0055 + tag 0x002E JpgFromRaw)
        rw2_prev = make_jpeg(1920, 1440, sof_marker=0xC0, pad_len=5500)
        rw2_bytes = build_tiff_exif(make=b"Panasonic\x00", model=b"DC-S5M2\x00",
                                    dt=b"2026:12:14 07:00:00\x00", rw2_jpg=rw2_prev, magic=0x0055)
        open(os.path.join(ph_dir, "P1000005.RW2"), "wb").write(rw2_bytes)

        # 6. PNG & WebP + symlink (symlink must be ignored!)
        open(os.path.join(ph_dir, "shot_06.png"), "wb").write(build_png(800, 600))
        open(os.path.join(ph_dir, "shot_07.webp"), "wb").write(build_webp_vp8x(1024, 768))
        os.symlink("/etc/passwd", os.path.join(ph_dir, "evil_link.jpg"))

        # 7. SD card fixtures: Fujifilm .RAF + JPEG + text file + AppleDouble junk (must be skipped!)
        sd_raf_exif = build_tiff_exif(make=b"FUJIFILM\x00", model=b"X-T5\x00", dt=b"2026:12:20 12:00:00\x00", iso=250)
        sd_raf_prev = make_jpeg(2048, 1365, sof_marker=0xC0, pad_len=6400, app1_exif=sd_raf_exif)
        sd_raf_bytes = build_raf(sd_raf_prev)
        open(os.path.join(sd_dcim, "DSCF9001.RAF"), "wb").write(sd_raf_bytes)
        open(os.path.join(sd_dcim, "._DSCF9001.RAF"), "wb").write(b"APPLEDOUBLE")
        open(os.path.join(sd_dir, "README.txt"), "wb").write(b"Hello from SD card\n")

        port = find_free_port()
        proc = subprocess.Popen(
            [WEBD_BIN, "--port", str(port), "--web-root", WEBUI_DIR,
             "--cfg-dir", cfg_dir, "--data-root", data_dir, "--sd-root", sd_dir],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
        )
        for _ in range(50):
            try:
                if req(port, "GET", "/api/auth/status")[0] == 200:
                    break
            except Exception:
                time.sleep(0.05)

        # Unauthenticated MUST return 401
        assert req(port, "GET", "/api/photos/status")[0] == 401

        st, rh, _ = req(port, "POST", "/api/auth/login", {"username": "admin", "password": "korra"})
        assert st == 200
        auth = {"Cookie": rh["set-cookie"].split(";")[0], "Origin": f"http://127.0.0.1:{port}"}

        # Trigger synchronous scan & verify stats
        st, _, raw = req(port, "POST", "/api/photos/rescan?sync=1", {}, headers=auth)
        assert st == 200, (st, raw)
        sd = json.loads(raw)
        assert sd["ok"] and sd["total"] == 7 and sd["raw_count"] == 4 and sd["gps_count"] == 1, sd
        print("  [PASS] Photos scan: 7 indexed (4 RAW + 3 web, symlink skipped, GPS=1)")

        # Cursor pagination (limit=3 across 3 pages -> all 7 unique items in taken_at DESC order)
        seen_ids = []
        cts, cid = 0, 0
        for _ in range(5):
            qs = f"limit=3" + (f"&cursor_ts={cts}&cursor_id={cid}" if cts else "")
            st, _, raw = req(port, "GET", f"/api/photos/list?{qs}", headers=auth)
            assert st == 200
            ld = json.loads(raw)
            seen_ids.extend(x["id"] for x in ld["items"])
            if not ld["has_more"]:
                break
            cts, cid = ld["next_cursor_ts"], ld["next_cursor_id"]
        assert len(seen_ids) == 7 and len(set(seen_ids)) == 7, seen_ids
        print("  [PASS] Cursor pagination across all 7 items with zero duplicates")

        # Full list inspection of EXIF & Zero-Copy slices
        st, _, raw = req(port, "GET", "/api/photos/list?limit=50", headers=auth)
        items = {x["name"]: x for x in json.loads(raw)["items"]}

        j1 = items["DSC00001.JPG"]
        assert j1["camera"] == "SONY ILCE-7M4" and j1["lens"] == "FE 50mm F1.4 GM", j1
        assert j1["iso"] == 400 and j1["f_num_x10"] == 28 and j1["expo_us"] == 1000 and j1["focal_x10"] == 500, j1
        assert j1["orient"] == 6 and j1["w"] == 4000 and j1["h"] == 3000 and j1["has_thumb"], j1
        assert abs(j1["lat"] - 41.715) < 0.002 and abs(j1["lon"] - 44.827) < 0.002, j1

        # Verify ARW skipped SOF3 and serves exact SOF0 baseline preview + IFD1 thumb
        arw = items["DSC00002.ARW"]
        assert arw["is_raw"] and arw["camera"] == "SONY ILCE-7RV" and arw["has_preview"] and arw["has_thumb"], arw
        st, rh, prev_data = req(port, "GET", f"/api/photos/preview?id={arw['id']}", headers=auth)
        assert st == 200 and rh["content-type"] == "image/jpeg" and prev_data == arw_prev_jpg, (st, len(prev_data), len(arw_prev_jpg))
        st, rh, th_data = req(port, "GET", f"/api/photos/thumb?id={arw['id']}", headers=auth)
        assert st == 200 and th_data == arw_thumb_jpg and "etag" in rh
        st, _, _ = req(port, "GET", f"/api/photos/thumb?id={arw['id']}", headers={**auth, "If-None-Match": rh["etag"]})
        assert st == 304

        # Verify RAF, CR3, RW2 zero-copy previews & camera deduplication
        for fn, expected_prev, expected_cam in [
            ("DSCF0003.RAF", raf_prev, "FUJIFILM X-T5"),
            ("IMG_0004.CR3", cr3_prev, "Canon EOS R5"),
            ("P1000005.RW2", rw2_prev, "Panasonic DC-S5M2"),
        ]:
            it = items[fn]
            assert it["is_raw"] and it["camera"] == expected_cam and it["has_preview"], (fn, it)
            st, rh, data = req(port, "GET", f"/api/photos/preview?id={it['id']}", headers=auth)
            assert st == 200 and rh["content-type"] == "image/jpeg" and data == expected_prev, (fn, st, len(data), len(expected_prev))

        # Verify PNG & WebP dimensions
        assert items["shot_06.png"]["w"] == 800 and items["shot_06.png"]["h"] == 600
        assert items["shot_07.webp"]["w"] == 1024 and items["shot_07.webp"]["h"] == 768
        print("  [PASS] Zero-Copy RAW previews (.ARW SOF3-skip, .RAF, .CR3, .RW2) + EXIF + ETag/304")

        # Original download
        st, rh, orig = req(port, "GET", f"/api/photos/original?id={arw['id']}", headers=auth)
        assert st == 200 and orig == arw_bytes and 'filename="DSC00002.ARW"' in rh.get("content-disposition", "")

        # Buckets, RAW-only filter & Geo pins
        st, _, raw = req(port, "GET", "/api/photos/buckets", headers=auth)
        bd = json.loads(raw)
        assert len(bd["folders"]) == 2 and len(bd["cameras"]) >= 4, bd
        st, _, raw = req(port, "GET", "/api/photos/list?raw_only=1", headers=auth)
        assert len(json.loads(raw)["items"]) == 4
        st, _, raw = req(port, "GET", "/api/photos/geo", headers=auth)
        pts = json.loads(raw)["points"]
        assert len(pts) == 1 and pts[0][0] == j1["id"], pts
        print("  [PASS] Buckets, RAW filter, Original download & Geo Map pins")

        # Rating + Adobe .xmp sidecar export + Batch Delete Rejected
        st, _, raw = req(port, "POST", "/api/photos/rate", {"id": arw["id"], "rating": 5}, headers=auth)
        assert st == 200 and json.loads(raw)["xmp"] is True
        xmp_p = os.path.join(ph_dir, "DSC00002.xmp")
        assert os.path.exists(xmp_p) and 'xmp:Rating="5"' in open(xmp_p).read()

        st, _, raw = req(port, "POST", "/api/photos/rate", {"id": items["shot_06.png"]["id"], "rating": -1}, headers=auth)
        assert st == 200
        xmp_rej = os.path.join(ph_dir, "shot_06.xmp")
        assert os.path.exists(xmp_rej) and 'xmp:Label="Rejected"' in open(xmp_rej).read()

        st, _, raw = req(port, "POST", "/api/photos/delete", {"delete_rejected": 1}, headers=auth)
        dp = json.loads(raw)
        assert st == 200 and dp["deleted"] == 1 and dp["trashed"] is True, dp
        assert not os.path.exists(os.path.join(ph_dir, "shot_06.png")) and not os.path.exists(xmp_rej)
        tl_p = json.loads(req(port, "GET", "/api/files/trash/list", headers=auth)[2])["items"]
        assert any(it["name"] == "shot_06.png" for it in tl_p), tl_p
        assert any(it["name"] == "shot_06.xmp" for it in tl_p), tl_p

        # Config save + backup allowlist check
        st, _, raw = req(port, "POST", "/api/photos/config", {"auto_xmp": 0}, headers=auth)
        assert st == 200 and json.loads(raw)["auto_xmp"] is False
        st, _, raw = req(port, "GET", "/api/system/backup", headers=auth)
        assert st == 200
        bk = os.path.join(tmp, "bk.tar.gz")
        open(bk, "wb").write(raw)
        with tarfile.open(bk, "r:gz") as tf:
            assert any("photos/photos.conf" in n for n in tf.getnames()), tf.getnames()
        print("  [PASS] Rating + .xmp sidecar export, Batch Delete Rejected & Config Backup")

        # Folder delete: traversal & outside-root guards + subfolder delete + root-dir safe cleanup
        other_dir = os.path.join(data_dir, "Music")
        os.makedirs(other_dir, exist_ok=True)
        assert req(port, "POST", "/api/photos/delete-folder", {"folder": "../cfg"}, headers=auth)[0] == 400
        assert req(port, "POST", "/api/photos/delete-folder", {"folder": "Music"}, headers=auth)[0] == 403

        st, _, raw = req(port, "POST", "/api/photos/delete-folder", {"folder": "Imports/SD_01"}, headers=auth)
        assert st == 200, (st, raw)
        df = json.loads(raw)
        assert df["ok"] and df["removed_dir"] is True and df["deleted"] == 2 and df["trashed"] is True and df["id"], df
        assert not os.path.exists(imp_dir)
        tl_pf = json.loads(req(port, "GET", "/api/files/trash/list", headers=auth)[2])["items"]
        assert any(it["id"] == df["id"] and it["path"] == "/Imports/SD_01" for it in tl_pf), tl_pf

        root_png = os.path.join(data_dir, "Photos", "root_only.png")
        open(root_png, "wb").write(build_png(320, 240))
        assert req(port, "POST", "/api/photos/rescan?sync=1", {}, headers=auth)[0] == 200
        st, _, raw = req(port, "POST", "/api/photos/delete-folder", {"folder": "Photos"}, headers=auth)
        assert st == 200, (st, raw)
        rf = json.loads(raw)
        assert rf["ok"] and rf["removed_dir"] is False and rf["deleted"] == 1 and rf["trashed"] is True, rf
        assert not os.path.exists(root_png) and os.path.isdir(os.path.join(data_dir, "Photos"))
        assert os.path.isdir(ph_dir) and os.path.exists(os.path.join(ph_dir, "DSC00001.JPG"))
        tl_pr = json.loads(req(port, "GET", "/api/files/trash/list", headers=auth)[2])["items"]
        assert any(it["name"] == "root_only.png" for it in tl_pr), tl_pr
        print("  [PASS] Folder delete to Trash (jailed guard, subfolder removal & safe root-dir cleanup)")

        # 8. SD Card browsing in Files + Photos (strictly read-only!) + Unmount / Remount
        assert req(port, "GET", "/api/sd/status")[0] == 401
        st, _, raw = req(port, "GET", "/api/sd/status", headers=auth)
        assert st == 200
        sdst = json.loads(raw)
        assert sdst["ok"] and sdst["present"] and sdst["mounted"], sdst

        # Files listing, search, stat, raw, download on root=sd
        st, _, raw = req(port, "GET", "/api/files/list?path=/&root=sd", headers=auth)
        assert st == 200
        fl = json.loads(raw)
        assert fl["ok"] and fl["root"] == "sd" and fl["readonly"] is True
        names = {e["name"] for e in fl["entries"]}
        assert "DCIM" in names and "README.txt" in names, names

        st, _, raw = req(port, "GET", "/api/files/raw?path=/README.txt&root=sd", headers=auth)
        assert st == 200 and raw == b"Hello from SD card\n"
        st, _, raw = req(port, "GET", "/api/files/download?path=/README.txt&root=sd", headers=auth)
        assert st == 200 and raw == b"Hello from SD card\n"
        st, _, raw = req(port, "GET", "/api/files/stat?path=/DCIM/100_FUJI/DSCF9001.RAF&root=sd", headers=auth)
        assert st == 200 and json.loads(raw)["size"] == len(sd_raf_bytes)
        st, _, raw = req(port, "GET", "/api/files/search?path=/&q=DSCF9001&root=sd", headers=auth)
        assert st == 200 and len(json.loads(raw)["entries"]) == 1
        # Traversal guard on root=sd
        assert req(port, "GET", "/api/files/raw?path=/../data/Photos/Trip_2026/DSC00001.JPG&root=sd", headers=auth)[0] == 403

        # Mutating Files endpoints MUST reject root=sd with 403!
        assert req(port, "POST", "/api/files/mkdir?root=sd", {"path": "/evil"}, headers=auth)[0] == 403
        assert req(port, "POST", "/api/files/mkdir", {"path": "/evil", "root": "sd"}, headers=auth)[0] == 403
        assert req(port, "POST", "/api/files/delete?root=sd", {"path": "/README.txt"}, headers=auth)[0] == 403
        assert req(port, "POST", "/api/files/move", {"from": "/README.txt", "to": "/X.txt", "root": "sd"}, headers=auth)[0] == 403
        assert req(port, "POST", "/api/files/copy?root=sd", {"from": "/README.txt", "to": "/Y.txt"}, headers=auth)[0] == 403
        assert req(port, "POST", "/api/files/upload?path=/x.txt&root=sd", b"abc", headers=auth)[0] == 403
        assert req(port, "POST", "/api/files/write?path=/README.txt&root=sd", b"overwrite", headers=auth)[0] == 403
        assert open(os.path.join(sd_dir, "README.txt"), "rb").read() == b"Hello from SD card\n"

        # Photos on source=sd: scan, list, buckets, RAW preview + original download, read-only guard
        st, _, raw = req(port, "POST", "/api/photos/rescan?source=sd&sync=1", {}, headers=auth)
        assert st == 200, (st, raw)
        psd = json.loads(raw)
        assert psd["ok"] and psd["source"] == "sd" and psd["readonly"] is True and psd["total"] == 1 and psd["raw_count"] == 1, psd

        st, _, raw = req(port, "GET", "/api/photos/list?source=sd", headers=auth)
        sd_items = json.loads(raw)["items"]
        assert len(sd_items) == 1 and sd_items[0]["name"] == "DSCF9001.RAF" and sd_items[0]["folder"] == "DCIM/100_FUJI", sd_items
        sd_id = sd_items[0]["id"]

        st, rh, prev = req(port, "GET", f"/api/photos/preview?source=sd&id={sd_id}", headers=auth)
        assert st == 200 and prev == sd_raf_prev and rh["content-type"] == "image/jpeg"
        st, rh, orig = req(port, "GET", f"/api/photos/original?source=sd&id={sd_id}", headers=auth)
        assert st == 200 and orig == sd_raf_bytes
        st, _, raw = req(port, "GET", "/api/photos/buckets?source=sd", headers=auth)
        assert st == 200 and len(json.loads(raw)["folders"]) == 1

        # Mutating Photos endpoints MUST reject source=sd with 403!
        assert req(port, "POST", "/api/photos/delete?source=sd", {"id": sd_id}, headers=auth)[0] == 403
        assert req(port, "POST", "/api/photos/delete", {"id": sd_id, "source": "sd"}, headers=auth)[0] == 403
        assert req(port, "POST", "/api/photos/rate?source=sd", {"id": sd_id, "rating": 5}, headers=auth)[0] == 403
        assert req(port, "POST", "/api/photos/delete-folder?source=sd", {"folder": "DCIM/100_FUJI"}, headers=auth)[0] == 403
        assert os.path.exists(os.path.join(sd_dcim, "DSCF9001.RAF"))

        # Unmount SD -> purges SD DB, Files root=sd returns 409, Photos source=sd reports sd_mounted=false
        st, _, raw = req(port, "POST", "/api/sd/unmount", {}, headers=auth)
        assert st == 200 and json.loads(raw)["mounted"] is False
        assert not os.path.exists(os.path.join(data_dir, ".korraos", "photos", "sd-photos.sqlite"))
        assert req(port, "GET", "/api/files/list?path=/&root=sd", headers=auth)[0] == 409
        st, _, raw = req(port, "GET", "/api/photos/status?source=sd", headers=auth)
        assert st == 200 and json.loads(raw)["sd_mounted"] is False

        # Remount SD -> works again cleanly
        st, _, raw = req(port, "POST", "/api/sd/mount", {}, headers=auth)
        assert st == 200 and json.loads(raw)["mounted"] is True
        assert req(port, "GET", "/api/files/list?path=/&root=sd", headers=auth)[0] == 200

        # Import stop & eject API endpoints (auth guard + SD DB purge + unmount)
        assert req(port, "POST", "/api/import/stop", {})[0] == 401
        assert req(port, "POST", "/api/import/eject", {})[0] == 401
        st, _, raw = req(port, "POST", "/api/import/stop", {}, headers=auth)
        assert st == 200 and json.loads(raw)["ok"] is True, (st, raw)
        # Stop must NOT eject/unmount the card — SD remains mounted until explicit Eject
        assert req(port, "GET", "/api/files/list?path=/&root=sd", headers=auth)[0] == 200
        st, _, raw = req(port, "POST", "/api/import/eject", {}, headers=auth)
        ej = json.loads(raw)
        assert st == 200 and ej["ok"] is True and ej["mounted"] is False, (st, raw)
        assert req(port, "GET", "/api/files/list?path=/&root=sd", headers=auth)[0] == 409

        # Direct korra-import stop & eject script behavior (descendant kill + stop flag)
        imp_script = os.path.join(REPO_ROOT, "buildroot-external", "board", "wd", "korra", "rootfs-overlay", "usr", "sbin", "korra-import")
        assert subprocess.run(["sh", "-n", imp_script]).returncode == 0
        imp_env = os.environ.copy()
        imp_env.update({
            "KORRA_IMPORT_STATUS": os.path.join(tmp, "imp-status.json"),
            "KORRA_IMPORT_LOCK": os.path.join(tmp, "imp.lock"),
            "KORRA_IMPORT_STOP": os.path.join(tmp, "imp.stop"),
            "KORRA_SD_MNT": os.path.join(tmp, "no-sd-mnt"),
            "KORRA_USB_MNT": os.path.join(tmp, "no-usb-mnt"),
            "KORRA_SD_PHOTOS_DB": os.path.join(tmp, "sd-photos.sqlite"),
        })
        # Idle stop & eject
        out = subprocess.check_output([imp_script, "stop"], env=imp_env, text=True)
        assert json.loads(out) == {"ok": True, "stopped": False, "was_running": False}, out
        # Simulate a live importing parent shell with a blocking child process
        fake_imp = subprocess.Popen(["sh", "-c", "sleep 30 & wait"], env=imp_env)
        try:
            open(imp_env["KORRA_IMPORT_LOCK"], "w").write(f"{fake_imp.pid}\n")
            open(imp_env["KORRA_IMPORT_STATUS"], "w").write('{"state":"running","copied":1,"skipped":0,"failed":0,"percent":50}\n')
            # Eject without --stop must refuse while importing
            out_ref = subprocess.check_output([imp_script, "eject"], env=imp_env, text=True)
            assert json.loads(out_ref)["ok"] is False and json.loads(out_ref)["error"] == "import_running", out_ref
            # Eject --stop must stop the running import (killing child too) and succeed
            out_ej = subprocess.check_output([imp_script, "eject", "--stop"], env=imp_env, text=True)
            ej_res = json.loads(out_ej)
            assert ej_res["ok"] is True and ej_res["importing"] is False and ej_res["mounted"] is False, ej_res
            fake_imp.wait(timeout=3)
            st_after = json.loads(open(imp_env["KORRA_IMPORT_STATUS"]).read())
            assert st_after["state"] == "stopped", st_after
        finally:
            if fake_imp.poll() is None:
                fake_imp.kill()
        print("  [PASS] SD Card Files & Photos (read-only isolation, RAW preview, unmount/remount, import stop/eject)")

        print("ALL PHOTOS & ZERO-COPY RAW TESTS PASSED!")
        return 0
    finally:
        if proc:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except Exception:
                proc.kill()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())

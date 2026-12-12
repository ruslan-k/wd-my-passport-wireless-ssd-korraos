# Changelog

All notable changes to KorraOS are documented here.

## [1.0.5] — 2026-12-12 (Soulseek `.incomplete` Downloads, Wishlist Search, User Share Browsing & Private Messages)

### Added
- **Incomplete Downloads Directory (`/mnt/data/Downloads/Soulseek/.incomplete`):** Partial `.part` files now download into `<download_dir>/.incomplete` by default (configurable via `SLSK_INCOMPLETE_DIR`), resume via `uint64 FileOffset`, and move atomically into `<download_dir>` on completion (cleaning up empty `.incomplete` subdirectories).
- **Wishlist Search (`WishlistSearch 103` + `WishlistInterval 104`):** Persistent wishlist queries saved in `0600` `/config/korraos/slsk/wishlist.conf`, automatically polled round-robin respecting the server's interval, with deduplicated per-item hit lists and 1-click downloads in Web UI (`/api/slsk/wishlist`, `/api/slsk/wishlist/results`).
- **Browse & Download User Shares (`SharesRequest 4` → `SharesResponse 5`):** Click **Shares** on any user in search/wishlist results (or enter any username) to browse their shared folders & files, filter locally, download individual files, or click **Download Folder** to queue an entire album (`/api/slsk/browse`, `/api/slsk/download/dir`).
- **User-to-User Private Messages (`MessageUser 22` + `MessageAcked 23`):** Direct PM-only chat between users (no public chat rooms) with automatic server ack, click-to-reply, and 1-click **PM** shortcut from search results (`/api/slsk/chat`, `/api/slsk/chat/pm`).
- **Automated E2E Coverage:** Extended `tests/test_korra_slskd.py` and `tests/test_korra_webd.py` to test `.incomplete` download + 64 KiB resume + atomic move, Wishlist interval/search/persistence, user share browsing + folder download, and PM messaging end-to-end.

## [1.0.4] — 2026-12-12 (Native Lightweight Soulseek Daemon `korra-slskd` + Web UI)

### Added
- **`korra-slskd` (Native C Soulseek P2P Daemon):** Ultra-lightweight event-driven C daemon (~50 KiB stripped ARMv7 binary, **~2 MiB RAM** even with a 20,000-file / ~500 GB FLAC library, zero extra Buildroot runtime dependencies beyond already-present `zlib`).
- **On-Disk Inverted Search Index & Streaming Shares:**
  - Builds compact binary `shares.idx` + pre-compressed streaming `shares.zlib` in a forked worker process (100% of temporary scan RAM returned to OS on exit).
  - Zero-dependency audio header parser for FLAC (`STREAMINFO`), MP3 (MPEG/Xing/VBRI), and WAV metadata.
  - Sub-millisecond on-disk token search (`AND` + `-exclusions`), O(log N) exact virtual-path upload lookup (symlink & path-traversal immune), and 0 MiB RAM-spike streaming `SharesResponse`.
  - Sets `AcceptChildren=0` (leaf node) and supports **battery-aware upload auto-pause** via `/run/korra-hwd.json`.
- **Full Soulseek Wire Protocol:** Server Login (MD5), `SetWaitPort`, `SharedFoldersFiles`, `FileSearch`, `GetPeerAddress`, `ConnectToPeer`, `PierceFirewall`, `PeerInit`, `SharesRequest`/`SharesResponse`, `FileSearchResponse`, `QueueUpload`, `TransferRequest`/`TransferResponse`, and `F`-socket P2P transfers with `uint64` `.part` resume.
- **Web UI & REST API (`/api/slsk/*`):** New **Soulseek P2P** tab (EN/RU) with status/RAM/index telemetry, connection & sharing settings (`0600` `/config/korraos/slsk/slsk.conf`, excluded from config backups, password never exposed via GET), live network search, 1-click downloads, and transfer queue/cancel controls.
- **Automated Protocol E2E & 20K-File Scale Benchmark:** Added `tests/test_korra_slskd.py` (8 tests covering full mock Soulseek server/peer downloads with resume, uploads, battery pause, and 20,000-file scale benchmark) and wired into GitHub Actions CI.

## [1.0.3] — 2026-12-12 (SMB3 Enable/Disable Toggle)

### Added
- **SMB3 Service Control (`/usr/sbin/korra-smb`, `GET/POST /api/system/smb`):** Added persistent enable/disable control for Samba SMB2/SMB3 (`smbd`, port `445`) via `/config/korraos/services.conf` (`ENABLE_SMB=0|1`, `0600` permissions) — takes effect immediately and persists across reboots.
- **Web UI Card:** Added **SMB3 File Server (Samba)** card in **System & ZRAM** tab (EN/RU) with live running/boot status and toggle synced with the **System Services** card.
- **Hardened `S60korra-samba`:** Made `start` idempotent and ensured `stop` cleanly terminates all `smbd` workers and removes stale `/run/samba/smbd.pid`.
- **Automated Tests:** Added `GET/POST /api/system/smb` persistence, `0600` mode, and input-validation assertions in `tests/test_korra_webd.py`.

## [1.0.2] — 2026-12-12 (Native HTTPS / TLS 1.2 & 1.3)

### Added
- **Native GnuTLS HTTPS (`:443`)** in `korra-webd` (TLS 1.2 / 1.3 only, zero extra library bloat by reusing existing `libgnutls.so.30`).
- **Auto-generated ECDSA P-256 self-signed X.509v3 certificate** stored persistently in `/config/korraos/tls/` (`0700` dir, `0600` key, excluded from `/api/system/backup`) with SANs (`korraos.local`, `192.168.60.1`, `127.0.0.1`, active LAN IPv4); custom `cert.pem`/`key.pem` supported automatically.
- **Web UI & API (`GET/POST /api/system/tls`):** Displays HTTPS status & certificate SHA-256 fingerprint, plus persistent toggle to enforce **HTTP (:80) → HTTPS (:443) 301 redirect** with `Strict-Transport-Security` and `Secure` session cookies.
- **CI & Live Verification:** Added `libgnutls28-dev` to GitHub Actions CI to test full TLS 1.2/1.3 HTTPS, `Secure` cookie, 301 redirect, and HSTS automatically.

## [1.0.1] — 2026-12-12 (Security Hardening)

### Security Fixes & Hardening (see `docs/SECURITY_AUDIT.md`)
- **`korra-webd`:** Fixed dangling-symlink file-write bypass (`O_NOFOLLOW` + `lstat()` check), `Content-Disposition` filename header injection, config backup secret exposure (excluded `dropbear`, `samba`, `auth.hash`, moved temp archive to `0600` private dir), added per-IP login brute-force rate limiting (`429`), constant-time hash/token compare, fail-closed `/dev/urandom`, strict single-line `Cookie:` parser, `POST /api/auth/logout`, session invalidation on password change, `Origin` vs `Host` CSRF protection, strict `Content-Security-Policy` + `X-Frame-Options: DENY` + `Referrer-Policy`, duplicate/negative `Content-Length` & `413` oversized JSON guards, `%00` URL NUL-byte rejection, and `/run/korra-poweroff` handoff.
- **`korra-ota` & `korra-install.sh`:** Added tarball path-traversal (`..`) and absolute-path (`/`) rejection in both `korra-ota` and Slot A `init.korra-selector`, plus strict `0700`/`0600` OTA staging permissions.
- **Samba (`smb.conf`):** Disabled legacy NetBIOS port `139` (`smb ports = 445`, `disable netbios = yes`), disabled NTLMv1/LanMan (`ntlm auth = no`, `lanman auth = no`), enabled `smb encrypt = desired` & `server signing = auto`, and disabled symlinks/wide links (`follow symlinks = no`, `wide links = no`, `unix extensions = no`).
- **System & Daemons:** Tightened `/run/korra-hwd.sock` and `/run/hostapd-*.conf` to `0600`, `/config/korraos/*` dirs to `0700`, `umask 077` in `S50korra-webd`, strict SSH key base64 validation & empty-root-password guard in `korra-ssh`, moved script temp files to `/run/`, added Linux 3.10 network hardening sysctls, and expanded `tests/test_korra_webd.py` to 15 integration & security tests.

## [1.0.0] — 2026-12-12

### Added & Verified on Physical Hardware
- Native `/dev/gpio` physical button interrupt handling in `korra-hwd` (`gpio-78` SD Copy -> `SIGUSR2` -> `korra-import --button`, `gpio-77` Power -> `SIGUSR1`), automatic startup `chemical_id` (`0x28`) query, and coordinated `MCU_CMD_SW_POWEROFF` (`0x19`) in `S15korra-hwd` after clean `/mnt/data` unmount.
- exFAT / NTFS / HFS+ read-only fallback via `ufsd.ko` (`mount -t ufsd -o ro,nls=utf8`), live deduplication skip progress reporting, and clean `SIGTERM`/`SIGINT` lock/unmount cleanup in `korra-import`.
- Web UI config backup (`GET /api/system/backup`), HTTP OTA upload (`POST /api/system/ota` with `/config/korraos/ota/` staging and automatic SHA-256 calculation), SSH/SFTP management, AP+STA Wi-Fi client uplink, and full EN/RU human-readable cards/tables across all 6 tabs.
- Full physical acceptance verification on WD My Passport Wireless SSD with Samsung 870 QVO 8 TB:
  - 10/10 consecutive warm reboots + **10/10 physical cold power-off/power-on cycles** on battery (`20..21 MiB` RAM, `256 MiB` ZRAM, `7.2 TiB` EXT4 with 0 journal recovery, `MCU 5.19`, `chemical_id 0014`, HTTP `200`).
  - Live mounted EXT4 R/W + `drop_caches` SHA-256 verified up to **6.53 TiB** physical LBA (`14` files >2 TiB, `8` >4 TiB) and `2.5 TiB` 64-bit file offset.
  - Physical SD Copy button on 128 GB exFAT SDXC (42.8 MiB RAW SHA-256 match), 8 GB USB-A FAT32 flash import + deduplication (`copied: 2` / `skipped: 2`), and USB 3.0 Micro-B DAS hot-switch (`1058:2601` 7.3T EXT4 on host PC, SHA-256 match).
  - Live fail-safe auto-rollback drill (`boot-mode=try` + `boot-tried` without `boot-ok` -> auto `stock` -> KorraOS) and Web UI HTTP transactional OTA update.

### P0 — Hardware Baseline (Complete)
- Verified autonomous boot on WD My Passport Wireless SSD with unlocked Samsung 870 QVO 8 TB and patched ASM1151W bridge (`1007`).
- Verified SMART (`smartctl -d sat`) and ATA TRIM pass-through.
- Backed up SPI NOR (`/dev/mtd0`, 8 MiB), `/dev/sdc1` boot assets, and 4 GiB HiddenV1..3 privately with SHA-256 verification.
- Documented hardware architecture, multi-LUN storage layout, and stock firmware baseline metrics.

### P1–P5 — Live Hardware Bring-Up on WD My Passport Wireless SSD (2026-12-11)
- Installed KorraOS cleanly into Slot B (`/dev/sdd2`, 66 MiB used) with stock `/dev/sdd1` untouched and zero SPI NOR/bridge/MCU writes.
- Verified 3 consecutive zero-touch boots into KorraOS (`21 MiB` idle RAM / `477 MiB` total, `load average 0.03`).
- Verified live STM32F0 MCU telemetry via `korra-hwd` (`484 KiB` RSS: battery %, charging state, mV, 4x temperatures).
- Fixed dual-band Wi-Fi AP bring-up on upstream `hostapd 2.12` + vendor `8811au.ko` (`chbw_info` `40 1 2` after HT_SCAN): `KorraOS-5G` (ch 40 HT40) + `KorraOS-2G` (ch 6) on `br0`.
- Formatted 8 TB Samsung 870 QVO (`/dev/sda2`) to Linux 3.10.24-compatible EXT4 (`7.2 TiB`) with SSD-endurance tuning (`noatime,nodiratime,commit=60`, `vm.swappiness=20`, `dirty_writeback_centisecs=1500`, ZRAM 256 MiB ON, SSD disk swap OFF).
- Verified full-disk TRIM, backup superblocks at 2.40 TiB and 7.21 TiB, 64 MiB and >4 GiB SHA-256, live Web UI + File Manager 8 MiB SHA-256, SFTP SHA-256, and Samba 4.22.11 SMB3 8 MiB SHA-256 (with SMB1 and anonymous access rejected).

### P1–P5 — Initial System Implementation
- Added Buildroot 2025.02.20 LTS external tree (`korraos_defconfig`) targeting ARMv7 Cortex-A7 with glibc compiled against Linux 3.10 headers.
- Reverse engineered and documented the complete STM32F0 MCU UART1 (`/dev/ttyS1`) protocol (`docs/MCU_PROTOCOL.md`).
- Implemented native C event-driven hardware daemon (`korra-hwd`, ~23 KiB) with 6 host unit test groups.
- Implemented native C HTTP/REST backend (`korra-webd`, ~39 KiB) with 64-bit streaming file operations, canonical path jail, SHA-512 session auth, and 8 host integration tests.
- Created offline ZimaOS/CasaOS-inspired responsive Web UI (`webui/`, ~25 KiB total, EN/RU, light/dark, zero external CDN).
- Implemented `korra-zram` (safe ZRAM + SSD swap manager), `korra-import` (SD/USB deduplicating importer with MCU LED progress), `korra-net`, and `korra-storage`.
- Implemented safe A/B Slot B (`/dev/sdd2`) installer (`scripts/korra-install.sh`) with preflight, dry-run, and automatic rollback to stock WD OS (verified `--preflight` and `--dry-run` on live hardware).
- Added GitHub Actions CI workflow (passing).

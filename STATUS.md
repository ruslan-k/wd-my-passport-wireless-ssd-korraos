# KorraOS — Project Status

Last updated: 2026-12-21
Current release: **`v1.7.0`**
Target hardware: WD My Passport Wireless SSD (KORRA / Realtek RTD1195PN, dual-core ARMv7 Cortex-A7, 512 MiB RAM)
Repository: https://github.com/ruslan-k/wd-my-passport-wireless-ssd-korraos

## Release & Phase Overview

| Milestone | Status | Summary |
|---|---|---|
| P0–P6 (`v1.0.0`) | **DONE (LIVE VERIFIED)** | Slot B `/dev/sdd2` fail-safe dual-slot boot, unlocked **8 TB SATA SSD** EXT4 verified past 4 TiB physical LBA & `2.5 TiB` offset, `256 MiB` ZRAM (`lzo`), Samba 4.22.11 SMB3, SFTP, STM32F0 MCU telemetry & physical buttons, exFAT SDXC & USB-A import, USB 3.0 DAS hot-switch, fail-safe auto-rollback drill, 10/10 warm + 10/10 physical cold power cycles. |
| `v1.0.1` – `v1.0.3` | **RELEASED & LIVE VERIFIED** | Full security hardening suite (CSRF, symlink jail, brute-force `429`, backup secret exclusion), native **GnuTLS TLS 1.2/1.3 HTTPS** with auto ECDSA P-256 cert, and SMB3 enable/disable control. |
| `v1.0.4` – `v1.0.7` | **RELEASED & LIVE VERIFIED** | Native C **Soulseek** daemon (`korra-slskd`, UPnP IGD, 20K-file scale benchmark), **Books + OPDS 1.2 + KOReader Sync**, native C **Debrid** client (`korra-debridd` for 8 providers, magnet/torrent/NZB/webdl + `.incomplete` resume), and **Music Player** (HTTP `Range`, ID3v2.4/FLAC tag editor, 6-source metadata lookup, template renamer). |
| `v1.0.8` – `v1.0.11` | **RELEASED & LIVE VERIFIED** | **Hardware STM32F0 Battery Protection** (TI BQ2419x NVDC charge-pause firmware patch), automatic/manual EXT4 `fsck`, fail-safe AP auto-off, **Midnight Commander** (`mc 4.8.33`), native C **mDNS/Bonjour** (`korra-mdnsd` → `korraos.local`), battery idle auto-poweroff, **`SNTPv4` + `TZif2` timezones**, and **Quantum-style Files Manager**. |
| `v1.0.12` | **RELEASED & LIVE VERIFIED** | Low-RAM **Syncthing** (`v2.2.0`, SQLite `index-v2` on SSD, `~11.7 MiB` idle RSS, QR pairing, `.stignore`, `Receive Only` revert), native **RFC 4918 WebDAV (`/dav/`)**, **Zero-Knowledge KeePass Vault (`kdbx.js`)**, and Linux 3.10 sysctl hardening. |
| `v1.0.13` | **RELEASED & LIVE VERIFIED** | Full 3-wave Cortex-A7 optimization (**`Thumb-2` + `-flto=auto` + `zlib-ng` NEON** `+82%` deflate / `+50%` inflate, `0.0 Hz` idle daemons, RAM `gzip -9` minified UI, `sendfile`, weekly `fstrim`), incremental `mmap` + `inotify` scanners for **Music** & **Books**, **Audiobooks Player** (`/mnt/data/Audiobooks/`, per-book resume, `↻1 Repeat track`, delete confirm), **Files** Move modal + direct `.mkv`/video preview + SSD-persisted video resume, **KeePass** Web Worker Argon2 + KeePassXC XML fix, and **`S-Lang 2.3.3` + `C.UTF-8` Midnight Commander**. |
| `v1.1.0` – `v1.5.0` | **RELEASED & LIVE VERIFIED** | **Ed25519-signed A/B OTA**, default-deny **`iptables` firewall**, scoped revocable **App Passwords** (`webdav`, `opds`, `audiobookshelf`, `komga`), **Knowledge** offline survival library (ZIM encyclopedias, PMTiles vector World Map, durable lock-owning download queue), **Debrid native indexer search** (Torznab/Newznab/Apibay/YTS/Nyaa/RuTor, offline RuTracker SQLite FTS5, daily JacRed FileDB snapshot), **Audiobookshelf API**, **OPDS-PSE & Komga REST API** with unified comic progress, **Passwords → Versions** (up to 30 encrypted `.kdbx` snapshots beside each vault in `<folder>/.korra-vaults`), **Files** server-side sorting & pagination, live 12h battery sparkline, and 24h RAM SMART history. |
| `v1.6.0` | **RELEASED & LIVE VERIFIED** | **Native Photos & Zero-Copy Camera RAW Gallery** (SQLite index, lightbox, EXIF/histogram/zebra, lossless ±90° rotation), **Storage Disk Usage Analyzer** (Sunburst & Treemap), 24h multi-sensor Temperature & Network Speed RAM charts, native ZIP64 **Lastbook** library with bounded ZIM LRU eviction, OTA downgrade guard, and DNS rebinding protection. |
| `v1.7.0` (Current) | **RELEASED & LIVE VERIFIED** | **Native OpenSubsonic 1.16.1 REST API (`/rest/*`)** with scoped `subsonic` App Passwords, fast incremental Wi-Fi sync (`korraSyncManifest.view`) & offline radio catalog (`korraRadioCatalog.view`), **Offline Radio Engine** (Artist, Mood-only & Top-100 alphabetical Style/Era Radio with `< 1 ms` RAM cache), **Album-First Homonym-Safe Enricher** (free keyless sources, auto-resume, zero-write RAM status), **Native ListenBrainz Scrobbling** (`Music` folder only, offline queue), **Read-Only SD Card Browsing & Auto-Unmount** in Files & Photos (RAM index, bounded timeouts, sector-0 probe) + **in-RAM `rtksd_mod` `SDR50` 100 MHz + `400 ms` debounce patch** (`S05korra-modules`), and full >128-byte filename support in `music.idx`. |

## Measured Comparison: Stock WD 1.04.17 vs Live KorraOS `v1.7.0` (8 TB SSD)

| Metric | Stock WD 1.04.17 | Live KorraOS `v1.7.0` (Slot B) |
|---|---|---|
| Idle RAM (core NAS stack) | >120 MiB used (systemd, 7x Apache2, wdmcserver, twonky) | **`~24 MiB` used** (`~453 MiB` free; `~51 MiB` with Syncthing + ~20K-track demo `music.idx`) |
| Rootfs tarball (`rootfs.tar.gz`) | 329 MiB on disk | **`~43 MiB`** compressed (`Thumb-2` + `zlib-ng` + full app suite incl. OpenSubsonic/Photos/ZIM/MapLibre/SQLite) |
| Web daemon RSS | >40 MiB (7x Apache2 + PHP) | **`~3.2 MiB`** (`korra-webd`, GnuTLS TLS 1.3 + OpenSubsonic/Radio/Photos/WebDAV/OPDS-PSE/Komga/ABS/ZIM) |
| Hardware / mDNS daemons RSS | Stock MCU daemon + Avahi | **`556 KiB`** (`korra-hwd`) / **`568 KiB`** (`korra-mdnsd`), `0.0 Hz` idle |
| Samba 4.22.11 RSS | Legacy SMB1/SMB2 | **`~2.1 MiB`** (`Thumb-2` + `zlib-ng`, SMB2/SMB3 only) |
| `zlib` on Cortex-A7 | Scalar `libzlib` (`9.6 MiB/s` deflate `-1`) | **`zlib-ng` NEON (`17.5 MiB/s`, `+82%` deflate / `+50%` inflate)** |
| SSH / SFTP throughput | Legacy Dropbear small-code | **Up to `14.0 MB/s` SCP** (`Thumb-2` full-speed Dropbear `-W 262144`) |
| ZRAM / SSD swap | 534 MiB SSD swap | **`256 MiB` ZRAM (`lzo`)**, SSD swap **OFF**, `noatime,nodiratime,commit=60`, weekly `fstrim` |
| Automated CI tests | None | **11+ test suites green on GitHub Actions CI** (`hwd`, `mdnsd`, `sntp`, `slskd`, `webd`, `syncthing`, `webdav/vault`, `books/komga`, `audiobooks/abs`, `music`, `debridd`, `knowledge`, `ota-verify`) |

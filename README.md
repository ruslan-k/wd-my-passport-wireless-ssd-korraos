# KorraOS — Ultra-Lightweight Custom Firmware for WD My Passport Wireless SSD

> **Languages:** **English** | [Русский](README.ru.md)

**KorraOS** is a standalone, ultra-lightweight, privacy-first Linux firmware built with Buildroot for the **WD My Passport Wireless SSD** (board codename `KORRA`, Realtek RTD1195PN dual-core ARMv7 Cortex-A7, 512 MiB RAM).

> **Current release**: **[`v1.5.0`](https://github.com/ruslan-k/wd-my-passport-wireless-ssd-korraos/releases/tag/v1.5.0)** — hardware-verified on physical WD My Passport Wireless SSD with unlocked **8 TB Samsung 870 QVO** (`Thumb-2` + `zlib-ng` NEON userspace, `~24 MiB` idle RAM, dual-band Wi-Fi AP+STA, `korraos.local` mDNS, native HTTPS TLS 1.3, Samba 4.22.11 SMB3, RFC 4918 WebDAV, Zero-Knowledge KeePass Vault with version history, Syncthing P2P, Soulseek, Debrid with native indexer search, Music Player + Tag Editor, Audiobooks + Audiobookshelf API, Books + OPDS-PSE + Komga API + KOReader Sync, offline Knowledge library with ZIM & vector maps, hardware STM32F0 battery protection, and Ed25519-signed A/B OTA). See [`CHANGELOG.md`](CHANGELOG.md), [`STATUS.md`](STATUS.md), and [`TEST_RESULTS.md`](TEST_RESULTS.md).

## Key Features (`v1.5.0`)

- **Cortex-A7 Performance & Endurance:** Full **`Thumb-2`** + `-flto=auto` build with NEON-accelerated **`zlib-ng`** (`+82%` deflate / `+50%` inflate on live RTD1195PN), `0.0 Hz` idle daemons, `256 MiB` ZRAM (`lzo`, SSD swap OFF), `noatime,nodiratime,commit=60` on `/` & `/mnt/data`, live 12h battery trend sparkline & 24h RAM SMART written/temp/wear history, weekly battery/fsck-safe SSD `fstrim`, and automatic EXT4 `fsck` on unclean shutdown.
- **Hardware Preservation (`korra-hwd`):** Event-driven native C daemon (`~556 KiB` RSS) for STM32F0 MCU telemetry (battery %, mV, 4-channel thermal sensors), **Hardware Battery Protection** (custom STM32F0 NVDC charge-pause firmware — 80%/75% or custom 50–95% limit on USB wall power), adaptive low-battery download hold (≤20% on battery), idle auto-poweroff on battery, physical Power & SD-Copy buttons (`/dev/gpio`), LEDs, exFAT/FAT32 SDXC & USB-A deduplicated import, and USB 3.0 DAS hot-switch.
- **Networking, Discovery & Security:** Dual-band Wi-Fi (`hostapd 2.12` 5 GHz + 2.4 GHz) + concurrent home Wi-Fi STA uplink with fail-safe AP auto-off, native C mDNS/Bonjour (`korraos.local`), native **GnuTLS TLS 1.2/1.3 HTTPS** with auto-generated ECDSA P-256 cert, default-deny **`iptables` firewall**, scoped revocable **App Passwords** (`webdav`, `opds`, `audiobookshelf`, `komga`), Dropbear SSH/SFTP (`-W 262144`, up to `14 MB/s`), **Samba 4.22.11 SMB2/SMB3** (SMB1 & anonymous rejected, optional enable/disable), **RFC 4918 WebDAV (`/dav/`)**, kernel 3.10 sysctl hardening, `SNTPv4` + zero-tzdata `TZif2` timezones, and **Ed25519-signed A/B OTA updates**.
- **Built-in Apps & Media Suite (Offline Web UI, EN/RU, Dark/Light):**
  - **Files:** Quantum-style file manager with breadcrumbs, server-side directory sorting (`name`/`size`/`mtime`/`hidden`), 200-entry pagination for large folders, recursive search, EXIF JPEG thumbnails, multi-select (`Copy`/`Cut`/`Paste`/`Move to folder` with Tab autocomplete), shared-library group-write preservation, inline text/code editor, and direct browser video/audio/photo/PDF preview (`.mp4`, `.mkv`, `.webm`, `.mov`, `.ogv`, etc.) with central SSD-stored video resume positions (`.korraos/video/state.conf`).
  - **Syncthing:** Low-RAM P2P synchronization (`v2.2.0`, SQLite `index-v2` on SSD, `0600` secrets, live transfer rates, scan progress, QR pairing, `.stignore` editor, `ignorePerms`, and `Receive Only` revert).
  - **Passwords (Zero-Knowledge KeePass Vault):** Client-side KDBX 3.1/4.x (`Argon2id`/`Argon2d`/`AES-KDF` in a Web Worker, ChaCha20/AES-256, 2FA TOTP, CSPRNG generator) synced atomically over `/dav/` with KeePassium/Strongbox/KeePassDX/KeePassXC. **Versions** shows the current encrypted file and up to 30 previous versions stored alongside each database in `<folder>/.korra-vaults/<database>/<revision>.kdbx` (hidden from WebDAV and Files, readable by Syncthing in shared folders as `0750`/`0640`). Lock the vault, pick a version and choose **Restore**; the replaced copy stays in history and SHA-256 is verified before publishing. External changes in discovered vault folders are captured while the web service runs.
  - **Music:** Dual-root incremental `mmap` + `inotify` scanner (`Music` + `Downloads/Soulseek`), HTTP `Range` streaming, Track/Folder shuffle, ID3v2.4/FLAC tag editor, 6-source online metadata & cover lookup, and template-based tag renamer.
  - **Audiobooks & Audiobookshelf API:** Folder-based player for `/mnt/data/Audiobooks/` with natural-order recursive playback across subdirectories, per-book server-side resume position, **`↻1 Repeat track`**, `−15s`/`+30s` skip, `0.75×`–`2.0×` speed, folder covers, and confirmed delete.
    - **Audiobookshelf clients (e.g. Tome):** select **Audiobookshelf** in Audiobooks, create an app password and enter the generated username and password in the client. Use `https://korraos.local` without `/api`. For a self-signed certificate, check its fingerprint against TLS settings before trusting it. This REST subset supports browsing, covers, direct play, individual file downloads, bookmarks and progress. Resume positions are shared with the web player. No transcoding or OpenID. Revoking the app password also invalidates issued tokens.
  - **Books, OPDS-PSE & Komga API:** Incremental `mmap` + `inotify` EPUB/FB2/PDF/CBZ/CBR library with cover extraction (up to 8 MiB), fullscreen built-in reader, **OPDS 1.2 + OPDS-PSE** page streaming (`/opds`), **Komga REST API** subset (`/api/v1/*`, `/api/v2/*` for Mihon, Koharia, CDisplayEx, Komelia, and Lagrange Reader — comics with `?zero_based=true` streaming + PDFs), and **KOReader Progress Sync** (`/koreader/*`). Creating a **Komga** app password (`System → Security & TLS → App Passwords`) enables Basic Auth, `X-API-Key: username:password`, and shared reading progress across Komga clients, OPDS-PSE, KOReader Sync (`partialMD5`), and the WebUI reader.
  - **Debrid (`korra-debridd`):** Native C downloader (~1.8 MiB RSS) for TorBox, Real-Debrid, AllDebrid, Premiumize, Debrid-Link, Offcloud, PikPak, and Mega-Debrid (magnet, `.torrent`, `.nzb` upload, WebDL + `.incomplete` resume) with **built-in native indexer search** (Torznab, Newznab, Apibay, YTS, Nyaa, RuTor, offline RuTracker SQLite FTS5 ~2.87M releases, and daily JacRed FileDB snapshots) over a private `0600` Unix socket, instant in-memory filter/sort, and network retry backoff.
  - **Knowledge (Offline Survival Library):** Built-in zero-connectivity reference hub — native ZIM reader for offline Wikipedia / MDWiki / iFixit, offline PMTiles vector World Map (MapLibre), Post-Disaster PDF archive, and a durable lock-owning download queue (`transfer.lock`) that survives `korra-webd` restarts and resumes `.part` files after cold boots.
  - **Soulseek (`korra-slskd`):** Native C Soulseek daemon (~1.5 MiB RSS) with search, folder downloads, wishlist, peer share browsing, 20K+ file shares, UPnP IGD, and automatic peer retry recovery.
  - **Console Tools:** Midnight Commander (`mc 4.8.33`) built with native **`S-Lang 2.3.3`** and glibc **`C.UTF-8`** locale for crisp UTF-8 borders, mouse, and Cyrillic filenames over SSH.

## Web UI Screenshots (`v1.5.0`, Synthetic Demo Data)

| Dashboard (Dark, EN) | Dashboard (Light, EN) |
|---|---|
| ![Dashboard Dark](docs/screenshots/01-dashboard-dark.png) | ![Dashboard Light](docs/screenshots/02-dashboard-light.png) |

| Dashboard (RU) | Files (Server-Side Sort, Pagination & Video) |
|---|---|
| ![Dashboard RU](docs/screenshots/03-dashboard-ru.png) | ![Files](docs/screenshots/04-files.png) |

| Syncthing (P2P Sync) | Passwords (KeePass Vault & Versions) |
|---|---|
| ![Syncthing](docs/screenshots/05-syncthing.png) | ![Passwords](docs/screenshots/06-passwords.png) |

| Music Player & Tag Editor | Audiobooks & Audiobookshelf API |
|---|---|
| ![Music](docs/screenshots/07-music.png) | ![Audiobooks](docs/screenshots/08-audiobooks.png) |

| Books (OPDS-PSE, Komga & KOReader Sync) | Debrid (Native Indexer Search & Queue) |
|---|---|
| ![Books](docs/screenshots/09-books.png) | ![Debrid](docs/screenshots/10-debrid.png) |

| Knowledge (Offline ZIM, Maps & Queue) | Soulseek (Native P2P Search) |
|---|---|
| ![Knowledge](docs/screenshots/11-knowledge.png) | ![Soulseek](docs/screenshots/12-soulseek.png) |

| Storage (8 TB EXT4, 24h SMART & Fsck) | System (MCU Battery Protect, NTP & Services) |
|---|---|
| ![Storage](docs/screenshots/13-storage.png) | ![System](docs/screenshots/14-system.png) |

## Measured Comparison: Stock WD 1.04.17 vs KorraOS `v1.5.0` (8 TB SSD)

| Metric | Stock WD 1.04.17 | KorraOS `v1.5.0` (Slot B `/dev/sdd2`) |
|---|---|---|
| Boot time to Wi-Fi + SSH | ~75 s | **<35 s** |
| Rootfs tarball (`rootfs.tar.gz`) | 329 MiB on disk | **`41.9 MiB`** compressed (`Thumb-2` + `zlib-ng` + Samba4 + GnuTLS + Syncthing + ZIM/MapLibre + SQLite + MC) |
| Idle RAM (core NAS stack) | ~120+ MiB used (systemd, 7x Apache2, Twonky, wdmcserver) | **`~24 MiB` used / `~453 MiB` free** (`~51 MiB` with Syncthing + 19K-track `music.idx` active) |
| Swap & SSD endurance | 534 MiB swap partition on SSD | **`256 MiB` ZRAM in RAM**, SSD swap **OFF**, `noatime,nodiratime,commit=60`, weekly `fstrim` |
| Data volume filesystem | exFAT (`ufsd.ko`) | **EXT4** (`7.2 TiB`, verified to `6.53 TiB` physical LBA, 24h SMART history + TRIM + auto-fsck) |
| SMB & WebDAV | Legacy SMB1/SMB2 | **Samba 4.22.11 SMB2/SMB3 only** (`2.1 MiB` RSS) + native **RFC 4918 WebDAV** |
| Web UI & HTTPS | Apache2 + PHP (>40 MiB RSS, HTTP only) | **`korra-webd` `~3.0 MiB` RSS** (GnuTLS TLS 1.3, OPDS-PSE/Komga/ABS/ZIM, RAM `gzip -9` UI, `sendfile`, `0.0 Hz` idle) |
| `zlib` compression on Cortex-A7 | Scalar `libzlib` (`9.6 MiB/s` deflate `-1`) | **`zlib-ng` NEON (`17.5 MiB/s`, `+82%` deflate / `+50%` inflate)** |
| SSH / SFTP throughput | Legacy Dropbear small-code | **Full-speed `Thumb-2` Dropbear `-W 262144` (up to `14.0 MB/s` SCP)** |

## Documentation

- [Russian README](README.ru.md)
- [`CHANGELOG.md`](CHANGELOG.md) — full release history (`v1.0.0` – `v1.5.0`)
- [`STATUS.md`](STATUS.md) — project status and hardware benchmarks
- [`HARDWARE.md`](HARDWARE.md) — verified hardware specs, multi-LUN layout, and feature matrix
- [`docs/INSTALL_AND_BUILD.md`](docs/INSTALL_AND_BUILD.md) — installation, OTA, and Buildroot build instructions
- [`docs/SECURITY_AUDIT.md`](docs/SECURITY_AUDIT.md) — security hardening & audit summary
- [`docs/MCU_PROTOCOL.md`](docs/MCU_PROTOCOL.md) — STM32F0 UART protocol & battery protection notes
- [`docs/SSD_8TB_GUIDE.md`](docs/SSD_8TB_GUIDE.md) — 8 TB SSD unlock & EXT4 setup guide
- [`docs/UART_AND_RECOVERY.md`](docs/UART_AND_RECOVERY.md) — UART console & fail-safe recovery
- [`TEST_RESULTS.md`](TEST_RESULTS.md) — physical hardware & CI verification evidence

## License & Disclaimer

- **KorraOS original sources** (`src/korra-*`, `webui/`, `scripts/`, `buildroot-external/`) are licensed under the **MIT License** ([`LICENSE`](LICENSE)).
- **Third-party open-source packages** bundled in release rootfs images retain their respective licenses (GPL-2.0/3.0, LGPL-2.1, MPL-2.0, Apache-2.0, BSD, MIT). See [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md) for the full component list and corresponding source code instructions.
- **No proprietary vendor files redistributed:** stock WD firmware images, STM32F0 MCU binaries, and proprietary kernel modules (`8811au.ko`, `8189es.ko`, `ufsd.ko`, `jnl.ko`) are **not** distributed in this repository or in release archives. Local helper scripts are provided so device owners can extract/patch files from their own legally obtained stock firmware.
- **Trademarks:** KorraOS is an independent, unofficial community project and is **not** affiliated with, endorsed by, or sponsored by Western Digital Corporation. *Western Digital*, *WD*, and *My Passport* are registered trademarks of Western Digital Corporation and are used solely to identify hardware compatibility. Flashing custom firmware is done at your own risk and may void any remaining manufacturer warranty.

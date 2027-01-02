# KorraOS — Ultra-Lightweight Custom Firmware for WD My Passport Wireless SSD

> **Languages:** **English** | [Русский](README.ru.md)

**KorraOS** is a standalone, ultra-lightweight, privacy-first Linux firmware built with Buildroot for the **WD My Passport Wireless SSD** (board codename `KORRA`, Realtek RTD1195PN dual-core ARMv7 Cortex-A7, 512 MiB RAM).

> **Current release**: **[`v1.10.0`](https://github.com/ruslan-k/wd-my-passport-wireless-ssd-korraos/releases/tag/v1.10.0)** — hardware-verified on physical WD My Passport Wireless SSD with unlocked **8 TB SATA SSD** (`Thumb-2` + `zlib-ng` NEON userspace, `~24 MiB` idle RAM, dual-band Wi-Fi AP+STA, `korraos.local` mDNS, native HTTPS TLS 1.3, **Debrid IMDb + AI Consensus Recommendations**, **Lightweight Videos Player with Zero-Reencode CMAF Remux & Offline Subtitle Fonts**, **Remote Access via Tailscale + Public Tailscale Funnel + Cloudflare/Pinggy Quick Tunnels**, **Native Telegram Alerts, ChatOps Bot & Telegram 2FA**, Samba 4.22.11 SMB3, RFC 4918 WebDAV, Zero-Knowledge KeePass Vault with version history, Syncthing P2P, Soulseek, Debrid with native indexer search, Native Photos & Camera RAW Gallery, Music Player + OpenSubsonic 1.16.1 + Offline Radio Engine + Homonym-Safe Enricher + ListenBrainz Scrobbling, Read-Only SD Card Files & Photos Browsing + Auto-Unmount, Audiobooks + Audiobookshelf API, Books + OPDS-PSE + Komga API + KOReader Sync, offline Knowledge & Lastbook library with ZIM & vector maps, Baobab-style Disk Usage Analyzer, 24h temperature/network telemetry, hardware STM32F0 battery protection, and Ed25519-signed A/B OTA). See [`CHANGELOG.md`](CHANGELOG.md), [`STATUS.md`](STATUS.md), and [`TEST_RESULTS.md`](TEST_RESULTS.md).

## Key Features (`v1.10.0`)

- **Cortex-A7 Performance & Endurance:** Full **`Thumb-2`** + `-flto=auto` build with NEON-accelerated **`zlib-ng`** (`+82%` deflate / `+50%` inflate on live RTD1195PN), `0.0 Hz` idle daemons, `256 MiB` ZRAM (`lzo`, SSD swap OFF), `noatime,nodiratime,commit=60` on `/` & `/mnt/data`, live 12h battery trend sparkline & 24h RAM temperature/network/SMART telemetry, Baobab-style **Storage Disk Usage Analyzer** (Sunburst & Treemap), weekly battery/fsck-safe SSD `fstrim`, and automatic EXT4 `fsck` on unclean shutdown.
- **Hardware Preservation (`korra-hwd` & `korra-import`):** Event-driven native C daemon (`~556 KiB` RSS) for STM32F0 MCU telemetry (battery %, mV, 4-channel thermal sensors), **Hardware Battery Protection** (custom STM32F0 NVDC charge-pause firmware — 80%/75% or custom 50–95% limit on USB wall power), adaptive low-battery download hold (≤20% on battery), idle auto-poweroff on battery, physical Power & SD-Copy buttons (`/dev/gpio`), LEDs, verified SHA-256 exFAT/FAT32 SDXC & USB-A deduplicated import (with automatic in-RAM `rtksd_mod` **UHS-I `SDR50` 100 MHz + `400 ms` hotplug debounce** compatibility patch in `S05korra-modules`, queue tuning, sector-0 probe, automatic remount recovery & guaranteed post-import auto-unmount), and USB 3.0 DAS hot-switch.
- **Networking, Discovery & Security:** Dual-band Wi-Fi (`hostapd 2.12` 5 GHz + 2.4 GHz) + concurrent home Wi-Fi STA uplink with fail-safe AP auto-off, fallback AP passphrase management in `Network → Wi-Fi & AP` (default-AP warning suppressed when STA uplink is connected or local `hostapd` is off), native C mDNS/Bonjour (`korraos.local`), native **GnuTLS TLS 1.2/1.3 HTTPS** with auto-generated ECDSA P-256 cert, DNS rebinding protection, default-deny **`iptables` firewall**, scoped revocable **App Passwords** (`webdav`, `opds`, `audiobookshelf`, `komga`, `subsonic`), Dropbear SSH/SFTP (`-W 262144`, up to `14 MB/s`), **Samba 4.22.11 SMB2/SMB3** (SMB1 & anonymous rejected, optional enable/disable), **RFC 4918 WebDAV (`/dav/`)**, kernel 3.10 sysctl hardening, `SNTPv4` + zero-tzdata `TZif2` timezones, **Ed25519-signed A/B OTA updates** (`korra-ota-verify` with downgrade guard), and **data-safe hardware password & network reset** (hold **Power + SD Copy** ~10 s → stops internet tunnels, clears Telegram 2FA, resets Web UI password to `korra`, firewall STA rules & default AP without touching `/mnt/data` or SSH keys; see [`docs/UART_AND_RECOVERY.md`](docs/UART_AND_RECOVERY.md#5-password--network-recovery-without-data-loss)).
- **Remote Access, Telegram Alerts/ChatOps & 2FA (`v1.8.0`):**
  - **Tailscale `1.106.6` (`userspace-networking`, 0 kernel `TUN`) & Tailscale Funnel:** private Tailnet HTTPS Serve (`unix:/run/korra-webd-tunnel.sock`) plus on-demand public **Tailscale Funnel** (`https://<node>.<tailnet>.ts.net`, Let's Encrypt HTTPS, no timeout by default, no 429/upload caps, no custom domain needed).
  - **Quick Tunnels (`Cloudflare 2026.12.2` + automatic `Pinggy Free` fallback):** temporary public HTTPS links with strict ephemeral `Host:` allowlist, configurable auto-stop TTL timer, and automatic fallback to Pinggy Free (SSH/443) when `trycloudflare.com` rate-limits (HTTP `429`).
  - **Native Telegram Bot (`korra-tgd`) & Two-Factor Authentication:** unprivileged C daemon (`libcurl`) for health/power/thermal/SSD/security/import alerts (with optional alert channel), owner-only ChatOps commands (`/status`, `/funnel on|off`, `/cf on|off`, `/ts on|off`, `/logout`, `/alerts`), and **Telegram 2FA** (1-tap Push **Approve / Deny & Block** + 6-digit OTP + 8 offline single-use backup codes + revocable Trusted Browsers + per-tunnel remote policies blocking admin ops by default).
- **Built-in Apps & Media Suite (Offline Web UI, EN/RU, Dark/Light):**
  - **Files:** Quantum-style file manager with Solid Explorer-style lazy-loaded **Dual Panel** mode (`Alt+2`), breadcrumbs, server-side directory sorting (`name`/`size`/`mtime`/`hidden`), 200-entry pagination for large folders, recursive search, EXIF JPEG thumbnails, **Read-Only SD Card switcher & safe ⏏ Unmount SD** (`?root=sd`), multi-select (`Copy`/`Cut`/`Paste`/`Move to folder` with Tab autocomplete), shared-library group-write preservation, inline text/code editor, and direct browser video/audio/photo/PDF preview (`.mp4`, `.mkv`, `.webm`, `.mov`, `.ogv`, etc.) with central SSD-stored video resume positions (`.korraos/video/state.conf`).
  - **Videos (Zero-Reencode CMAF + WASM Legacy Player, Online Subtitles & Auto-Sync, `v1.9.0`):** Dedicated `~/Videos`-jailed library with posters, natural sorting, Continue Watching, chapter markers, external player handoff (`M3U`/`VLC`/`IINA`/`Infuse`), Direct Play + live zero-reencode fMP4/CMAF remux (`-threads 2`, `2 s` GOP fragments, proactive MSE eviction, slim LGPL-only **FFmpeg `6.1.5`** with Matroska attachment-skip patch), **browser-side LGPL FFmpeg WASM legacy decoder** (`mpeg4`/XviD/DivX, `mpeg2video`, `mpeg1video`, `h263`, `mjpeg`, `vc1`, `wmv3` with WebGL rendering, background-tab playback & PTS-aligned audio), **Online Subtitles** (OpenSubtitles.com REST API v1 + Stremio v3 fallback, dedupe, homonym pills), **multi-point Auto Subtitle Sync** (native C 8 kHz `FC`/mid-side VAD + 7-scale 50 Hz FFT & optional on-demand browser TinyASR WASM packs `EN/RU/UK`), Stremio-style live subtitle styling & sync (`Aa`, `G`/`H` hotkeys, per-video track/sync & global style persistence), 5s auto-hiding controls, click-to-play/pause, and **7 self-hosted offline variable WOFF2 Cyrillic+Latin fonts** (SIL OFL 1.1, lazy-loaded).
  - **Photos (Native Gallery & Zero-Copy Camera RAW Viewer):** SQLite-indexed gallery with timeline/folder browsing, lightbox with EXIF/histogram/zebra overlays, lossless ±90° JPEG rotation, zero-copy embedded preview extraction from camera RAW files (`.RAF`, `.CR2`/`.CR3`, `.NEF`, `.ARW`, `.DNG`, `.ORF`, `.RW2`), and **Read-Only SD Card photo browsing** (`?source=sd`) backed by an ephemeral RAM SQLite index (`/run/korra-sd-photos.sqlite` — 0 SSD/SD writes).
  - **Syncthing:** Low-RAM P2P synchronization (`v2.2.0`, SQLite `index-v2` on SSD, `0600` secrets, live transfer rates, scan progress, QR pairing, `.stignore` editor, `ignorePerms`, and `Receive Only` revert).
  - **Passwords (Zero-Knowledge KeePass Vault):** Client-side KDBX 3.1/4.x (`Argon2id`/`Argon2d`/`AES-KDF` in a Web Worker, ChaCha20/AES-256, 2FA TOTP, CSPRNG generator) synced atomically over `/dav/` with KeePassium/Strongbox/KeePassDX/KeePassXC. **Versions** shows the current encrypted file and up to 30 previous versions stored alongside each database in `<folder>/.korra-vaults/<database>/<revision>.kdbx` (hidden from WebDAV and Files, readable by Syncthing in shared folders as `0750`/`0640`).
  - **Music, OpenSubsonic 1.16.1, Offline Radio & ListenBrainz Scrobbling:**
    - Dual-root incremental `mmap` + `inotify` scanner (`Music` + `Downloads/Soulseek`, supporting long >128-byte track filenames), HTTP `Range` streaming, Track/Folder shuffle, ID3v2.4/FLAC tag editor, 6-source online metadata & cover lookup, and template-based tag renamer.
    - **Native OpenSubsonic 1.16.1 REST API (`/rest/*`, 0 extra daemons):** Strictly isolated to the primary `Music` folder (`root_idx == 0`) with revocable `subsonic` App Passwords (`apiKeyAuthentication`), zero-copy streaming/covers, fast incremental sync manifest (`GET /rest/korraSyncManifest.view`), and album-level offline radio catalog sync (`GET /rest/korraRadioCatalog.view`) for DAPs such as [`fiio-m6-gabagoolOS`](https://github.com/ruslan-k/fiio-m6-gabagoolOS), Symfonium, Feishin, Tempo, and Amperfy.
    - **Offline Radio Engine & Album-First Homonym-Safe Enricher:** Artist Radio (TF-IDF cosine style similarity, Mood Jaccard overlap, Era/BPM proximity & diversity interleaving), Mood Radio (mood-only tags), and Top-100 alphabetical Genre/Style Radio with `< 1 ms` RAM-cached options. Optional background album-first enricher queries free keyless sources (Deezer, MusicBrainz, ListenBrainz, Bandcamp, TheAudioDB + optional Discogs) without modifying audio files, separates true homonym artists via MusicBrainz UUIDs, and auto-resumes across power cycles with zero-write RAM status.
    - **Native ListenBrainz Scrobbling (`Music` folder only):** Direct GnuTLS API v1 client (`playing_now`, `single`, batch `import`) with persistent offline queue (up to 2,000 listens) and optional OpenSubsonic scrobble forwarding.
  - **Audiobooks & Audiobookshelf API:** Folder-based player for `/mnt/data/Audiobooks/` with natural-order recursive playback across subdirectories, per-book server-side resume position, **`↻1 Repeat track`**, `−15s`/`+30s` skip, `0.75×`–`2.0×` speed, folder covers, and confirmed delete.
    - **Audiobookshelf clients (e.g. Tome):** create an **Audiobookshelf** app password and connect to `https://korraos.local` (without `/api`) for browsing, covers, direct play, file downloads, bookmarks, and shared progress.
  - **Books, OPDS-PSE & Komga API:** Incremental `mmap` + `inotify` EPUB/FB2/PDF/CBZ/CBR library with cover extraction (up to 8 MiB), fullscreen built-in reader, **OPDS 1.2 + OPDS-PSE** page streaming (`/opds`), **Komga REST API** subset (`/api/v1/*`, `/api/v2/*` for Mihon, Koharia, CDisplayEx, Komelia, and Lagrange Reader), and **KOReader Progress Sync** (`/koreader/*`).
  - **Debrid (`korra-debridd`):** Native C downloader (~1.8 MiB RSS) for TorBox, Real-Debrid, AllDebrid, Premiumize, Debrid-Link, Offcloud, PikPak, and Mega-Debrid (magnet, `.torrent`, `.nzb` upload, WebDL + `.incomplete` resume) with **built-in native indexer search** (Torznab, Newznab, Apibay, YTS, Nyaa, RuTor, **Knaben**, **Torrents-CSV**, **TheRARBG**, offline RuTracker SQLite FTS5, and daily JacRed FileDB snapshots) over a private `0600` Unix socket, direct **IMDb Watchlist** (`ur...`/`ls...`, configured in Settings, 30-day monthly auto-sync, 1-click search), and **IMDb + Optional AI Recommendations** (`v1.10.0`: Auto Taste Profile from IMDb `userRatings`, IMDb Similar & Discovery, 3-state subgenre filter chips, 11 AI providers incl. OpenCode Go/Zen & local Ollama with IMDb GraphQL verification and re-ranking, consensus tiers `3/3 → 2/3 → 1/3`, and `Hide already downloaded`).
  - **Knowledge (Offline Survival Library):** Built-in zero-connectivity reference hub — native ZIM reader with bounded LRU eviction for offline Wikipedia / MDWiki / iFixit, offline PMTiles vector World Map (MapLibre), native ZIP64 Lastbook library & Post-Disaster PDF archive, and a durable lock-owning download queue (`transfer.lock`) that resumes `.part` files across reboots.
  - **Soulseek (`korra-slskd`):** Native C Soulseek daemon (~1.5 MiB RSS) with search, folder downloads with persistent queue state & live progress feedback, Last.fm album recommendations with smart local-library deduplication, wishlist, peer share browsing, 20K+ file shares, UPnP IGD, and automatic peer retry recovery.
  - **Console Tools:** Midnight Commander (`mc 4.8.33`) built with native **`S-Lang 2.3.3`** and glibc **`C.UTF-8`** locale for crisp UTF-8 borders, mouse, and Cyrillic filenames over SSH.

> [!WARNING]
> **Built-in SD Card Slot Compatibility:** The legacy Realtek RTD1195 SD controller and vendor kernel `3.10.24` driver (`rtksd_mod.ko`) frequently fail or drop newer/high-capacity UHS-I SDXC cards in stock `SDR104` mode (~189–208 MHz) and suffer from a `1 ms` hotplug debounce bug. **KorraOS automatically applies a verified 4-instruction in-RAM patch (`S05korra-modules`, 0 SSD writes, no vendor binary redistributed)** that drops only `SDR104` → **`1.8 V UHS-I SDR50` (100 MHz, `PAD_DRIVE=0x3f`, full `CMD19` phase tuning, ~28–36 MB/s)** and raises hotplug debounce to **`400 ms`** (opt-out: `touch /etc/korraos-sd-sdr104`). Hardware controller limits still apply: **SDUC (>2 TB)** is not supported, **UHS-II** cards operate in UHS-I fallback mode, and if a specific card remains electrically incompatible with the built-in slot, use an external **USB card reader** in the USB-A port (`korra-import` supports it directly).

## Web UI Screenshots (`v1.7.0`, Synthetic Demo Data)

| Dashboard (Dark, EN — 24h Network & Thermal Charts) | Dashboard (Light, EN) |
|---|---|
| ![Dashboard Dark](docs/screenshots/01-dashboard-dark.png) | ![Dashboard Light](docs/screenshots/02-dashboard-light.png) |

| Dashboard (RU) | Files (SSD / Read-Only SD Card Switcher & Unmount) |
|---|---|
| ![Dashboard RU](docs/screenshots/03-dashboard-ru.png) | ![Files](docs/screenshots/04-files.png) |

| Photos (Native Gallery, Camera RAW & SD Card) | Music (Albums, Folders & OpenSubsonic) |
|---|---|
| ![Photos](docs/screenshots/05-photos.png) | ![Music](docs/screenshots/06-music.png) |

| Music → Radio (Offline Mood, Style & Artist Radio) | Audiobooks & Audiobookshelf API |
|---|---|
| ![Music Radio](docs/screenshots/07-music-radio.png) | ![Audiobooks](docs/screenshots/08-audiobooks.png) |

| Books (OPDS-PSE, Komga & KOReader Sync) | Passwords (KeePass Vault & Versions) |
|---|---|
| ![Books](docs/screenshots/09-books.png) | ![Passwords](docs/screenshots/10-passwords.png) |

| Syncthing (P2P Sync) | Debrid (Native Indexer Search & Queue) |
|---|---|
| ![Syncthing](docs/screenshots/11-syncthing.png) | ![Debrid](docs/screenshots/12-debrid.png) |

| Soulseek (Native P2P Search & Shares) | Knowledge (Offline ZIM, Maps & Lastbook) |
|---|---|
| ![Soulseek](docs/screenshots/13-soulseek.png) | ![Knowledge](docs/screenshots/14-knowledge.png) |

| Storage (8 TB EXT4, Disk Usage Sunburst & SMART) | Network (Dual-Band AP+STA, mDNS & PHY) |
|---|---|
| ![Storage](docs/screenshots/15-storage.png) | ![Network](docs/screenshots/16-network.png) |

| SD / USB Import (Verified SHA-256 & Auto-Unmount) | System (MCU Battery Protect, NTP & Services) |
|---|---|
| ![SD Import](docs/screenshots/17-import.png) | ![System](docs/screenshots/18-system.png) |

## Measured Comparison: Stock WD 1.04.17 vs KorraOS `v1.10.0` (8 TB SSD)

| Metric | Stock WD 1.04.17 | KorraOS `v1.10.0` (Slot B `/dev/sdd2`) |
|---|---|---|
| Boot time to Wi-Fi + SSH | ~75 s | **<35 s** |
| Rootfs tarball (`rootfs.tar.gz`) | 329 MiB on disk | **`69.79 MiB`** compressed (`Thumb-2` + `zlib-ng` + FFmpeg 6.1.5 LGPL + WASM legacy decoder + Samba4 + GnuTLS + Syncthing + Tailscale + cloudflared + ZIM/MapLibre + SQLite + MC + offline fonts) |
| Idle RAM (core NAS stack) | ~120+ MiB used (systemd, 7x Apache2, Twonky, wdmcserver) | **`~24 MiB` used / `~453 MiB` free** (`~51 MiB` with Syncthing + ~20K-track demo `music.idx`) |
| Swap & SSD endurance | 534 MiB swap partition on SSD | **`256 MiB` ZRAM in RAM**, SSD swap **OFF**, `noatime,nodiratime,commit=60`, weekly `fstrim` |
| Data volume filesystem | exFAT (`ufsd.ko`) | **EXT4** (`7.2 TiB`, verified past 4 TiB physical LBA, 24h SMART history + TRIM + auto-fsck) |
| SMB & WebDAV | Legacy SMB1/SMB2 | **Samba 4.22.11 SMB2/SMB3 only** (`2.1 MiB` RSS) + native **RFC 4918 WebDAV** |
| Web UI & HTTPS | Apache2 + PHP (>40 MiB RSS, HTTP only) | **`korra-webd` `~3.2 MiB` RSS** (GnuTLS TLS 1.3, OpenSubsonic/Radio/Photos/OPDS-PSE/Komga/ABS/ZIM, RAM `gzip -9` UI, `sendfile`, `0.0 Hz` idle) |
| `zlib` compression on Cortex-A7 | Scalar `libzlib` (`9.6 MiB/s` deflate `-1`) | **`zlib-ng` NEON (`17.5 MiB/s`, `+82%` deflate / `+50%` inflate)** |
| SSH / SFTP throughput | Legacy Dropbear small-code | **Full-speed `Thumb-2` Dropbear `-W 262144` (up to `14.0 MB/s` SCP)** |

## Documentation

- [Russian README](README.ru.md)
- [`CHANGELOG.md`](CHANGELOG.md) — full release history (`v1.0.0` – `v1.10.0`)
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

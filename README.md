# KorraOS — Ultra-Lightweight Custom Firmware for WD My Passport Wireless SSD

**KorraOS** is a standalone, ultra-lightweight, privacy-first Linux firmware built with Buildroot for the **WD My Passport Wireless SSD** (board codename `KORRA`, Realtek RTD1195PN dual-core ARMv7 Cortex-A7, 512 MiB RAM).

> **Current release**: **[`v1.0.13`](https://github.com/ruslan-k/wd-my-passport-wireless-ssd-korraos/releases/tag/v1.0.13)** — hardware-verified on physical WD My Passport Wireless SSD with unlocked **8 TB Samsung 870 QVO** (`Thumb-2` + `zlib-ng` NEON userspace, `~22 MiB` idle RAM, dual-band Wi-Fi AP+STA, `korraos.local` mDNS, native HTTPS TLS 1.3, Samba 4.22.11 SMB3, RFC 4918 WebDAV, Zero-Knowledge KeePass Vault, Syncthing P2P, Soulseek, Debrid, Music Player + Tag Editor, Audiobooks Player, Books + OPDS 1.2 + KOReader Sync, hardware STM32F0 battery protection, and fail-safe A/B OTA). See [`CHANGELOG.md`](CHANGELOG.md), [`STATUS.md`](STATUS.md), and [`TEST_RESULTS.md`](TEST_RESULTS.md).

## Key Features (`v1.0.13`)

- **Cortex-A7 Performance & Endurance:** Full **`Thumb-2`** + `-flto=auto` build with NEON-accelerated **`zlib-ng`** (`+82%` deflate / `+50%` inflate on live RTD1195PN), `0.0 Hz` idle daemons, `256 MiB` ZRAM (`lzo`, SSD swap OFF), `noatime,nodiratime,commit=60` on `/` & `/mnt/data`, weekly battery/fsck-safe SSD `fstrim`, and automatic EXT4 fsck on unclean shutdown.
- **Hardware Preservation (`korra-hwd`):** Event-driven native C daemon (`~556 KiB` RSS) for STM32F0 MCU telemetry (battery %, mV, 4-channel thermal sensors), **Hardware Battery Protection** (custom STM32F0 NVDC charge-pause firmware — 80%/75% or custom 50–95% limit on USB wall power), idle auto-poweroff on battery, physical Power & SD-Copy buttons (`/dev/gpio`), LEDs, exFAT/FAT32 SDXC & USB-A deduplicated import, and USB 3.0 DAS hot-switch.
- **Networking, Discovery & Security:** Dual-band Wi-Fi (`hostapd 2.12` 5 GHz + 2.4 GHz) + concurrent home Wi-Fi STA uplink with fail-safe AP auto-off, native C mDNS/Bonjour (`korraos.local`), native **GnuTLS TLS 1.2/1.3 HTTPS** with auto-generated ECDSA P-256 cert, Dropbear SSH/SFTP (`-W 262144`, up to `14 MB/s`), **Samba 4.22.11 SMB2/SMB3** (SMB1 & anonymous rejected, optional enable/disable), **RFC 4918 WebDAV (`/dav/`)**, kernel 3.10 sysctl hardening, and `SNTPv4` + zero-tzdata `TZif2` timezones.
- **Built-in Apps & Media Suite (Offline Web UI, EN/RU, Dark/Light):**
  - **Files:** Quantum-style file manager with breadcrumbs, recursive search, EXIF JPEG thumbnails, multi-select (`Copy`/`Cut`/`Paste`/`Move to folder` with Tab autocomplete), inline text/code editor, and direct browser video/audio/photo/PDF preview (`.mp4`, `.mkv`, `.webm`, `.mov`, `.ogv`, etc.) with central SSD-stored video resume positions (`.korraos/video/state.conf`).
  - **Syncthing:** Low-RAM P2P synchronization (`v2.2.0`, SQLite `index-v2` on SSD, `0600` secrets, QR pairing, `.stignore` editor, `Receive Only` revert).
  - **Passwords (Zero-Knowledge KeePass Vault):** Client-side KDBX 3.1/4.x (`Argon2id`/`Argon2d`/`AES-KDF` in a Web Worker, ChaCha20/AES-256, 2FA TOTP, CSPRNG generator) synced atomically over `/dav/` with KeePassium/Strongbox/KeePassDX/KeePassXC. **Versions** shows the current encrypted file and up to 30 previous versions stored alongside each database in `<folder>/.korra-vaults/<database>/<revision>.kdbx` (hidden from WebDAV and Files, readable by Syncthing in shared folders as `0750`/`0640`). Lock the vault, pick a version and choose **Restore**; the replaced copy stays in history and SHA-256 is verified before publishing. External changes in discovered vault folders are captured while the web service runs.
  - **Music:** Dual-root incremental `mmap` + `inotify` scanner (`Music` + `Downloads/Soulseek`), HTTP `Range` streaming, Track/Folder shuffle, ID3v2.4/FLAC tag editor, 6-source online metadata & cover lookup, and template-based tag renamer.
  - **Audiobooks:** Folder-based player for `/mnt/data/Audiobooks/` with natural-order recursive playback across subdirectories, per-book server-side resume position, **`↻1 Repeat track`**, `−15s`/`+30s` skip, `0.75×`–`2.0×` speed, folder covers, and confirmed delete.
    - **Audiobookshelf clients (e.g. Tome):** select **Audiobookshelf** in Audiobooks, create an app password and enter the generated username and password in the client. Use `https://korraos.local` without `/api`. For a self-signed certificate, check its fingerprint against TLS settings before trusting it. This REST subset supports browsing, covers, direct play, individual file downloads, bookmarks and progress. Resume positions are shared with the web player. No transcoding or OpenID. Revoking the app password also invalidates issued tokens.
  - **Books & OPDS:** Incremental `mmap` + `inotify` EPUB/FB2/PDF/CBZ/CBR library with cover extraction, **OPDS 1.2 + OPDS-PSE** page streaming (`/opds`), **Komga REST API** subset (`/api/v1/*`, `/api/v2/*` for Mihon, Koharia, CDisplayEx, Komelia), and **KOReader Progress Sync** (`/koreader/*`). Creating a **Komga** app password (`Settings → Security → App Passwords`) enables Basic Auth, `X-API-Key: username:password`, and shared comic reading progress across Komga clients, OPDS-PSE `pse:lastRead`, KOReader partial-MD5 sync, and the built-in web reader.
  - **Soulseek & Debrid:** Native C Soulseek daemon (`korra-slskd`, UPnP IGD, wishlist, browse, 20K+ file shares) and native C Debrid client (`korra-debridd` for TorBox, Real-Debrid, AllDebrid, Premiumize, etc. with magnet/torrent/NZB/webdl + `.incomplete` resume).
  - **Console Tools:** Midnight Commander (`mc 4.8.33`) built with native **`S-Lang 2.3.3`** and glibc **`C.UTF-8`** locale for crisp UTF-8 borders, mouse, and Cyrillic filenames over SSH.

## Web UI Screenshots (`v1.0.13`, Demo Data)

| Dashboard (Dark, EN) | Dashboard (Light, EN) |
|---|---|
| ![Dashboard Dark](docs/screenshots/01-dashboard-dark.png) | ![Dashboard Light](docs/screenshots/02-dashboard-light.png) |

| Dashboard (RU) | Files (Quantum Manager & Video Resume) |
|---|---|
| ![Dashboard RU](docs/screenshots/03-dashboard-ru.png) | ![Files](docs/screenshots/04-files.png) |

| Syncthing (P2P Sync) | Passwords (Zero-Knowledge KeePass Vault) |
|---|---|
| ![Syncthing](docs/screenshots/05-syncthing.png) | ![Passwords](docs/screenshots/06-passwords.png) |

| Music Player & Tag Editor | Audiobooks Player (Resume & Repeat Track) |
|---|---|
| ![Music](docs/screenshots/07-music.png) | ![Audiobooks](docs/screenshots/08-audiobooks.png) |

| Books, OPDS 1.2 & KOReader Sync | Debrid Client (Magnet / NZB / WebDL) |
|---|---|
| ![Books](docs/screenshots/09-books.png) | ![Debrid](docs/screenshots/10-debrid.png) |

| Storage (8 TB EXT4, SMART & Fsck) | System (MCU Battery Protect, Time, ZRAM, TLS & OTA) |
|---|---|
| ![Storage](docs/screenshots/11-storage.png) | ![System](docs/screenshots/12-system.png) |

## Measured Comparison: Stock WD 1.04.17 vs KorraOS `v1.0.13` (8 TB SSD)

| Metric | Stock WD 1.04.17 | KorraOS `v1.0.13` (Slot B `/dev/sdd2`) |
|---|---|---|
| Boot time to Wi-Fi + SSH | ~75 s | **<35 s** |
| Rootfs tarball (`rootfs.tar.gz`) | 329 MiB on disk | **`37.5 MiB`** compressed (`Thumb-2` + `zlib-ng` + Samba4 + GnuTLS + Syncthing + MC) |
| Idle RAM (core NAS stack) | ~120+ MiB used (systemd, 7x Apache2, Twonky, wdmcserver) | **`~21–24 MiB` used / `~455 MiB` free** (`~51 MiB` with Syncthing + 19K-track `music.idx` active) |
| Swap & SSD endurance | 534 MiB swap partition on SSD | **`256 MiB` ZRAM in RAM**, SSD swap **OFF**, `noatime,nodiratime,commit=60`, weekly `fstrim` |
| Data volume filesystem | exFAT (`ufsd.ko`) | **EXT4** (`7.2 TiB`, verified to `6.53 TiB` physical LBA, SMART + TRIM + auto-fsck) |
| SMB & WebDAV | Legacy SMB1/SMB2 | **Samba 4.22.11 SMB2/SMB3 only** (`2.0 MiB` RSS) + native **RFC 4918 WebDAV** |
| Web UI & HTTPS | Apache2 + PHP (>40 MiB RSS, HTTP only) | **`korra-webd` `~2.1 MiB` RSS** (GnuTLS TLS 1.3, RAM `gzip -9` UI, `sendfile`, `0.0 Hz` idle) |
| `zlib` compression on Cortex-A7 | Scalar `libzlib` (`9.6 MiB/s` deflate `-1`) | **`zlib-ng` NEON (`17.5 MiB/s`, `+82%` deflate / `+50%` inflate)** |
| SSH / SFTP throughput | Legacy Dropbear small-code | **Full-speed `Thumb-2` Dropbear `-W 262144` (up to `14.0 MB/s` SCP)** |

## Documentation

- [Russian README](README.ru.md)
- [`CHANGELOG.md`](CHANGELOG.md) — full release history (`v1.0.0` – `v1.0.13`)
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

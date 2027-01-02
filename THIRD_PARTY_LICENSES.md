# Third-Party Licenses & Source Compliance

KorraOS original sources (`src/korra-hwd`, `src/korra-webd`, `src/korra-slskd`, `src/korra-debridd`, `src/korra-mdnsd`, `src/korra-sntp`, `src/korra-tgd`, `src/korra-ota-verify`, `webui/`, `scripts/`, `buildroot-external/`) are licensed under the **MIT License** ([`LICENSE`](LICENSE)).

KorraOS release images (`rootfs.tar.gz`) are built using **Buildroot 2025.02.20 LTS** and incorporate the following open-source userspace components and GPL kernel modules, each governed by its respective upstream license:

| Component | Version | License |
|---|---|---|
| Buildroot | 2025.02.20 LTS | GPL-2.0-or-later |
| GNU C Library (glibc) | 2.41 | LGPL-2.1-or-later |
| BusyBox | 1.37.0 | GPL-2.0-only |
| Dropbear SSH | 2026.93 | MIT |
| gesftpserver | upstream | GPL-2.0-or-later |
| Samba | 4.22.11 | GPL-3.0-or-later |
| GnuTLS | 3.8.x | LGPL-2.1-or-later |
| Syncthing | v2.2.0 | MPL-2.0 |
| Tailscale (`tailscaled` / `tailscale`) | 1.106.6 | BSD-3-Clause |
| Cloudflare Tunnel (`cloudflared`) | 2026.12.2 | Apache-2.0 |
| FFmpeg (`ffmpeg` / `ffprobe`, LGPL-only build) | 6.1.5 | LGPL-2.1-or-later |
| FFmpeg WASM legacy decoder (`webui/video/legacy-dec.wasm`, LGPL-only build) | 6.1.5 | LGPL-2.1-or-later |
| Bundled Subtitle Fonts (Rubik, Golos Text, Open Sans, Nunito, Roboto Condensed, Literata, JetBrains Mono) | variable WOFF2 | SIL OFL-1.1 |
| Midnight Commander (`mc`) | 4.8.x | GPL-3.0-or-later |
| ncurses | 6.x | MIT-like |
| hostapd / wpa_supplicant | 2.12 | BSD-3-Clause |
| iw / wireless-tools | upstream | ISC / GPL-2.0-only |
| bridge-utils | upstream | GPL-2.0-or-later |
| dnsmasq | 2.90 | GPL-2.0-only or GPL-3.0-only |
| e2fsprogs | 1.47.2 | GPL-2.0-or-later / LGPL-2.1-or-later |
| exfatprogs | 1.2.5 | GPL-2.0-only |
| dosfstools | 4.2 | GPL-3.0-or-later |
| util-linux | 2.40.x | GPL-2.0-or-later / LGPL-2.1-or-later |
| smartmontools | 7.4 | GPL-2.0-or-later |
| hdparm | 9.65 | BSD-style |
| parted | 3.8 | GPL-3.0-or-later |
| iproute2 | 6.14.0 | GPL-2.0-only |
| rsync | 3.5.2 | GPL-3.0-or-later |
| curl / libcurl | 8.23.0 | curl (MIT-like) |
| OpenSSL | 3.x | Apache-2.0 |
| zlib | 1.3.x | Zlib |
| ca-certificates | upstream | MPL-2.0 / GPL-2.0-or-later |
| IANA tzdata | upstream | Public Domain |
| Linux `3.10.24` out-of-tree modules (`zsmalloc.ko`, `zram.ko`, `squashfs.ko`) | 3.10.24 | GPL-2.0-only |

## Corresponding Source Code (GPL / LGPL / MPL Compliance)

All open-source packages shipped in KorraOS binary releases can be reproduced from source using this repository:

- **Buildroot & all userspace packages:** built unmodified (plus the patches in `buildroot-external/board/wd/korra/patches/`, including `ffmpeg/0001-matroska-skip-attachments.patch`) from upstream **Buildroot 2025.02.20 LTS** (`https://buildroot.org/downloads/buildroot-2025.02.20.tar.xz`) using `buildroot-external/configs/korraos_defconfig` and `scripts/build.sh`.
- **Browser-side FFmpeg WASM legacy decoder (`webui/video/legacy-dec.wasm`, LGPL-2.1-or-later):** built from `src/korra-video-wasm/legacy_dec.c` and unmodified LGPL-only upstream FFmpeg `6.1.5` (`--disable-gpl --disable-nonfree`) using `scripts/build-video-wasm.sh`. Optional user-downloaded TinyASR packs (`TelegramMessenger/TinyASR`) are **not** bundled in this repository or in release artifacts.
- **Bundled Subtitle Fonts (SIL OFL-1.1):** variable Cyrillic + Latin WOFF2 subsets (`400–700`) sourced from Google Fonts; attribution and license notices are in `webui/fonts/OFL-NOTICE.txt`.
- **Syncthing v2.2.0 (MPL-2.0):** official unmodified upstream release binary (`syncthing-linux-arm-v2.2.0.tar.gz`, SHA-256 verified in `buildroot-external/package/korra-syncthing/korra-syncthing.hash`); corresponding upstream source is available at `https://github.com/syncthing/syncthing/releases/tag/v2.2.0`.
- **Tailscale 1.106.6 (BSD-3-Clause):** official unmodified upstream static ARM binary (`tailscale_1.106.6_arm.tgz`, SHA-256 verified in `buildroot-external/package/korra-tailscale/korra-tailscale.hash`); upstream source at `https://github.com/tailscale/tailscale`.
- **cloudflared 2026.12.2 (Apache-2.0):** official unmodified upstream static ARM binary (`cloudflared-linux-arm`, SHA-256 verified in `buildroot-external/package/korra-cloudflared/korra-cloudflared.hash`); upstream source at `https://github.com/cloudflare/cloudflared`.
- **Linux 3.10.24 GPL-2.0 modules (`zsmalloc.ko`, `zram.ko`, `squashfs.ko`):** built by `scripts/build-zram-module.sh` from Western Digital's official GPL-2.0 source archive for the WD My Passport Wireless SSD (`GPL_Source_Code`, Linux `3.10.24-rtk-nas`).

## Vendor Proprietary Software & Trademarks

- Proprietary vendor binaries — including the stock STM32F0 MCU firmware (`MCU_STM32F0_*.bin`), `mcu_daemon`, and proprietary kernel modules (`8811au.ko`, `8189es.ko`, `ufsd.ko`, `jnl.ko`) — are **not** distributed in this repository or in release artifacts.
- Helper scripts (`scripts/extract-vendor-modules.sh`, `scripts/build-mcu-battery-protect.py`) operate locally on firmware legally obtained by the hardware owner.
- KorraOS is an independent community project and is not affiliated with, endorsed by, or sponsored by Western Digital Corporation. All product names and trademarks belong to their respective owners.

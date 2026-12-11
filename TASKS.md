# KorraOS — Task Tracker

## P0 — Hardware Baseline (DONE)
- [x] Verify autonomous boot with Samsung 870 QVO 8 TB and patched ASM1151W bridge (v1007)
- [x] Verify SMART (`-d sat`) and TRIM support through bridge
- [x] Back up SPI NOR (`/dev/mtd0`, 8 MiB) privately with SHA-256 verification
- [x] Back up `/dev/sdc1` boot files (kernel, DTB, rescue, audio) privately with SHA-256 verification
- [x] Back up 4 GiB HiddenV1..3 image privately with SHA-256 verification
- [x] Audit stock RAM/CPU/kernel config/partition layout/Wi-Fi capabilities
- [x] Initialize repository structure and persistent engineering logs (`STATUS.md`, `TASKS.md`, `DECISIONS.md`, `HARDWARE.md`, `TEST_RESULTS.md`)

## P1 — Bootable Minimal Linux (DONE)
- [x] Create Buildroot external tree (`buildroot-external/`) with `korraos_defconfig` (ARMv7 Cortex-A7, glibc, Linux 3.10 headers, BusyBox, Dropbear, e2fsprogs, Samba 4.22.11, iw, wpa_supplicant, hostapd, dnsmasq)
- [x] Build `zsmalloc.ko`, `zram.ko`, and `squashfs.ko` against exact vendor kernel `3.10.24-rtk-nas`
- [x] Extract clean vendor `.ko` driver bundle script (non-redistributable modules copied from user's stock firmware)
- [x] Build KorraOS rootfs image (`23 MiB` compressed / `61 MiB` unpacked, `66 MiB` on `/dev/sdd2`)
- [x] Implement safe non-SPI-destructive Slot B (`/dev/sdd2`) fail-safe selector with automatic fallback to stock `/dev/sdd1`
- [x] Boot KorraOS on physical WD device, verify SSH/8 TB block device/idle RAM (`21 MiB`) and CPU (`load 0.03`)

## P2 — Hardware Compatibility (DONE — LIVE VERIFIED)
- [x] Complete STM32F0 MCU UART1 (`/dev/ttyS1`) protocol specification from `mcu_daemon` binary analysis (`docs/MCU_PROTOCOL.md`)
- [x] Implement native C event-driven hardware daemon (`korra-hwd`, 6/6 host tests + 488 KiB ARMv7 RSS verified, `/dev/gpio` physical buttons + `MCU_CMD_SW_POWEROFF` + `chemical_id`)
- [x] Verify live STM32F0 MCU telemetry on physical device (`mcu_version: "5.19 "`, `chemical_id: "0014"`, battery %, charging, mV, 4-channel temps) & dual-band Wi-Fi AP (`KorraOS-5G` ch 40 HT40 + `KorraOS-2G` ch 6)
- [x] Physical hands-on checks: Power button short/long press (`MCU_CMD_SW_POWEROFF 0x19` rail cut), SD Copy physical button press (`gpio-78` -> `SIGUSR2`), physical 128 GB exFAT SDXC & 8 GB USB-A flash import/dedup (SHA-256 PASS), LED visual inspection, USB 3.0 Micro-B DAS hot-switch (`1058:2601` 7.3T EXT4 on host PC), battery-only operation (`korra-hwd` `<=5%` shutdown unit-tested)

## P3 — NAS Functionality (DONE — LIVE VERIFIED ON 8 TB EXT4)
- [x] Linux 3.10.24-compatible EXT4 on 8 TB `/dev/sda2` (`7.2 TiB`, `noatime,nodiratime,commit=60`, full TRIM, backup superblocks at 2.40 TiB & 7.21 TiB, 64 MiB & >4 GiB SHA-256 PASS)
- [x] Dual-band Wi-Fi AP (`KorraOS-5G` + `KorraOS-2G`) + concurrent 5 GHz STA scan (`iw dev wlan1 scan`) + `korra-net`
- [x] Samba 4.22.11 SMB2/SMB3 server (8 MiB SHA-256 PASS over 5 GHz, SMB1 & anonymous rejected) + SFTP (SHA-256 PASS)
- [x] SD/USB import service (`korra-import`) live E2E verified on loopback FAT32 (copy + SHA-256 + deduplication skip)
- [x] ZRAM (`256 MiB` lzo) + SSD-endurance VM tuning (`swappiness=20`, SSD disk swap OFF, `dirty_writeback_centisecs=1500`, 128 MiB tmpfs load test zero OOM, settings persistence verified across OTA)

## P4 — Web Interface (DONE — LIVE E2E VERIFIED)
- [x] Implement native C HTTP/REST backend (`korra-webd`, 480 KiB ARMv7 RSS, 8/8 host HTTP tests, session auth, path jail)
- [x] Build modern ZimaOS/CasaOS-inspired responsive HTML5/CSS/JS frontend (`28.2 KiB` <1 MiB, zero CDN, EN/RU, light/dark)
- [x] Live browser verification & real screenshots on `http://192.168.60.1/` (all 6 tabs, dark/light/RU/EN, File Manager 8 MiB download SHA-256 PASS)

## P5 — Installer & Recovery (DONE — LIVE VERIFIED)
- [x] Implement reproducible build, Slot B installer (`scripts/korra-install.sh`), transactional OTA (`korra-ota` + Slot A selector), and stock revert
- [x] Verify Slot B install, Stock WD 1.04.17 manual revert round-trip (Boot #4), live **fail-safe auto-rollback drill** (`boot-mode=try` + `boot-tried` without `boot-ok` -> auto `stock` -> KorraOS), negative OTA checks, and full CLI + Web UI HTTP transactional OTA update with config/SSH/Samba/AP+STA/vendor-`.ko` preservation

## P6 — Optimization, Testing & Release (v1.0.0 RELEASED)
- [x] Host unit/integration tests + GitHub Actions CI
- [x] 10/10 consecutive warm reboots verified on physical device (`21 MiB` RAM, `MCU 5.19`, `7.2T` EXT4, `256 MiB` ZRAM, HTTP 200 every cycle)
- [x] 8 TB >2 TiB / >4 TiB / **6.53 TiB** live mounted EXT4 R/W + `drop_caches` SHA-256 verification (`14` files >2 TiB, `8` >4 TiB, `2.5 TiB` 64-bit file offset, backup superblocks at `2.40 TiB` & `7.21 TiB`)
- [x] English (`README.md`) & Russian (`README.ru.md`) docs, UART/recovery/8 TB/install/build guides, `THIRD_PARTY_LICENSES.md`, live UI screenshots, Stock vs KorraOS benchmarks, `CHANGELOG.md`, `LICENSE`
- [x] 10/10 physical cold power-off/power-on cycles + hands-on P2 button/SD/USB-DAS checks verified live on hardware (`0` EXT4 recovery/errors across all 10 cycles)
- [x] Final `v1.0.0` `rootfs.tar.gz` (`4c7c5c3d...1d34cd`) live OTA-verified and published as GitHub Release `v1.0.0` with `SHA256SUMS` (RAM-only 24h soak logger active on live `v1.0.0`)

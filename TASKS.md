# KorraOS — Task Tracker

## P0 — Hardware Baseline
- [x] Verify autonomous boot with Samsung 870 QVO 8 TB and patched ASM1151W bridge (v1007)
- [x] Verify SMART (`-d sat`) and TRIM support through bridge
- [x] Back up SPI NOR (`/dev/mtd0`, 8 MiB) privately with SHA-256 verification
- [x] Back up `/dev/sdc1` boot files (kernel, DTB, rescue, audio) privately with SHA-256 verification
- [x] Back up 4 GiB HiddenV1..3 image privately with SHA-256 verification
- [x] Audit stock RAM/CPU/kernel config/partition layout/Wi-Fi capabilities
- [x] Initialize repository structure and persistent engineering logs (`STATUS.md`, `TASKS.md`, `DECISIONS.md`, `HARDWARE.md`, `TEST_RESULTS.md`)

## P1 — Bootable Minimal Linux
- [x] Create Buildroot external tree (`buildroot-external/`) with `korraos_defconfig` (ARMv7 Cortex-A7, glibc, Linux 3.10 headers, BusyBox, Dropbear, e2fsprogs, iw, wpa_supplicant, hostapd, dnsmasq)
- [x] Build `zsmalloc.ko` and `zram.ko` (and verify `squashfs.ko` feasibility) against exact vendor kernel `3.10.24-rtk-nas` (live `insmod` + ZRAM swap verified)
- [x] Extract clean vendor `.ko` driver bundle script (non-redistributable modules extracted from user's stock firmware)
- [x] Build minimal KorraOS rootfs image (`8.1 MiB` compressed / `21 MiB` unpacked, BusyBox init, UART shell, Dropbear SSH, Wi-Fi 5GHz/2.4GHz bring-up)
- [x] Implement safe non-SPI-destructive slot-B (`/dev/sdd2`) boot test path with automatic fallback to stock `/dev/sdd1` (live `--preflight` & `--dry-run` passed)
- [ ] Boot KorraOS on physical WD device, verify UART/SSH/8 TB block device/RAM/CPU idle metrics (awaiting owner approval to write `/dev/sdd2`)

## P2 — Hardware Compatibility
- [x] Complete STM32F0 MCU UART1 (`/dev/ttyS1`) protocol specification from `mcu_daemon` binary analysis (`docs/MCU_PROTOCOL.md`)
- [x] Implement native C event-driven hardware daemon (`korra-hwd`, 6/6 host tests + 480 KiB ARMv7 RSS verified)
- [ ] Verify power button, SD copy button, reset combo, battery/charging/voltage/cycle telemetry, 4-channel temperature, overheat protection, critical battery shutdown, LEDs, DAS/NAS mode on physical device

## P3 — NAS Functionality
- [ ] Safe EXT4 compatibility verification for 8 TB volume on Linux 3.10.24 (>2 TiB and tail-of-disk SHA-256 R/W test)
- [ ] Wi-Fi AP + Client + dual-band mode switching + persistent network profiles + safe recovery (`korra-net` implemented; live hardware test pending)
- [ ] Samba4 SMB2/SMB3 server (no SMB1, auth enabled, user & share management) + SFTP + optional DLNA (`smb.conf` & `S60korra-samba` ready; adding `samba4` package)
- [ ] SD/USB one-button and automatic import service with deduplication, progress, and checksum verification (`korra-import` implemented; live hardware test pending)
- [ ] ZRAM + SSD swap file/partition manager (CLI + API + safe swapoff guard; `zram.ko` live-verified, full load test pending)

## P4 — Web Interface
- [x] Implement native C HTTP/REST backend (`korra-webd`, 480 KiB ARMv7 RSS, 8/8 host HTTP tests, session auth, path jail, no raw shell injection)
- [x] Build modern ZimaOS/CasaOS-inspired responsive HTML5/CSS/JS frontend (~25 KiB <1 MiB, zero CDN, EN/RU, light/dark)
- [ ] Connect & verify remaining live views on booted KorraOS: Dashboard, File Manager (>4 GiB streaming, cancel), Storage (SMART/TRIM), Network, SD/USB Import, System (ZRAM/Swap, Services, Firmware Update, Backup, Diagnostics, Power, LEDs)

## P5 — Installer & Recovery
- [x] Implement reproducible build & installer/updater scripts with preflight, dry-run, hardware check, transactional A/B Slot B install, auto-rollback
- [ ] Verify full Slot B boot, UART/USB recovery, and clean revert to stock WD 1.04.17 on physical hardware

## P6 — Optimization, Testing & Release
- [x] Host unit/integration tests + GitHub Actions CI (green)
- [ ] 10x consecutive cold boot test & 10x shutdown/reboot test
- [ ] 8 TB >2 TiB and end-of-disk R/W SHA-256 test + >4 GiB file test
- [ ] 24-hour stability soak test + stock vs KorraOS RAM/CPU/power/network benchmarks
- [ ] Full English (`README.md`) & Russian (`README.ru.md`) docs, UART pinout, install/recovery/8 TB guides, real UI screenshots, CHANGELOG, LICENSE, GitHub Release

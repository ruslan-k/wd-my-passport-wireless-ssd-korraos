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
- [ ] Create Buildroot external tree (`buildroot-external/`) with `korraos_defconfig` (ARMv7 Cortex-A7, glibc, Linux 3.10 headers, BusyBox, Dropbear, e2fsprogs, iw, wpa_supplicant, hostapd, dnsmasq)
- [ ] Build `zsmalloc.ko` and `zram.ko` (and verify `squashfs.ko` feasibility) against exact vendor kernel `3.10.24-rtk-nas`
- [ ] Extract clean vendor `.ko` driver bundle script (non-redistributable modules extracted from user's stock firmware)
- [ ] Build minimal KorraOS rootfs image (<64 MiB compressed, BusyBox init, UART shell, Dropbear SSH, Wi-Fi 5GHz/2.4GHz bring-up)
- [ ] Implement safe non-SPI-destructive slot-B (`/dev/sdd2`) boot test path with automatic fallback to stock `/dev/sdd1`
- [ ] Boot KorraOS on physical WD device, verify UART/SSH/8 TB block device/RAM/CPU idle metrics

## P2 — Hardware Compatibility
- [ ] Complete STM32F0 MCU UART1 (`/dev/ttyS1`) protocol specification from `mcu_daemon` binary analysis
- [ ] Implement native C event-driven hardware daemon (`korra-hwd`)
- [ ] Verify power button, SD copy button, reset combo, battery/charging/voltage/cycle telemetry, 4-channel temperature, overheat protection, critical battery shutdown, LEDs, DAS/NAS mode on physical device

## P3 — NAS Functionality
- [ ] Safe EXT4 compatibility verification for 8 TB volume on Linux 3.10.24 (>2 TiB and tail-of-disk SHA-256 R/W test)
- [ ] Wi-Fi AP + Client + dual-band mode switching + persistent network profiles + safe recovery
- [ ] Samba4 SMB2/SMB3 server (no SMB1, auth enabled, user & share management) + SFTP + optional DLNA
- [ ] SD/USB one-button and automatic import service with deduplication, progress, and checksum verification
- [ ] ZRAM + SSD swap file/partition manager (CLI + API + safe swapoff guard)

## P4 — Web Interface
- [ ] Implement native C HTTP/REST backend (`korra-webd`) with session auth, CSRF protection, strict validated parameters (no raw shell injection)
- [ ] Build modern ZimaOS/CasaOS-inspired responsive HTML5/CSS/JS frontend (<1 MiB, zero CDN, EN/RU, light/dark)
- [ ] Connect all views to real backend: Dashboard, File Manager (streaming >4 GiB, pagination, cancel), Storage (SMART/TRIM), Network, SD/USB Import, System (ZRAM/Swap, Services, Firmware Update, Backup, Diagnostics, Power, LEDs)

## P5 — Installer & Recovery
- [ ] Implement reproducible build & release packaging scripts (compact update bundle + SHA256SUMS, no 8 TB raw images)
- [ ] Implement installer/updater with preflight, dry-run, hardware check, backup, transactional A/B install, auto-rollback
- [ ] Verify UART/USB recovery and clean revert to stock WD 1.04.17

## P6 — Optimization, Testing & Release
- [ ] Host unit/integration tests + GitHub Actions CI
- [ ] 10x consecutive cold boot test & 10x shutdown/reboot test
- [ ] 8 TB >2 TiB and end-of-disk R/W SHA-256 test + >4 GiB file test
- [ ] 24-hour stability soak test + stock vs KorraOS RAM/CPU/power/network benchmarks
- [ ] Full English (`README.md`) & Russian (`README.ru.md`) docs, UART pinout, install/recovery/8 TB guides, real UI screenshots, CHANGELOG, LICENSE, GitHub Release

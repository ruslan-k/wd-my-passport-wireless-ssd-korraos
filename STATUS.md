# KorraOS — Project Status

Last updated: 2026-12-11
Target hardware: WD My Passport Wireless SSD (KORRA / Realtek RTD1195PN)
Repository: https://github.com/ruslan-k/wd-my-passport-wireless-ssd-custom-fw

## Phase Overview

| Phase | Name | Status | Summary |
|---|---|---|---|
| P0 | Hardware baseline | DONE | Live 8 TB SSD verified on stock FW 1.04.17; SPI NOR (8 MiB), sdc1 boot assets, HiddenV1..3 (4 GiB), and partition tables backed up privately with SHA-256 verification. |
| P1 | Bootable minimal Linux | IN PROGRESS | Setting up Buildroot 2025.02.20 LTS external tree (`korraos_defconfig`) with Linux 3.10.24 headers, glibc, BusyBox, Dropbear, vendor modules, and safe A/B slot B (`/dev/sdd2`) boot path. |
| P2 | Hardware compatibility | PENDING | MCU UART1 protocol reverse engineering started; will implement event-driven `korra-hwd` (buttons, LEDs, battery, thermal, safe shutdown, DAS/NAS mode). |
| P3 | NAS functionality | PENDING | EXT4 8 TB data volume, dual-band Wi-Fi AP/STA, SMB2/SMB3 (Samba4), SFTP, SD/USB import, ZRAM (`zram.ko` for 3.10.24) + swap management. |
| P4 | Web interface | PENDING | Lightweight C HTTP/API daemon (`korra-webd`) + modern zero-framework responsive HTML5/CSS/JS UI (ZimaOS/CasaOS inspired, EN/RU, light/dark). |
| P5 | Installer and recovery | PENDING | Preflight, dry-run, checksum verification, transactional A/B install on `/dev/sdd2`, auto-rollback, UART/USB recovery, stock revert. |
| P6 | Optimization and release | PENDING | 10x cold boot, 10x shutdown/reboot, 8 TB >2 TiB R/W SHA-256, 24h soak test, benchmarks vs stock, GitHub release. |

## Stock Firmware Baseline Metrics (WD 1.04.17 on 8 TB SSD)

- Kernel: `Linux 3.10.24-rtk-nas #58 SMP PREEMPT armv7l`
- CPU: 2x ARMv7 Cortex-A7 (`rtd1195`), governors `ondemand`/`performance`, current 1.1 GHz
- Usable RAM (`MemTotal`): `488,260 KiB` (476.8 MiB)
- Stock idle userspace footprint: systemd + 7x Apache2 + wdmcserver + twonky + avahi + afpd + smbd + nmbd + dbus + rsyslogd (>120 MiB cumulative RSS; ~32 MiB reported free-used after cache/swap, heavy background daemons)
- Storage: Samsung 870 QVO 8 TB exposed via patched ASM1151W bridge (UserV = 15,619,598,336 sectors / 7.27 TiB; HiddenV1=sdb, HiddenV2=sdc, HiddenV3=sdd)
- SMART (`smartctl -d sat`) and TRIM (`Data Set Management TRIM`, deterministic zeros) confirmed working through bridge.
- Wi-Fi hardware: dual adapters — 2.4 GHz SDIO `8189es` (`nl80211` AP+STA) and 5 GHz USB `8811au` (`0bda:a811`, `nl80211` AP+STA). Note: stock 2.4 GHz AP degrades to 1 Mbit/s (~5 KB/s); 5 GHz delivers multi-MB/s.

# KorraOS — Project Status

Last updated: 2026-12-11
Target hardware: WD My Passport Wireless SSD (KORRA / Realtek RTD1195PN)
Repository: https://github.com/ruslan-k/wd-my-passport-wireless-ssd-custom-fw

## Phase Overview

| Phase | Name | Status | Summary |
|---|---|---|---|
| P0 | Hardware baseline | DONE | Live 8 TB SSD verified on stock FW 1.04.17; SPI NOR (8 MiB), sdc1 boot assets, HiddenV1..3 (4 GiB), and partition tables backed up privately with SHA-256 verification. |
| P1 | Bootable minimal Linux | READY FOR FIRST BOOT | Buildroot 2025.02.20 LTS image built (`23 MiB` compressed / `61 MiB` unpacked incl. Samba 4.22.11), `zsmalloc.ko` + `zram.ko` + `squashfs.ko` built & live-loaded on stock `3.10.24-rtk-nas`, ARMv7 chroot verified (`BusyBox 1.37`, `Dropbear 2026.93`, `Samba 4.22.11`, `hostapd 2.12`, `smartctl 7.4`, `korra-hwd` 480 KiB RSS, `korra-webd` 480 KiB RSS). Waiting for owner confirmation to install into Slot B (`/dev/sdd2`). |
| P2 | Hardware compatibility | HOST+CHROOT VERIFIED | STM32F0 MCU UART1 protocol documented (`docs/MCU_PROTOCOL.md`); `korra-hwd` implemented (6/6 host unit tests pass, 480 KiB RSS on ARMv7). Pending live hardware button/LED/MCU run after Slot B boot. |
| P3 | NAS functionality | READY FOR DEVICE TEST | `zram.ko` live-tested on 3.10.24 (64 MiB ZRAM swap prio 100 PASS); `Samba 4.22.11` (`smbd -V` & `testparm` SMB2/3) live-verified on RTD1195PN; 8 TB SMART/TRIM/64 MiB SHA-256 live PASS; `korra-zram`, `korra-import`, `korra-net`, `korra-storage` bundled. |
| P4 | Web interface | HOST+CHROOT VERIFIED | `korra-webd` (480 KiB RSS on ARMv7, 8/8 host HTTP tests PASS) + offline ZimaOS-inspired Web UI (`webui/`, ~25 KiB, EN/RU, light/dark) live-verified on RTD1195PN (`GET /` 200, unauth `/api/*` 401). |
| P5 | Installer and recovery | PREFLIGHT VERIFIED | `scripts/korra-install.sh` (major:minor active-root guard, preflight, dry-run, Slot B `/dev/sdd2` + `/oldroot` pivot + auto-rollback to stock `/dev/sdd1`) passed live `--preflight` and `--dry-run` on WD. |
| P6 | Optimization and release | PENDING | 10x cold boot, 10x shutdown/reboot, 8 TB >2 TiB R/W SHA-256, 24h soak test, benchmarks vs stock, GitHub release. |

## Stock Firmware Baseline Metrics (WD 1.04.17 on 8 TB SSD)

- Kernel: `Linux 3.10.24-rtk-nas #58 SMP PREEMPT armv7l`
- CPU: 2x ARMv7 Cortex-A7 (`rtd1195`), governors `ondemand`/`performance`, current 1.1 GHz
- Usable RAM (`MemTotal`): `488,260 KiB` (476.8 MiB)
- Stock idle userspace footprint: systemd + 7x Apache2 + wdmcserver + twonky + avahi + afpd + smbd + nmbd + dbus + rsyslogd (>120 MiB cumulative RSS; ~32 MiB reported free-used after cache/swap, heavy background daemons)
- Storage: Samsung 870 QVO 8 TB exposed via patched ASM1151W bridge (UserV = 15,619,598,336 sectors / 7.27 TiB; HiddenV1=sdb, HiddenV2=sdc, HiddenV3=sdd)
- SMART (`smartctl -d sat`) and TRIM (`Data Set Management TRIM`, deterministic zeros) confirmed working through bridge.
- Wi-Fi hardware: dual adapters — 2.4 GHz SDIO `8189es` (`nl80211` AP+STA) and 5 GHz USB `8811au` (`0bda:a811`, `nl80211` AP+STA). Note: stock 2.4 GHz AP degrades to 1 Mbit/s (~5 KB/s); 5 GHz delivers multi-MB/s.

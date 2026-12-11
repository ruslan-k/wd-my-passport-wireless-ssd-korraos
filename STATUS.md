# KorraOS — Project Status

Last updated: 2026-12-12
Target hardware: WD My Passport Wireless SSD (KORRA / Realtek RTD1195PN)
Repository: https://github.com/ruslan-k/wd-my-passport-wireless-ssd-custom-fw

## Phase Overview

| Phase | Name | Status | Summary |
|---|---|---|---|
| P0 | Hardware baseline | DONE | Live 8 TB SSD verified on stock FW 1.04.17; SPI NOR (8 MiB), sdc1 boot assets, HiddenV1..3 (4 GiB), and partition tables backed up privately with SHA-256 verification. |
| P1 | Bootable minimal Linux | **LIVE BOOTED ON DEVICE (PASS)** | Installed to Slot B (`/dev/sdd2`, 66 MiB / 991 MiB, stock `/dev/sdd1` untouched, SPI NOR/bridge/MCU untouched). 3 clean zero-touch boots verified. Idle RAM **`21 MiB`** / `477 MiB` (goal <=96 MiB), load average `0.03`. `rootfs.tar.gz` = `23 MiB` (SHA-256 `6bfdb9ce...31d2edb`). |
| P2 | Hardware compatibility | **DONE (LIVE VERIFIED)** | Live STM32F0 MCU telemetry via `korra-hwd` (`488 KiB` RSS): battery %, charging state, mV, cycles, `chemical_id` (`0014`), 4x thermal sensors. Dual-band AP `KorraOS-5G` + `KorraOS-2G` + concurrent STA uplink. Physical hands-on verified: battery-only operation & short Power press, long-press Power shutdown (`MCU_CMD_SW_POWEROFF 0x19` rail cut), physical SD Copy button (`/dev/gpio` `gpio-78` -> `SIGUSR2`) on 128 GB exFAT SDXC (`ufsd` `ro`, SHA-256 PASS), USB-A 8 GB FAT32 flash import & dedup (`copied: 2`, `skipped: 2`), USB 3.0 Micro-B DAS hot-switch (`1058:2601` 7.3T EXT4 on host PC, SHA-256 PASS). |
| P3 | NAS functionality | **LIVE VERIFIED ON 8 TB EXT4** | `/dev/sda2` formatted to Linux 3.10.24-compatible EXT4 (`7.2 TiB`, `noatime,nodiratime,commit=60`), auto-mounted at `/mnt/data`; full-capacity TRIM (`1,952,398,080` blocks), backup superblocks verified at **2.40 TiB** and **7.21 TiB** (99.1% of 8 TB), live mounted EXT4 R/W + `drop_caches` SHA-256 verified up to **6.53 TiB** physical LBA (`14` files >2 TiB, `8` >4 TiB) and **2.5 TiB** 64-bit file offset. **Samba 4.22.11** SMB3 E2E 8 MiB SHA-256 PASS (SMB1 & anonymous rejected). **SFTP** SHA-256 PASS. **ZRAM 256 MiB** (`lzo`) active with SSD-endurance tuning (`swappiness=20`, `disk_swap=OFF`, `dirty_writeback_centisecs=1500`). |
| P4 | Web interface | **LIVE E2E VERIFIED ON DEVICE** | `korra-webd` (`480 KiB` RSS) + offline ZimaOS-inspired Web UI (`48 KiB` total, EN/RU, dark/light) live-verified on device: auth login, human-readable cards/tables on all 6 tabs, File Manager 8 MiB SHA-256, SSH/SFTP management, AP+STA Wi-Fi client uplink, Config Backup (`.tar.gz`), and Web UI HTTP OTA upload. |
| P5 | Installer and recovery | **DONE (LIVE VERIFIED)** | `scripts/korra-install.sh` Slot B install, CLI & Web UI HTTP transactional Slot-B OTA (`korra-ota` + `/api/system/ota`, negative checks, config/SSH/Samba/AP+STA/vendor-`.ko` preservation), Stock 1.04.17 manual revert round-trip, and live **fail-safe auto-rollback drill** (`boot-mode=try` + `boot-tried` without `boot-ok` -> auto `boot-mode=stock` -> Stock 1.04.17 -> KorraOS) all verified on physical hardware. |
| P6 | Optimization and release | **RELEASED (`v1.0.0`)** | 10/10 consecutive warm reboots + **10/10 physical cold power-off/power-on cycles** PASS (`20..21 MiB` RAM, `MCU 5.19`, `chemical_id 0014`, `7.2T` EXT4 0 journal recovery, `256 MiB` ZRAM, HTTP 200 every cycle); final `v1.0.0` `rootfs.tar.gz` (`4c7c5c3d...1d34cd`) live OTA-verified; GitHub Release `v1.0.0` published (`rootfs.tar.gz` + `SHA256SUMS`); 24h continuous soak logger running on live `v1.0.0`. |

## Measured Comparison: Stock WD 1.04.17 vs Live KorraOS (on 8 TB Samsung 870 QVO)

| Metric | Stock WD 1.04.17 | Live KorraOS (Slot B) | Target |
|---|---|---|---|
| Idle RAM (`-/+ buffers/cache`) | >120 MiB cumulative userspace (systemd, 7x Apache2, wdmcserver, twonky, avahi, afpd, dbus) | **`21 MiB`** (`456 MiB` free) | <= 96 MiB |
| Rootfs image size (compressed / unpacked) | ~300+ MiB | **`23 MiB` / `61 MiB`** (66 MiB on Slot B with vendor `.ko`) | <= 64 / <= 128 MiB |
| Web UI bundle size | Multi-MB Apache/PHP/JS | **`28.2 KiB`** (`9.1K` HTML + `4.5K` CSS + `14.6K` JS) | <= 1 MiB |
| Web daemon RSS | >40 MiB (7x Apache2) | **`480 KiB`** (`korra-webd`) | Minimal |
| Hardware daemon RSS | Stock MCU daemon + shell polling | **`484 KiB`** (`korra-hwd`, event-driven) | Minimal |
| ZRAM / SSD swap | No ZRAM | **`256 MiB` ZRAM (`lzo`)**, SSD swap **OFF**, `swappiness=20` | ZRAM ON, SSD swap OFF |
| Storage filesystem | exFAT (`ufsd.ko`) | **EXT4** (`7.2 TiB`, `noatime,nodiratime,commit=60`, TRIM verified) | EXT4 8 TB |
| File protocols | SMB1/2, AFP, DLNA | **SMB2/SMB3** (Samba 4.22.11, SMB1 rejected), **SFTP**, **HTTP Web File Manager** | SMB2/3 + SFTP + Web |
| Wi-Fi AP | 2.4G + 5G (legacy `hostapd v2.0-devel_rtw`) | **Dual-band `KorraOS-5G` (ch 40 HT40) + `KorraOS-2G` (ch 6)** on upstream `hostapd 2.12` | Dual-band AP + STA |

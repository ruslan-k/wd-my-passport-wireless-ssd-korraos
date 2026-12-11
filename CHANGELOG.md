# Changelog

All notable changes to KorraOS are documented here.

## [Unreleased] — Active Development

### P0 — Hardware Baseline (Complete)
- Verified autonomous boot on WD My Passport Wireless SSD with unlocked Samsung 870 QVO 8 TB and patched ASM1151W bridge (`1007`).
- Verified SMART (`smartctl -d sat`) and ATA TRIM pass-through.
- Backed up SPI NOR (`/dev/mtd0`, 8 MiB), `/dev/sdc1` boot assets, and 4 GiB HiddenV1..3 privately with SHA-256 verification.
- Documented hardware architecture, multi-LUN storage layout, and stock firmware baseline metrics.

### P1–P5 — Live Hardware Bring-Up on WD My Passport Wireless SSD (2026-12-11)
- Installed KorraOS cleanly into Slot B (`/dev/sdd2`, 66 MiB used) with stock `/dev/sdd1` untouched and zero SPI NOR/bridge/MCU writes.
- Verified 3 consecutive zero-touch boots into KorraOS (`21 MiB` idle RAM / `477 MiB` total, `load average 0.03`).
- Verified live STM32F0 MCU telemetry via `korra-hwd` (`484 KiB` RSS: battery %, charging state, mV, 4x temperatures).
- Fixed dual-band Wi-Fi AP bring-up on upstream `hostapd 2.12` + vendor `8811au.ko` (`chbw_info` `40 1 2` after HT_SCAN): `KorraOS-5G` (ch 40 HT40) + `KorraOS-2G` (ch 6) on `br0`.
- Formatted 8 TB Samsung 870 QVO (`/dev/sda2`) to Linux 3.10.24-compatible EXT4 (`7.2 TiB`) with SSD-endurance tuning (`noatime,nodiratime,commit=60`, `vm.swappiness=20`, `dirty_writeback_centisecs=1500`, ZRAM 256 MiB ON, SSD disk swap OFF).
- Verified full-disk TRIM, backup superblocks at 2.40 TiB and 7.21 TiB, 64 MiB and >4 GiB SHA-256, live Web UI + File Manager 8 MiB SHA-256, SFTP SHA-256, and Samba 4.22.11 SMB3 8 MiB SHA-256 (with SMB1 and anonymous access rejected).

### P1–P5 — Initial System Implementation
- Added Buildroot 2025.02.20 LTS external tree (`korraos_defconfig`) targeting ARMv7 Cortex-A7 with glibc compiled against Linux 3.10 headers.
- Reverse engineered and documented the complete STM32F0 MCU UART1 (`/dev/ttyS1`) protocol (`docs/MCU_PROTOCOL.md`).
- Implemented native C event-driven hardware daemon (`korra-hwd`, ~23 KiB) with 6 host unit test groups.
- Implemented native C HTTP/REST backend (`korra-webd`, ~39 KiB) with 64-bit streaming file operations, canonical path jail, SHA-512 session auth, and 8 host integration tests.
- Created offline ZimaOS/CasaOS-inspired responsive Web UI (`webui/`, ~25 KiB total, EN/RU, light/dark, zero external CDN).
- Implemented `korra-zram` (safe ZRAM + SSD swap manager), `korra-import` (SD/USB deduplicating importer with MCU LED progress), `korra-net`, and `korra-storage`.
- Implemented safe A/B Slot B (`/dev/sdd2`) installer (`scripts/korra-install.sh`) with preflight, dry-run, and automatic rollback to stock WD OS (verified `--preflight` and `--dry-run` on live hardware).
- Added GitHub Actions CI workflow (passing).

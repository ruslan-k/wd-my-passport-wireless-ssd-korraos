# Changelog

All notable changes to KorraOS are documented here.

## [Unreleased] — Active Development

### P0 — Hardware Baseline (Complete)
- Verified autonomous boot on WD My Passport Wireless SSD with unlocked Samsung 870 QVO 8 TB and patched ASM1151W bridge (`1007`).
- Verified SMART (`smartctl -d sat`) and ATA TRIM pass-through.
- Backed up SPI NOR (`/dev/mtd0`, 8 MiB), `/dev/sdc1` boot assets, and 4 GiB HiddenV1..3 privately with SHA-256 verification.
- Documented hardware architecture, multi-LUN storage layout, and stock firmware baseline metrics.

### P1–P5 — Initial System Implementation (In Progress)
- Added Buildroot 2025.02.20 LTS external tree (`korraos_defconfig`) targeting ARMv7 Cortex-A7 with glibc compiled against Linux 3.10 headers.
- Reverse engineered and documented the complete STM32F0 MCU UART1 (`/dev/ttyS1`) protocol (`docs/MCU_PROTOCOL.md`).
- Implemented native C event-driven hardware daemon (`korra-hwd`, ~23 KiB) with 6 host unit test groups.
- Implemented native C HTTP/REST backend (`korra-webd`, ~39 KiB) with 64-bit streaming file operations, canonical path jail, SHA-512 session auth, and 8 host integration tests.
- Created offline ZimaOS/CasaOS-inspired responsive Web UI (`webui/`, ~25 KiB total, EN/RU, light/dark, zero external CDN).
- Implemented `korra-zram` (safe ZRAM + SSD swap manager), `korra-import` (SD/USB deduplicating importer with MCU LED progress), `korra-net`, and `korra-storage`.
- Implemented safe A/B Slot B (`/dev/sdd2`) installer (`scripts/korra-install.sh`) with preflight, dry-run, and automatic rollback to stock WD OS (verified `--preflight` and `--dry-run` on live hardware).
- Added GitHub Actions CI workflow (passing).

# KorraOS — Ultra-Lightweight Custom Firmware for WD My Passport Wireless SSD

**KorraOS** is a clean, standalone, ultra-lightweight Linux firmware built with Buildroot for the **WD My Passport Wireless SSD** (board codename `KORRA`, Realtek RTD1195PN dual-core Cortex-A7, 512 MiB RAM).

> **Project status**: **v1.0.0 hardware-verified** on physical WD My Passport Wireless SSD with unlocked **8 TB Samsung 870 QVO** (EXT4 verified up to 6.53 TiB LBA, `21 MiB` idle RAM, dual-band Wi-Fi AP+STA, Samba 4.22.11 SMB3, SFTP, live STM32F0 MCU telemetry & `/dev/gpio` physical buttons, exFAT SDXC & USB-A import, USB 3.0 DAS hot-switch, verified fail-safe auto-rollback, 10/10 warm + 10/10 physical cold power cycles). See [`STATUS.md`](STATUS.md) and [`TEST_RESULTS.md`](TEST_RESULTS.md).

## Live Screenshots (Captured from Physical WD Device)

| Dark Dashboard (EN) | Light Dashboard (EN) |
|---|---|
| ![Dashboard Dark](docs/screenshots/02-dashboard-dark.png) | ![Dashboard Light](docs/screenshots/08-dashboard-light.png) |

| Dashboard (RU) | File Manager (7.2 TiB EXT4) |
|---|---|
| ![Dashboard RU](docs/screenshots/09-dashboard-ru.png) | ![Files](docs/screenshots/03-files.png) |

| Network (Dual-Band AP + Wi-Fi Client Uplink) | System, ZRAM & SSH/SFTP Settings |
|---|---|
| ![Network](docs/screenshots/05-network.png) | ![System](docs/screenshots/07-system.png) |

| Storage (8 TB EXT4, SMART & TRIM) | SD / USB Card Import |
|---|---|
| ![Storage](docs/screenshots/04-storage.png) | ![Import](docs/screenshots/06-import.png) |

## Measured Comparison: Stock WD 1.04.17 vs Live KorraOS (8 TB SSD)

| Metric | Stock WD 1.04.17 | Live KorraOS (Slot B `/dev/sdd2`) |
|---|---|---|
| Boot time to Wi-Fi + SSH | ~75 s | **<35 s** |
| Installed rootfs size on disk | 329 MiB | **66 MiB** (`23 MiB` compressed tarball) |
| Idle RAM (`used` / `free`) | 342 MiB free (systemd, 7x Apache2, Twonky, wdmcserver) | **`21 MiB` used / `456 MiB` free** |
| Swap / SSD endurance | 534 MiB swap partition on SSD | **`256 MiB` ZRAM in RAM**, SSD swap **OFF**, `swappiness=20`, `commit=60` |
| Data volume filesystem | exFAT (`ufsd.ko`) | **EXT4** (`7.2 TiB`, TRIM + SMART verified) |
| SMB protocol | Legacy SMB1/SMB2 | **Samba 4.22.11 SMB2/SMB3 only** (SMB1 & anonymous rejected) |
| Web UI stack | Apache2 + PHP (>40 MiB RSS) | **`korra-webd` `480 KiB` RSS**, `28 KiB` offline assets |

## Goals

- Replace the bloated stock WD userspace (systemd + Apache2 + Twonky + wdmcserver) with a fast, minimal BusyBox + glibc Buildroot system (<96 MiB idle RAM, <2–3% idle CPU, <64 MiB compressed rootfs).
- Full support for large SATA SSDs including **8 TB** (tested with Samsung 870 QVO 8 TB) using Linux 3.10-compatible **EXT4**, SMART (`-d sat`), and TRIM.
- Full hardware preservation via a single event-driven native C daemon (`korra-hwd`): power & SD-copy buttons, STM32F0 MCU telemetry (battery, charging, 4-channel temperature, overheat/low-battery shutdown), LEDs, dual-band Wi-Fi (2.4 GHz + 5 GHz), SD/USB import, and USB DAS mode.
- Configurable **ZRAM** + optional SSD swap with safe memory guards.
- Modern, lightweight, offline-first responsive Web UI (ZimaOS/CasaOS-inspired, EN/RU, light/dark, zero frameworks/CDN) powered by a native C backend (`korra-webd`).
- Safe A/B installation on the device's existing `/dev/sdd1` + `/dev/sdd2` slots without modifying bootloader or bridge firmware.

## Documentation

- [Russian README](README.ru.md)
- [`STATUS.md`](STATUS.md) — current phase status and stock baseline metrics
- [`HARDWARE.md`](HARDWARE.md) — verified hardware specs, multi-LUN storage layout, and feature matrix
- [`DECISIONS.md`](DECISIONS.md) — architecture decision records (ADRs)
- [`TASKS.md`](TASKS.md) — milestone checklist
- [`TEST_RESULTS.md`](TEST_RESULTS.md) — physical hardware test evidence

## License & Disclaimer

- **KorraOS original sources** (`src/korra-*`, `webui/`, `scripts/`, `buildroot-external/`) are licensed under the **MIT License** ([`LICENSE`](LICENSE)).
- **Third-party open-source packages** bundled in release rootfs images retain their respective licenses (GPL-2.0/3.0, LGPL-2.1, MPL-2.0, Apache-2.0, BSD, MIT). See [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md) for the full component list and corresponding source code instructions.
- **No proprietary vendor files redistributed:** stock WD firmware images, STM32F0 MCU binaries, and proprietary kernel modules (`8811au.ko`, `8189es.ko`, `ufsd.ko`, `jnl.ko`) are **not** distributed in this repository or in release archives. Local helper scripts are provided so device owners can extract/patch files from their own legally obtained stock firmware.
- **Trademarks:** KorraOS is an independent, unofficial community project and is **not** affiliated with, endorsed by, or sponsored by Western Digital Corporation. *Western Digital*, *WD*, and *My Passport* are registered trademarks of Western Digital Corporation and are used solely to identify hardware compatibility. Flashing custom firmware is done at your own risk and may void any remaining manufacturer warranty.

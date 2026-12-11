# KorraOS — Ultra-Lightweight Custom Firmware for WD My Passport Wireless SSD

**KorraOS** is a clean, standalone, ultra-lightweight Linux firmware built with Buildroot for the **WD My Passport Wireless SSD** (board codename `KORRA`, Realtek RTD1195PN dual-core Cortex-A7, 512 MiB RAM).

> **Project status**: Active development — P0 Hardware Baseline complete; P1 minimal bootable Buildroot image in progress. See [`STATUS.md`](STATUS.md) and [`TASKS.md`](TASKS.md).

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

## License

MIT License for original KorraOS sources and build scripts. Third-party open-source packages retain their respective licenses. Vendor binary kernel modules are not redistributed in this repository; an extraction helper is provided for legally obtained stock firmware.

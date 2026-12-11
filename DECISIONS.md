# KorraOS — Architecture Decisions

## ADR-001: Keep Vendor Kernel 3.10.24-rtk-nas Initially
- **Decision**: Retain the working SPI-resident vendor kernel `3.10.24-rtk-nas`, DTB, and vendor `.ko` drivers (`8189es.ko`, `8811au.ko`, `rtksd_mod.ko`, USB/XHCI) for v1.0. Build missing kernel features (`zsmalloc.ko`, `zram.ko`, optionally `squashfs.ko`) as out-of-tree loadable modules matching exact `vermagic` from WD GPL 1.04.17 kernel sources.
- **Rationale**: Zero SPI NOR flashing required during P1–P4; guarantees immediate hardware support for RTD1195PN clocks, SDIO/USB Wi-Fi, SD reader, and MCU UART1. Mainline kernel porting is deferred to a separate follow-up project.

## ADR-002: Buildroot 2025.02.20 LTS External Tree with Internal glibc Toolchain (Linux 3.10 Headers)
- **Decision**: Use Buildroot 2025.02.20 LTS (`BR2_EXTERNAL`) with an internal ARMv7 Cortex-A7 hard-float (`VFPv4-D16`/`NEON`) **glibc** toolchain built against **Linux 3.10** custom headers (`BR2_KERNEL_HEADERS_CUSTOM_TARBALL` from vendor 3.10.24 sources).
- **Rationale**:
  - `samba4` (required for SMB2/SMB3 on Linux 3.10 where in-kernel `ksmbd` is unavailable) does not support `musl` in Buildroot (`depends on !BR2_TOOLCHAIN_USES_MUSL`).
  - Compiling with exact Linux 3.10 kernel headers ensures no userspace package emits syscalls unavailable in 3.10.24 (e.g. `getrandom`, `statx`, `openat2`, `io_uring`).
  - Also maintains ABI compatibility with optional vendor binaries if needed during early bring-up.
  - Expected rootfs footprint stays well below target (<50 MiB uncompressed, <35 MiB idle RAM without systemd/Apache/Java/Python).

## ADR-003: Safe A/B Rootfs Deployment on Existing `/dev/sdd1` + `/dev/sdd2`
- **Decision**: Leverage the hardware's existing dual 1 GiB rootfs partitions on HiddenV3 (`/dev/sdd1` = Stock WD 1.04.17, `/dev/sdd2` = KorraOS) plus persistent config on `/dev/sdb1` (512 MiB ext4) without repartitioning the SSD or modifying SPI NOR during bring-up.
- **Rationale**:
  - Stock U-Boot (`cmd_bootp.c`) natively supports booting `root=/dev/sdd1` or `root=/dev/sdd2` via `fwtable.rootfilesystem` in SPI NOR, and for zero-SPI-write bring-up a tiny fail-safe `switch_root` boot selector can chain-boot `/dev/sdd2` with automatic one-shot fallback to stock `/dev/sdd1` if KorraOS fails to mark boot-healthy.
  - Preserves 100% intact stock OS for instant rollback.

## ADR-004: Lightweight Init and Native C Daemons
- **Decision**: Use BusyBox `init` + `runit`/lightweight supervision instead of `systemd`. Implement two small native C daemons:
  - `korra-hwd`: event-driven hardware daemon (`poll()` on `/dev/ttyS1` STM32F0 MCU UART, GPIO/input events, Unix control socket) replacing `mcu_daemon` and polling bash scripts.
  - `korra-webd`: minimal embedded HTTP/REST + static asset server in C (zero Node.js/Python/Apache overhead) with strict parameterized actions (no arbitrary shell execution from user input).
- **Rationale**: Meets RAM (<96 MiB idle) and CPU (<2–3% idle) targets while staying auditable and dependency-free.

## ADR-005: Data Volume Filesystem (EXT4) and Non-Destructive Handling
- **Decision**: Primary KorraOS data filesystem is EXT4 with Linux 3.10.24-compatible feature flags (`-O ^metadata_csum,^64bit` verified — wait: >16 TiB needs 64bit, 8 TB fits 32-bit block count with 4 KiB blocks up to 16 TiB, and 3.10.24 `ext4` supports `extent,flex_bg,uninit_bg,dir_index,sparse_super,large_file,huge_file,extra_isize` while **rejecting** `metadata_csum` and `orphan_file` from modern `e2fsprogs`!). Never auto-format unknown disks; require explicit user confirmation before any filesystem conversion.
- **Rationale**: Modern `mke2fs` enables `metadata_csum` (added in 3.18) and `orphan_file` (5.15) by default, which Linux 3.10.24 refuses to mount. Explicit compatible mkfs flags prevent mount failure and data loss.

## ADR-006: Bridge Firmware & Bootloader Separation
- **Decision**: KorraOS installer and OTA updater never touch ASM1151W bridge firmware, STM32F0 MCU firmware, or SPI NOR bootloader.
- **Rationale**: Protects the unlocked 8 TB bridge configuration and eliminates brick vectors during routine firmware updates.

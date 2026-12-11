# KorraOS — Test Results

## P0 — Hardware Baseline (2026-12-11)

| Test | Target | Result | Evidence |
|---|---|---|---|
| Autonomous boot with 8 TB SSD | Stock WD 1.04.17 + ASM1151W v1007 | PASS | Booted autonomously on battery/AC, Wi-Fi AP up, SSH reachable |
| Full 8 TB capacity detection | `/dev/sda` (Samsung 870 QVO 8 TB) | PASS | `15,619,598,336` 512B sectors (7.27 TiB UserV); `hdparm -I` LBA48 `15,628,053,168` |
| Data volume R/W sanity | `/DataVolume` (8 MiB random) | PASS | Written, MD5 verified, cleaned up |
| SMART pass-through | `smartctl -d sat -H -A /dev/sda` | PASS | Health PASSED, 28°C, 0 reallocated sectors, Wear Leveling Count 3 |
| TRIM capability | `hdparm -I /dev/sda` | PASS | `Data Set Management TRIM supported (limit 8 blocks)`, deterministic zeros |
| SPI NOR backup | `/dev/mtd0` (8,388,608 bytes) | PASS | Private backup verified SHA-256 match between device & host |
| Boot partition backup | `/dev/sdc1` (normal/rescue kernel+DTB+audio) | PASS | Private tarball verified SHA-256 match between device & host |
| HiddenV1..3 backup | 4.00 GiB system image | PASS | Written to 8 TB LBA `15,619,598,336` and read-back SHA-256 verified |
| Dual-band Wi-Fi nl80211 | `iw phy` on `8189es` & `8811au` | PASS | Both PHYs report `AP` + `managed`; 5 GHz HTTP transfer reached 3.25 MB/s |

## P1–P5 Host & Live Pre-Boot Verification (2026-12-11)

| Test | Target | Result | Evidence |
|---|---|---|---|
| Buildroot 2025.02.20 full ARMv7 build (with Samba 4.22.11) | `korraos_defconfig` (glibc + Linux 3.10.108 headers + `FICLONERANGE` patch) | PASS | `rootfs.tar.gz` = `23 MiB` (<=64 MiB goal), unpacked `61 MiB` (<=128 MiB goal), SHA-256 `5831e015...04a435`, ELF ARM EABI5 for GNU/Linux 3.10.0 |
| Samba 4.22.11 live ARMv7 check on `3.10.24-rtk-nas` | `smbd -V`, `testparm -s /etc/samba/smb.conf` | PASS | `Version 4.22.11`, `Loaded services file OK`, `server min protocol = SMB2`, `[Storage]` share validated |
| Out-of-tree kernel modules for `3.10.24-rtk-nas` | `zsmalloc.ko`, `zram.ko`, `squashfs.ko` | PASS | Exact `vermagic=3.10.24-rtk-nas SMP preempt mod_unload ARMv7`; live `insmod` PASS on stock WD |
| Live ZRAM swap on stock `3.10.24-rtk-nas` | `/dev/zram0` (64 MiB, prio 100) | PASS | `mkswap` + `swapon -p 100 /dev/zram0` -> `/proc/swaps` 65532 KiB prio 100, clean `swapoff` + `rmmod` |
| Live SquashFS registration | `/proc/filesystems` after `insmod squashfs.ko` | PASS | `squashfs` registered in running kernel `3.10.24-rtk-nas` |
| Live ARMv7 chroot smoke on RTD1195PN | BusyBox 1.37, Dropbear 2026.93, hostapd 2.12, smartctl 7.4, mke2fs 1.47.2 | PASS | All binaries executed natively on `3.10.24-rtk-nas` |
| `korra-hwd` host tests + live ARMv7 RSS | `tests/test_korra_hwd.c` + live RTD1195PN chroot | PASS | 6/6 host unit test groups PASS; live ARMv7 `VmRSS = 480 kB`, clean `SIGTERM exit=0` |
| `korra-webd` host tests + live ARMv7 HTTP/RSS | `tests/test_korra_webd.py` + live RTD1195PN chroot | PASS | 8/8 host HTTP tests PASS (auth, CRUD + 1 MiB SHA-256, password change); live ARMv7 `VmRSS = 480 kB`, `GET /` 200 (9088 B), unauth `/api/system/overview` 401, clean `SIGTERM exit=0` |
| Live 8 TB SSD smoke test | `tests/korra-8tb-smoke.sh` on `/DataVolume` | PASS | 7448 GiB LBA48, SMART PASSED, TRIM confirmed, 64 MiB R/W + `drop_caches` SHA-256 match (`bc785c80...0a4c72`) |
| Live installer safety check | `scripts/korra-install.sh --preflight` & `--dry-run` | PASS | Kernel `3.10.24-rtk-nas`, active root `/dev/sdd1` (`dev=831`), Slot B `/dev/sdd2` 1023 MiB untouched |
| GitHub Actions CI | `.github/workflows/ci.yml` | PASS | Build, host unit/HTTP tests, shell syntax, Web UI size budget (<1 MiB), secret-leak check all green |

## Remaining Hardware Acceptance Gates (After Slot B Boot Approval)

- [ ] P1: Minimal KorraOS boot on `/dev/sdd2`, UART + SSH + 8 TB block device + idle RAM/CPU
- [ ] P2: Full Hardware Feature Matrix verification (buttons, LEDs, MCU, battery, thermal, DAS/NAS)
- [ ] P3: 8 TB EXT4 >2 TiB & tail-of-disk SHA-256 test, >4 GiB file test, SMB2/SMB3, SFTP, SD/USB import, ZRAM/swap
- [ ] P4: Full Web UI E2E against live hardware backend
- [ ] P5: Installer preflight, dry-run, transactional update, rollback, recovery, stock revert
- [ ] P6: 10x cold boot, 10x reboot/shutdown, 24h stability soak, stock vs KorraOS benchmarks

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

## P1–P6 Test Gates (Pending)

- [ ] P1: Minimal KorraOS boot on `/dev/sdd2`, UART + SSH + 8 TB block device + idle RAM/CPU
- [ ] P2: Full Hardware Feature Matrix verification (buttons, LEDs, MCU, battery, thermal, DAS/NAS)
- [ ] P3: 8 TB EXT4 >2 TiB & tail-of-disk SHA-256 test, >4 GiB file test, SMB2/SMB3, SFTP, SD/USB import, ZRAM/swap
- [ ] P4: Full Web UI E2E against live hardware backend
- [ ] P5: Installer preflight, dry-run, transactional update, rollback, recovery, stock revert
- [ ] P6: 10x cold boot, 10x reboot/shutdown, 24h stability soak, stock vs KorraOS benchmarks

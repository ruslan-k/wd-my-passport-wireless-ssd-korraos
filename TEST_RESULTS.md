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

## Live Booted KorraOS Hardware Acceptance Tests (2026-12-11, Slot B `/dev/sdd2`)

| Test | Target | Result | Evidence |
|---|---|---|---|
| Slot B installation & fail-safe selector | `scripts/korra-install.sh --install` + `--enable-korra` | PASS | Installed 66 MiB to `/dev/sdd2` (7% used), all 13 `.ko` populated, `/sbin/init.korra-stock-backup` preserved, zero SPI NOR/bridge/MCU writes |
| Zero-touch KorraOS boot (3 consecutive reboots) | Realtek U-Boot -> `init.korra-selector` -> `pivot_root` -> `/dev/sdd2` | PASS | Booted cleanly in <35s on all 3 reboots; `/config/korraos/boot-ok` created; `/oldroot` cleanly unmounted |
| Idle RAM & CPU footprint | Full stack (`korra-hwd`, `korra-webd`, 2x `hostapd`, `dnsmasq`, `dropbear`, `smbd`) | PASS | **`21 MiB`** used / `477 MiB` total (`456 MiB` free), load average `0.03`; `korra-hwd` 484 KiB RSS, `korra-webd` 480 KiB RSS, `dropbear` 440 KiB RSS, `smbd` 5.5 MiB RSS |
| Live STM32F0 MCU telemetry | `/dev/ttyS1` via `korra-hwd` -> `/run/korra-hwd.json` | PASS | Live battery `65%`, `charging: true`, `4149 mV`, 4x thermal sensors `[39, 41, 27, 32] °C` |
| Dual-band Wi-Fi AP on `br0` (`192.168.60.1`) | `8811au` (5 GHz) + `8189es` (2.4 GHz) + upstream `hostapd 2.12` | PASS | Both `KorraOS-5G` (`5200 MHz`, ch 40 HT40 via `chbw_info` `40 1 2`) and `KorraOS-2G` (`2437 MHz`, ch 6) auto-started after reboot |
| 8 TB Samsung 870 QVO EXT4 & TRIM | `mkfs.ext4` (`^metadata_csum,^orphan_file,^64bit`) on `/dev/sda2` | PASS | Full-disk TRIM `1,952,398,080` blocks done; auto-mounted `7.2 TiB` (`7.1 TiB` free) with `noatime,nodiratime,commit=60`; SMART PASSED |
| 8 TB >2 TiB & tail-of-disk verification | `dumpe2fs` backup superblocks + 64 MiB & >4 GiB SHA-256 | PASS | Backup superblocks verified at **2.40 TiB** (`block 644972544`) & **7.21 TiB** (`block 1934917632`, 99.1% of 8 TB); 64 MiB R/W + `drop_caches` SHA-256 match; `4.1 GiB` file (`4200 MiB` offset) SHA-256 match |
| ZRAM & SSD-endurance VM tuning | `/dev/zram0` + `/etc/sysctl.conf` + 128 MiB tmpfs pressure | PASS | `256 MiB` ZRAM (`lzo`) auto-active, `disk_swap_enabled: false`, `swappiness=20`, `dirty_writeback_centisecs=1500`, `vfs_cache_pressure=50`, zero OOM under 128 MiB tmpfs pressure |
| Samba 4.22.11 SMB3 E2E & security | `smbclient -m SMB3 //192.168.60.1/Storage` over 5 GHz | PASS | Sees full `7.2 TiB` (`7,746,959,788` 1K-blocks); 8 MiB put (1.77 MB/s) + get (1.86 MB/s) SHA-256 match; **SMB1 (`NT1`) rejected**; **anonymous access rejected (`NT_STATUS_ACCESS_DENIED`)** |
| SFTP E2E | `dropbear` + `gesftpserver` over SSH ED25519 key | PASS | 1 MiB put + get + rm SHA-256 match |
| Live Web UI & REST API E2E | `http://192.168.60.1` (`korra-webd`) over 5 GHz | PASS | `GET /` (9088 B), `/app.css`, `/app.js` 200; auth login PASS; `/api/system/overview` live metrics PASS; mkdir + upload + 8 MiB download (1.59 MB/s) SHA-256 match; live browser screenshots captured (`docs/screenshots/`, dark/light/RU/EN) |
| `korra-import` E2E (copy + dedup + SHA-256) | Virtual FAT32 SD card (`/dev/loop0`, label `TESTSD`) | PASS | Pass 1: `copied: 1, skipped: 0, failed: 0`, SHA-256 match; Pass 2: `copied: 0, skipped: 1, failed: 0` (verified dedup) |
| Wi-Fi client scan (`iw dev wlan1 scan`) | 5 GHz STA interface concurrent with AP | PASS | Live 5 GHz scan returned surrounding AP SSIDs while AP stayed active |
| P5 Stock-Revert Round-Trip (`KorraOS -> Stock 1.04.17 -> KorraOS`) | `boot-mode=stock` -> reboot -> verify `/dev/sdd1` 1.04.17 -> `boot-mode=korra` -> reboot | PASS | Cleanly booted stock WD 1.04.17 (`root_hex=831`, 329 MiB rootfs, ~75s boot), then cleanly returned to KorraOS (Boot #4, `21 MiB` idle RAM, 7.2 TiB EXT4, ZRAM 256 MiB, dual-band AP) |
| P5 Negative OTA Error Handling | `korra-ota` with bad SHA-256 and invalid tarball (missing `./sbin/init`) | PASS | Both bad SHA-256 and invalid tarball cleanly rejected with exit code 1; no `ota-pending` staged |
| P5 Transactional OTA Update & Settings Persistence (Boot #5) | `korra-ota` -> reboot -> Slot A selector formats `/dev/sdd2`, extracts new `rootfs.tar.gz`, preserves vendor `.ko`, SSH keys, Dropbear host keys, Samba user db | PASS | Booted updated KorraOS in fail-safe `try` mode -> `boot-ok` created; new `korra-hwd` reported live `mcu_version: "5.19 "`; persisted custom `SWAPPINESS=25` survived full Slot-B format; Samba SMB3 creds & SSH ED25519 key survived OTA; staging files auto-cleaned |
| P6 10x Consecutive Warm Reboot Stress Series (Boots #1–#10) | 10 consecutive clean reboots verifying Wi-Fi AP, SSH, `7.2T` EXT4, `256 MiB` ZRAM, `swappiness=20`, `MCU 5.19`, Web UI HTTP 200, idle RAM | PASS (10/10) | Every cycle (#6–#10 automated after #1–#5): exact `ram=21MiB`, `zram=262140KiB`, `swappiness=20`, `data=7.2T`, `mcu_version="5.19 "`, `web_http=200` |
| P4/P3 Live SSH & SFTP Settings UI/API (`korra-ssh` + `korra-webd`) | `GET/POST /api/system/ssh`, key add/delete, invalid key 400 rejection, persistent `/config/korraos/ssh/` | PASS | Bootstrapped existing ED25519 key to `/config/korraos/ssh/authorized_keys`; live key add/delete verified; invalid/injection key rejected with 400; `/api/system/services` reports all 6 daemons `true` |
| P6 60s Idle Resource & Disk I/O Audit | `/proc/diskstats`, `free -m`, `/proc/<pid>/fd`, `/proc/loadavg` over 60s idle | PASS | `ram_mb`: `21 -> 21` (0 leak), `hwd_fd`: `5 -> 5`, `webd_fd`: `4 -> 4`, `load`: `0.00`, `sdb_writes`: `0`, `sda_writes`: `+3` (journal flush only) |
| P4/P5 Live Web UI Backup & HTTP OTA Update + AP+STA Auto-Reconnect (2026-12-12) | `GET /api/system/backup`, `POST /api/system/ota` (negative + real `23.4 MB` `rootfs.tar.gz`), transactional Slot-B reboot | PASS | Backup returned valid `2,380 B` gzip archive (`14` config entries); invalid tarball & bad SHA-256 both rejected HTTP `400`; real `rootfs.tar.gz` staged via HTTP (`200`, `staged: true`), rebooted transactionally into Slot B (`boot-ok` set, `ota-pending` cleaned), auto-reconnected AP+STA home Wi-Fi + preserved SSH/Samba/config (`22 MiB` RAM, `MCU 5.19`) |
| P5 Live Fail-Safe Selector Auto-Rollback Drill (2026-12-12) | Simulated crashed OTA trial (`boot-mode=try`, `boot-tried` set, `boot-ok` deleted) -> reboot | PASS | Slot A `/sbin/init.korra-selector` detected missing `boot-ok`, automatically rewrote `/dev/sdb1/korraos/boot-mode` to `stock`, and booted Stock WD `1.04.17` (`ROOT_DEV=831`, `/dev/sdd1`); setting `boot-mode=korra` cleanly returned to KorraOS (`22 MiB` RAM, `7.2T` EXT4, `MCU 5.19`) |
| P3/P6 Live 8 TB Mounted EXT4 High-LBA (>2 TiB / >4 TiB / 6.53 TiB) & 2.5 TiB Offset R/W (2026-12-12) | Real mounted `/mnt/data` EXT4 files allocated past 2 TiB & 4 TiB (`filefrag -v`) + `2.5 TiB` 64-bit sparse offset + `drop_caches` | PASS | `14/14` files physically >2 TiB (`8` >4 TiB, max physical 4K block `1,752,203,264` = **`6.53 TiB`**) + `2.5 TiB` sparse offset (`2,748,783,263,744 B`) passed `drop_caches` SHA-256 readback with zero kernel/SCSI/EXT4 errors in `dmesg` |
| P2 Live Battery-Only Operation, Short Power Press & LED Inspection (2026-12-12) | Unplug charger, short Power press, MCU telemetry & Wi-Fi/Web UI on battery | PASS | `korra-hwd` transitioned `charging: true -> false`, `97%`, `4145 -> 4083 mV`, temps `[33,34,25,26] °C`, `chemical_id: "0014"`; short Power press did not trigger false poweroff; Wi-Fi AP+STA & Web UI HTTP `200` stayed up; charging/DAS LEDs visually confirmed |
| P2 Live Physical SD Copy Button (`gpio-78`) & Real 128 GB exFAT SDXC Import (2026-12-12) | Physical SD Copy button -> `/dev/gpio` `SIGUSR2` -> `korra-hwd` -> `korra-import --button` -> `ufsd` `ro` mount on 128 GB Fujifilm X-T5 exFAT SDXC (`/dev/mmcblk0p1`) | PASS | Physical press launched `korra-import --button`, mounted exFAT `ro` via `ufsd`, copied 8x ~42 MiB RAW files (`330 MiB`) + `FFDB/` to `/mnt/data/Imports/...`; independent SHA-256 of `DSCF0220.RAF` (42.8 MiB) matched (`5d81e3b5...cfcab97`); clean `SIGTERM` lock/temp cleanup & `/mnt/sd` unmount |
| P2/P3 Live External USB-A Flash Import & Deduplication (2026-12-12) | 8 GB Transcend JetFlash FAT32 (`/dev/sde1`, label `USB`, 222.7 MiB / 2 files) | PASS | Pass 1: `copied: 2, skipped: 0, failed: 0, percent: 100` (SHA-256 verified); Pass 2: `copied: 0, skipped: 2, failed: 0, percent: 100` (dedup verified); `/mnt/usb` cleanly unmounted; internal LUNs `sda..sdd` untouched |
| P2 Live USB 3.0 Micro-B DAS Mode Hot-Switch & Host Readback (2026-12-12) | Hot-plug USB 3.0 Micro-B data cable to Linux host (`aoostar`) -> verify DAS 8 TB EXT4 -> safe unmount & return to KorraOS | PASS | MCU triggered `switch_to_das` (`0x0A`), KorraOS cleanly unmounted `/mnt/data` & powered off (Wi-Fi LED off, power LED white); host saw `1058:2601` `Samsung SSD 870 QVO 8TB` (`7.3T` EXT4 `KorraData`); readback SHA-256 of `DSCF0220.RAF` matched `5d81e3b5...cfcab97`; clean return to KorraOS with 0 EXT4 recovery |
| P2/P6 10x Physical Cold Power-Off / Power-On Stress Series (2026-12-12) | 10 consecutive physical long-press Power button shutdowns (`power_button_off` + `MCU_CMD_SW_POWEROFF 0x19` rail cut -> LEDs off -> 5s pause -> physical Power on) on battery | PASS (10/10) | Every cold boot (#1–#10) reached `ram=20..21 MiB`, `zram=256 MiB`, `7.2T` EXT4 mounted cleanly with **0 journal recovery / 0 I/O errors**, `MCU 5.19`, `chemical_id=0014`, `Web UI HTTP 200`; battery `100% -> 97%` (`3991 mV`) across 10 full cold cycles |

## Remaining Release Gate

- [ ] P6: 24h continuous stability soak test on final `v1.0.0` image (`/tmp/korra-soak.log`) & final stable GitHub Release (`v1.0.0`) with `rootfs.tar.gz` and `SHA256SUMS` (optional: low-battery `<=5%` live rundown; shutdown logic unit-tested in `korra-hwd` test #4)

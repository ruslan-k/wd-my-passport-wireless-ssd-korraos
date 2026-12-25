# KorraOS — Hardware Documentation & Feature Matrix

Device: WD My Passport Wireless SSD (board codename: KORRA)
SoC: Realtek RTD1195PN (Dual-core ARMv7 Cortex-A7, NEON/VFPv4)
RAM: 512 MiB physical (`488,260 KiB` / `476.8 MiB` usable by Linux)
SPI NOR: 8 MiB (`RtkSFC`, `/dev/mtd0`, erase size 4 KiB) — hosts U-Boot 2012.07 (`ubv=KD3_02`), `fwtable`, `normal.knl`, `normal.dtb`, `rescue.knl`, `rescue.dtb`, `bluecore.audio`.
UART Console: `/dev/ttyS0` at `115200 8N1`.
MCU: STM32F0 connected on `/dev/ttyS1` (stock MCU FW `5.19`).

## Storage Architecture (Multi-LUN ASM1151W Bridge)

Internal USB 3.0–SATA bridge (`1058:2601`, ASMedia ASM1151W) splits the single internal SATA SSD into 4 SCSI LUNs:

| LUN | Role | Size (512B sectors) | Layout |
|---|---|---|---|
| `/dev/sda` | UserV (user data) | `disk_sectors - 8,454,832` (8 TB SSD: `15,619,598,336` = 7.27 TiB) | GPT: p1 200 MiB FAT32 EFI, p2 ~7.27 TiB user volume |
| `/dev/sdb` | HiddenV1 (cache/config) | `2,097,152` (1.00 GiB) | MBR: p1 512 MiB ext4 (CacheVolume), p2 511 MiB ext4 (hwcollect) |
| `/dev/sdc` | HiddenV2 (boot/swap) | `2,097,152` (1.00 GiB) | MBR: p1 489 MiB FAT16 (boot images/logs), p2 534.7 MiB Linux swap |
| `/dev/sdd` | HiddenV3 (A/B rootfs) | `4,194,304` (2.00 GiB) | MBR: p1 1.00 GiB ext4 (Slot A), p2 1023 MiB ext4 (Slot B) |

- Physical hidden region on SSD starts at `LBA = UserV_sectors` (`15,619,598,336` on 8 TB Samsung 870 QVO; `3,898,574,848` on stock 2 TB SanDisk X600) and spans `4.00 GiB` (`8,388,608` sectors), followed by zeroed tail padding.
- SMART pass-through works with `smartctl -d sat /dev/sda`.
- ATA TRIM (`Data Set Management TRIM`, deterministic zero read) is reported supported by the SSD through the bridge.

## Wireless & Peripherals

- **Wi-Fi 2.4 GHz**: Realtek `8189es` (SDIO), module `8189es.ko`, `nl80211` AP + managed (HT20/HT40).
- **Wi-Fi 5 GHz**: Realtek `8811au` (USB `0bda:a811`), module `8811au.ko`, `nl80211` AP + managed (VHT/HT).
- **SD Card Reader**: Realtek SD controller, module `rtksd_mod.ko` (`/dev/mmcblk0*`).
  > [!WARNING]
  > Stock `rtksd_mod.ko` (kernel `3.10.24`) pushes UHS-I SDXC cards to `SDR104` (~189–208 MHz) where marginal signal integrity causes `CR_TRANSFER_TO` / I/O errors or unreadable partition tables, and uses a `1 ms` hotplug debounce (`rtk_crsd_plug_timer`). KorraOS's `S05korra-modules` applies a SHA-256-verified 4-instruction in-RAM patch (`/run/rtksd_mod_sdr50.ko`, 0 SSD writes, no vendor binary redistributed) capping UHS-I to **`1.8 V SDR50` (100 MHz, `PAD_DRIVE=0x3f`, full 32×32 `CMD19` TX/RX tuning)** and raising hotplug debounce to **`400 ms`** (opt-out: `/etc/korraos-sd-sdr104`). Remaining physical controller limits: **SDUC (>2 TB)** is unsupported, **UHS-II** cards operate in UHS-I fallback mode, and electrically incompatible cards can still be read via an external USB card reader in the USB-A host port.
- **USB Host Port**: USB 2.0/3.0 external storage import (`ehci-hcd`, `ohci-hcd`, `xhci`).
- **GPIO / LEDs**: SoC GPIOs (`rtk_iso_gpio`: `gpio-78` = SD Copy physical button, `gpio-77` = Power button via `/dev/gpio` ioctl interrupt delivery; `gpio-41` = `crsd_power`), I2C GPIO expander (`i2c-0/0-0030/gpiochip81`), plus MCU-driven battery/status/sync-progress LEDs via `/dev/ttyS1`.

## Vendor Kernel 3.10.24-rtk-nas Capabilities

- Built-in (`=y`): `EXT4_FS`, `EFI_PARTITION`, `VFAT_FS`, `TMPFS`, `DEVTMPFS`, `FUSE_FS`, `BLK_DEV_LOOP`, `SWAP`, `BRIDGE`, `CFG80211`, `CFG80211_WEXT`, `CGROUPS`, `MEMCG_SWAP`, `EPOLL`, `INOTIFY_USER`, `CRYPTO_LZO`, `LZO_COMPRESS`, `LZO_DECOMPRESS`, `CRYPTO_SHA256`, `CRYPTO_AES`.
- Missing in stock kernel (to be built as `.ko` modules for 3.10.24): `ZSMALLOC`, `ZRAM`, `SQUASHFS`.
- Stock out-of-tree modules in `/lib/modules/3.10.24-rtk-nas/`: `8189es.ko`, `8811au.ko`, `rtksd_mod.ko`, `ufsd.ko`, `jnl.ko`, `pmxcache.ko`, `pmxfs.ko`, `ehci-hcd.ko`, `ohci-hcd.ko`, `rtk-ehci-hcd.ko`, `rtk-ohci-hcd.ko`, `crypto_hash.ko`, `sha1_generic.ko`, `autofs4.ko`, `nls_utf8.ko`.

## Hardware Feature Matrix

| Feature | Stock Mechanism | KorraOS Status | Evidence / Notes |
|---|---|---|---|
| Power button (on/off, short/long) | STM32F0 MCU (`/dev/ttyS1`) + `/dev/gpio` (`gpio-77`) | **LIVE VERIFIED (PASS)** | Short press battery LED; long press triggers `power_button_off` + `MCU_CMD_SW_POWEROFF (0x19)` clean rail cut with 0 EXT4 recovery across 10/10 cold cycles |
| SD Copy button | `/dev/gpio` (`gpio-78`, `SIGUSR2`) + MCU `0x15` | **LIVE VERIFIED (PASS)** | Physical press launches `korra-import --button` via `korra-hwd` (`SIGUSR2`), verified on 128 GB exFAT SDXC |
| Factory reset combo | STM32F0 MCU `0x07` -> `korra-net-reset` | IMPLEMENTED (script tested) | MCU RX `0x07` (Power + SD Copy ~10 s) dispatched by `korra-hwd` to `korra-net-reset`: resets Web UI password (`korra`), unlocks STA firewall & restores default AP (`KorraOS` / `korraos1234`) with zero data loss |
| Battery level / mV / charging / cycle count / chem ID | STM32F0 MCU (`/dev/ttyS1`) -> `/run/korra-hwd.json` | **LIVE VERIFIED (PASS)** | Live MCU `5.19`: %, charging true/false transition, mV (`3978–4198 mV`), cycles (`0`), Chemical ID (`0014`) |
| Critical battery shutdown (<=5%) | STM32F0 MCU `0x05` -> `korra-hwd` | UNIT TESTED | `korra-hwd` unit test #4 verified (`!charging && percent <= 5` -> `battery_critical` -> `poweroff` + `0x19`) |
| Thermal sensors (4 channels) & overheat protection | STM32F0 MCU `0x0F` / `0x12` -> `korra-hwd` | **LIVE VERIFIED (PASS)** | 4 live channels (`[33..37, 34..36, 25..26, 26..36] °C`), warn/crit thresholds active |
| System & Battery LEDs | MCU UART commands (`0x18`, `0x2A`) + MCU charging/DAS LEDs | **LIVE VERIFIED (PASS)** | Charging/battery LEDs, Wi-Fi/power white DAS transition, `sync_progress` (`0x2A`) wired in `korra-import` |
| Wi-Fi 2.4 GHz AP/STA (`8189es`) | `8189es.ko` (`nl80211`) | **LIVE VERIFIED (PASS)** | `KorraOS-2G` (ch 6) on `hostapd 2.12` |
| Wi-Fi 5 GHz AP/STA (`8811au`) | `8811au.ko` (`nl80211`) | **LIVE VERIFIED (PASS)** | `KorraOS-5G` (ch 40 HT40) AP + concurrent STA uplink (`wpa_supplicant`) |
| Internal 8 TB SSD (Samsung 870 QVO) | Patched ASM1151W bridge (`1007`) + `sda` | **LIVE VERIFIED (PASS)** | 7.2 TiB EXT4 (`noatime,nodiratime,commit=60`), SMART (`-d sat`), full TRIM, R/W + `drop_caches` SHA-256 verified up to **6.53 TiB** physical LBA |
| SD Card reader (`rtksd_mod.ko`) | `/dev/mmcblk0*` + `ufsd.ko` (exFAT/NTFS) / `vfat` | **LIVE VERIFIED (PASS)** | In-RAM `S05korra-modules` patch (`SDR50` 100 MHz + `CMD19` tuning + `400 ms` debounce): verified on 128 GB & 256 GB UHS-I exFAT SDXC cards that fail under stock `SDR104` (**28–36 MB/s**, 256 MiB stress read + double 42 MiB RAW SHA-256 match, 0 errors). Physical limits: SDUC (>2 TB) unsupported; UHS-II uses UHS-I fallback |
| External USB storage import | `ehci/ohci` + `korra-import` | **LIVE VERIFIED (PASS)** | 8 GB Transcend JetFlash FAT32 (`/dev/sde1`, 222.7 MiB): Pass 1 `copied: 2` SHA-256 PASS, Pass 2 `skipped: 2` dedup PASS |
| USB Mass Storage (DAS) mode | MCU `0x0A` (`switch_to_das`) + ASM1151W USB 3.0 Micro-B | **LIVE VERIFIED (PASS)** | Hot-plugging USB 3.0 Micro-B cleanly shuts down KorraOS & exposes `1058:2601` 7.3T EXT4 on host PC with 100% SHA-256 match; clean return to KorraOS on unplug |
| CPU frequency scaling | `cpufreq` (`ondemand`/`performance`, 500–1100 MHz) | VERIFIED | Live sysfs verified (`1099985` kHz) |
| UART debug console | `/dev/ttyS0` 115200 8N1 | VERIFIED | `getty` on `ttyS0` active |

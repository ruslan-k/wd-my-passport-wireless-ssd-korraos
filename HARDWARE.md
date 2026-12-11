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
- **USB Host Port**: USB 2.0/3.0 external storage import (`ehci-hcd`, `ohci-hcd`, `xhci`).
- **GPIO / LEDs**: SoC GPIOs (`39, 40, 42, 43, 47`), I2C GPIO expander (`i2c-0/0-0030/gpiochip81`), system LED sysfs (`/sys/class/leds/system_led/{color,blink}`), plus MCU-driven battery/status LEDs via `/dev/ttyS1`.

## Vendor Kernel 3.10.24-rtk-nas Capabilities

- Built-in (`=y`): `EXT4_FS`, `EFI_PARTITION`, `VFAT_FS`, `TMPFS`, `DEVTMPFS`, `FUSE_FS`, `BLK_DEV_LOOP`, `SWAP`, `BRIDGE`, `CFG80211`, `CFG80211_WEXT`, `CGROUPS`, `MEMCG_SWAP`, `EPOLL`, `INOTIFY_USER`, `CRYPTO_LZO`, `LZO_COMPRESS`, `LZO_DECOMPRESS`, `CRYPTO_SHA256`, `CRYPTO_AES`.
- Missing in stock kernel (to be built as `.ko` modules for 3.10.24): `ZSMALLOC`, `ZRAM`, `SQUASHFS`.
- Stock out-of-tree modules in `/lib/modules/3.10.24-rtk-nas/`: `8189es.ko`, `8811au.ko`, `rtksd_mod.ko`, `ufsd.ko`, `jnl.ko`, `pmxcache.ko`, `pmxfs.ko`, `ehci-hcd.ko`, `ohci-hcd.ko`, `rtk-ehci-hcd.ko`, `rtk-ohci-hcd.ko`, `crypto_hash.ko`, `sha1_generic.ko`, `autofs4.ko`, `nls_utf8.ko`.

## Hardware Feature Matrix

| Feature | Stock Mechanism | KorraOS Status | Evidence / Notes |
|---|---|---|---|
| Power button (on/off, short/long) | STM32F0 MCU (`/dev/ttyS1`) -> `mcu_daemon` | PENDING (P2) | Stock strings verified (`Receive MCU Power OFF notice`, `halt MCUPowerOff`) |
| SD Copy button | STM32F0 MCU -> `ButtonStorageTransfer.sh SD` | PENDING (P2) | Stock mechanism verified |
| Factory reset combo | STM32F0 MCU -> `Button_factoryRestore.sh` | PENDING (P2) | Stock mechanism verified |
| Battery level / mV / charging / cycle count | STM32F0 MCU (`/tmp/battery`, `/tmp/batterymV`, `/tmp/batteryCount`) | PENDING (P2) | Live stock readout verified (`charging 29`, `off 3945 mV`) |
| Critical battery shutdown (<=5%) | STM32F0 MCU -> `halt MCU5Percent` | PENDING (P2) | Stock mechanism verified |
| Thermal sensors (4 channels) & overheat protection | STM32F0 MCU (`/tmp/mcuTemperature`) + `MCU_Temp_Trigger.sh` | PENDING (P2) | Live stock readout verified (`39 43 27 27`) |
| System & Battery LEDs | `/sys/class/leds/system_led/` + MCU UART commands | PENDING (P2) | Stock `ledConfig.sh` + MCU cmd table under RE |
| Wi-Fi 2.4 GHz AP/STA (`8189es`) | `8189es.ko` (`nl80211`) | PENDING (P1/P3) | `iw phy` verified AP+managed on live device |
| Wi-Fi 5 GHz AP/STA (`8811au`) | `8811au.ko` (`nl80211`) | PENDING (P1/P3) | `iw phy` verified AP+managed; 3.25 MB/s HTTP verified |
| Internal 8 TB SSD (Samsung 870 QVO) | Patched ASM1151W bridge (`1007`) + `sda` | VERIFIED (stock) | Full 7.27 TiB capacity, R/W MD5, SMART (`-d sat`), TRIM verified |
| SD Card reader (`rtksd_mod.ko`) | `/dev/mmcblk0*` | PENDING (P2/P3) | Module present in `/lib/modules/3.10.24-rtk-nas/` |
| External USB storage import | `ehci/ohci/xhci` + `ButtonStorageTransfer.sh` | PENDING (P3) | Modules present |
| USB Mass Storage (DAS) mode | MCU DAS/NAS switch + ASM1151W USB upstream | VERIFIED (stock) | Confirmed 8 TB USB3 DAS read/write on host PC |
| CPU frequency scaling | `cpufreq` (`ondemand`/`performance`, 500–1100 MHz) | VERIFIED (stock) | Live sysfs verified (`1099985` kHz) |
| UART debug console | `/dev/ttyS0` 115200 8N1 | VERIFIED (stock) | Used in hardware bring-up |
